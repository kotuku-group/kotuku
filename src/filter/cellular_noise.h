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
#include <utility>
#include <kotuku/modules/vector.h>

// Field modes share their values with WLF so that WorleyMode can be passed through unchanged.  CELL returns the
// seeded value of the nearest feature, which is constant within each cell.

enum class cellular_mode : int { F1 = 0, F2_F1 = 1, F2 = 2, WEIGHTED = 3, PEAKS = 4, CELL = 5, CELL_RADIUS = 6 };

static_assert(int(cellular_mode::F1) IS int(WLF::F1));
static_assert(int(cellular_mode::F2_F1) IS int(WLF::F2_F1));
static_assert(int(cellular_mode::F2) IS int(WLF::F2));
static_assert(int(cellular_mode::WEIGHTED) IS int(WLF::WEIGHTED));
static_assert(int(cellular_mode::PEAKS) IS int(WLF::PEAKS));
static_assert(int(cellular_mode::CELL) IS int(WLF::CELL));
static_assert(int(cellular_mode::CELL_RADIUS) IS int(WLF::CELL_RADIUS));

constexpr int CELLULAR_MAX_OCTAVES = 12;
constexpr int CELLULAR_MAX_PERIOD = 1<<20;
constexpr double CELLULAR_MAX_HEIGHT = 4.0;

// Cell indices stay exact while lattice positions remain below 2^52.

constexpr double CELLULAR_LATTICE_LIMIT = 4503599627370496.0;

// The search never needs to visit more rings than this while heights lie within +/- CELLULAR_MAX_HEIGHT.  The
// worst case is WEIGHTED or PEAKS under the Manhattan metric with the full height range, which completes in ring 10.

constexpr int CELLULAR_MAX_RINGS = 12;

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
   else return std::sqrt((Dx * Dx) + (Dy * Dy));
}

//********************************************************************************************************************
// Checks combinations of parameters that individual field setters cannot.  Ranges of single values are the
// responsibility of the setters.  Rotation of a periodic domain is not represented here and must be checked by the
// caller.

inline ERR cellular_check(const cellular_params &Params)
{
   if ((Params.Mode IS cellular_mode::CELL_RADIUS) and (Params.Metric != WLM::EUCLIDEAN)) return ERR::InvalidValue;
   if ((Params.Mode IS cellular_mode::CELL) and (Params.Octaves > 1)) return ERR::InvalidValue;

   if (((Params.PeriodX > 0) or (Params.PeriodY > 0)) and (Params.Octaves > 1)) {
      if (Params.Lacunarity != std::trunc(Params.Lacunarity)) return ERR::InvalidValue;
   }

   return ERR::Okay;
}

//********************************************************************************************************************

class cellular_sampler {
   using eval_fn = double (*)(const cellular_layer &, double, double, double, double, double);

   cellular_params m_params;
   cellular_layer m_layers[CELLULAR_MAX_OCTAVES];
   int m_octaves;
   double m_height_min, m_height_max;
   double m_amplitude_scale;
   eval_fn m_eval;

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
   static double cell_radius(const cellular_layer &Layer, double X, double Y, double Jitter, double, double) {
      const auto i0 = int64_t(std::floor(X)), j0 = int64_t(std::floor(Y));
      const double x = X - double(i0), y = Y - double(j0);
      if (Jitter IS 0.0) return 2.0 * std::max(std::abs(x - 0.5), std::abs(y - 0.5));

      auto feature = [&](int64_t I, int64_t J) {
         const auto key = cellular_cell_key(Layer.Seed, cellular_wrap(i0 + I, Layer.PeriodX),
            cellular_wrap(j0 + J, Layer.PeriodY));
         return std::pair(double(I) + 0.5 + Jitter * (cellular_hash(key, 0) - 0.5),
            double(J) + 0.5 + Jitter * (cellular_hash(key, 1) - 0.5));
      };

      double nearest_sq = std::numeric_limits<double>::infinity();
      double sx = 0, sy = 0;
      for (int ring = 0; ; ring++) {
         visit_ring(0, 0, ring, [&](int64_t I, int64_t J) {
            const auto [fx, fy] = feature(I, J);
            const double dx = x - fx, dy = y - fy;
            const double dist_sq = dx * dx + dy * dy;
            if (dist_sq < nearest_sq) {
               nearest_sq = dist_sq;
               sx = fx;
               sy = fy;
            }
         });
         const double bound = ring_bound_at(ring + 1, Jitter * 0.5);
         if (bound * bound >= nearest_sq) break;
      }
      if (nearest_sq IS 0.0) return 0.0;

      // Along the ray S + t (X - S), each competitor gives an upper bound on t at its bisector.
      // The largest reciprocal is the requested fraction.  Every Voronoi point is within sqrt(2)
      // of its seed (its own lattice square contains a feature), so only seeds within 2 sqrt(2)
      // of S can bound its cell.  These lie within three lattice rings of S's square.
      const double dx = x - sx, dy = y - sy;
      const auto si = int64_t(std::floor(sx)), sj = int64_t(std::floor(sy));
      double fraction = 0;
      for (int ring = 0; ring <= 3; ring++) {
         visit_ring(si, sj, ring, [&](int64_t I, int64_t J) {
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

   // Evaluates one octave at lattice position (X, Y) with the given feature jitter and height range.

   template <WLM Metric, cellular_mode Mode>
   static double evaluate(const cellular_layer &Layer, double X, double Y, double Jitter, double HeightMin,
      double HeightMax) {
      const auto i0 = int64_t(std::floor(X));
      const auto j0 = int64_t(std::floor(Y));
      const double half_jitter = Jitter * 0.5;

      [[maybe_unused]] double f1 = std::numeric_limits<double>::infinity();
      [[maybe_unused]] double f2 = std::numeric_limits<double>::infinity();
      [[maybe_unused]] double best;
      [[maybe_unused]] uint64_t best_key = 0;

      if constexpr (Mode IS cellular_mode::PEAKS) best = -std::numeric_limits<double>::infinity();
      else best = std::numeric_limits<double>::infinity();

      // The smallest lower bound at which a cell can no longer change the result.

      auto threshold = [&]() -> double {
         if constexpr ((Mode IS cellular_mode::F1) or (Mode IS cellular_mode::CELL)) return f1;
         else if constexpr ((Mode IS cellular_mode::F2) or (Mode IS cellular_mode::F2_F1)) return f2;
         else if constexpr (Mode IS cellular_mode::WEIGHTED) return best + HeightMax;
         else return HeightMax - best;
      };

      auto visit = [&](int64_t I, int64_t J) {
         if (cell_bound_at<Metric>(X, Y, I, J, half_jitter) >= threshold()) return;

         const uint64_t key = cellular_cell_key(Layer.Seed, cellular_wrap(I, Layer.PeriodX),
            cellular_wrap(J, Layer.PeriodY));
         const double fx = double(I) + 0.5 + Jitter * (cellular_hash(key, 0) - 0.5);
         const double fy = double(J) + 0.5 + Jitter * (cellular_hash(key, 1) - 0.5);
         const double dist = cellular_distance<Metric>(std::abs(X - fx), std::abs(Y - fy));

         if constexpr ((Mode IS cellular_mode::WEIGHTED) or (Mode IS cellular_mode::PEAKS)) {
            const double height = HeightMin + ((HeightMax - HeightMin) * cellular_hash(key, 2));
            if constexpr (Mode IS cellular_mode::WEIGHTED) best = std::min(best, dist - height);
            else best = std::max(best, height - dist);
         }
         else if (dist < f1) {
            f2 = f1;
            f1 = dist;
            if constexpr (Mode IS cellular_mode::CELL) best_key = key;
         }
         else if (dist < f2) f2 = dist;
      };

      int ring = 0;
      do {
         visit_ring(i0, j0, ring, visit);
         ring++;
         assert(ring < CELLULAR_MAX_RINGS);
      } while ((ring_bound_at(ring, half_jitter) < threshold()) and (ring < CELLULAR_MAX_RINGS));

      if constexpr (Mode IS cellular_mode::F1) return f1;
      else if constexpr (Mode IS cellular_mode::F2) return f2;
      else if constexpr (Mode IS cellular_mode::F2_F1) return f2 - f1;
      else if constexpr (Mode IS cellular_mode::CELL) return cellular_hash(best_key, 3);
      else return best;
   }

   template <WLM Metric> static eval_fn select_mode(cellular_mode Mode) {
      switch (Mode) {
         case cellular_mode::F2_F1:    return &evaluate<Metric, cellular_mode::F2_F1>;
         case cellular_mode::F2:       return &evaluate<Metric, cellular_mode::F2>;
         case cellular_mode::WEIGHTED: return &evaluate<Metric, cellular_mode::WEIGHTED>;
         case cellular_mode::PEAKS:    return &evaluate<Metric, cellular_mode::PEAKS>;
         case cellular_mode::CELL:     return &evaluate<Metric, cellular_mode::CELL>;
         default:                      return &evaluate<Metric, cellular_mode::F1>;
      }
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

      if (Params.Mode IS cellular_mode::CELL_RADIUS) m_eval = &cell_radius;
      else if (Params.Metric IS WLM::MANHATTAN) m_eval = select_mode<WLM::MANHATTAN>(Params.Mode);
      else if (Params.Metric IS WLM::CHEBYSHEV) m_eval = select_mode<WLM::CHEBYSHEV>(Params.Mode);
      else m_eval = select_mode<WLM::EUCLIDEAN>(Params.Mode);
   }

   // Returns true if every lattice position within Extent base units of the origin keeps exact cell indices at the
   // highest octave.

   bool lattice_fits(double Extent) const {
      const double extent = std::abs(Extent) * std::pow(m_params.Lacunarity, m_octaves - 1);
      return std::isfinite(extent) and (extent < CELLULAR_LATTICE_LIMIT);
   }

   // The amplitude-weighted mean of all octaves at base lattice position (X, Y).

   double sample(double X, double Y) const {
      if (m_octaves IS 1) return m_eval(m_layers[0], X, Y, m_params.Jitter, m_height_min, m_height_max);

      double total = 0;
      for (int k=0; k < m_octaves; k++) {
         const auto &layer = m_layers[k];
         if (layer.Amplitude IS 0.0) break;
         total += layer.Amplitude * m_eval(layer, X * layer.Frequency, Y * layer.Frequency, m_params.Jitter,
            m_height_min, m_height_max);
      }
      return total * m_amplitude_scale;
   }

   // Per-sample mapped evaluation for parameter maps.  Matches sample() identically when given the constant parameters.

   template<class Profile = std::identity>
   double sample(double X, double Y, double Jitter, double HeightMin, double HeightMax, double Persistence,
      Profile Shape = {}) const {
      const double jitter = std::clamp(Jitter, 0.0, 1.0);
      const double h_min = std::clamp(std::min(HeightMin, HeightMax), -CELLULAR_MAX_HEIGHT, CELLULAR_MAX_HEIGHT);
      const double h_max = std::clamp(std::max(HeightMin, HeightMax), -CELLULAR_MAX_HEIGHT, CELLULAR_MAX_HEIGHT);
      if (m_octaves IS 1) return Shape(m_eval(m_layers[0], X, Y, jitter, h_min, h_max));

      const double persistence = std::clamp(Persistence, 0.0, 1.0);
      double amplitude = 1.0;
      double weight_total = 0.0;
      double total = 0.0;
      for (int k=0; k < m_octaves; k++) {
         if (amplitude IS 0.0) break;
         const auto &layer = m_layers[k];
         total += amplitude * Shape(m_eval(layer, X * layer.Frequency, Y * layer.Frequency, jitter, h_min, h_max));
         weight_total += amplitude;
         amplitude *= persistence;
      }
      return total * (1.0 / weight_total);
   }
};
