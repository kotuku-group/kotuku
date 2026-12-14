// Copyright Paul Manias (c) 2026.  SPDX-License-Identifier: LGPL-3.0-or-later
//
// PPTBF model: stringed Gabor features, the local point process and raw sampling, independent of the
// filter class and display conversion.
//
// Formula and draw order reference: PascalGuehl/semiproctex

#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <span>
#include <type_traits>

#ifndef IS
#define IS ==
#endif

namespace pptbf {

//********************************************************************************************************************
// Features.  Point generation and window evaluation are supplied by callers.

enum class mixture {
   CONSTANT, SIGNED_GABOR, POSITIVE_GABOR, PRIORITY, NEIGHBOUR_MAX, MARKOV_PLACEHOLDER, RESERVED_PLACEHOLDER
};

constexpr int MAX_KERNELS_PER_CELL = 20;
constexpr size_t MAX_CELLS = size_t(1) << 20;
constexpr size_t MAX_KERNELS = size_t(1) << 20;

struct parameters {
   mixture Mixture = mixture::CONSTANT;
   int MinKernels = 1, MaxKernels = 1;
   double Frequency = 0; // Twice the cycles per unit of carrier radius.
   double Norm = 2, Correlation = 0, Anisotropy = 0;
   double Decay = 1, DecayVariation = 0, Footprint = 1;
   double Phase = 0, Thickness = 1, Curvature = 0, OrientationSpread = 0; // Angles are in radians.
   double BaseAngle = 0, CarrierPhase = 0, CarrierPhaseJitter = 0; // Optional extensions, in radians.
};

struct point { double X, Y; };

// The point process supplies both permutation-derived PRNG states before any draws. The window and feature streams
// are independent. Half extents and positions are in lattice units.
struct cell {
   point Seed, Centre, Half;
   uint32_t WindowState, FeatureState;
};

struct candidate {
   uint32_t CellIndex; // Index into the cell span supplied at build time.
   double Window; // Already blended by the caller. Priority and maximum use every candidate, including zero weights.
};

struct kernel {
   point Centre;
   double Cos, Sin, DecayScale, CarrierPhase;
   float Priority, Weight;
};

struct orientation_field {
   const void *Context = nullptr;
   double (*Angle)(const void *, const cell &, point Centre, double BaseAngle) = nullptr;
};

struct feature_controls {
   double Decay, Stretch, StripeRate;

   feature_controls(double Decay, double Anisotropy, double Frequency)
      : Decay(Decay), Stretch(std::exp2(-Anisotropy)), StripeRate(std::numbers::pi * Frequency) { }

   explicit feature_controls(const parameters &P) : feature_controls(P.Decay, P.Anisotropy, P.Frequency) { }
};

struct random_stream {
   uint32_t State;

   float next()
   {
      State *= 3039177861u;
      // Use the shader's float conversion so draws near the high end can round to exactly 1.
      return float(State) * 0x1p-31f - 1.f;
   }
};

inline bool uses_kernels(mixture Mode)
{
   return Mode >= mixture::SIGNED_GABOR and Mode <= mixture::NEIGHBOUR_MAX;
}

inline bool valid_feature_parameters(const parameters &P)
{
   if (P.MinKernels < 0 or P.MaxKernels < P.MinKernels or P.MaxKernels > MAX_KERNELS_PER_CELL) return false;
   if (P.Mixture < mixture::CONSTANT or P.Mixture > mixture::RESERVED_PLACEHOLDER) return false;
   if (P.Mixture != mixture::CONSTANT and not std::isfinite(P.Phase)) return false;
   if (not uses_kernels(P.Mixture)) return true;

   return P.Frequency >= 0 and std::isfinite(P.Frequency) and P.Norm >= 1 and P.Norm <= 3 and
      P.Correlation >= 0 and P.Correlation <= 1 and
      P.Thickness >= 0 and P.Thickness <= 1 and P.Curvature >= 0 and P.Curvature <= 1 and
      std::isfinite(P.OrientationSpread) and std::isfinite(P.Anisotropy) and P.Anisotropy >= 0 and
      std::isfinite(P.BaseAngle) and std::isfinite(P.CarrierPhase) and std::isfinite(P.CarrierPhaseJitter) and
      std::isfinite(P.Footprint) and P.Footprint > 0 and P.Decay >= 0 and P.DecayVariation >= 0 and
      std::isfinite(P.Decay * (1 + P.DecayVariation) / P.Footprint);
}

inline int kernel_count(int Min, int Max, float Draw)
{
   return Min + int(float(Max - Min) * (0.5f * Draw + 0.5f));
}

inline int cell_kernel_count(const parameters &P, const cell &Cell)
{
   random_stream stream{ Cell.WindowState };
   stream.next(); // The first draw is reserved for the window's polygon rotation, even for a fixed kernel count.
   return kernel_count(P.MinKernels, P.MaxKernels, stream.next());
}

// Interpolates Manhattan, Euclidean and Chebyshev distances for non-negative X and Y.  The float form serves the
// shader's window distances, whose Euclidean case is a plain square root; the double form keeps hypot's accuracy.
template<class T> inline T feature_norm(T X, T Y, T Norm)
{
   if (Norm IS 1) return X + Y;
   if (Norm IS 2) {
      if constexpr (std::is_same_v<T, float>) return std::sqrt(X * X + Y * Y);
      else return std::hypot(X, Y);
   }
   if (Norm IS 3) return std::max(X, Y);
   const T power = std::pow(std::pow(X, Norm) + std::pow(Y, Norm), 1 / Norm);
   if (Norm < 2) return power;
   return (Norm - 2) * std::max(X, Y) + (3 - Norm) * power;
}

// Build once in point order, then share the read-only view among workers. The caller owns the cells and scratch
// memory and keeps them alive through sampling. The allocator follows get_filter_scratch's typed pointer interface.
class feature_evaluator {
   parameters Params;
   std::span<const cell> Cells;
   std::span<const uint32_t> Offsets;
   std::span<const kernel> Kernels;
   feature_controls Controls{ parameters{} };
   double StripePower = 1, CosPhase = 1, SinPhase = 0;
   bool Ready = false;

public:
   template<class Allocator>
   bool build(const parameters &P, std::span<const cell> Input, Allocator &Allocate, orientation_field Field = {})
   {
      *this = {};
      if (not valid_feature_parameters(P)) return false;
      if (uses_kernels(P.Mixture)) {
         if (Input.size() > MAX_CELLS) return false;
         size_t total = 0;
         // Check the actual total before allocating or writing offsets. In particular, zero counts consume no kernels.
         for (const auto &cell : Input) {
            const size_t count = cell_kernel_count(P, cell);
            if (count > MAX_KERNELS - total) return false;
            total += count;
            if (not (cell.Half.X > 0 and cell.Half.Y > 0) or
                not std::isfinite(cell.Half.X) or not std::isfinite(cell.Half.Y) or
                not std::isfinite(cell.Seed.X) or not std::isfinite(cell.Seed.Y) or
                not std::isfinite(cell.Centre.X) or not std::isfinite(cell.Centre.Y)) return false;
         }

         uint32_t *offsets = nullptr;
         kernel *kernels = nullptr;
         if (not Allocate(Input.size() + 1, offsets) or (total > 0 and not Allocate(total, kernels))) return false;

         uint32_t offset = 0;
         for (size_t i = 0; i < Input.size(); ++i) {
            const auto &cell = Input[i];
            offsets[i] = offset;
            const int count = cell_kernel_count(P, cell);
            random_stream stream{ cell.FeatureState };
            random_stream phase_stream{ cell.FeatureState ^ 0xa511e9b3u };
            for (int k = 0; k < count; ++k) {
               const float amplitude = stream.next();
               const float priority = 0.5f * stream.next() + 0.5f;
               const double x = cell.Centre.X + stream.next() * 0.99 * cell.Half.X;
               const double y = cell.Centre.Y + stream.next() * 0.99 * cell.Half.Y;
               const double random_angle = P.OrientationSpread * stream.next();
               const double decay_scale = (1 + (stream.next() + 1) * 0.5 * P.DecayVariation) / P.Footprint;
               const point centre{
                  P.Correlation * cell.Seed.X + (1 - P.Correlation) * x,
                  P.Correlation * cell.Seed.Y + (1 - P.Correlation) * y
               };
               const double angle = random_angle + (Field.Angle ? Field.Angle(Field.Context, cell, centre,
                  P.BaseAngle) : P.BaseAngle);
               double phase = P.CarrierPhase;
               if (P.CarrierPhaseJitter != 0) phase += P.CarrierPhaseJitter * phase_stream.next();
               const float weight = (amplitude < 0 ? -0.25f : 0.25f) + 0.75f * amplitude;
               kernels[offset++] = { centre, std::cos(angle), std::sin(angle), decay_scale, phase, priority, weight };
            }
         }
         offsets[Input.size()] = offset;
         Offsets = { offsets, Input.size() + 1 };
         if (total) Kernels = { kernels, total };
         Controls = feature_controls(P);
         StripePower = 1 / (0.0001 + P.Thickness);
      }
      if (P.Mixture != mixture::CONSTANT) {
         const double c = std::cos(P.Phase), s = std::sin(P.Phase);
         CosPhase = c * c;
         SinPhase = s * s;
      }
      Cells = Input;
      Params = P;
      Ready = true;
      return true;
   }

   std::span<const kernel> cell_kernels(size_t Index) const
   {
      if (Offsets.empty()) return {};
      return Kernels.subspan(Offsets[Index], Offsets[Index + 1] - Offsets[Index]);
   }

   // Keep the caller's candidate order. Strict priority comparisons give the first qualifying kernel a tie.
   // The raw value is floored after accumulation and can exceed one.
   double sample(point Q, std::span<const candidate> Candidates, bool NormaliseWindows,
      const feature_controls *Mapped = nullptr) const
   {
      if (not Ready) return 0;

      const bool priority = Params.Mixture IS mixture::PRIORITY;
      const bool maximum = Params.Mixture IS mixture::NEIGHBOUR_MAX;
      const bool constant = not uses_kernels(Params.Mixture);
      const bool signed_gabor = Params.Mixture IS mixture::SIGNED_GABOR;
      const auto &controls = Mapped ? *Mapped : Controls;
      double value = 0, window_sum = 0;
      float best_priority = -1;

      for (const auto &candidate : Candidates) {
         double feature = constant ? 1 : 0;
         if (Params.Mixture IS mixture::RESERVED_PLACEHOLDER) {
            feature = cell_kernel_count(Params, Cells[candidate.CellIndex]) > 0 ? 1 : 0;
         }
         if (not constant) {
            const auto &half = Cells[candidate.CellIndex].Half;
            for (const auto &kernel : cell_kernels(candidate.CellIndex)) {
               const double dx = (Q.X - kernel.Centre.X) / half.X;
               const double dy = (Q.Y - kernel.Centre.Y) / half.Y;
               // The shader's angle is applied with the negative sign inside its rotation matrix.
               const double x = dx * kernel.Cos - dy * kernel.Sin;
               const double y = (dx * kernel.Sin + dy * kernel.Cos) * controls.Stretch;
               const double distance = controls.Decay > 0 ?
                  feature_norm(std::abs(x), std::abs(y), Params.Norm) * (controls.Decay * kernel.DecayScale) : 0;
               if (priority and (distance >= 1 or kernel.Priority <= best_priority)) continue;
               const double radius = std::hypot(x * Params.Curvature, y);
               const double crest = controls.StripeRate > 0 ?
                  std::pow(0.5 + 0.5 * std::cos(controls.StripeRate * radius + kernel.CarrierPhase), StripePower) : 1;
               if (priority) {
                  if (crest > 0.5) {
                     best_priority = kernel.Priority;
                     value = 2 * (crest - 0.5) * std::exp(-distance);
                  }
               }
               else {
                  const double response = crest * std::exp(-distance);
                  if (maximum) value = std::max(value, response);
                  else feature += signed_gabor ? response * kernel.Weight : response;
               }
            }
         }
         if (priority or maximum) continue;

         if (signed_gabor) feature = 0.5 + 0.5 * feature;
         else if (Params.Mixture IS mixture::POSITIVE_GABOR) feature /= std::max(1, Params.MaxKernels / 2);
         if (Params.Mixture != mixture::CONSTANT) feature = feature * CosPhase + (1 - feature) * SinPhase;
         value += candidate.Window * feature;
         window_sum += candidate.Window;
      }

      if (not (priority or maximum) and NormaliseWindows and window_sum > 0) value /= window_sum;
      return std::max(0.0, value);
   }
};

//********************************************************************************************************************
// Local point process.

constexpr int PRESET_COUNT = 18;
constexpr int LOCAL_POINTS = 36;
constexpr int MAX_MOTIF_TILES = 12;
constexpr int PERIODIC_POINTS = 9 * MAX_MOTIF_TILES * 4;
constexpr int NEIGHBOURS = 18;
constexpr double DEFAULT_JITTER = .8;

// Keep float lattice coordinates fine enough to resolve the smallest subdivided tiles and boundary steps.
constexpr float COORDINATE_LIMIT = 8192;
constexpr int MAX_PERIOD = int(COORDINATE_LIMIT);

struct position { float X, Y; };

struct point_set {
   std::array<cell, PERIODIC_POINTS> Cells;
   size_t Count = 0;

   std::span<const cell> cells() const { return { Cells.data(), Count }; }
};

struct pavement_key {
   int X, Y, Column, Row;
   bool operator==(const pavement_key &) const = default;
};

struct point_parameters {
   int Preset = 0;
   float Jitter = float(DEFAULT_JITTER);
   int PeriodX = 0, PeriodY = 0;
};

struct neighbours {
   std::array<uint32_t, NEIGHBOURS> Order{};
   size_t Count = 0;
};

bool valid_position(position Q);
bool valid_period(int Preset, int PeriodX, int PeriodY);
// Call with a valid position and preset. A generated key belongs to that preset's pavement.
pavement_key local_pavement(position Q, int Preset);
// The cell span comes from a non-empty local point set.
neighbours order_neighbours(position Q, std::span<const cell> Cells, float Norm, float TileBlend);
uint32_t closest_point(position Q, std::span<const cell> Cells, float Norm, float TileBlend);
float value_noise(position Q, int PeriodX = 0, int PeriodY = 0);

//********************************************************************************************************************
// Raw sampling.

constexpr double DEFAULT_WARP_GAIN = .4;

enum class window_shape { NORMALISED_EXPONENTIAL, EXPONENTIAL, TRIANGLE, BOX };

struct window_parameters {
   window_shape Shape = window_shape::NORMALISED_EXPONENTIAL;
   float Norm = 2, TileBlend = 0, Blend = 0;
   float Arity = 3, Smoothness = .5f, Decay = 1;
};

struct domain_transform {
   int Resolution = 20; // Shader uniform. The zoom is the raster width divided by this value.
   float ShiftX = 0, ShiftY = 0, Rotation = 0, RescaleX = 1;
   float Turbulence = 0, Gain = float(DEFAULT_WARP_GAIN), NoiseFrequency = .75f;
};

// The reference mapping normalises each axis of the raster and applies the zoom of its width.  A periodic or Metric
// domain is mapped isotropically instead: a lattice unit spans Resolution raster units on both axes, and
// PeriodicExtent holds the exact (unrounded) extent.  A Metric domain also measures warp amplitude in lattice units
// and permits rotation when it is not periodic.

struct raster_domain {
   int X, Y, Width, Height;
   point PeriodicExtent{};
   bool Metric = false;

   point extent() const {
      return PeriodicExtent.X > 0 ? PeriodicExtent : point{ double(Width), double(Height) };
   }
};

struct raster_parameters {
   point_parameters Points;
   window_parameters Window;
   domain_transform Transform;
   parameters Feature;
};

// Class defaults use a pure cellular window over the jittered regular preset.
inline constexpr raster_parameters glCellStructureDefaults{
   .Window = { .Shape = window_shape::EXPONENTIAL, .Blend = 1 }
};

enum class diagnostic { NONE, CELL_DISTANCE, CELL_ID };

struct sample_controls {
   window_parameters Window;
   feature_controls Feature;
};

float window_footprint(window_shape Shape, int Preset);
float regular_window(window_shape Shape, float Footprint, float Distance);
float cellular_profile(float Value, float Decay);
// Vertices optionally caches the owner's boundary vertices: four entries per sector, NaN until computed.  The vertices
// depend on the cells, the owner, Arity, Norm and TileBlend, but not on Q.
float owner_window(position Q, std::span<const cell> Cells, uint32_t Owner, const window_parameters &P,
   std::span<position> Vertices = {});

bool valid_raster_parameters(const raster_parameters &P, raster_domain Raster);

// Initialise one sampler per worker with the full raster domain.  Initialisation fails if valid_raster_parameters()
// rejects the parameters or the kernel cache cannot be allocated. Clips and bands reuse that domain and pass absolute
// pixel coordinates. A sampler belongs to one worker and does not share its pavement or kernel cache.
class raster_sampler {
   // Rows revisit each pavement they cross, so vertices are cached for several pavements.  Larger arities sample too
   // few pixels per sector for a cache to pay for its memory.
   static constexpr int MAX_CACHED_SECTORS = 256;
   static constexpr size_t VERTEX_CACHE_BYTES = 512 * 1024;
   static constexpr size_t MAX_VERTEX_SLOTS = 32;

   struct vertex_slot {
      pavement_key Key{};
      std::bitset<PERIODIC_POINTS> Ready; // Cells whose vertices have been cleared for this pavement.
      bool Used = false;
   };

   raster_parameters Params;
   raster_domain Domain{};
   float Zoom = 0, Cos = 0, Sin = 0, Footprint = 0;
   point_set Points;
   pavement_key Key{};
   bool Initialised = false, Cached = false;
   feature_evaluator Features;
   std::array<uint32_t, PERIODIC_POINTS + 1> Offsets;
   std::unique_ptr<kernel[]> Kernels;
   orientation_field Field;
   // Cellular boundary vertices, direct-mapped by pavement key.  Slot is the entry for the current pavement.
   std::unique_ptr<position[]> Vertices;
   std::unique_ptr<vertex_slot[]> Slots;
   size_t SlotCount = 0, Slot = 0, VerticesPerCell = 0, PointsPerPavement = 0;

   std::span<position> owner_vertices(uint32_t Owner, const window_parameters &Window);

public:
   raster_sampler() = default;
   raster_sampler(const raster_sampler &) = delete;
   raster_sampler & operator=(const raster_sampler &) = delete;

   bool initialise(const raster_parameters &P, raster_domain Raster, orientation_field Orientation = {});
   bool map_pixel(int X, int Y, position &Q) const;
   bool map_raster(double X, double Y, position &Q) const;
   bool sample_pixel(int X, int Y, float &Value);
   bool sample_lattice(position Q, float &Value, const sample_controls *Controls = nullptr,
      diagnostic Diagnostic = diagnostic::NONE);
};

} // namespace pptbf
