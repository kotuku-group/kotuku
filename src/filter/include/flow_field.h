// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
//
// Pipeline-free direction-field, streamline integration, cross-section profile and deterministic seeding math for
// FlowFX.  Isolated from the filter pipeline so that the noise derivatives, curl divergence, RK2 stepping, profiles
// and fractional-density seeding can be unit tested directly and reused by future textile/fibre filters.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <type_traits>
#include <vector>
#include <kotuku/modules/filter.h>
#include "cellular_noise.h"
#include "easing.h"

#define FILTER_FLOW_GRADIENT_LUT 1 // Fast lookups - very slight accuracy cost.  Set to 0 for exact gradients.

constexpr int FLOW_MAX_OCTAVES = 8;
constexpr int FLOW_MAX_STEPS = 256;
constexpr int FLOW_MAX_SUBDIV_DEPTH = 2;
constexpr int FLOW_MAX_SUBDIV = 1 << FLOW_MAX_SUBDIV_DEPTH;
constexpr double FLOW_SUBDIV_COS_THRESHOLD = 0.9961946980917455; // cos(5 degrees)
constexpr double FLOW_MAX_DENSITY = 16.0;
constexpr double FLOW_MAX_WIDTH_JITTER = 0.95;
constexpr double FLOW_MAX_TAPER = 1.0;
constexpr int FLOW_MAX_LAYERS = 8;
constexpr double FLOW_MIN_LAYER_SCALE = 0.1;
constexpr int FLOW_MAX_PERIOD = 1048576;
constexpr double FLOW_PERIOD_TOLERANCE = 1e-6;
constexpr int64_t FLOW_MAX_CELLS = 500000;
constexpr size_t FLOW_MAX_STRANDS = 100000;
constexpr size_t FLOW_MAX_SEGMENTS = 2000000;
constexpr double FLOW_CURL_EPSILON = 1e-6;
// Potential gradient magnitude, in noise units, at which the built-in curl pulls as strongly as the base direction.
// This is close to the median magnitude for every octave count, so weaker regions bend less and stronger regions more.
constexpr double FLOW_CURL_REFERENCE = 0.8;
constexpr double FLOW_LATTICE_LIMIT = 4503599627370496.0; // 2^52
constexpr double FLOW_PI = 3.14159265358979323846;
constexpr double FLOW_TWO_PI = 6.28318530717958647692;
constexpr double FLOW_DEG_TO_RAD = FLOW_PI / 180.0;

// Indices of the uniform draws taken from a strand candidate key.

enum flow_draw : int {
   FLOW_U_X = 1,         // Horizontal seed jitter within cell
   FLOW_U_Y = 2,         // Vertical seed jitter within cell
   FLOW_U_DENSITY = 3,   // Fractional density acceptance
   FLOW_U_STEPS = 4,     // Step-count jitter
   FLOW_U_WIDTH = 5,     // Width jitter
   FLOW_U_HEIGHT = 6,    // Peak-height jitter
   FLOW_Z_KEY = 7,       // Deterministic stacking key for OVER compositing
   FLOW_STRAND_ID = 8    // Deterministic per-strand ID in [0, 1)
};

struct flow_vec2 {
   double X = 0.0;
   double Y = 0.0;
};

struct flow_base_direction {
   double Angle;
   flow_vec2 Unit;

   explicit flow_base_direction(double AngleRad) : Angle(AngleRad), Unit{ std::cos(AngleRad), std::sin(AngleRad) } { }
};

struct flow_potential_sample {
   double Value = 0.0;
   double Dx = 0.0;
   double Dy = 0.0;
};

struct flow_field_params {
   FLD FieldMode = FLD::CURL;
   int64_t Seed = 0;
   double OriginX = 0.0;
   double OriginY = 0.0;
   double WavelengthX = 1.0;
   double WavelengthY = 1.0;
   int Octaves = 2;
   double Persistence = 0.5;
   double Lacunarity = 2.0;
   int64_t NoisePeriodX = 0; // Period in base noise cells; 0 disables horizontal wrapping
   int64_t NoisePeriodY = 0; // Period in base noise cells; 0 disables vertical wrapping
};

struct flow_noise_layer {
   uint64_t Seed = 0;
   double Frequency = 1.0;
   double ValueWeight = 1.0;
   double DxWeight = 1.0;
   double DyWeight = 1.0;
   int64_t PeriodX = 0;
   int64_t PeriodY = 0;
};

//********************************************************************************************************************
// Deterministic hashing helpers built on cellular_noise.h.

inline uint64_t flow_seed_base(int64_t Seed)
{
   return cellular_octave_seed(Seed, 0);
}

inline uint64_t flow_candidate_key(uint64_t SeedBase, int64_t WI, int64_t WJ, int K)
{
   return cellular_mix(cellular_cell_key(SeedBase, WI, WJ) + (uint64_t(K) + 1) * CELLULAR_GOLDEN);
}

inline double flow_unit(uint64_t CandidateKey, int DrawIndex)
{
   return cellular_unit(cellular_mix(CandidateKey + uint64_t(DrawIndex) * CELLULAR_GOLDEN));
}

inline uint64_t flow_z_key(uint64_t CandidateKey)
{
   return cellular_mix(CandidateKey + uint64_t(FLOW_Z_KEY) * CELLULAR_GOLDEN);
}

inline std::array<uint64_t, 4> flow_corner_keys(uint64_t Seed, int64_t I, int64_t J, int64_t PeriodX, int64_t PeriodY)
{
   const int64_t i0 = cellular_wrap(I, PeriodX), j0 = cellular_wrap(J, PeriodY);
   const int64_t i1 = (i0 + 1 IS PeriodX) and (PeriodX > 0) ? 0 : i0 + 1;
   const int64_t j1 = (j0 + 1 IS PeriodY) and (PeriodY > 0) ? 0 : j0 + 1;
   const uint64_t x0 = cellular_column_key(Seed, i0), x1 = cellular_column_key(Seed, i1);
   return { cellular_row_key(x0, j0), cellular_row_key(x1, j0),
      cellular_row_key(x0, j1), cellular_row_key(x1, j1) };
}

//********************************************************************************************************************
// Fractional-density candidate rule (matches ScatterFX).  Raising Density only adds candidates and never moves or
// removes existing ones.

inline int flow_max_candidates(double MaxDensity)
{
   if (not (MaxDensity > 0.0)) return 0; // Also rejects NaN
   return int(std::ceil(std::min(MaxDensity, FLOW_MAX_DENSITY)));
}

inline bool flow_accept(int K, double Density, uint64_t CandidateKey)
{
   if (not (Density > 0.0)) return false;
   const double d = std::min(Density, FLOW_MAX_DENSITY);
   const double whole = std::floor(d);
   if (double(K) < whole) return true;
   return (double(K) IS whole) and (d > whole) and (flow_unit(CandidateKey, FLOW_U_DENSITY) < (d - whole));
}

//********************************************************************************************************************
// Cross-section height profiles and longitudinal taper.

// Returns the width scale at signed seed-relative position T, falling from 1 at the seed (T = 0) to Taper at either
// tip (|T| = 1) along the Easing curve.

inline double flow_taper(double T, double Taper, GEZ Easing = GEZ::LINEAR)
{
   return 1.0 + ((Taper - 1.0) * gez_ease(Easing, std::min(std::abs(T), 1.0)));
}

// Evaluates cross-section height for normalised perpendicular distance Q = d / r >= 0.

template<FLP Profile>
inline double flow_profile_height(double Q)
{
   if constexpr (Profile IS FLP::FLAT) return 1.0;
   else {
      if (Q <= 0.0) return 1.0;
      if (Q >= 1.0) return 0.0;
      if constexpr (Profile IS FLP::CYLINDER) return std::sqrt(std::max(0.0, 1.0 - (Q * Q)));
      if constexpr (Profile IS FLP::PARABOLA) return std::max(0.0, 1.0 - (Q * Q));
      if constexpr (Profile IS FLP::COSINE)   return 0.5 * (1.0 + std::cos(FLOW_PI * Q));
      if constexpr (Profile IS FLP::LINEAR)   return std::max(0.0, 1.0 - Q);
   }
}

inline double flow_profile_height(FLP Profile, double Q)
{
   switch (Profile) {
      case FLP::CYLINDER: return flow_profile_height<FLP::CYLINDER>(Q);
      case FLP::PARABOLA: return flow_profile_height<FLP::PARABOLA>(Q);
      case FLP::COSINE:   return flow_profile_height<FLP::COSINE>(Q);
      case FLP::LINEAR:   return flow_profile_height<FLP::LINEAR>(Q);
      case FLP::FLAT:     return flow_profile_height<FLP::FLAT>(Q);
   }
   return (Q <= 0.0) ? 1.0 : 0.0;
}

//********************************************************************************************************************
// Normalisation uses a direct norm when the square is finite and a scaled norm for larger components.

inline double flow_direction_length(const flow_vec2 &V)
{
   const double len2 = (V.X * V.X) + (V.Y * V.Y);
   return std::isfinite(len2) ? std::sqrt(len2) : std::hypot(V.X, V.Y);
}

inline flow_vec2 flow_normalise_direction(const flow_vec2 &V, const flow_vec2 &Fallback)
{
   const double len = flow_direction_length(V);
   if ((len >= FLOW_CURL_EPSILON) and std::isfinite(len)) return { V.X / len, V.Y / len };
   return Fallback;
}

// Blend the unit base direction with the field direction scaled by Weight.  The pull fades where the field
// vanishes, avoiding abrupt reversals at intermediate strengths.  At full strength the field sets the direction.
// A degenerate or non-finite field or blend falls back to U0.

inline flow_vec2 flow_blend_direction(const flow_vec2 &U0, const flow_vec2 &V, double FieldStrength,
   double Weight = 1.0)
{
   if ((FieldStrength <= 0.0) or (not (Weight > 0.0))) return U0;
   if (FieldStrength >= 1.0) {
      return (Weight >= FLOW_CURL_EPSILON) ? flow_normalise_direction(V, U0) : U0;
   }

   const double len = flow_direction_length(V);
   if ((not (len >= FLOW_CURL_EPSILON)) or (not std::isfinite(len))) return U0;
   const double pull = (Weight * FieldStrength) / len;
   const double base = 1.0 - FieldStrength;
   return flow_normalise_direction({ (base * U0.X) + (pull * V.X), (base * U0.Y) + (pull * V.Y) }, U0);
}

// External vectors pull in proportion to their length, so their magnitude cancels out of the partial blend.

inline flow_vec2 flow_blend_vector(const flow_vec2 &U0, const flow_vec2 &V, double FieldStrength)
{
   if (FieldStrength <= 0.0) return U0;
   if (FieldStrength >= 1.0) return flow_normalise_direction(V, U0);
   const double len2 = (V.X * V.X) + (V.Y * V.Y);
   if (not (len2 >= FLOW_CURL_EPSILON * FLOW_CURL_EPSILON)) return U0;
   if ((not std::isfinite(len2)) and (not std::isfinite(std::hypot(V.X, V.Y)))) return U0;
   const double base = 1.0 - FieldStrength;
   return flow_normalise_direction(
      { (base * U0.X) + (FieldStrength * V.X), (base * U0.Y) + (FieldStrength * V.Y) }, U0);
}

//********************************************************************************************************************
// Resolves the period of the built-in field noise, in base noise cells, for a seeding period of Cells cells of size
// CellSize.  The period length must be a whole number of noise wavelengths (within FLOW_PERIOD_TOLERANCE), and an
// octave stack must use an integer Lacunarity so that every octave repeats too.  Cells <= 0 disables wrapping and
// yields a noise period of 0.  Returns false if the combination cannot repeat seamlessly.

inline bool flow_noise_period(int Cells, double CellSize, double Wavelength, int Octaves, double Lacunarity,
   int64_t &NoisePeriod)
{
   NoisePeriod = 0;
   if (Cells <= 0) return true;
   if ((not (CellSize > 0.0)) or (not (Wavelength > 0.0))) return false;
   if ((Octaves > 1) and (Lacunarity != std::trunc(Lacunarity))) return false;

   const double ratio = (double(Cells) * CellSize) / Wavelength;
   if (not std::isfinite(ratio)) return false;
   const double whole = std::round(ratio);
   if ((whole < 1.0) or (whole > double(FLOW_MAX_PERIOD) * double(FLOW_MAX_PERIOD))) return false;
   if (std::abs(ratio - whole) > FLOW_PERIOD_TOLERANCE) return false;

   NoisePeriod = int64_t(whole);
   return true;
}

//********************************************************************************************************************
// Periodic 2D quintic Perlin gradient noise with exact analytic partial derivatives.

class flow_field_sampler {
   flow_field_params m_params;
   flow_noise_layer m_layers[FLOW_MAX_OCTAVES];
   int m_octaves = 1;
   double m_inv_wx = 1.0;
   double m_inv_wy = 1.0;
   double m_wx = 1.0;
   double m_wy = 1.0;
   double m_curl_min_length = 0.0;

   static flow_vec2 gradient(uint64_t Key) {
#if FILTER_FLOW_GRADIENT_LUT
      // Use the centre of each angular bucket.  Build the first quadrant by rotation and derive the other three
      // by symmetry.  The initial angle is pi / 256 and the rotation step is 2 * pi / 256.
      static constexpr auto gradient_table = [] {
         std::array<flow_vec2, 256> gradients;
         constexpr size_t quadrant = gradients.size() / 4;
         constexpr flow_vec2 step { 0.99969881869620425, 0.024541228522912288 };
         flow_vec2 direction { 0.9999247018391445, 0.012271538285719925 };
         for (size_t i = 0; i < quadrant; i++) {
            const double x = direction.X, y = direction.Y;
            gradients[i] = { x, y };
            gradients[i + quadrant] = { -y, x };
            gradients[i + 2 * quadrant] = { -x, -y };
            gradients[i + 3 * quadrant] = { y, -x };
            direction = { (x * step.X) - (y * step.Y), (x * step.Y) + (y * step.X) };
         }
         return gradients;
      }();

      return gradient_table[Key >> 56];
#else
      const double angle = cellular_unit(Key) * FLOW_TWO_PI;
      return { std::cos(angle), std::sin(angle) };
#endif
   }

   template<bool Value, bool Derivatives>
   static flow_potential_sample eval_octave(const flow_noise_layer &Layer, double X, double Y) {
      const double ix = std::floor(X);
      const double iy = std::floor(Y);
      const auto i0 = int64_t(ix);
      const auto j0 = int64_t(iy);
      const double u = X - ix;
      const double v = Y - iy;

      // Quintic fade and derivative.
      const double s = u * u * u * (u * (u * 6.0 - 15.0) + 10.0);
      const double t = v * v * v * (v * (v * 6.0 - 15.0) + 10.0);
      const auto keys = flow_corner_keys(Layer.Seed, i0, j0, Layer.PeriodX, Layer.PeriodY);
      const auto g00 = gradient(keys[0]), g10 = gradient(keys[1]);
      const auto g01 = gradient(keys[2]), g11 = gradient(keys[3]);

      const double d00 = g00.X * u         + g00.Y * v;
      const double d10 = g10.X * (u - 1.0) + g10.Y * v;
      const double d01 = g01.X * u         + g01.Y * (v - 1.0);
      const double d11 = g11.X * (u - 1.0) + g11.Y * (v - 1.0);

      const double k1 = d10 - d00;
      const double k2 = d01 - d00;
      const double k3 = d00 - d10 - d01 + d11;

      flow_potential_sample sample;
      if constexpr (Value) sample.Value = d00 + (k1 * s) + (k2 * t) + (k3 * s * t);
      if constexpr (Derivatives) {
         const double ds = 30.0 * u * u * (u - 1.0) * (u - 1.0);
         const double dt = 30.0 * v * v * (v - 1.0) * (v - 1.0);
         const double oms = 1.0 - s, omt = 1.0 - t;
         const double gx = omt * (oms * g00.X + s * g10.X) + t * (oms * g01.X + s * g11.X);
         const double gy = omt * (oms * g00.Y + s * g10.Y) + t * (oms * g01.Y + s * g11.Y);
         sample.Dx = gx + (ds * (k1 + (k3 * t)));
         sample.Dy = gy + (dt * (k2 + (k3 * s)));
      }
      return sample;
   }

   template<bool Value, bool Derivatives>
   flow_potential_sample eval(double X, double Y) const {
      const double nx = (X - m_params.OriginX) * m_inv_wx;
      const double ny = (Y - m_params.OriginY) * m_inv_wy;

      flow_potential_sample result;
      for (int k = 0; k < m_octaves; k++) {
         const auto &layer = m_layers[k];
         const double octave_x = nx * layer.Frequency, octave_y = ny * layer.Frequency;
         // Stop once the coordinates can no longer resolve subcell positions, including non-finite coordinates.
         if ((not (std::abs(octave_x) < FLOW_LATTICE_LIMIT)) or
             (not (std::abs(octave_y) < FLOW_LATTICE_LIMIT))) break;
         const auto sample = eval_octave<Value, Derivatives>(layer, octave_x, octave_y);
         if constexpr (Value) result.Value += layer.ValueWeight * sample.Value;
         if constexpr (Derivatives) {
            result.Dx += layer.DxWeight * sample.Dx;
            result.Dy += layer.DyWeight * sample.Dy;
         }
      }
      return result;
   }

public:
   explicit flow_field_sampler(const flow_field_params &Params) : m_params(Params) {
      m_octaves = std::clamp(Params.Octaves, 1, FLOW_MAX_OCTAVES);
      m_inv_wx = (Params.WavelengthX > 0.0) ? (1.0 / Params.WavelengthX) : 1.0;
      m_inv_wy = (Params.WavelengthY > 0.0) ? (1.0 / Params.WavelengthY) : 1.0;
      m_wx = 1.0 / m_inv_wx;
      m_wy = 1.0 / m_inv_wy;
      m_curl_min_length = FLOW_CURL_EPSILON * FLOW_CURL_REFERENCE * std::max(m_inv_wx, m_inv_wy);

      double frequency = 1.0;
      double amplitude = 1.0;
      double weight_sum = 0.0;
      for (int k = 0; k < m_octaves; k++) {
         if (amplitude IS 0.0) {
            m_octaves = k;
            break;
         }
         const double scale = std::pow(Params.Lacunarity, k);
         m_layers[k] = {
            .Seed = cellular_octave_seed(Params.Seed, k),
            .Frequency = frequency,
            .ValueWeight = amplitude,
            .PeriodX = (Params.NoisePeriodX > 0) ? int64_t(std::llround(double(Params.NoisePeriodX) * scale)) : 0,
            .PeriodY = (Params.NoisePeriodY > 0) ? int64_t(std::llround(double(Params.NoisePeriodY) * scale)) : 0
         };
         weight_sum += amplitude;
         frequency *= Params.Lacunarity;
         amplitude *= Params.Persistence;
      }
      const double inv_sum = (weight_sum > 0.0) ? (1.0 / weight_sum) : 1.0;
      for (int k = 0; k < m_octaves; k++) {
         auto &layer = m_layers[k];
         layer.ValueWeight *= inv_sum;
         layer.DxWeight = layer.ValueWeight * (layer.Frequency * m_inv_wx);
         layer.DyWeight = layer.ValueWeight * (layer.Frequency * m_inv_wy);
      }
   }

   // Evaluates the fBm Perlin potential and its exact partial derivatives in primitive coordinates.

   flow_potential_sample eval_potential(double X, double Y) const {
      return eval<true, true>(X, Y);
   }

   double eval_value(double X, double Y) const {
      return eval<true, false>(X, Y).Value;
   }

   flow_vec2 eval_derivatives(double X, double Y) const {
      const auto sample = eval<false, true>(X, Y);
      return { sample.Dx, sample.Dy };
   }

   // Unnormalised divergence-free curl vector (dP/dy, -dP/dx) in primitive coordinates.

   flow_vec2 raw_curl(double X, double Y) const {
      const auto derivative = eval_derivatives(X, Y);
      return { derivative.Y, -derivative.X };
   }

   // Unit flow direction for built-in CURL or PERLIN_ANGLE modes.

   flow_vec2 eval_direction(double X, double Y, const flow_base_direction &Base, double FieldStrength) const {
      if (FieldStrength <= 0.0) return Base.Unit;

      if (m_params.FieldMode IS FLD::PERLIN_ANGLE) {
         const double theta = Base.Angle + (FieldStrength * FLOW_PI * eval_value(X, Y));
         return { std::cos(theta), std::sin(theta) };
      }

      if ((not std::isfinite(m_wx)) or (not std::isfinite(m_wy))) return Base.Unit;
      const auto derivative = eval_derivatives(X, Y);
      const flow_vec2 curl { derivative.Y, -derivative.X };
      if (FieldStrength >= 1.0) {
         const double len = flow_direction_length(curl);
         if ((not (len >= FLOW_CURL_EPSILON)) or (not std::isfinite(len))) return Base.Unit;
         // Only a short curl can also fall below the degeneracy threshold in noise coordinates.
         if (len < m_curl_min_length) {
            const double nx = derivative.X * m_wx, ny = derivative.Y * m_wy;
            constexpr double min_weight = FLOW_CURL_EPSILON * FLOW_CURL_REFERENCE;
            if (((nx * nx) + (ny * ny)) < min_weight * min_weight) return Base.Unit;
         }
         return { curl.X / len, curl.Y / len };
      }

      // Weight the pull in noise coordinates so it is independent of the wavelengths.
      const double weight = flow_direction_length({ derivative.X * m_wx, derivative.Y * m_wy }) *
         (1.0 / FLOW_CURL_REFERENCE);
      return flow_blend_direction(Base.Unit, curl, FieldStrength, weight);
   }

   flow_vec2 eval_direction(double X, double Y, double AngleRad, double FieldStrength) const {
      return eval_direction(X, Y, flow_base_direction(AngleRad), FieldStrength);
   }

   // Stream function of the built-in CURL field for FOLDS mode, with its exact partial derivatives.  The contours of
   // the returned value are the streamlines that eval_direction() traces, and its gradient magnitude is the speed of
   // the unnormalised field, so contours crowd where the flow is fast.
   //
   // With equal wavelengths the curl blend is linear: (1 - s) * u0 + (s * W / REF) * curl(P) for s = FieldStrength.
   // The base direction u0 = (cos a, sin a) has the stream function y * cos(a) - x * sin(a), so the stream function of
   // the blend is (1 - s) * (y * cos(a) - x * sin(a)) + (s * W / REF) * P.  Unequal wavelengths make the pull weight
   // direction-dependent, which this approximates with their geometric mean.

   flow_potential_sample eval_stream(double X, double Y, const flow_base_direction &Base, double FieldStrength) const {
      const double s = std::clamp(FieldStrength, 0.0, 1.0);
      const double ca = Base.Unit.X, sa = Base.Unit.Y;
      const double base = 1.0 - s;
      const double pull = s / (std::sqrt(m_inv_wx * m_inv_wy) * FLOW_CURL_REFERENCE);
      const auto p = (s > 0.0) ? eval_potential(X, Y) : flow_potential_sample { };
      return {
         .Value = (base * ((Y * ca) - (X * sa))) + (pull * p.Value),
         .Dx = (-base * sa) + (pull * p.Dx),
         .Dy = (base * ca) + (pull * p.Dy)
      };
   }

   flow_potential_sample eval_stream(double X, double Y, double AngleRad, double FieldStrength) const {
      return eval_stream(X, Y, flow_base_direction(AngleRad), FieldStrength);
   }
};

//********************************************************************************************************************
// Cross-section of a periodic fold field at Phase, where whole phases are ridge crests and half phases are troughs.

inline double flow_fold_ridge(FLP Profile, double Phase)
{
   return flow_profile_height(Profile, 2.0 * std::abs(Phase - std::round(Phase)));
}

// Shapes the folds of FOLDS mode so that they read as cloth rather than contour lines.
//
// The surface rests at the mean of the cross-section, which is where flat cloth sits, and folds rise and dip around it.
// Each crest n has its own depth, reduced by up to HeightJitter, and its own envelope: a smooth noise of wavelength
// FoldLength, offset per crest, that raises the fold over a Coverage fraction of its length and lets it subside
// elsewhere.  The amplitude between two crests is a smoothstep blend of theirs, so neighbouring folds vary
// independently without seams.  Folds are also scaled by their local pitch relative to the nominal spacing, as buckled
// cloth keeps a near-constant slope: crowded folds are shallow and broad folds are deep.  The result lies in [0, 1].

constexpr double FLOW_FOLD_MAX_PITCH_GAIN = 1.5;
constexpr double FLOW_FOLD_ENVELOPE_BAND = 0.15;

struct flow_fold_shaper {
   const flow_field_sampler *Envelope = nullptr; // Single-octave noise with wavelength FoldLength
   uint64_t SeedBase = 0;
   double FoldLength = 1.0;
   double HeightJitter = 0.0;
   FLP Profile = FLP::COSINE;
   double Mean = 0.0; // flow_fold_mean(Profile)

   // Amplitude of crest N at (X, Y), in [0, 1].

   double crest_amplitude(int64_t N, double X, double Y, double Coverage) const {
      const uint64_t key = cellular_mix(SeedBase + uint64_t(N) * CELLULAR_GOLDEN);
      double amplitude = 1.0 - (HeightJitter * cellular_unit(key));

      if ((Coverage < 1.0) and Envelope) {
         if (not (Coverage > 0.0)) return 0.0;
         // Offset each crest by a hashed whole number of envelope wavelengths, decorrelating neighbouring folds.
         const double ox = double(int64_t(cellular_mix(key + 1) % 4096)) * FoldLength;
         const double oy = double(int64_t(cellular_mix(key + 2) % 4096)) * FoldLength;
         const double v = Envelope->eval_value(X + ox + (0.37 * FoldLength), Y + oy + (0.61 * FoldLength));
         // Sweep the entire noise range and the smoothing band so the envelope reaches both coverage endpoints.
         constexpr double noise_limit = 0.5;
         constexpr double threshold_limit = noise_limit + FLOW_FOLD_ENVELOPE_BAND;
         const double threshold = std::lerp(threshold_limit, -threshold_limit, Coverage);
         const double t = std::clamp((std::clamp(v, -noise_limit, noise_limit) - threshold +
            FLOW_FOLD_ENVELOPE_BAND) / (2.0 * FLOW_FOLD_ENVELOPE_BAND),
            0.0, 1.0);
         amplitude *= t * t * (3.0 - (2.0 * t));
      }
      return amplitude;
   }

   // Phase is the stream value divided by the spacing, with crests at whole phases.  PitchRatio is the local crest
   // spacing over the nominal spacing.  Fade blends the cross-section to its mean as folds approach the pixel scale.

   double height(double X, double Y, double Phase, double PitchRatio, double Coverage, double Fade,
      double Ridge = -1.0) const {
      const double lower = std::floor(Phase);
      if (not (std::abs(lower) < FLOW_LATTICE_LIMIT)) return Mean;
      const auto n = int64_t(lower);
      const double f = Phase - lower;
      const double w = f * f * (3.0 - (2.0 * f));
      const double a0 = crest_amplitude(n, X, Y, Coverage);
      const double a1 = crest_amplitude(n + 1, X, Y, Coverage);
      double amplitude = a0 + ((a1 - a0) * w);
      amplitude *= std::clamp(PitchRatio, 0.0, FLOW_FOLD_MAX_PITCH_GAIN) / FLOW_FOLD_MAX_PITCH_GAIN;
      amplitude *= 1.0 - Fade;
      const double ridge = (Ridge >= 0.0) ? Ridge : flow_fold_ridge(Profile, Phase);
      return Mean + (amplitude * (ridge - Mean));
   }
};

// Mean height of a fold cross-section over one period, which a fold blurred below the pixel scale converges to.

inline double flow_fold_mean(FLP Profile)
{
   constexpr int SAMPLES = 256;
   double sum = 0.0;
   for (int i = 0; i < SAMPLES; i++) sum += flow_fold_ridge(Profile, (double(i) + 0.5) / double(SAMPLES));
   return sum / double(SAMPLES);
}

//********************************************************************************************************************
// RK2 midpoint streamline integrator for a unit direction field.  Each step can split into up to FLOW_MAX_SUBDIV
// segments while covering the same arc length.  Vertices run from the backward tip (if present) to the forward tip.
// T is the signed position for tapering: 0 at the seed, -1 at the backward tip and 1 at the forward tip.

struct flow_vertex {
   double X = 0.0;
   double Y = 0.0;
   double T = 0.0;
};

template <class FieldFn, class AcceptFn = std::nullptr_t>
inline void flow_trace_streamline(double SeedX, double SeedY, int Steps, double StepLength, bool Bidirectional,
   FieldFn &&Field, std::vector<flow_vertex> &Out, AcceptFn Accept = nullptr)
{
   Out.clear();
   if ((Steps < 1) or (not (StepLength > 0.0))) return;

   constexpr bool separated = not std::is_same_v<AcceptFn, std::nullptr_t>;
   if constexpr (separated) {
      if (not Accept(SeedX, SeedY, SeedX, SeedY)) return;
   }

   const int bwd_steps = Bidirectional ? (Steps / 2) : 0;
   const flow_vec2 v_start = Field(SeedX, SeedY);
   Out.push_back({ SeedX, SeedY, 0.0 });

   auto trace_half = [&](int Count, double Sign) {
      const size_t first = Out.size();
      double px = SeedX, py = SeedY;
      flow_vec2 v_cur = v_start;

      auto trace_substep = [&](const auto &TraceSubstep, double H, double T0, double T1, int Depth) -> bool {
         const double h = Sign * H;
         const flow_vec2 v_mid = Field(px + (0.5 * h * v_cur.X), py + (0.5 * h * v_cur.Y));
         const double nx = px + (h * v_mid.X), ny = py + (h * v_mid.Y);
         const flow_vec2 v_end = Field(nx, ny);

         if (Depth < FLOW_MAX_SUBDIV_DEPTH) {
            const double d1 = (v_cur.X * v_mid.X) + (v_cur.Y * v_mid.Y);
            const double d2 = (v_mid.X * v_end.X) + (v_mid.Y * v_end.Y);
            const double d3 = (v_cur.X * v_end.X) + (v_cur.Y * v_end.Y);
            if (not ((d1 >= FLOW_SUBDIV_COS_THRESHOLD) and (d2 >= FLOW_SUBDIV_COS_THRESHOLD) and
                     (d3 >= FLOW_SUBDIV_COS_THRESHOLD))) {
               const double t_mid = 0.5 * (T0 + T1);
               return TraceSubstep(TraceSubstep, 0.5 * H, T0, t_mid, Depth + 1) and
                      TraceSubstep(TraceSubstep, 0.5 * H, t_mid, T1, Depth + 1);
            }
         }

         if constexpr (separated) {
            if (not Accept(px, py, nx, ny)) return false;
         }

         Out.push_back({ nx, ny, T1 });
         px = nx;
         py = ny;
         v_cur = v_end;
         return true;
      };

      double t0 = 0.0;
      for (int s = 0; s < Count; s++) {
         const double t1 = Sign * double(s + 1) / double(Count);
         if (not trace_substep(trace_substep, StepLength, t0, t1, 0)) break;
         t0 = t1;
      }

      if constexpr (separated) {
         // Taper the surviving half proportionally to the distance traced before it was blocked.
         if ((Out.size() > first) and (Out.back().T != Sign)) {
            const double tip = std::abs(Out.back().T);
            for (size_t i = first; i < Out.size(); i++) Out[i].T /= tip;
         }
      }
   };

   if (bwd_steps > 0) {
      trace_half(bwd_steps, -1.0);
      std::reverse(Out.begin(), Out.end());
   }
   trace_half(Steps - bwd_steps, 1.0);
}

//********************************************************************************************************************
// Seeding lattice range and strand candidate generation.

struct flow_cell_range {
   int64_t I0 = 0, I1 = -1, J0 = 0, J1 = -1;

   double count() const {
      if ((I1 < I0) or (J1 < J0)) return 0.0;
      return double(I1 - I0 + 1) * double(J1 - J0 + 1);
   }

   void shrinking(const flow_cell_range &Other) {
      I0 = std::max(I0, Other.I0);
      I1 = std::min(I1, Other.I1);
      J0 = std::max(J0, Other.J0);
      J1 = std::min(J1, Other.J1);
   }
};

inline bool flow_cells(double OriginX, double OriginY, double CellWidth, double CellHeight,
   double MinX, double MinY, double MaxX, double MaxY, double MaxReach, flow_cell_range &Range)
{
   if ((not (CellWidth > 0.0)) or (not (CellHeight > 0.0)) or (not std::isfinite(MaxReach)) or (MaxReach < 0.0)) {
      return false;
   }

   const double x0 = (MinX - MaxReach - OriginX) / CellWidth;
   const double x1 = (MaxX + MaxReach - OriginX) / CellWidth;
   const double y0 = (MinY - MaxReach - OriginY) / CellHeight;
   const double y1 = (MaxY + MaxReach - OriginY) / CellHeight;

   if ((not std::isfinite(x0)) or (not std::isfinite(x1)) or (not std::isfinite(y0)) or (not std::isfinite(y1))) {
      return false;
   }
   if ((std::abs(x0) >= FLOW_LATTICE_LIMIT) or (std::abs(x1) >= FLOW_LATTICE_LIMIT) or
       (std::abs(y0) >= FLOW_LATTICE_LIMIT) or (std::abs(y1) >= FLOW_LATTICE_LIMIT)) {
      return false;
   }

   Range.I0 = int64_t(std::floor(x0));
   Range.I1 = int64_t(std::floor(x1));
   Range.J0 = int64_t(std::floor(y0));
   Range.J1 = int64_t(std::floor(y1));
   return true;
}

//********************************************************************************************************************
// Returns the unit vector of (DX, DY), or +X if it has no length.

inline flow_vec2 flow_unit_vector(double DX, double DY)
{
   const double len2 = (DX * DX) + (DY * DY);
   const double length = std::isnormal(len2) ? std::sqrt(len2) : std::hypot(DX, DY);
   if (not (length > 0.0)) return { 1.0, 0.0 };
   return { DX / length, DY / length };
}

//********************************************************************************************************************
// Lengthens a traced strand by Start and End, in the direction of its first and last segments.  The new vertices
// share the taper positions of the tips, so the width and height of the strand are constant across a cap.

inline void flow_extend_tips(std::vector<flow_vertex> &Vertices, double Start, double End)
{
   if (Vertices.size() < 2) return;
   auto extend = [](const flow_vertex &Tip, const flow_vertex &Inner, double Distance) -> flow_vertex {
      const auto unit = flow_unit_vector(Tip.X - Inner.X, Tip.Y - Inner.Y);
      return { Tip.X + (unit.X * Distance), Tip.Y + (unit.Y * Distance), Tip.T };
   };
   const auto first = extend(Vertices.front(), Vertices[1], Start);
   const auto last = extend(Vertices.back(), Vertices[Vertices.size() - 2], End);
   Vertices.insert(Vertices.begin(), first);
   Vertices.push_back(last);
}

//********************************************************************************************************************
// Centreline geometry for the separation index.  Bounds can have zero width or height.

struct flow_centreline {
   flow_vec2 A, B;
   flow_vec2 Delta;
   double Length2;

   flow_centreline(flow_vec2 Start, flow_vec2 End) : A(Start), B(End),
      Delta{ End.X - Start.X, End.Y - Start.Y }, Length2((Delta.X * Delta.X) + (Delta.Y * Delta.Y)) { }

   TClipRectangle<double> bounds() const {
      return { std::min(A.X, B.X), std::min(A.Y, B.Y), std::max(A.X, B.X), std::max(A.Y, B.Y) };
   }

   bool is_point() const { return (Delta.X IS 0.0) and (Delta.Y IS 0.0); }

   double side(flow_vec2 Point) const {
      const double x = Point.X - A.X, y = Point.Y - A.Y;
      const double cross = (Delta.X * y) - (Delta.Y * x);
      if (std::isfinite(cross) and ((cross != 0.0) or (Length2 >= std::numeric_limits<double>::min()))) {
         return cross;
      }
      const double length = std::hypot(Delta.X, Delta.Y);
      return (length > 0.0) ? ((Delta.X / length) * y) - ((Delta.Y / length) * x) : 0.0;
   }

   // Retain scaled distance arithmetic for values outside the range of the squared test.
   double distance(flow_vec2 Point) const {
      const double x = Point.X - A.X, y = Point.Y - A.Y;
      const double length = std::hypot(Delta.X, Delta.Y);
      if (length <= 0.0) return std::hypot(x, y);
      const double tx = Delta.X / length, ty = Delta.Y / length;
      const double along = (x * tx) + (y * ty);
      if (along <= 0.0) return std::hypot(x, y);
      if (along >= length) return std::hypot(Point.X - B.X, Point.Y - B.Y);
      return std::abs((tx * y) - (ty * x));
   }

   double distance2(flow_vec2 Point) const {
      double x = Point.X - A.X, y = Point.Y - A.Y;
      const double along = (x * Delta.X) + (y * Delta.Y);
      if (along > 0.0) {
         if (along >= Length2) {
            x = Point.X - B.X;
            y = Point.Y - B.Y;
         }
         else {
            const double t = along / Length2;
            x -= t * Delta.X;
            y -= t * Delta.Y;
         }
      }
      if (std::isnan(along)) return along;
      return (x * x) + (y * y);
   }

   bool point_within(flow_vec2 Point, double Separation, double Sep2) const {
      if (std::isnormal(Sep2) and (std::isnormal(Length2) or is_point())) {
         const double dist2 = distance2(Point);
         if (std::isfinite(dist2)) return dist2 < Sep2;
      }
      return distance(Point) < Separation;
   }

   bool within(const flow_centreline &Other, double Separation, double Sep2) const {
      if (is_point()) return Other.point_within(A, Separation, Sep2);
      if (Other.is_point()) return point_within(Other.A, Separation, Sep2);
      const auto opposite = [](double L, double R) {
         return ((L < 0.0) and (R > 0.0)) or ((R < 0.0) and (L > 0.0));
      };
      // Interior crossings have zero distance even when all four endpoints are far apart.
      return (opposite(side(Other.A), side(Other.B)) and opposite(Other.side(A), Other.side(B))) or
         point_within(Other.A, Separation, Sep2) or point_within(Other.B, Separation, Sep2) or
         Other.point_within(A, Separation, Sep2) or Other.point_within(B, Separation, Sep2);
   }
};

//********************************************************************************************************************
// Incremental bounding box hierarchy.  Insert into the branch that grows least and rotate to keep the tree
// balanced.  Independent X and Y bounds let long, close parallel segments be pruned along their narrow axis.

template <class Item> class flow_hierarchy {
   struct branch {
      TClipRectangle<double> Bounds;
      int Left, Right, Height;
   };

   // Non-negative indices address branches.  The leaf for item i has index -1-i.
   std::vector<branch> m_branches;
   std::vector<Item> m_items;
   int m_root = -1;

   TClipRectangle<double> bounds(int Index) const {
      return (Index < 0) ? m_items[-1 - Index].bounds() : m_branches[Index].Bounds;
   }

   int height(int Index) const {
      return (Index < 0) ? 0 : m_branches[Index].Height;
   }

   double growth(int Index, const TClipRectangle<double> &Extra) const {
      const auto box = bounds(Index);
      return std::max(0.0, box.left - Extra.left) + std::max(0.0, Extra.right - box.right) +
         std::max(0.0, box.top - Extra.top) + std::max(0.0, Extra.bottom - box.bottom);
   }

   void refit(int Root, int Left, int Right) {
      auto box = bounds(Left);
      box.expanding(bounds(Right));
      m_branches[Root] = { box, Left, Right, 1 + std::max(height(Left), height(Right)) };
   }

   int insert(int Root, int Leaf, const TClipRectangle<double> &Box) {
      if (Root < 0) {
         const int parent = int(m_branches.size());
         m_branches.emplace_back();
         refit(parent, Root, Leaf);
         return parent;
      }

      int left = m_branches[Root].Left, right = m_branches[Root].Right;
      const double left_growth = growth(left, Box), right_growth = growth(right, Box);
      if ((left_growth < right_growth) or ((left_growth IS right_growth) and (height(left) <= height(right)))) {
         left = insert(left, Leaf, Box);
      }
      else right = insert(right, Leaf, Box);

      if (height(left) < height(right)) std::swap(left, right);
      if (height(left) > height(right) + 1) {
         // Promote the taller branch and move one grandchild under the old root.  Move the shorter one to
         // maintain balance, breaking ties by which grandchild fits better with the other branch.
         int near = m_branches[left].Left, far = m_branches[left].Right;
         if ((height(near) > height(far)) or ((height(near) IS height(far)) and
             (growth(right, bounds(near)) > growth(right, bounds(far))))) std::swap(near, far);
         refit(Root, near, right);
         refit(left, far, Root);
         return left;
      }

      refit(Root, left, right);
      return Root;
   }

   public:
   size_t size() const { return m_items.size(); }

   void reserve(size_t ExpectedItems) {
      if (ExpectedItems IS 0) return;
      const size_t initial = std::min(ExpectedItems, size_t(65536));
      m_items.reserve(initial);
      m_branches.reserve(initial - 1);
   }

   void add(const Item &Value) {
      m_items.push_back(Value);
      const int leaf = -int(m_items.size());
      m_root = (leaf IS -1) ? leaf : insert(m_root, leaf, Value.bounds());
   }

   // Returns true if Test accepts any item with bounds that touch Box.

   template <class Fn> bool any(const TClipRectangle<double> &Box, const Fn &Test) const {
      if (m_items.empty()) return false;
      // One deferred sibling per tree level.  The balanced tree has fewer than 2^21 leaves.
      int stack[64];
      int pending = 1;
      stack[0] = m_root;
      while (pending > 0) {
         const int index = stack[--pending];
         const auto box = bounds(index);
         if ((box.right < Box.left) or (box.left > Box.right) or
             (box.bottom < Box.top) or (box.top > Box.bottom)) continue;
         if (index < 0) {
            if (Test(m_items[-1 - index])) return true;
         }
         else {
            stack[pending++] = m_branches[index].Right;
            stack[pending++] = m_branches[index].Left;
         }
      }
      return false;
   }
};

inline TClipRectangle<double> flow_inflate(TClipRectangle<double> Box, double Distance)
{
   Box.left   -= Distance;
   Box.top    -= Distance;
   Box.right  += Distance;
   Box.bottom += Distance;
   return Box;
}

//********************************************************************************************************************
// Keeps the centre lines of strands at least Separation apart.

class flow_separation {
   flow_hierarchy<flow_centreline> m_segments;
   const double m_distance;
   const double m_distance2;

   public:
   explicit flow_separation(double Separation, size_t ExpectedSegments = 0) :
      m_distance(Separation), m_distance2(Separation * Separation) {
      if (m_distance > 0.0) m_segments.reserve(ExpectedSegments);
   }

   bool allows(const flow_centreline &Line) const {
      if ((not std::isfinite(Line.A.X)) or (not std::isfinite(Line.A.Y)) or
          (not std::isfinite(Line.B.X)) or (not std::isfinite(Line.B.Y))) return false;
      return not m_segments.any(flow_inflate(Line.bounds(), m_distance), [&](const flow_centreline &Other) {
         return Line.within(Other, m_distance, m_distance2);
      });
   }

   bool add(std::span<const flow_vertex> Vertices) {
      if (Vertices.empty()) return true;
      if (Vertices.size() - 1 > FLOW_MAX_SEGMENTS - m_segments.size()) return false;
      for (size_t i = 1; i < Vertices.size(); i++) {
         m_segments.add({ { Vertices[i - 1].X, Vertices[i - 1].Y }, { Vertices[i].X, Vertices[i].Y } });
      }
      return true;
   }
};

//********************************************************************************************************************
// The area covered by one strand segment: a capsule if Flat is false, or else a rectangle that ends at A and B.
// Axis is the unit direction of the segment, which orientates a rectangle of zero length.

struct flow_footprint {
   flow_centreline Line;
   flow_vec2 Axis;
   double Radius;
   bool Flat;

   flow_footprint(flow_vec2 A, flow_vec2 B, flow_vec2 Direction, double Radius, bool Flat) :
      Line(A, B), Axis(Direction), Radius(Radius), Flat(Flat) { }

   TClipRectangle<double> bounds() const { return flow_inflate(Line.bounds(), Radius); }

   std::array<flow_vec2, 4> corners() const {
      const double nx = -Axis.Y * Radius, ny = Axis.X * Radius;
      return {{ { Line.A.X + nx, Line.A.Y + ny }, { Line.A.X - nx, Line.A.Y - ny },
         { Line.B.X + nx, Line.B.Y + ny }, { Line.B.X - nx, Line.B.Y - ny } }};
   }

   // The outside of a bend is a circular sector.  Extend the rectangle back to its furthest projection along
   // this segment.  The entire sector lies within one radius of the axis, even when the strand doubles back.

   flow_footprint including_joint(flow_vec2 Incoming) const {
      if (not Flat) return *this;
      const double dot = (Incoming.X * Axis.X) + (Incoming.Y * Axis.Y);
      const double cross = (Incoming.X * Axis.Y) - (Incoming.Y * Axis.X);
      const double reach = Radius * ((dot < 0.0) ? 1.0 : std::abs(cross));
      return { { Line.A.X - reach * Axis.X, Line.A.Y - reach * Axis.Y }, Line.B, Axis, Radius, true };
   }

   // Project the device footprint onto both primitive axes.  At a flat segment's start the preceding rectangle
   // already fits.  Check the arc between their corners if a region normal lies in the outside wedge.

   bool inside(const TClipRectangle<double> &Region, flow_vec2 X = { 1.0, 0.0 }, flow_vec2 Y = { 0.0, 1.0 },
      flow_vec2 Incoming = {}, double ScaleX = -1.0, double ScaleY = -1.0) const {
      auto fits = [&](flow_vec2 Normal, double Scale, double Low, double High) {
         auto dot = [Normal](flow_vec2 V) { return (V.X * Normal.X) + (V.Y * Normal.Y); };
         const double a = dot(Line.A), b = dot(Line.B);
         const double r = Radius * ((Scale >= 0.0) ? Scale : std::hypot(Normal.X, Normal.Y));
         const double side = Flat ? Radius * std::abs(Axis.X * Normal.Y - Axis.Y * Normal.X) : r;
         if (not ((a - side >= Low) and (b - side >= Low) and (a + side <= High) and (b + side <= High))) {
            return false;
         }
         if (Flat) {
            const double before = dot(Incoming), after = dot(Axis);
            if ((before > 0.0) and (after < 0.0) and (a + r > High)) return false;
            if ((before < 0.0) and (after > 0.0) and (a - r < Low)) return false;
         }
         return true;
      };
      return fits(X, ScaleX, Region.left, Region.right) and fits(Y, ScaleY, Region.top, Region.bottom);
   }

   // Tests the corners of another rectangle in the frame of this one.  Separated is set if either axis of this
   // rectangle lies between the two.

   bool corners_within(const std::array<flow_vec2, 4> &Corners, double Gap, double Gap2, bool &Separated) const {
      constexpr double INF = std::numeric_limits<double>::infinity();
      const double length = ((Line.B.X - Line.A.X) * Axis.X) + ((Line.B.Y - Line.A.Y) * Axis.Y);
      const bool check_gap = Gap > 0.0;
      const bool use_sq = std::isnormal(Gap2);
      double min_u = INF, max_u = -INF, min_v = INF, max_v = -INF;
      for (const auto &corner : Corners) {
         const double x = corner.X - Line.A.X, y = corner.Y - Line.A.Y;
         const double u = (x * Axis.X) + (y * Axis.Y), v = (y * Axis.X) - (x * Axis.Y);
         min_u = std::min(min_u, u);
         max_u = std::max(max_u, u);
         min_v = std::min(min_v, v);
         max_v = std::max(max_v, v);
         if (check_gap) {
            const double du = std::max({ 0.0, -u, u - length }), dv = std::max(0.0, std::abs(v) - Radius);
            if (use_sq) {
               const double d2 = (du * du) + (dv * dv);
               if (std::isfinite(d2)) {
                  if (d2 < Gap2) return true;
                  continue;
               }
            }
            if (std::hypot(du, dv) < Gap) return true;
         }
      }
      if ((min_u > length) or (max_u < 0.0) or (min_v > Radius) or (max_v < -Radius)) Separated = true;
      return false;
   }

   // Returns true if the clear space between the two areas is less than Gap.

   bool within(const flow_footprint &Other, double Gap, double Gap2,
      const std::array<flow_vec2, 4> &SelfCorners) const {
      if (not Flat) {
         const double distance = Radius + Other.Radius + Gap;
         return Line.within(Other.Line, distance, distance * distance);
      }

      // Overlapping rectangles have no separating axis.  Otherwise a corner of one rectangle is always among the
      // closest points.
      bool separated = false;
      return corners_within(Other.corners(), Gap, Gap2, separated) or
         Other.corners_within(SelfCorners, Gap, Gap2, separated) or (not separated);
   }

   bool within(const flow_footprint &Other, double Gap) const {
      if (not Flat) {
         const double distance = Radius + Other.Radius + Gap;
         return Line.within(Other.Line, distance, distance * distance);
      }
      return within(Other, Gap, Gap * Gap, corners());
   }
};

//********************************************************************************************************************
// Keeps the edges of strands at least Gap apart.  All of the footprints in an index must have the same cap style.

class flow_clearance {
   flow_hierarchy<flow_footprint> m_segments;
   const double m_gap;
   const double m_gap2;

   public:
   explicit flow_clearance(double Gap, size_t ExpectedSegments = 0) : m_gap(Gap), m_gap2(Gap * Gap) {
      if (m_gap > 0.0) m_segments.reserve(ExpectedSegments);
   }

   size_t size() const { return m_segments.size(); }

   void reserve(size_t ExpectedSegments) {
      if (m_gap > 0.0) m_segments.reserve(ExpectedSegments);
   }

   void release() { m_segments = {}; }

   bool allows(const flow_footprint &Area) const {
      const auto box = flow_inflate(Area.bounds(), m_gap);
      if ((not std::isfinite(box.left)) or (not std::isfinite(box.top)) or
          (not std::isfinite(box.right)) or (not std::isfinite(box.bottom))) return false;
      if (not Area.Flat) {
         return not m_segments.any(box, [&](const flow_footprint &Other) {
            return Area.within(Other, m_gap, m_gap2, {});
         });
      }
      const auto self_corners = Area.corners();
      return not m_segments.any(box, [&](const flow_footprint &Other) {
         return Area.within(Other, m_gap, m_gap2, self_corners);
      });
   }

   bool add(std::span<const flow_vertex> Vertices, double Radius, bool Flat) {
      if (Vertices.empty()) return true;
      if (Vertices.size() - 1 > FLOW_MAX_SEGMENTS - m_segments.size()) return false;
      flow_vec2 incoming;
      for (size_t i = 1; i < Vertices.size(); i++) {
         const flow_vec2 a = { Vertices[i - 1].X, Vertices[i - 1].Y }, b = { Vertices[i].X, Vertices[i].Y };
         if (Flat and (a.X IS b.X) and (a.Y IS b.Y)) continue;
         const auto axis = Flat ? flow_unit_vector(b.X - a.X, b.Y - a.Y) : flow_vec2{};
         m_segments.add(flow_footprint(a, b, axis, Radius, Flat).including_joint(incoming));
         incoming = axis;
      }
      return true;
   }
};

struct flow_seed_config {
   uint64_t SeedBase = 0;
   double OriginX = 0.0;
   double OriginY = 0.0;
   double CellWidth = 1.0;
   double CellHeight = 1.0;
   double Jitter = 1.0;
   int Steps = 24;
   double StepsJitter = 0.25;
   bool NeedZKey = true;
   bool NeedStrandID = true;
};

struct flow_local_params {
   double Density = 1.0;
   double Width = 1.0;
   double AngleDeg = 0.0;
   double FieldStrength = 1.0;
   double PeakHeight = 1.0;
   double Taper = 1.0;
   double WidthJitter = 0.2;
   double HeightJitter = 0.15;
};

struct flow_strand_seed {
   double X = 0.0;
   double Y = 0.0;
   double Width = 0.0;
   double AngleRad = 0.0;
   double FieldStrength = 1.0;
   double PeakHeight = 0.0;
   double Taper = 1.0;
   int Steps = 1;
   uint64_t ZKey = 0;
   float StrandID = 0.0f;
   int64_t I = 0, J = 0;
   int64_t WI = 0, WJ = 0;
   uint32_t K = 0;
};

// Clip-invariant stacking order for OVER compositing: (ZKey, WI, WJ, K, J, I).

inline bool flow_before(const flow_strand_seed &A, const flow_strand_seed &B)
{
   if (A.ZKey != B.ZKey) return A.ZKey < B.ZKey;
   if (A.WI != B.WI) return A.WI < B.WI;
   if (A.WJ != B.WJ) return A.WJ < B.WJ;
   if (A.K != B.K) return A.K < B.K;
   if (A.J != B.J) return A.J < B.J;
   return A.I < B.I;
}

// Clip-invariant stacking order by seed position along the unit direction (DX, DY): strands further along it come
// first and so are stacked beneath.  Projections depend only on relative seed positions, so periodic output still
// repeats.  Ties fall back to flow_before().

struct flow_strand_order {
   double Projection;
   size_t Index;
};

inline void flow_sort_along(std::span<const flow_strand_seed> Strands, double DX, double DY,
   std::vector<flow_strand_order> &Order)
{
   Order.clear();
   Order.reserve(Strands.size());
   for (size_t i = 0; i < Strands.size(); i++) {
      const auto &strand = Strands[i];
      Order.push_back({ (strand.X * DX) + (strand.Y * DY), i });
   }
   std::sort(Order.begin(), Order.end(), [Strands](const flow_strand_order &A, const flow_strand_order &B) {
      if (A.Projection != B.Projection) return A.Projection > B.Projection;
      return flow_before(Strands[A.Index], Strands[B.Index]);
   });
}

// Generates deterministic strand seeds for cell (I, J) using wrapped indices (WI, WJ).

template <class LocalFn, class VisitFn>
inline void flow_cell_seeds(const flow_seed_config &Config, int64_t I, int64_t J, int64_t WI, int64_t WJ,
   int MaxCandidates, LocalFn &&Local, VisitFn &&Visit)
{
   for (int k = 0; k < MaxCandidates; k++) {
      const uint64_t key = flow_candidate_key(Config.SeedBase, WI, WJ, k);
      const double u_x = flow_unit(key, FLOW_U_X);
      const double u_y = flow_unit(key, FLOW_U_Y);
      const double cx = Config.OriginX + (double(I) + 0.5 + Config.Jitter * (u_x - 0.5)) * Config.CellWidth;
      const double cy = Config.OriginY + (double(J) + 0.5 + Config.Jitter * (u_y - 0.5)) * Config.CellHeight;

      const flow_local_params local = Local(cx, cy);
      if (not flow_accept(k, local.Density, key)) continue;

      const double u_steps  = flow_unit(key, FLOW_U_STEPS);
      const double u_width  = flow_unit(key, FLOW_U_WIDTH);
      const double u_height = flow_unit(key, FLOW_U_HEIGHT);

      const double steps_scale = 1.0 + Config.StepsJitter * ((2.0 * u_steps) - 1.0);
      const int steps = std::clamp(int(std::lround(double(Config.Steps) * steps_scale)), 1, FLOW_MAX_STEPS);

      const double width_scale = 1.0 + local.WidthJitter * ((2.0 * u_width) - 1.0);
      const double width = std::max(0.0, local.Width * width_scale);
      if (not (width > 0.0)) continue;

      const double height_scale = 1.0 + local.HeightJitter * ((2.0 * u_height) - 1.0);
      const double peak = std::max(0.0, local.PeakHeight * height_scale);

      flow_strand_seed seed;
      seed.X = cx;
      seed.Y = cy;
      seed.Width = width;
      seed.AngleRad = local.AngleDeg * FLOW_DEG_TO_RAD;
      seed.FieldStrength = std::clamp(local.FieldStrength, 0.0, 1.0);
      seed.PeakHeight = peak;
      seed.Taper = local.Taper;
      seed.Steps = steps;
      if (Config.NeedZKey) seed.ZKey = flow_z_key(key);
      if (Config.NeedStrandID) seed.StrandID = float(flow_unit(key, FLOW_STRAND_ID));
      seed.I = I;
      seed.J = J;
      seed.WI = WI;
      seed.WJ = WJ;
      seed.K = uint32_t(k);
      Visit(seed);
   }
}

//********************************************************************************************************************
// LIC grain: zero-mean 2D value noise with lattice values uniform in [-1, 1] and quintic interpolation.  The lattice
// spacing is the grain scale, optionally wrapped after a whole number of lattice cells per axis.

// Standard deviation of the grain averaged over a lattice cell: sqrt(1/3) * E[s^2 + (1 - s)^2] for the quintic
// fade s, where the expectation is exactly 181/231.

constexpr double FLOW_GRAIN_SIGMA = (181.0 / 231.0) * 0.57735026918962576451;

// Number of standard deviations of the convolved grain that map to the full [0, PeakHeight] output range.

constexpr double FLOW_LIC_RANGE = 2.5;

struct flow_grain_noise {
   uint64_t Seed = 0;
   double OriginX = 0.0;
   double OriginY = 0.0;
   double InvSpacingX = 1.0;
   double InvSpacingY = 1.0;
   int64_t PeriodX = 0; // Period in lattice cells; 0 disables wrapping
   int64_t PeriodY = 0;

   double eval(double X, double Y) const {
      const double gx = (X - OriginX) * InvSpacingX;
      const double gy = (Y - OriginY) * InvSpacingY;
      if ((not (std::abs(gx) < FLOW_LATTICE_LIMIT)) or (not (std::abs(gy) < FLOW_LATTICE_LIMIT))) return 0.0;

      const double fx = std::floor(gx);
      const double fy = std::floor(gy);
      const auto i = int64_t(fx);
      const auto j = int64_t(fy);
      const double u = gx - fx;
      const double v = gy - fy;
      const double s = u * u * u * (u * (u * 6.0 - 15.0) + 10.0);
      const double t = v * v * v * (v * (v * 6.0 - 15.0) + 10.0);

      const auto keys = flow_corner_keys(Seed, i, j, PeriodX, PeriodY);
      const double a = (2.0 * cellular_unit(keys[0])) - 1.0;
      const double b = (2.0 * cellular_unit(keys[1])) - 1.0;
      const double c = (2.0 * cellular_unit(keys[2])) - 1.0;
      const double d = (2.0 * cellular_unit(keys[3])) - 1.0;
      const double top = a + (s * (b - a));
      const double bottom = c + (s * (d - c));
      return top + (t * (bottom - top));
   }
};

// Resolves the grain lattice spacing for one axis.  A periodic axis rounds the number of grain cells per period to a
// whole number (at least 1) so that the grain repeats seamlessly; the spacing then differs slightly from Scale.

inline void flow_grain_axis(double Scale, int Cells, double CellSize, double &Spacing, int64_t &Period)
{
   Spacing = Scale;
   Period = 0;
   if (Cells <= 0) return;
   const double length = double(Cells) * CellSize;
   const double count = std::max(1.0, std::round(length / Scale));
   if ((not std::isfinite(count)) or (count >= FLOW_LATTICE_LIMIT)) return;
   Period = int64_t(count);
   Spacing = length / count;
}

// Autocorrelation of the grain's quintic interpolation kernel f(t) = 1 - fade(|t|) on [-1, 1].
// Integrate f(t) * f(t + d) on [-1, 1 - d], splitting at the sign changes of t and t + d.
// The two resulting polynomials are normalised by the integral at zero lag, 181/231.  Use (2 - d) for the
// outer interval so that correlation approaches zero without cancellation.

inline double flow_grain_correlation(double D)
{
   const double d = std::abs(D);
   if (d >= 2.0) return 0.0;
   if (d >= 1.0) {
      const double u = 2.0 - d, u2 = u * u;
      const double tail = 330.0 + u * (-495.0 + u * (275.0 + u * (-66.0 + u * 6.0)));
      return (u2 * u2 * u2 * u) * tail / 362.0;
   }

   const double d2 = d * d;
   const double tail = -924.0 + d * (990.0 + d * (-495.0 + d * (165.0 + d * (-66.0 + d * 18.0))));
   return 1.0 + d2 * (-660.0 + d2 * (660.0 + d2 * tail)) / 362.0;
}

// Largest distance between grain samples along a streamline, in grain cells.  Coarser sampling aliases: shifting a
// pixel by one step along the streamline reuses almost the same taps, so the output repeats at the step length and
// strands look like twisted cords once the grain is magnified above the pixel scale.

constexpr double FLOW_LIC_MAX_SAMPLE = 0.5;

// Upper bound on the grain samples taken in each direction, which caps the cost of finely sampled long kernels.

constexpr int FLOW_LIC_MAX_SAMPLES = 1024;

// Hann-weighted kernel that convolves the grain along a streamline traced in Steps field steps in each direction.
// The window is a continuous function of arc length that falls to zero one field step beyond the last traced step.
// Taps are spaced at the field step length, or closer when the grain is fine (see set_grain()), and are interpolated
// along the chords between field steps so that extra taps cost no field evaluations.  The tap spacing, weights and
// normalisation vary continuously with the grain width, so a mapped StrandWidth never introduces seams.
//
// With taps on the field steps the kernel has 2 * Steps + 1 taps, and StepLag stores the sum of tap weight products
// for each lag so that a varying grain width only requires recomputing the correlations.

struct flow_lic_kernel {
   int Steps = 0;
   double TapStep = 1.0;          // Distance between taps, in field steps
   double Norm = 1.0;             // Normalises the weighted sum to unit variance
   std::vector<double> Weight;    // Weight[k] applies to the taps k * TapStep field steps forward and backward
   std::vector<double> StepWeight;
   std::vector<double> StepLag;
   std::vector<double> TapCos;    // cos and sin of the tap angles, retained by set_grain() between calls
   std::vector<double> TapSin;

   explicit flow_lic_kernel(int Steps) : Steps(std::clamp(Steps, 0, FLOW_MAX_STEPS)) {
      StepWeight.resize(size_t(this->Steps) + 1);
      for (int k = 0; k <= this->Steps; k++) StepWeight[k] = window(double(k));

      const int taps = (2 * this->Steps) + 1;
      StepLag.resize(size_t(taps), 0.0);
      auto tap_weight = [&](int I) { return StepWeight[std::abs(I - this->Steps)]; };
      double variance = 0.0;
      for (int i = 0; i < taps; i++) {
         const double wi = tap_weight(i);
         variance += wi * wi;
         for (int m = 1; i + m < taps; m++) {
            StepLag[m] += 2.0 * wi * tap_weight(i + m);
         }
      }
      StepLag[0] = variance;
      Weight = StepWeight;
   }

   // Hann window at a distance of Position field steps from the centre.

   double window(double Position) const {
      return 0.5 * (1.0 + std::cos(FLOW_PI * Position / double(Steps + 1)));
   }

   // Configures the taps for a grain lattice of the given spacing, measured in field steps.  SampleSpacing is the
   // narrowest lattice spacing, which bounds the tap spacing, and NormSpacing is the spacing that the normalisation
   // assumes for the grain's correlation.

   void set_grain(double SampleSpacing, double NormSpacing) {
      const double extent = double(Steps + 1);
      const double min_step = extent / double(FLOW_LIC_MAX_SAMPLES);
      double tap_step = std::min(1.0, FLOW_LIC_MAX_SAMPLE * SampleSpacing);
      if (not (tap_step >= min_step)) tap_step = min_step;
      TapStep = tap_step;

      const double ratio = tap_step / NormSpacing; // Tap spacing in grain cells
      double variance;
      if (tap_step IS 1.0) {
         Weight = StepWeight;
         variance = StepLag[0];
         for (size_t lag = 1; lag < StepLag.size(); lag++) {
            const double distance = double(lag) * ratio;
            if (distance >= 2.0) break;
            variance += StepLag[lag] * flow_grain_correlation(distance);
         }
      }
      else {
         // Taps lie strictly inside the window, where the weight is positive.  The weights are generated by
         // rotating (cos, sin) through the tap angle, which avoids a std::cos() call per tap.

         const int half = std::max(0, int(std::ceil(extent / tap_step)) - 1);
         const double theta = FLOW_PI * tap_step / extent;
         const double c1 = std::cos(theta), s1 = std::sin(theta);
         Weight.resize(size_t(half) + 1);
         TapCos.resize(size_t(half) + 1);
         TapSin.resize(size_t(half) + 1);
         double c = 1.0, s = 0.0, sum_w = 0.0, sum_wc = 0.0;
         for (int k = 0; k <= half; k++) {
            if (k > 0) {
               const double next_c = (c * c1) - (s * s1);
               s = (s * c1) + (c * s1);
               c = next_c;
            }
            TapCos[k] = c;
            TapSin[k] = s;
            const double w = 0.5 * (1.0 + c);
            Weight[k] = w;
            const double fold = (k IS 0) ? 1.0 : 2.0;
            sum_w += fold * w;
            sum_wc += fold * w * c;
         }

         // With w(i) = (1 + cos(i * theta)) / 2, the taps at i + lag have the weight
         // (1 + cos(lag * theta) * cos(i * theta) - sin(lag * theta) * sin(i * theta)) / 2, so each lag's sum of
         // weight products follows from the sums of w(i), w(i) * cos(i * theta) and w(i) * sin(i * theta) over
         // i = -half .. half - lag.  These are the totals over all taps less the lag highest taps, which accumulate
         // from one lag to the next.  The sine sum is odd, so its total is zero.

         auto tap = [&](int I, double &W, double &C, double &S) {
            const int k = std::abs(I);
            W = Weight[k];
            C = TapCos[k];
            S = (I < 0) ? -TapSin[k] : TapSin[k];
         };

         variance = 0.0;
         double top_w = 0.0, top_wc = 0.0, top_ws = 0.0;
         for (int lag = 0; lag <= 2 * half; lag++) {
            const double distance = double(lag) * ratio;
            if (distance >= 2.0) break;
            if (lag > 0) {
               double w, c, s;
               tap(half - lag + 1, w, c, s);
               top_w += w;
               top_wc += w * c;
               top_ws += w * s;
            }

            double lag_c, lag_s;
            if (lag <= half) {
               lag_c = TapCos[lag];
               lag_s = TapSin[lag];
            }
            else { // Angle sum over the half and the remainder, both within the table
               const int rest = lag - half;
               lag_c = (TapCos[half] * TapCos[rest]) - (TapSin[half] * TapSin[rest]);
               lag_s = (TapSin[half] * TapCos[rest]) + (TapCos[half] * TapSin[rest]);
            }

            const double products = 0.5 * ((sum_w - top_w) + (lag_c * (sum_wc - top_wc)) + (lag_s * top_ws));
            variance += ((lag IS 0) ? 1.0 : 2.0) * products * flow_grain_correlation(distance);
         }
      }
      Norm = 1.0 / (FLOW_GRAIN_SIGMA * std::sqrt(variance));
   }

   int taps() const { return int(Weight.size()) - 1; } // Taps in each direction, excluding the centre
};

// Convolves the grain along the streamline through (X, Y) using RK2 midpoint steps of StepLength, and returns the
// result in units of standard deviations (zero mean).  Field steps are traced on demand as the taps advance.

template <class FieldFn>
inline double flow_lic_sample(double X, double Y, double StepLength, const flow_lic_kernel &Kernel,
   const flow_grain_noise &Grain, FieldFn &&Field)
{
   double sum = Kernel.Weight[0] * Grain.eval(X, Y);
   const int taps = Kernel.taps();
   if (taps <= 0) return sum * Kernel.Norm;

   const flow_vec2 centre = Field(X, Y);
   auto advance = [&](double &PX, double &PY, double H, const flow_vec2 &V1) {
      const flow_vec2 v2 = Field(PX + (0.5 * H * V1.X), PY + (0.5 * H * V1.Y));
      PX += H * v2.X;
      PY += H * v2.Y;
   };

   if (Kernel.TapStep IS 1.0) {
      for (int dir = -1; dir <= 1; dir += 2) {
         const double h = double(dir) * StepLength;
         double px = X, py = Y;
         for (int k = 1; k <= taps; k++) {
            const flow_vec2 v1 = (k IS 1) ? centre : Field(px, py);
            advance(px, py, h, v1);
            sum += Kernel.Weight[k] * Grain.eval(px, py);
         }
      }
      return sum * Kernel.Norm;
   }

   for (int dir = -1; dir <= 1; dir += 2) {
      const double h = double(dir) * StepLength;
      double ax = X, ay = Y; // Start of the current field step
      double bx = X, by = Y; // End of the current field step
      int traced = 0;
      for (int k = 1; k <= taps; k++) {
         const double position = double(k) * Kernel.TapStep;
         while (double(traced) < position) {
            ax = bx;
            ay = by;
            const flow_vec2 v1 = (traced IS 0) ? centre : Field(bx, by);
            advance(bx, by, h, v1);
            traced++;
         }
         const double t = position - double(traced - 1);
         if (t IS 1.0) sum += Kernel.Weight[k] * Grain.eval(bx, by);
         else sum += Kernel.Weight[k] * Grain.eval(ax + (t * (bx - ax)), ay + (t * (by - ay)));
      }
   }

   return sum * Kernel.Norm;
}

// Maps a normalised LIC sample to a height in [0, PeakHeight].

inline double flow_lic_height(double Sample, double PeakHeight)
{
   return PeakHeight * std::clamp(0.5 + (Sample * (0.5 / FLOW_LIC_RANGE)), 0.0, 1.0);
}
