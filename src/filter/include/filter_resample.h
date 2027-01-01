// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <cstring>
#include "filter.h"

namespace filter_resample {

constexpr double MIN_SCALE = 0.125, MAX_SCALE = 4.0;

// Coordinates describe pixel edges.  Add 0.5 to a pixel index to convert its centre.

inline double scene_to_step(double Coordinate, double Scale) { return Coordinate * Scale; }
inline double step_to_scene(double Coordinate, double Scale) { return Coordinate / Scale; }

inline bool valid_scale(double Scale) { return (Scale >= MIN_SCALE) and (Scale <= MAX_SCALE); }

inline bool valid_method(VSM Method)
{
   return (Method IS VSM::AUTO) or (Method IS VSM::NEIGHBOUR) or (Method IS VSM::BILINEAR) or
      (Method IS VSM::BICUBIC);
}

// Retain every grid pixel covered by the base rectangle.

inline TClipRectangle<double> scaled_grid_bounds(const TClipRectangle<double> &Clip, double Scale)
{
   return { std::floor(Clip.left * Scale), std::floor(Clip.top * Scale),
      std::ceil(Clip.right * Scale), std::ceil(Clip.bottom * Scale) };
}

// Expand the origin-anchored clip in step pixels, then intersect it with the scaled processing limit.

inline TClipRectangle<int> scaled_step_clip(const TClipRectangle<int> &SceneClip,
   const TClipRectangle<int> &SceneLimit, double Scale, int Halo = 0)
{
   if ((not valid_scale(Scale)) or (not SceneClip.valid()) or (not SceneLimit.valid()) or (Halo < 0)) return { 0 };

   auto scale_clip = [Scale](const TClipRectangle<int> &Clip, int Margin) {
      auto bound = [](double Value) {
         return int(std::clamp(Value, double(std::numeric_limits<int>::min()),
            double(std::numeric_limits<int>::max())));
      };
      return TClipRectangle<int>{
         bound(std::floor(scene_to_step(Clip.left, Scale)) - Margin),
         bound(std::floor(scene_to_step(Clip.top, Scale)) - Margin),
         bound(std::ceil(scene_to_step(Clip.right, Scale)) + Margin),
         bound(std::ceil(scene_to_step(Clip.bottom, Scale)) + Margin)
      };
   };

   auto clip = scale_clip(SceneClip, Halo);
   clip.shrinking(scale_clip(SceneLimit, 0));
   return clip.valid() ? clip : TClipRectangle<int>{ 0 };
}

// Kernel support in source pixels.  The caller can use this to size the producer's halo at a scale boundary.

inline int resample_halo(double SourceScale, double TargetScale, VSM Method)
{
   if ((not valid_scale(SourceScale)) or (not valid_scale(TargetScale)) or
       (SourceScale IS TargetScale) or (Method IS VSM::NEIGHBOUR)) return 0;

   const double ratio = SourceScale / TargetScale;
   if (Method IS VSM::BICUBIC) return int(std::ceil(agg::image_filter_catrom::radius() * std::max(1.0, ratio)));
   return (ratio > 1.0) ? int(std::ceil(0.5 * ratio)) : 1;
}

//********************************************************************************************************************

struct target_view {
   std::span<uint8_t> Data;
   TClipRectangle<int> Clip; // Absolute step coordinates
   int Stride;               // Bytes per row
   double Scale;
};

struct colour_channels {
   int Red = 0, Green = 1, Blue = 2, Alpha = 3;

   bool valid() const {
      unsigned mask = 0;
      for (int channel : { Red, Green, Blue, Alpha }) {
         if ((channel < 0) or (channel > 3)) return false;
         mask |= 1u << channel;
      }
      return mask IS 0x0f;
   }
};

struct options {
   VSM Method = VSM::AUTO;
   CS ColourSpace = CS::SRGB; // Working colour space; input and output are straight sRGB.
   FEM Edge = FEM::CLAMP;     // Applies at the storage edge.  Uninitialised pixels within storage are always missing.
   colour_channels SourceChannels, TargetChannels;
   size_t ScratchLimit = MAX_FILTER_SURFACE_BYTES;
   std::span<uint8_t> Workspace = {}; // Optional reusable storage for an externally parallelised crop
};

namespace detail {

//********************************************************************************************************************
// Compute weights from absolute indices.  Rebasing only the addresses keeps the weights bit-identical for crops of
// the same grid.  Visit even the missing taps so transparent colour edges retain their full coverage denominator.

struct axis_filter {
   double Ratio; // Source pixels per target pixel
   VSM Method;
   FEM Edge;

   template<class Function>
   void visit(int64_t Target, int SourceOrigin, int Length, const Function &Tap) const {
      auto emit = [&](int64_t Index, double Weight) {
         Tap(filter_edge_index(Index - SourceOrigin, 0, Length, Edge), Weight);
      };

      const double centre = (double(Target) + 0.5) * Ratio;
      if (Method IS VSM::BICUBIC) {
         const double stretch = std::max(1.0, Ratio);
         const double radius = agg::image_filter_catrom::radius() * stretch;
         const double sample = centre - 0.5;
         const auto first = int64_t(std::floor(sample - radius)) + 1;
         const auto end = int64_t(std::ceil(sample + radius));
         for (auto index = first; index < end; ++index) {
            const double weight = agg::image_filter_catrom::calc_weight(std::abs(double(index) - sample) / stretch);
            if (weight != 0.0) emit(index, weight);
         }
      }
      else if (Ratio <= 1.0) {
         const double sample = centre - 0.5;
         const auto first = int64_t(std::floor(sample));
         const double fraction = sample - double(first);
         emit(first, 1.0 - fraction);
         if (fraction > 0.0) emit(first + 1, fraction);
      }
      else if ((Ratio IS 2.0) or (Ratio IS 4.0)) {
         // Aligned box reductions average two or four whole pixels per axis.
         const auto first = Target * int64_t(Ratio);
         emit(first, 1.0);
         emit(first + 1, 1.0);
         if (Ratio IS 4.0) {
            emit(first + 2, 1.0);
            emit(first + 3, 1.0);
         }
      }
      else {
         const double left = double(Target) * Ratio, right = double(Target + 1) * Ratio;
         const auto end = int64_t(std::ceil(right));
         for (auto index = int64_t(std::floor(left)); index < end; ++index) {
            const double weight = std::min(right, double(index + 1)) - std::max(left, double(index));
            if (weight > 0.0) emit(index, weight);
         }
      }
   }
};

// Numerical samples keep double sums so that constant fields resample exactly.  Samples have no default member
// initialisers, so scratch storage can be allocated without being cleared.  Use value initialisation ({}) for a
// zero sample.

template<size_t Components, class Scalar = double>
struct weighted_sample {
   using scalar = Scalar;
   std::array<Scalar, Components> Value;
   Scalar Weight;

   void add(const weighted_sample &Other, Scalar Weight) {
      for (size_t c = 0; c < Components; ++c) Value[c] += Other.Value[c] * Weight;
      this->Weight += Other.Weight * Weight;
   }
};

// Numerical cubic kernels can have only negative lobes over valid pixels, or their signed weights can cancel.
// Keep an absolute-weight sum as well so cancellation still yields a finite estimate from the valid taps.

template<size_t Components>
struct cubic_sample {
   using scalar = double;
   weighted_sample<Components> Signed, Absolute;

   void add(const cubic_sample &Other, double Weight) {
      Signed.add(Other.Signed, Weight);
      Absolute.add(Other.Absolute, std::abs(Weight));
   }
};

//********************************************************************************************************************
// The taps of every target position along one axis, computed once and shared by all rows or columns.  Indices are
// local to the source storage, and -1 marks a transparent tap beyond its edge until compact() removes them.

template<class Scalar>
struct axis_table {
   struct tap { int Index; Scalar Weight; };
   std::unique_ptr<tap[]> OwnedTaps;
   std::unique_ptr<uint32_t[]> OwnedStart;
   std::span<tap> Taps;
   std::span<uint32_t> Start; // Count + 1 offsets into Taps
   int First = std::numeric_limits<int>::max(), Last = -1; // Range of the source indices that are read
   int MaxSpan = 0; // Maximum source-index span read by any single target position

   static size_t capacity(const axis_filter &Axis) {
      return (Axis.Method IS VSM::BICUBIC) ?
         size_t(std::ceil(agg::image_filter_catrom::radius() * 2.0 * std::max(1.0, Axis.Ratio))) + 2 :
         size_t(std::ceil(std::max(1.0, Axis.Ratio))) + 2;
   }

   size_t bytes(const axis_filter &Axis, size_t Count) const {
      const auto size = Count * capacity(Axis) * sizeof(tap) + (Count + 1) * sizeof(uint32_t);
      return (size + 15) & ~size_t(15);
   }

   bool build(const axis_filter &Axis, int64_t Target, int Count, int SourceOrigin, int Length, uint8_t *Storage) {
      const size_t capacity_needed = size_t(Count) * capacity(Axis);
      if (Storage) {
         Taps = { (tap *)Storage, capacity_needed };
         Start = { (uint32_t *)(Storage + capacity_needed * sizeof(tap)), size_t(Count) + 1 };
      }
      else {
         OwnedStart.reset(new (std::nothrow) uint32_t[size_t(Count) + 1]);
         OwnedTaps.reset(new (std::nothrow) tap[capacity_needed]);
         if ((not OwnedStart) or (not OwnedTaps)) return false;
         Start = { OwnedStart.get(), size_t(Count) + 1 };
         Taps = { OwnedTaps.get(), capacity_needed };
      }
      size_t used = 0;
      for (int i = 0; i < Count; ++i) {
         Start[i] = uint32_t(used);
         Axis.visit(Target + i, SourceOrigin, Length, [&](int Index, double Weight) {
            Taps[used++] = { Index, Scalar(Weight) };
            if (Index >= 0) {
               First = std::min(First, Index);
               Last = std::max(Last, Index);
            }
         });
      }
      Start[Count] = uint32_t(used);
      return true;
   }

   std::span<const tap> taps(int Position) const {
      return { Taps.data() + Start[Position], Taps.data() + Start[Position + 1] };
   }

   bool empty() const { return Last < First; }

   // Divide each position's weights by their sum, including transparent taps.  Colour passes then average directly.

   void normalise() {
      for (size_t i = 0; i + 1 < Start.size(); ++i) {
         Scalar total = 0;
         for (auto t = Start[i]; t < Start[i + 1]; ++t) total += Taps[t].Weight;
         if (total != Scalar(0)) {
            const Scalar inverse = Scalar(1) / total;
            for (auto t = Start[i]; t < Start[i + 1]; ++t) Taps[t].Weight *= inverse;
         }
      }
   }

   // Drop transparent (-1) taps, rebase remaining indices to First, and record the widest single-position index span.

   void compact() {
      if (empty()) {
         Taps = {};
         std::fill(Start.begin(), Start.end(), 0u);
         MaxSpan = 0;
         return;
      }

      uint32_t out = 0;
      MaxSpan = 0;
      for (size_t i = 0; i + 1 < Start.size(); ++i) {
         const uint32_t begin = Start[i], end = Start[i + 1];
         Start[i] = out;
         int low = std::numeric_limits<int>::max(), high = -1;
         for (uint32_t t = begin; t < end; ++t) {
            if (Taps[t].Index < 0) continue;
            const int rebased = Taps[t].Index - First;
            Taps[out++] = { rebased, Taps[t].Weight };
            low = std::min(low, rebased);
            high = std::max(high, rebased);
         }
         if (high >= low) MaxSpan = std::max(MaxSpan, high - low + 1);
      }
      Start.back() = out;
      Taps = Taps.first(out);
   }
};

//********************************************************************************************************************
// Nearest-neighbour samples each output pixel directly.  Only the column indices are shared across rows.

template<class CopyPixel, class WriteMissing>
inline ERR run_nearest_direct(const filter_surface_view &Source, double SourceScale, const target_view &Target,
   const options &Options, size_t PixelBytes, const CopyPixel &Copy, const WriteMissing &Missing)
{
   const int width = Target.Clip.width(), height = Target.Clip.height();
   const double ratio = SourceScale / Target.Scale;
   auto nearest = [&](int64_t TargetIndex, int SourceOrigin, int Length) {
      const auto index = int64_t(std::floor((double(TargetIndex) + 0.5) * ratio));
      return filter_edge_index(index - SourceOrigin, 0, Length, Options.Edge);
   };

   std::unique_ptr<int[]> owned;
   if (Options.Workspace.empty()) owned.reset(new (std::nothrow) int[width]);
   else if (Options.Workspace.size() < size_t(width) * sizeof(int)) return ERR::AllocMemory;
   auto columns = Options.Workspace.empty() ? owned.get() : (int *)Options.Workspace.data();
   if (not columns) return ERR::AllocMemory;
   for (int x = 0; x < width; ++x) {
      const int sx = nearest(int64_t(Target.Clip.left) + x, Source.OriginX, Source.Width);
      columns[x] = ((sx >= Source.Valid.left) and (sx < Source.Valid.right)) ? sx : -1;
   }

   auto rows = [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         const int sy = nearest(int64_t(Target.Clip.top) + y, Source.OriginY, Source.Height);
         auto target = Target.Data.data() + size_t(y) * Target.Stride;
         if ((sy >= Source.Valid.top) and (sy < Source.Valid.bottom)) {
            const auto source = Source.row(sy);
            for (int x = 0; x < width; ++x) {
               const int sx = columns[x];
               if (sx >= 0) Copy(target + size_t(x) * PixelBytes, source + size_t(sx) * PixelBytes);
               else Missing(target + size_t(x) * PixelBytes);
            }
         }
         else {
            for (int x = 0; x < width; ++x) Missing(target + size_t(x) * PixelBytes);
         }
      }
   };
   filter_rows(width, 0, height, rows);
   return ERR::Okay;
}

//********************************************************************************************************************
// Colour passes average premultiplied samples.  A missing tap is transparent black and keeps its weight, so the
// weights of each position can be normalised in advance.  Both passes are then plain weighted sums of four floats,
// and missing taps add nothing.

struct alignas(16) colour_sample {
   using scalar = float;
   std::array<float, 4> Value;

   void add(const colour_sample &Other, float Weight) {
      for (size_t c = 0; c < 4; ++c) Value[c] += Other.Value[c] * Weight;
   }
};

#ifdef KOTUKU_SSE42

inline colour_sample blend_colour_pair(const colour_sample &A, const colour_sample &B, __m128 WA, __m128 WB)
{
   colour_sample result;
   const auto a = _mm_mul_ps(_mm_load_ps(A.Value.data()), WA);
   const auto b = _mm_mul_ps(_mm_load_ps(B.Value.data()), WB);
   _mm_store_ps(result.Value.data(), _mm_add_ps(a, b));
   return result;
}

// Two finite samples have unit combined weight.  Retain the weighted path at transparent or missing taps.

using scalar_sample = weighted_sample<1>;

inline bool blend_scalar_pair(const scalar_sample *Data, const axis_table<double> &Columns, int X,
   scalar_sample *Destination)
{
   if ((Columns.Start[X + 1] - Columns.Start[X] != 2) or (Columns.Start[X + 2] - Columns.Start[X + 1] != 2)) {
      return false;
   }
   const auto taps = Columns.Taps.data() + Columns.Start[X];
   const auto &a = Data[taps[0].Index], &b = Data[taps[1].Index];
   const auto &c = Data[taps[2].Index], &d = Data[taps[3].Index];
   if ((a.Weight != 1) or (b.Weight != 1) or (c.Weight != 1) or (d.Weight != 1)) return false;
   const auto left = _mm_mul_pd(_mm_setr_pd(a.Value[0], c.Value[0]), _mm_setr_pd(taps[0].Weight, taps[2].Weight));
   const auto right = _mm_mul_pd(_mm_setr_pd(b.Value[0], d.Value[0]), _mm_setr_pd(taps[1].Weight, taps[3].Weight));
   double v[2];
   // The generic accumulator starts at positive zero, including when both inputs are negative zero.
   _mm_storeu_pd(v, _mm_add_pd(_mm_add_pd(_mm_setzero_pd(), left), right));
   Destination[X] = { { v[0] }, 1 };
   Destination[X + 1] = { { v[1] }, 1 };
   return true;
}

#endif

//********************************************************************************************************************
// Banded separable resampling.  Each worker streams horizontal-filtered source rows through a small ring buffer sized
// to the vertical kernel's span, so intermediate data stays cache-resident and only one parallel dispatch is needed.
// Taps are summed in the order that the axis filter visits them, keeping cropped and multi-threaded outputs identical.

template<bool Normalise, class Sample, class Reader, class Writer>
inline ERR run_banded_passes(const filter_surface_view &Source, double SourceScale, const target_view &Target,
   const options &Options, size_t PixelBytes, const Reader &Read, const Writer &Write)
{
   using scalar = typename Sample::scalar;
   const int width = Target.Clip.width(), height = Target.Clip.height();
   const axis_filter axis{ SourceScale / Target.Scale, Options.Method, Options.Edge };

   axis_table<scalar> columns, rows;
   auto workspace = Options.Workspace;
   const bool supplied = not workspace.empty();
   const size_t x_bytes = supplied ? columns.bytes(axis, width) : 0;
   const size_t y_bytes = supplied ? rows.bytes(axis, height) : 0;
   if (supplied and (workspace.size() < x_bytes + y_bytes)) return ERR::AllocMemory;
   if (not columns.build(axis, Target.Clip.left, width, Source.OriginX, Source.Width,
       supplied ? workspace.data() : nullptr)) return ERR::AllocMemory;
   if (not rows.build(axis, Target.Clip.top, height, Source.OriginY, Source.Height,
       supplied ? workspace.data() + x_bytes : nullptr)) return ERR::AllocMemory;
   if (supplied) workspace = workspace.subspan(x_bytes + y_bytes);
   if constexpr (Normalise) {
      columns.normalise();
      rows.normalise();
   }
   columns.compact();
   rows.compact();

   const int first_row = rows.empty() ? 0 : rows.First;
   const int first_column = columns.empty() ? 0 : columns.First;
   const int column_count = columns.empty() ? 0 : columns.Last - columns.First + 1;
   const int ring_rows = std::max(1, rows.MaxSpan);

   const size_t limit = std::min(Options.ScratchLimit, MAX_FILTER_SURFACE_BYTES) / sizeof(Sample);
   if (size_t(ring_rows) > limit / size_t(width)) return ERR::AllocMemory;
   const size_t ring_samples = size_t(ring_rows) * size_t(width);
   const size_t extra_samples = size_t(width) + size_t(column_count);
   if (extra_samples > limit - ring_samples) return ERR::AllocMemory;
   const size_t per_worker = ring_samples + extra_samples;

   const size_t cost = size_t(std::max(1.0, axis.Ratio)) * 4;
   const int max_workers = int(std::min<size_t>(limit / std::max<size_t>(1, per_worker),
      size_t(std::numeric_limits<int>::max())));
   const int workers = supplied ? 1 : std::max(1, std::min(filter_row_workers(width, height, cost), max_workers));
   if (supplied and (workspace.size() < per_worker * sizeof(Sample) + size_t(ring_rows) * sizeof(int))) {
      return ERR::AllocMemory;
   }

   const int valid_start = std::clamp(Source.Valid.left - first_column, 0, column_count);
   const int valid_end = std::clamp(Source.Valid.right - first_column, valid_start, column_count);

   // A missing row can mean transparent black, an invalid numerical sample or a neutral normal.  Encode one
   // pixel through the regular writer, then replicate its bytes without touching any stride padding.

   auto visible = [&](int Y) {
      for (const auto &tap : rows.taps(Y)) {
         const int source_y = first_row + tap.Index;
         if ((source_y >= Source.Valid.top) and (source_y < Source.Valid.bottom)) return true;
      }
      return false;
   };
   int top = 0, bottom = height;
   while ((top < bottom) and (not visible(top))) ++top;
   while ((bottom > top) and (not visible(bottom - 1))) --bottom;
   if ((top > 0) or (bottom < height)) {
      const size_t bytes = size_t(width) * PixelBytes;
      const int first_missing = top ? 0 : bottom;
      auto missing = Target.Data.data() + size_t(first_missing) * Target.Stride;
      Write(missing, Sample{});
      for (size_t n = PixelBytes; n < bytes; n *= 2) std::memcpy(missing + n, missing, std::min(n, bytes - n));
      for (int y = 1; y < top; y++) std::memcpy(Target.Data.data() + size_t(y) * Target.Stride, missing, bytes);
      for (int y = std::max(bottom, first_missing + 1); y < height; y++) {
         std::memcpy(Target.Data.data() + size_t(y) * Target.Stride, missing, bytes);
      }
      if (top IS bottom) return ERR::Okay;
   }

#ifdef KOTUKU_SSE42
   const bool bilinear = (axis.Method != VSM::BICUBIC) and (axis.Ratio <= 1.0);
#endif
   std::atomic<bool> alloc_failed{ false };
   auto band = [&](int Start, int End) {
      std::unique_ptr<Sample[]> scratch;
      std::unique_ptr<int[]> tags;
      if (not supplied) {
         scratch.reset(new (std::nothrow) Sample[per_worker]);
         tags.reset(new (std::nothrow) int[ring_rows]);
      }
      Sample *ring = supplied ? (Sample *)workspace.data() : scratch.get();
      int *ring_tag = supplied ? (int *)(ring + per_worker) : tags.get();
      if ((not ring) or (not ring_tag)) {
         alloc_failed.store(true, std::memory_order_relaxed);
         return;
      }

      Sample *sums = ring + ring_samples;
      Sample *decoded = sums + width;
      std::fill_n(ring_tag, ring_rows, -1);

      auto filter_horizontal = [&](int RebasedRow, Sample *Destination) {
         const int y_src = first_row + RebasedRow;
         if ((y_src < Source.Valid.top) or (y_src >= Source.Valid.bottom)) {
            std::fill_n(Destination, width, Sample{});
            return;
         }

         const auto row = Source.row(y_src);
         std::fill_n(decoded, valid_start, Sample{});
         for (int i = valid_start; i < valid_end; ++i) {
            decoded[i] = Read(row + size_t(first_column + i) * PixelBytes);
         }
         std::fill_n(decoded + valid_end, column_count - valid_end, Sample{});

         for (int x = 0; x < width; ++x) {
#ifdef KOTUKU_SSE42
            if constexpr (std::is_same_v<Sample, colour_sample>) {
               const auto taps = columns.taps(x);
               if (bilinear and (taps.size() IS 2)) {
                  Destination[x] = blend_colour_pair(decoded[taps[0].Index], decoded[taps[1].Index],
                     _mm_set1_ps(taps[0].Weight), _mm_set1_ps(taps[1].Weight));
                  continue;
               }
            }
            else if constexpr (std::is_same_v<Sample, scalar_sample>) {
               if (bilinear and (x + 1 < width) and blend_scalar_pair(decoded, columns, x, Destination)) {
                  ++x;
                  continue;
               }
            }
#endif
            Sample result{};
            for (const auto &tap : columns.taps(x)) result.add(decoded[tap.Index], tap.Weight);
            Destination[x] = result;
         }
      };

      auto ensure_row = [&](int RebasedRow) -> const Sample * {
         const int slot = RebasedRow % ring_rows;
         Sample *destination = ring + size_t(slot) * width;
         if (ring_tag[slot] != RebasedRow) {
            filter_horizontal(RebasedRow, destination);
            ring_tag[slot] = RebasedRow;
         }
         return destination;
      };

      for (int y = Start; y < End; ++y) {
         auto out = Target.Data.data() + size_t(y) * Target.Stride;
#ifdef KOTUKU_SSE42
         if constexpr (std::is_same_v<Sample, colour_sample> or std::is_same_v<Sample, scalar_sample>) {
            const auto taps = rows.taps(y);
            if (bilinear and (taps.size() IS 2)) {
               const auto a = ensure_row(taps[0].Index), b = ensure_row(taps[1].Index);
               const auto wa = taps[0].Weight, wb = taps[1].Weight;
               if constexpr (std::is_same_v<Sample, colour_sample>) {
                  const auto w0 = _mm_set1_ps(wa), w1 = _mm_set1_ps(wb);
                  for (int x = 0; x < width; ++x) {
                     Write(out + size_t(x) * PixelBytes, blend_colour_pair(a[x], b[x], w0, w1));
                  }
               }
               else {
                  const auto w0 = _mm_set1_pd(wa), w1 = _mm_set1_pd(wb);
                  for (int x = 0; x < width; ++x) {
                     if ((x + 1 < width) and (a[x].Weight IS 1) and (b[x].Weight IS 1) and
                         (a[x + 1].Weight IS 1) and (b[x + 1].Weight IS 1)) {
                        const auto v0 = _mm_setr_pd(a[x].Value[0], a[x + 1].Value[0]);
                        const auto v1 = _mm_setr_pd(b[x].Value[0], b[x + 1].Value[0]);
                        const auto v = _mm_cvtpd_ps(_mm_add_pd(_mm_mul_pd(v0, w0), _mm_mul_pd(v1, w1)));
                        _mm_storel_epi64((__m128i *)(out + size_t(x) * PixelBytes), _mm_castps_si128(v));
                        ++x;
                     }
                     else {
                        Sample value{};
                        value.add(a[x], wa);
                        value.add(b[x], wb);
                        Write(out + size_t(x) * PixelBytes, value);
                     }
                  }
               }
               continue;
            }
         }
#endif
         std::fill_n(sums, width, Sample{});
         for (const auto &tap : rows.taps(y)) {
            const Sample *source = ensure_row(tap.Index);
            const scalar weight = tap.Weight;
            for (int x = 0; x < width; ++x) sums[x].add(source[x], weight);
         }

         for (int x = 0; x < width; ++x) Write(out + size_t(x) * PixelBytes, sums[x]);
      }
   };

   filter_rows_limited(width, top, bottom, band, workers);
   return alloc_failed.load(std::memory_order_relaxed) ? ERR::AllocMemory : ERR::Okay;
}

//********************************************************************************************************************
template<size_t Components, bool Cubic>
inline ERR resample_numeric(const filter_surface_view &Source, double SourceScale, const target_view &Target,
   const options &Options)
{
   using pixel = std::array<float, Components>;
   using sample = weighted_sample<Components>;
   using accumulator = std::conditional_t<Cubic, cubic_sample<Components>, sample>;
   constexpr size_t pixel_bytes = Components * sizeof(float);

   auto read = [](const uint8_t *Data) -> accumulator {
      pixel values;
      std::memcpy(values.data(), Data, pixel_bytes);
      sample result{ {}, 1.0 };
      for (size_t c = 0; c < Components; ++c) {
         if (not std::isfinite(values[c])) return {};
         result.Value[c] = values[c];
      }

      if constexpr (Cubic) return { result, result };
      else return result;
   };

   auto write = [](uint8_t *Data, const accumulator &Result) {
      auto &result = [&]() -> const sample & {
         if constexpr (Cubic) {
            if (std::abs(Result.Signed.Weight) > 1e-12 * Result.Absolute.Weight) return Result.Signed;
            return Result.Absolute;
         }
         else return Result;
      }();

      pixel values;
      if (result.Weight IS 0.0) values.fill(INVALID_FILTER_SAMPLE);
      else {
         constexpr double limit = std::numeric_limits<float>::max();
         for (size_t c = 0; c < Components; ++c) {
            values[c] = float(std::clamp(result.Value[c] / result.Weight, -limit, limit));
         }
      }
      std::memcpy(Data, values.data(), pixel_bytes);
   };

   if constexpr (not Cubic) {
      if (Options.Method IS VSM::NEIGHBOUR) {
         pixel invalid;
         invalid.fill(INVALID_FILTER_SAMPLE);
         auto copy_pixel = [&](uint8_t *Dst, const uint8_t *Src) {
            pixel values;
            std::memcpy(values.data(), Src, pixel_bytes);
            for (size_t c = 0; c < Components; ++c) {
               if (not std::isfinite(values[c])) {
                  std::memcpy(Dst, invalid.data(), pixel_bytes);
                  return;
               }
            }
            std::memcpy(Dst, values.data(), pixel_bytes);
         };
         auto write_missing = [&](uint8_t *Dst) { std::memcpy(Dst, invalid.data(), pixel_bytes); };
         return run_nearest_direct(Source, SourceScale, Target, Options, pixel_bytes, copy_pixel, write_missing);
      }
   }
   return run_banded_passes<false, accumulator>(Source, SourceScale, Target, Options, pixel_bytes, read, write);
}

// Round a non-negative value to the nearest integer, with halves rounding up.  This matches std::lround() on the
// clamped values used here and is inlined, where std::lround() is a library call.

inline uint8_t colour_byte(float Value)
{
   return uint8_t(int(std::clamp(Value, 0.0f, 1.0f) * 255.0f + 0.5f));
}

inline uint16_t colour_word(float Value)
{
   return uint16_t(int(std::clamp(Value, 0.0f, 1.0f) * 65535.0f + 0.5f));
}

// Linear-light values of every sRGB byte, so that each source pixel is decoded with a single lookup.

inline const std::array<float, 256> & linear_table()
{
   static const auto table = []() {
      std::array<float, 256> result;
      for (int i = 0; i < 256; ++i) result[i] = float(glLinearRGB.convert16(uint8_t(i)) / 65535.0);
      return result;
   }();
   return table;
}

template<int Factor>
inline ERR run_box_downsample_srgb(const filter_surface_view &Source, const target_view &Target,
   const options &Options)
{
   constexpr uint32_t area = Factor * Factor;
   const int width = Target.Clip.width(), height = Target.Clip.height();
   const auto [sr, sg, sb, sa] = Options.SourceChannels;
   const auto [dr, dg, db, da] = Options.TargetChannels;

   const int vx0 = std::max(0, Source.Valid.left), vx1 = std::min(Source.Width, Source.Valid.right);
   const int vy0 = std::max(0, Source.Valid.top), vy1 = std::min(Source.Height, Source.Valid.bottom);

   auto interior_range = [&](int ValidStart, int ValidEnd, int SourceOrigin, int TargetOrigin, int Count) {
      if (ValidEnd <= ValidStart) return std::pair{ 0, 0 };
      const int64_t low = int64_t(std::ceil(double(int64_t(ValidStart) + SourceOrigin) / double(Factor))) - TargetOrigin;
      const int64_t high = int64_t(std::floor(double(int64_t(ValidEnd) + SourceOrigin) / double(Factor))) - TargetOrigin;
      const int start = int(std::clamp(low, int64_t(0), int64_t(Count)));
      const int end = int(std::clamp(high, int64_t(start), int64_t(Count)));
      return std::pair{ start, end };
   };

   const auto [ix0, ix1] = interior_range(vx0, vx1, Source.OriginX, Target.Clip.left, width);
   const auto [iy0, iy1] = interior_range(vy0, vy1, Source.OriginY, Target.Clip.top, height);

   auto write_sum = [&](uint8_t *Dst, uint32_t RSum, uint32_t GSum, uint32_t BSum, uint32_t ASum) {
      const uint32_t alpha = (ASum + (area >> 1)) / area;
      Dst[da] = uint8_t(alpha);
      if (alpha) {
         const uint32_t half = ASum >> 1;
         Dst[dr] = uint8_t((RSum + half) / ASum);
         Dst[dg] = uint8_t((GSum + half) / ASum);
         Dst[db] = uint8_t((BSum + half) / ASum);
      }
      else Dst[dr] = Dst[dg] = Dst[db] = 0;
   };

   auto sample_edge = [&](uint8_t *Dst, int X, int Y) {
      uint32_t r_sum = 0, g_sum = 0, b_sum = 0, a_sum = 0;
      const int64_t sy_base = (int64_t(Target.Clip.top) + Y) * Factor - Source.OriginY;
      const int64_t sx_base = (int64_t(Target.Clip.left) + X) * Factor - Source.OriginX;
      for (int ky = 0; ky < Factor; ++ky) {
         const int sy = filter_edge_index(sy_base + ky, 0, Source.Height, Options.Edge);
         if ((sy < Source.Valid.top) or (sy >= Source.Valid.bottom)) continue;
         const auto *row = Source.row(sy);
         for (int kx = 0; kx < Factor; ++kx) {
            const int sx = filter_edge_index(sx_base + kx, 0, Source.Width, Options.Edge);
            if ((sx < Source.Valid.left) or (sx >= Source.Valid.right)) continue;
            const auto *p = row + size_t(sx) * 4;
            const uint32_t a = p[sa];
            a_sum += a;
            r_sum += uint32_t(p[sr]) * a;
            g_sum += uint32_t(p[sg]) * a;
            b_sum += uint32_t(p[sb]) * a;
         }
      }
      write_sum(Dst, r_sum, g_sum, b_sum, a_sum);
   };

   auto band = [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         auto *out = Target.Data.data() + size_t(y) * Target.Stride;
         if ((y < iy0) or (y >= iy1) or (ix0 >= ix1)) {
            for (int x = 0; x < width; ++x) sample_edge(out + size_t(x) * 4, x, y);
            continue;
         }

         for (int x = 0; x < ix0; ++x) sample_edge(out + size_t(x) * 4, x, y);

         const int sy0 = int((int64_t(Target.Clip.top) + y) * Factor - Source.OriginY);
         const uint8_t *src_rows[Factor];
         for (int ky = 0; ky < Factor; ++ky) src_rows[ky] = Source.row(sy0 + ky);

         size_t bx = size_t((int64_t(Target.Clip.left) + ix0) * Factor - Source.OriginX) * 4;
         for (int x = ix0; x < ix1; ++x, bx += size_t(Factor) * 4) {
            uint32_t r_sum = 0, g_sum = 0, b_sum = 0, a_sum = 0;
            for (int ky = 0; ky < Factor; ++ky) {
               const auto *p = src_rows[ky] + bx;
               for (int kx = 0; kx < Factor; ++kx, p += 4) {
                  const uint32_t a = p[sa];
                  a_sum += a;
                  r_sum += uint32_t(p[sr]) * a;
                  g_sum += uint32_t(p[sg]) * a;
                  b_sum += uint32_t(p[sb]) * a;
               }
            }
            write_sum(out + size_t(x) * 4, r_sum, g_sum, b_sum, a_sum);
         }

         for (int x = ix1; x < width; ++x) sample_edge(out + size_t(x) * 4, x, y);
      }
   };

   filter_rows(width, 0, height, band, size_t(Factor) * 2);
   return ERR::Okay;
}

// Keep RGB premultiplied across both passes.  Cubic overshoot can push coverage outside [0,1],
// so divide by the actual accumulated weight before clamping the stored alpha.

inline ERR resample_hdr(const filter_surface_view &Source, double SourceScale, const target_view &Target,
   const options &Options)
{
   constexpr auto bytes = filter_pixel_bytes(filter_surface_format::RGBA_F32);
   auto store = [](uint8_t *Dst, float R, float G, float B, float A) {
      std::array<float, 4> pixel;
      write_hdr_pixel(pixel.data(), R, G, B, A);
      std::memcpy(Dst, pixel.data(), bytes);
   };
   if (Options.Method IS VSM::NEIGHBOUR) {
      auto copy = [&](uint8_t *Dst, const uint8_t *Src) {
         std::array<float, 4> pixel;
         std::memcpy(pixel.data(), Src, bytes);
         store(Dst, pixel[0], pixel[1], pixel[2], pixel[3]);
      };
      auto missing = [](uint8_t *Dst) { std::memset(Dst, 0, bytes); };
      return run_nearest_direct(Source, SourceScale, Target, Options, bytes, copy, missing);
   }

   auto read = [](const uint8_t *Data) {
      colour_sample sample;
      auto &v = sample.Value;
      std::memcpy(v.data(), Data, bytes);
      v[3] = std::clamp(finite_hdr(v[3]), 0.0f, 1.0f);
      for (int c = 0; c < 3; ++c) v[c] = finite_hdr(v[c]) * v[3];
      return sample;
   };
   auto write = [&](uint8_t *Dst, const colour_sample &Sample) {
      const auto &v = Sample.Value;
      if (v[3] > 0) store(Dst, v[0] / v[3], v[1] / v[3], v[2] / v[3], v[3]);
      else std::memset(Dst, 0, bytes);
   };
   return run_banded_passes<true, colour_sample>(Source, SourceScale, Target, Options, bytes, read, write);
}

template<bool Normal, bool Linear = false>
inline ERR resample_colour(const filter_surface_view &Source, double SourceScale, const target_view &Target,
   const options &Options)
{
   if constexpr ((not Normal) and (not Linear)) {
      if (((Options.Method IS VSM::AUTO) or (Options.Method IS VSM::BILINEAR)) and
          (Options.ScratchLimit >= sizeof(colour_sample))) {
         const double ratio = SourceScale / Target.Scale;
         if (ratio IS 2.0) return run_box_downsample_srgb<2>(Source, Target, Options);
         if (ratio IS 4.0) return run_box_downsample_srgb<4>(Source, Target, Options);
      }
   }

   const auto [sr, sg, sb, sa] = Options.SourceChannels;
   const auto [dr, dg, db, da] = Options.TargetChannels;
   const std::array source_channels{ sr, sg, sb };
   const std::array target_channels{ dr, dg, db };
   const auto &linear = linear_table();

   auto read = [&](const uint8_t *Data) {
      const float alpha = Data[sa] * (1.0f / 255.0f);
      colour_sample result{ { 0.0f, 0.0f, 0.0f, alpha } };
#ifdef KOTUKU_SSE42
      if constexpr ((not Normal) and (not Linear)) {
         const auto bytes = _mm_setr_epi32(Data[sr], Data[sg], Data[sb], Data[sa]);
         const auto values = _mm_mul_ps(_mm_cvtepi32_ps(bytes), _mm_set1_ps(1.0f / 255.0f));
         _mm_store_ps(result.Value.data(), _mm_mul_ps(values, _mm_setr_ps(alpha, alpha, alpha, 1)));
         return result;
      }
#endif
      for (size_t c = 0; c < source_channels.size(); ++c) {
         const auto value = Data[source_channels[c]];
         if constexpr (Normal) result.Value[c] = (value - NORMAL_MAP_CENTRE) / float(NORMAL_MAP_RANGE);
         else if constexpr (Linear) result.Value[c] = linear[value] * alpha;
         else result.Value[c] = value * (1.0f / 255.0f) * alpha;
      }
      return result;
   };

   auto write = [&](uint8_t *Data, const colour_sample &Result) {
      const auto &v = Result.Value;
      const uint8_t alpha = colour_byte(v[3]);
      Data[da] = alpha;
      if constexpr (Normal) {
         const double length = std::sqrt(double(v[0]) * v[0] + double(v[1]) * v[1] + double(v[2]) * v[2]);
         for (size_t c = 0; c < target_channels.size(); ++c) {
            Data[target_channels[c]] = encode_normal_channel(length > 0.0 ? v[c] / length : double(c IS 2));
         }
      }
      else {
         const float inverse = alpha ? 1.0f / v[3] : 0.0f;
         for (size_t c = 0; c < target_channels.size(); ++c) {
            const float value = v[c] * inverse;
            if constexpr (Linear) Data[target_channels[c]] = glLinearRGB.invert16(colour_word(value));
            else Data[target_channels[c]] = colour_byte(value);
         }
      }
   };

   if (Options.Method IS VSM::NEIGHBOUR) {
      if constexpr (Normal) {
         auto copy_normal = [&](uint8_t *Dst, const uint8_t *Src) { write(Dst, read(Src)); };
         auto write_missing = [&](uint8_t *Dst) { write(Dst, colour_sample{}); };
         return run_nearest_direct(Source, SourceScale, Target, Options, 4, copy_normal, write_missing);
      }
      else {
         const bool same_layout = (sr IS dr) and (sg IS dg) and (sb IS db) and (sa IS da);
         auto write_missing = [](uint8_t *Dst) { Dst[0] = Dst[1] = Dst[2] = Dst[3] = 0; };
         if (same_layout) {
            auto copy_pixel = [&](uint8_t *Dst, const uint8_t *Src) {
               if (Src[sa]) std::memcpy(Dst, Src, 4);
               else Dst[0] = Dst[1] = Dst[2] = Dst[3] = 0;
            };
            return run_nearest_direct(Source, SourceScale, Target, Options, 4, copy_pixel, write_missing);
         }
         auto copy_swizzle = [&](uint8_t *Dst, const uint8_t *Src) {
            const uint8_t alpha = Src[sa];
            if (alpha) {
               Dst[dr] = Src[sr];
               Dst[dg] = Src[sg];
               Dst[db] = Src[sb];
               Dst[da] = alpha;
            }
            else Dst[0] = Dst[1] = Dst[2] = Dst[3] = 0;
         };
         return run_nearest_direct(Source, SourceScale, Target, Options, 4, copy_swizzle, write_missing);
      }
   }
   return run_banded_passes<true, colour_sample>(Source, SourceScale, Target, Options, 4, read, write);
}

} // namespace detail

// Storage for a single band of a crop with clamped edges.  Bound the decoded row and ring by kernel support,
// including rounding of the first and last pixel centres.  No axis tables are needed for nearest neighbour.

inline size_t crop_workspace(int Width, int Height, double Ratio, VSM Method, filter_surface_format Format)
{
   if (Method IS VSM::NEIGHBOUR) return size_t(Width) * sizeof(int);
   const detail::axis_filter axis{ Ratio, Method, FEM::CLAMP };
   const detail::axis_table<double> table;
   const size_t taps = table.capacity(axis);
   const size_t decoded = size_t(std::ceil(Width * Ratio)) + taps + 2;
   const size_t sample = is_colour_format(Format) ? sizeof(detail::colour_sample) :
      (Method IS VSM::BICUBIC) ? sizeof(detail::cubic_sample<1>) : sizeof(detail::weighted_sample<1>);
   const size_t ring = (size_t(Width) * (taps + 1) + decoded) * sample + taps * sizeof(int);
   return table.bytes(axis, Width) + table.bytes(axis, Height) + ring;
}

//********************************************************************************************************************
// Resample into caller-owned rows of the source's format.  Origins and the target clip are in their respective
// step grids.  Source.Valid is local to Source.Data.  Missing colour taps are transparent and missing numeric
// taps carry no weight.  Bitmap objects are unnecessary; supply channel offsets for non-RGBA byte layouts.

inline ERR resample(const filter_surface_view &Source, double SourceScale, const target_view &Target,
   const options &Options = {})
{
   if ((not valid_scale(SourceScale)) or (not valid_scale(Target.Scale))) return ERR::InvalidValue;
   if ((not Options.Workspace.empty()) and (uintptr_t(Options.Workspace.data()) % 16)) return ERR::InvalidValue;
   const auto method = Options.Method;
   if (not valid_method(method)) return ERR::NoSupport;
   if ((Options.Edge != FEM::CLAMP) and (Options.Edge != FEM::TRANSPARENT)) return ERR::NoSupport;

   const bool colour = is_colour_format(Source.Format);
   const bool vector = Source.Format IS filter_surface_format::VECTOR_F32;
   if ((not colour) and (not vector) and (Source.Format != filter_surface_format::SCALAR_F32)) return ERR::NoSupport;
   if (Source.Format IS filter_surface_format::RGBA_F32) {
      if ((Source.Alpha != filter_alpha::STRAIGHT) or (Source.Encoding != CS::LINEAR_RGB) or Source.NormalMap) {
         return ERR::NoSupport;
      }
   }
   else if (colour) {
      if ((Source.Alpha != filter_alpha::STRAIGHT) or (Source.Encoding != CS::SRGB)) return ERR::NoSupport;
      if ((Options.ColourSpace != CS::SRGB) and (Options.ColourSpace != CS::LINEAR_RGB)) return ERR::NoSupport;
      if ((not Options.SourceChannels.valid()) or (not Options.TargetChannels.valid())) return ERR::InvalidValue;
   }

   const int pixel_bytes = int(filter_pixel_bytes(Source.Format));
   const int64_t width = int64_t(Target.Clip.right) - Target.Clip.left;
   const int64_t height = int64_t(Target.Clip.bottom) - Target.Clip.top;
   if ((not Source.Data) or (Source.Width <= 0) or (Source.Height <= 0) or
       (width <= 0) or (height <= 0) or (height > std::numeric_limits<int>::max())) return ERR::InvalidValue;
   if ((int64_t(Source.Width) * pixel_bytes > Source.Stride) or
       (width * pixel_bytes > Target.Stride)) return ERR::InvalidValue;

   const size_t last_row_bytes = size_t(width) * pixel_bytes;
   if ((last_row_bytes > Target.Data.size()) or
       (size_t(height - 1) > (Target.Data.size() - last_row_bytes) / size_t(Target.Stride))) return ERR::InvalidValue;

   if (Source.Format IS filter_surface_format::RGBA_F32) {
      return detail::resample_hdr(Source, SourceScale, Target, Options);
   }
   if (colour) {
      if (Source.NormalMap) return detail::resample_colour<true>(Source, SourceScale, Target, Options);
      if (Options.ColourSpace IS CS::LINEAR_RGB) {
         return detail::resample_colour<false, true>(Source, SourceScale, Target, Options);
      }
      return detail::resample_colour<false>(Source, SourceScale, Target, Options);
   }

   if (method IS VSM::BICUBIC) {
      if (vector) return detail::resample_numeric<2, true>(Source, SourceScale, Target, Options);
      return detail::resample_numeric<1, true>(Source, SourceScale, Target, Options);
   }
   if (vector) return detail::resample_numeric<2, false>(Source, SourceScale, Target, Options);
   return detail::resample_numeric<1, false>(Source, SourceScale, Target, Options);
}

} // namespace filter_resample
