// Copyright Paul Manias (c) 2026.  SPDX-License-Identifier: LGPL-3.0-or-later
//
// Seeded cellular (Worley) noise over an unbounded jittered lattice, as used by CellularFX.
//
// Every integer cell (i, j) holds one feature, whose position, height and cell value are derived from a hash of the
// octave seed and the cell index.  Fields are evaluated per sample by an exact nearest-feature search, so the result
// depends only on the sampled lattice position and never on the extent of the area being drawn.
//
// All positions are in base lattice units, in which one base cell measures 1 x 1.  Mapping a filter primitive into
// lattice units is the caller's responsibility.

#pragma once

#include "cell_hash.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <numbers>
#include <utility>
#include <kotuku/modules/vector.h>

// Field modes share their values with WLF so that WorleyMode can be passed through unchanged.  CELL returns the
// seeded value of the nearest feature in the sharp path.

enum class cellular_mode : int {
   F1 = 0, F2_F1 = 1, F2 = 2, WEIGHTED = 3, PEAKS = 4, CELL = 5, CELL_RADIUS = 6, EDGE = 7
};

static_assert(int(cellular_mode::F1) IS int(WLF::F1));
static_assert(int(cellular_mode::F2_F1) IS int(WLF::F2_F1));
static_assert(int(cellular_mode::F2) IS int(WLF::F2));
static_assert(int(cellular_mode::WEIGHTED) IS int(WLF::WEIGHTED));
static_assert(int(cellular_mode::PEAKS) IS int(WLF::PEAKS));
static_assert(int(cellular_mode::CELL) IS int(WLF::CELL));
static_assert(int(cellular_mode::CELL_RADIUS) IS int(WLF::CELL_RADIUS));
static_assert(int(cellular_mode::EDGE) IS int(WLF::EDGE));

constexpr int CELLULAR_MAX_OCTAVES = 12;
constexpr int CELLULAR_MAX_PERIOD = 1<<20;
constexpr double CELLULAR_MAX_HEIGHT = 4.0;

// Cell indices stay exact while lattice positions remain below 2^52.

constexpr double CELLULAR_LATTICE_LIMIT = 4503599627370496.0;

// Sanity bound for the expanding search.  Even in the stretched Chebyshev case, the ring bound grows by at least
// 0.5 / sqrt(2) per ring, and the centre cell bounds the threshold by 2 sqrt(2) + 8 + 4.5.

constexpr int CELLULAR_MAX_RINGS = 48;

struct cellular_params {
   cellular_mode Mode = cellular_mode::F1;
   WLM Metric = WLM::EUCLIDEAN;
   int64_t Seed = 0;
   double Jitter = 1.0;      // [0, 1]; 0 places every feature at its cell centre
   double HeightMin = 0.0;   // [-4, 4]; swapped with HeightMax if greater
   double HeightMax = 1.0;   // [-4, 4]
   int Octaves = 1;          // [1, 12]
   double Persistence = 0.5; // [0, 1]
   double Lacunarity = 2.0;  // [1, 8]
   int PeriodX = 0;          // Horizontal repeat in base cells; 0 disables
   int PeriodY = 0;          // Vertical repeat in base cells; 0 disables
   double Smoothness = 0.0;  // [0, 1]; 0 selects sharp Voronoi
   double Anisotropy = 0.0;  // [0, 1]; 0 disables per-feature stretch
};

// Per-octave state.  A period of zero disables wrapping on that axis.

struct cellular_layer {
   uint64_t Seed;
   double Frequency;
   double Amplitude;
   int64_t PeriodX, PeriodY;
};

//********************************************************************************************************************
// Converts a period in base cells to a whole number of scaled cells.  Zero disables wrapping.

inline bool cellular_layer_period(int Period, double Scale, int MaxPeriod, int64_t &Result)
{
   Result = 0;
   if (Period IS 0) return true;
   if ((Period < 0) or (not (Scale > 0.0)) or (not std::isfinite(Scale))) return false;
   const double cells = double(Period) / Scale;
   const double whole = std::round(cells);
   if ((not std::isfinite(cells)) or (std::abs(cells - whole) > 1e-6)) return false;
   if ((whole < 1.0) or (whole > double(MaxPeriod))) return false;
   Result = int64_t(whole);
   return true;
}

//********************************************************************************************************************
// Distance metrics.  Dx and Dy must be non-negative.

template <WLM Metric> inline double cellular_distance(double Dx, double Dy)
{
   if constexpr (Metric IS WLM::MANHATTAN) return Dx + Dy;
   else if constexpr (Metric IS WLM::CHEBYSHEV) return (Dx > Dy) ? Dx : Dy;
   else if constexpr (Metric IS WLM::OCTAGONAL) return std::max({ Dx, Dy, (Dx + Dy) / std::numbers::sqrt2 });
   else return std::sqrt((Dx * Dx) + (Dy * Dy));
}

//********************************************************************************************************************
// Checks combinations of parameters that individual field setters cannot.  Ranges of single values are the
// responsibility of the setters.  Rotation of a periodic domain is not represented here and must be checked by the
// caller.

inline ERR cellular_check(const cellular_params &Params)
{
   if ((Params.Mode IS cellular_mode::CELL_RADIUS) or (Params.Mode IS cellular_mode::EDGE)) {
      if ((Params.Metric != WLM::EUCLIDEAN) or (Params.Anisotropy != 0.0)) return ERR::InvalidValue;
   }

   if (((Params.PeriodX > 0) or (Params.PeriodY > 0)) and (Params.Octaves > 1)) {
      if (Params.Lacunarity != std::trunc(Params.Lacunarity)) return ERR::InvalidValue;
   }

   return ERR::Okay;
}

//********************************************************************************************************************

class cellular_sampler {
   using eval_fn = double (*)(const cellular_layer &, double, double, double, double, double, double, double);

   cellular_params m_params;
   cellular_layer m_layers[CELLULAR_MAX_OCTAVES];
   int m_octaves;
   double m_height_min, m_height_max;
   double m_amplitude_scale;
   double m_smoothing, m_stretch;
   eval_fn m_evaluators[2][2]; // Indexed by smoothing, then anisotropy
   eval_fn m_eval;

   // Accumulate relative to the smallest value seen so far.  PEAKS uses the same minimum over negated values.

   template <bool Blend = false> struct smooth_minimum {
      double Minimum = std::numeric_limits<double>::infinity();
      double Weight = 0.0;
      double WeightedValue = 0.0;

      void add(double Value, double Smoothing, uint64_t Key = 0) {
         if (Value < Minimum) {
            const double scale = std::exp((Value - Minimum) / Smoothing);
            Weight = Weight * scale + 1.0;
            if constexpr (Blend) WeightedValue = WeightedValue * scale + cellular_hash(Key, 3);
            Minimum = Value;
         }
         else {
            const double weight = std::exp((Minimum - Value) / Smoothing);
            Weight += weight;
            if constexpr (Blend) WeightedValue += weight * cellular_hash(Key, 3);
         }
      }

      double value(double Smoothing) const {
         if constexpr (Blend) return WeightedValue / Weight;
         else return Minimum - Smoothing * std::log(Weight);
      }
   };

   // Combine bisectors using 1 - product(1 - exp(-distance / smoothing)). A zero bisector gives the same result
   // from either cell, and flattening the slope there also makes the blend join smoothly across their border.

   struct smooth_edge {
      double Distance = std::numeric_limits<double>::infinity();

      void add(double Value, double Smoothing) {
         const double nearest = std::max(0.0, std::min(Distance, Value));
         const double farthest = std::max(Distance, Value);
         const double weight = std::exp((nearest - farthest) / Smoothing);
         Distance = nearest - Smoothing * std::log1p(weight * -std::expm1(-nearest / Smoothing));
      }

      double value(double Smoothing) const {
         const double distance = std::max(0.0, Distance);
         return distance * (distance / (distance + Smoothing));
      }
   };

   // Lower bound of the distance from (X, Y) to any feature of cell (I, J), using the box that contains every
   // possible feature position.

   template <WLM Metric>
   static double cell_bound_at(double X, double Y, int64_t I, int64_t J, double HalfJitter) {
      const double cx = double(I) + 0.5;
      const double cy = double(J) + 0.5;
      const double gx = std::max(0.0, std::abs(X - cx) - HalfJitter);
      const double gy = std::max(0.0, std::abs(Y - cy) - HalfJitter);
      return cellular_distance<Metric>(gx, gy);
   }

   // Lower bound of the distance from a sample in cell (I0, J0) to any feature in ring Ring or beyond.  Every metric
   // is at least the Chebyshev distance, which is at least the gap on the axis that is Ring cells away.

   static double ring_bound_at(int Ring, double HalfJitter) {
      return double(Ring) - 0.5 - HalfJitter;
   }

   // Calls Visit(I, J) for every cell in the square ring Ring cells away from (I0, J0).

   template <class T> static void visit_ring(int64_t I0, int64_t J0, int Ring, T &&Visit) {
      if (Ring IS 0) {
         Visit(I0, J0);
         return;
      }

      for (int64_t i = I0 - Ring; i <= I0 + Ring; i++) {
         Visit(i, J0 - Ring);
         Visit(i, J0 + Ring);
      }

      for (int64_t j = J0 - Ring + 1; j < J0 + Ring; j++) {
         Visit(I0 - Ring, j);
         Visit(I0 + Ring, j);
      }
   }

   // Work relative to the sample's lattice cell to retain the sub-cell offsets at large coordinates.

   template <cellular_mode Mode, bool Smooth = false>
   static double evaluate_bisector(const cellular_layer &Layer, double X, double Y, double Jitter, double, double,
      double Smoothing, double) {
      const auto i0 = int64_t(std::floor(X)), j0 = int64_t(std::floor(Y));
      const double x = X - double(i0), y = Y - double(j0);
      if constexpr (not Smooth) {
         if (Jitter IS 0.0) {
            const double radius = std::max(std::abs(x - 0.5), std::abs(y - 0.5));
            if constexpr (Mode IS cellular_mode::CELL_RADIUS) return 2.0 * radius;
            else return 0.5 - radius;
         }
      }

      auto feature = [&](int64_t I, int64_t J) {
         const double cx = double(I) + 0.5, cy = double(J) + 0.5;
         if (Jitter IS 0.0) return std::pair(cx, cy);
         const auto key = cellular_cell_key(Layer.Seed, cellular_wrap(i0 + I, Layer.PeriodX),
            cellular_wrap(j0 + J, Layer.PeriodY));
         return std::pair(cx + Jitter * (cellular_hash(key, 0) - 0.5),
            cy + Jitter * (cellular_hash(key, 1) - 0.5));
      };

      double nearest_sq = std::numeric_limits<double>::infinity();
      double sx = 0, sy = 0;
      [[maybe_unused]] int64_t si = 0, sj = 0;
      for (int ring = 0; ; ring++) {
         visit_ring(0, 0, ring, [&](int64_t I, int64_t J) {
            const auto [fx, fy] = feature(I, J);
            const double dx = x - fx, dy = y - fy;
            const double dist_sq = dx * dx + dy * dy;
            if (dist_sq < nearest_sq) {
               nearest_sq = dist_sq;
               sx = fx;
               sy = fy;
               if constexpr (Mode IS cellular_mode::EDGE) {
                  si = I;
                  sj = J;
               }
            }
         });
         const double bound = ring_bound_at(ring + 1, Jitter * 0.5);
         if (bound * bound >= nearest_sq) break;
      }

      // Every Voronoi point is within sqrt(2) of its seed since its own lattice square contains a feature.
      // Only seeds within 2 sqrt(2) of S can bound its cell, and these lie within three rings of S's square.
      const double dx = x - sx, dy = y - sy;
      if constexpr (Mode IS cellular_mode::EDGE) {
         return cell_edge<Smooth>(feature, si, sj, dx, dy, std::sqrt(nearest_sq), Jitter * 0.5, Smoothing);
      }
      else {
         if (nearest_sq IS 0.0) return 0.0;
         // Along the ray S + t (X - S), each bisector bounds t from above.  Take the largest reciprocal.
         const auto ri = int64_t(std::floor(sx)), rj = int64_t(std::floor(sy));
         double fraction = 0;
         for (int ring = 0; ring <= 3; ring++) {
            visit_ring(ri, rj, ring, [&](int64_t I, int64_t J) {
               const auto [fx, fy] = feature(I, J);
               const double vx = fx - sx, vy = fy - sy;
               const double projection = dx * vx + dy * vy;
               if (projection > 0.0) fraction = std::max(fraction, 2.0 * projection / (vx * vx + vy * vy));
            });
            const double bound = ring_bound_at(ring + 1, Jitter * 0.5);
            if (fraction * fraction * bound * bound >= 4.0 * nearest_sq) break;
         }
         return std::min(1.0, fraction);
      }
   }

   template <bool Smooth, class Feature>
   static double cell_edge(const Feature &Position, int64_t I, int64_t J, double Dx, double Dy,
      double NearestDistance, double HalfJitter, double Smoothing) {
      const auto [sx, sy] = Position(I, J);
      [[maybe_unused]] smooth_edge smooth;
      [[maybe_unused]] double best = std::numeric_limits<double>::infinity();
      for (int ring = 1; ring <= 3; ring++) {
         visit_ring(I, J, ring, [&](int64_t OtherI, int64_t OtherJ) {
            const auto [fx, fy] = Position(OtherI, OtherJ);
            const double vx = fx - sx, vy = fy - sy;
            const double length_sq = vx * vx + vy * vy;
            if (length_sq <= 0.0) return;
            const double distance = (length_sq - 2.0 * (Dx * vx + Dy * vy)) / (2.0 * std::sqrt(length_sq));
            if constexpr (Smooth) smooth.add(distance, Smoothing);
            else best = std::min(best, distance);
         });
         if constexpr (not Smooth) {
            const double next_bound = 0.5 * ring_bound_at(ring + 1, HalfJitter) - NearestDistance;
            if (next_bound >= best) break;
         }
      }
      if constexpr (Smooth) return smooth.value(Smoothing);
      else return std::max(0.0, best);
   }

   // Evaluates one octave at lattice position (X, Y) with the given feature jitter and height range.

   template <WLM Metric, cellular_mode Mode, bool Smooth, bool Anisotropic>
   static double evaluate(const cellular_layer &Layer, double X, double Y, double Jitter, double HeightMin,
      double HeightMax, double Smoothing, double Stretch) {
      const auto i0 = int64_t(std::floor(X));
      const auto j0 = int64_t(std::floor(Y));
      const double x = X - double(i0), y = Y - double(j0);
      const double half_jitter = Jitter * 0.5;

      [[maybe_unused]] double inverse_stretch, beta;
      if constexpr (Anisotropic) {
         inverse_stretch = 1.0 / Stretch;
         beta = inverse_stretch;
         if constexpr ((Metric IS WLM::CHEBYSHEV) or (Metric IS WLM::OCTAGONAL)) beta /= std::numbers::sqrt2;
      }

      [[maybe_unused]] smooth_minimum<Mode IS cellular_mode::CELL> smooth;
      [[maybe_unused]] const double cutoff = Smooth ? 18.0 * Smoothing : 0.0;
      [[maybe_unused]] double f1 = std::numeric_limits<double>::infinity();
      [[maybe_unused]] double f2 = std::numeric_limits<double>::infinity();
      [[maybe_unused]] double best;
      [[maybe_unused]] uint64_t best_key = 0;

      if constexpr (Mode IS cellular_mode::PEAKS) best = -std::numeric_limits<double>::infinity();
      else best = std::numeric_limits<double>::infinity();

      // The smallest lower bound at which a cell can no longer change the result.

      auto threshold = [&]() -> double {
         if constexpr (Smooth) {
            if constexpr ((Mode IS cellular_mode::WEIGHTED) or (Mode IS cellular_mode::PEAKS)) {
               return smooth.Minimum + HeightMax + cutoff;
            }
            else return smooth.Minimum + cutoff;
         }
         else if constexpr ((Mode IS cellular_mode::F1) or (Mode IS cellular_mode::CELL)) return f1;
         else if constexpr ((Mode IS cellular_mode::F2) or (Mode IS cellular_mode::F2_F1)) return f2;
         else if constexpr (Mode IS cellular_mode::WEIGHTED) return best + HeightMax;
         else return HeightMax - best;
      };

      auto visit = [&](int64_t I, int64_t J) {
         const int64_t i = I - i0, j = J - j0;
         if constexpr (Anisotropic) {
            if (beta * cell_bound_at<WLM::EUCLIDEAN>(x, y, i, j, half_jitter) >= threshold()) return;
         }
         else if (cell_bound_at<Metric>(x, y, i, j, half_jitter) >= threshold()) return;

         const uint64_t key = cellular_cell_key(Layer.Seed, cellular_wrap(I, Layer.PeriodX),
            cellular_wrap(J, Layer.PeriodY));
         const double dx = x - (double(i) + 0.5 + Jitter * (cellular_hash(key, 0) - 0.5));
         const double dy = y - (double(j) + 0.5 + Jitter * (cellular_hash(key, 1) - 0.5));
         double dist;
         if constexpr (Anisotropic) {
            const double angle = std::numbers::pi * cellular_hash(key, 4);
            const double cos_angle = std::cos(angle), sin_angle = std::sin(angle);
            const double u = (dx * cos_angle + dy * sin_angle) * inverse_stretch;
            const double v = (dy * cos_angle - dx * sin_angle) * Stretch;
            if constexpr (Metric IS WLM::EUCLIDEAN) dist = cellular_distance<Metric>(std::abs(u), std::abs(v));
            else {
               // Measure in lattice axes so the transform becomes the identity as Stretch approaches 1.
               const double sx = u * cos_angle - v * sin_angle;
               const double sy = u * sin_angle + v * cos_angle;
               dist = cellular_distance<Metric>(std::abs(sx), std::abs(sy));
            }
         }
         else dist = cellular_distance<Metric>(std::abs(dx), std::abs(dy));

         if constexpr ((Mode IS cellular_mode::WEIGHTED) or (Mode IS cellular_mode::PEAKS)) {
            const double height = HeightMin + ((HeightMax - HeightMin) * cellular_hash(key, 2));
            if constexpr (Smooth) smooth.add(dist - height, Smoothing);
            else if constexpr (Mode IS cellular_mode::WEIGHTED) best = std::min(best, dist - height);
            else best = std::max(best, height - dist);
         }
         else if constexpr (Smooth) smooth.add(dist, Smoothing, key);
         else if (dist < f1) {
            f2 = f1;
            f1 = dist;
            if constexpr (Mode IS cellular_mode::CELL) best_key = key;
         }
         else if (dist < f2) f2 = dist;
      };

      for (int ring = 0; ring < CELLULAR_MAX_RINGS; ring++) {
         visit_ring(i0, j0, ring, visit);
         double bound = ring_bound_at(ring + 1, half_jitter);
         if constexpr (Anisotropic) bound *= beta;
         if (not (bound < threshold())) break;
         assert(ring + 1 < CELLULAR_MAX_RINGS);
      }

      if constexpr (Smooth) {
         if constexpr (Mode IS cellular_mode::PEAKS) return -smooth.value(Smoothing);
         else return smooth.value(Smoothing);
      }
      else if constexpr (Mode IS cellular_mode::F1) return f1;
      else if constexpr (Mode IS cellular_mode::F2) return f2;
      else if constexpr (Mode IS cellular_mode::F2_F1) return f2 - f1;
      else if constexpr (Mode IS cellular_mode::CELL) return cellular_hash(best_key, 3);
      else return best;
   }

   template <WLM Metric, bool Smooth, bool Anisotropic>
   static eval_fn select_mode(cellular_mode Mode) {
      switch (Mode) {
         case cellular_mode::F2_F1:    return &evaluate<Metric, cellular_mode::F2_F1, false, Anisotropic>;
         case cellular_mode::F2:       return &evaluate<Metric, cellular_mode::F2, false, Anisotropic>;
         case cellular_mode::WEIGHTED: return &evaluate<Metric, cellular_mode::WEIGHTED, Smooth, Anisotropic>;
         case cellular_mode::PEAKS:    return &evaluate<Metric, cellular_mode::PEAKS, Smooth, Anisotropic>;
         case cellular_mode::CELL:     return &evaluate<Metric, cellular_mode::CELL, Smooth, Anisotropic>;
         default:                      return &evaluate<Metric, cellular_mode::F1, Smooth, Anisotropic>;
      }
   }

   template <bool Smooth, bool Anisotropic> static eval_fn select_eval(const cellular_params &Params) {
      if (Params.Mode IS cellular_mode::CELL_RADIUS) return &evaluate_bisector<cellular_mode::CELL_RADIUS>;
      if (Params.Mode IS cellular_mode::EDGE) return &evaluate_bisector<cellular_mode::EDGE, Smooth>;
      switch (Params.Metric) {
         case WLM::MANHATTAN: return select_mode<WLM::MANHATTAN, Smooth, Anisotropic>(Params.Mode);
         case WLM::CHEBYSHEV: return select_mode<WLM::CHEBYSHEV, Smooth, Anisotropic>(Params.Mode);
         case WLM::OCTAGONAL: return select_mode<WLM::OCTAGONAL, Smooth, Anisotropic>(Params.Mode);
         default:             return select_mode<WLM::EUCLIDEAN, Smooth, Anisotropic>(Params.Mode);
      }
   }

   template <class Profile>
   double sample_shaped(double X, double Y, double Jitter, double HeightMin, double HeightMax, double Persistence,
      eval_fn Eval, double Smoothing, double Stretch, Profile &Shape) const {
      const double jitter = std::clamp(Jitter, 0.0, 1.0);
      const double h_min = std::clamp(std::min(HeightMin, HeightMax), -CELLULAR_MAX_HEIGHT, CELLULAR_MAX_HEIGHT);
      const double h_max = std::clamp(std::max(HeightMin, HeightMax), -CELLULAR_MAX_HEIGHT, CELLULAR_MAX_HEIGHT);
      if (m_octaves IS 1) return Shape(Eval(m_layers[0], X, Y, jitter, h_min, h_max, Smoothing, Stretch));

      const double persistence = std::clamp(Persistence, 0.0, 1.0);
      double amplitude = 1.0;
      double weight_total = 0.0;
      double total = 0.0;
      for (int k=0; k < m_octaves; k++) {
         if (amplitude IS 0.0) break;
         const auto &layer = m_layers[k];
         total += amplitude * Shape(Eval(layer, X * layer.Frequency, Y * layer.Frequency,
            jitter, h_min, h_max, Smoothing, Stretch));
         weight_total += amplitude;
         amplitude *= persistence;
      }
      return total * (1.0 / weight_total);
   }

public:
   // Params must satisfy the documented ranges and cellular_check().  Out-of-range octave counts are clamped.

   explicit cellular_sampler(const cellular_params &Params) : m_params(Params) {
      m_octaves = std::clamp(Params.Octaves, 1, CELLULAR_MAX_OCTAVES);
      m_height_min = std::min(Params.HeightMin, Params.HeightMax);
      m_height_max = std::max(Params.HeightMin, Params.HeightMax);

      double frequency = 1.0;
      double amplitude = 1.0;
      double total = 0;
      for (int k=0; k < m_octaves; k++) {
         // Integer lacunarity is required for periodic octaves above 0, so the period products are exact.
         const double scale = std::pow(Params.Lacunarity, k);
         m_layers[k] = {
            .Seed      = cellular_octave_seed(Params.Seed, k),
            .Frequency = frequency,
            .Amplitude = amplitude,
            .PeriodX   = (Params.PeriodX > 0) ? int64_t(std::llround(double(Params.PeriodX) * scale)) : 0,
            .PeriodY   = (Params.PeriodY > 0) ? int64_t(std::llround(double(Params.PeriodY) * scale)) : 0
         };
         total += amplitude;
         frequency *= Params.Lacunarity;
         amplitude *= Params.Persistence;
      }
      m_amplitude_scale = 1.0 / total;

      m_evaluators[0][0] = select_eval<false, false>(Params);
      m_evaluators[0][1] = select_eval<false, true>(Params);
      m_evaluators[1][0] = select_eval<true, false>(Params);
      m_evaluators[1][1] = select_eval<true, true>(Params);
      m_smoothing = 0.25 * Params.Smoothness;
      const bool anisotropic = Params.Anisotropy > 0.0;
      m_stretch = anisotropic ? std::exp2(Params.Anisotropy) : 1.0;
      m_eval = m_evaluators[m_smoothing > 0.0][anisotropic];
   }

   // Returns true if every lattice position within Extent base units of the origin keeps exact cell indices at the
   // highest octave.

   bool lattice_fits(double Extent) const {
      const double extent = std::abs(Extent) * std::pow(m_params.Lacunarity, m_octaves - 1);
      return std::isfinite(extent) and (extent < CELLULAR_LATTICE_LIMIT);
   }

   // The amplitude-weighted mean of all octaves at base lattice position (X, Y).

   double sample(double X, double Y) const {
      if (m_octaves IS 1) {
         return m_eval(m_layers[0], X, Y, m_params.Jitter, m_height_min, m_height_max, m_smoothing, m_stretch);
      }

      double total = 0;
      for (int k=0; k < m_octaves; k++) {
         const auto &layer = m_layers[k];
         if (layer.Amplitude IS 0.0) break;
         total += layer.Amplitude * m_eval(layer, X * layer.Frequency, Y * layer.Frequency, m_params.Jitter,
            m_height_min, m_height_max, m_smoothing, m_stretch);
      }
      return total * m_amplitude_scale;
   }

   // Per-sample evaluation with parameter maps and optional octave shaping.
   // Matches sample() identically when given the constant parameters and the identity profile.

   template <class Profile = std::identity>
   double sample(double X, double Y, double Jitter, double HeightMin, double HeightMax, double Persistence,
      Profile Shape = {}) const {
      return sample_shaped(X, Y, Jitter, HeightMin, HeightMax, Persistence, m_eval, m_smoothing, m_stretch, Shape);
   }

   // Overrides anisotropy and smoothing per sample.  The caller must enforce mode compatibility for mapped fields.

   template <class Profile = std::identity>
   double sample(double X, double Y, double Jitter, double HeightMin, double HeightMax, double Persistence,
      double Smoothness, double Anisotropy, Profile Shape = {}) const {
      const double smoothing = 0.25 * std::clamp(Smoothness, 0.0, 1.0);
      const bool anisotropic = Anisotropy > 0.0;
      const double stretch = anisotropic ? std::exp2(std::min(Anisotropy, 1.0)) : 1.0;
      return sample_shaped(X, Y, Jitter, HeightMin, HeightMax, Persistence,
         m_evaluators[smoothing > 0.0][anisotropic], smoothing, stretch, Shape);
   }
};
