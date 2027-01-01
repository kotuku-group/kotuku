// Scalar constraints and streamed Gaussian reconstruction for diffusion fields.

#pragma once

#include "diffusion_solver.h"
#include <bit>
#include <optional>
#include <span>

namespace diffusion {

// Use the zero-initialised RHS as coverage scratch.  Reset it before the Laplace solve.

template<class Allocator>
inline void add_constraint(DiffusionSolverLevel<1, Allocator> &Level, size_t Index, float Weight, double Start,
   double End, double Fraction, double Cap)
{
   const double sigma = std::lerp(Start, End, Fraction);
   Level.solution[Index] += Weight * float(std::min(sigma, Cap) / Cap);
   Level.rhs[Index] += Weight;
}

// Report a positive uniform value only if all covered texels agree, including explicit zero constraints.
template<class Allocator>
inline bool fix_constraints(DiffusionSolverLevel<1, Allocator> &Level, float *Uniform = nullptr)
{
   float minimum = 1, maximum = 0;
   for (size_t i = 0; i < Level.mask.size(); i++) {
      if (Level.rhs[i] <= 0) continue;
      Level.mask[i] = 255;
      Level.solution[i] /= Level.rhs[i];
      Level.rhs[i] = 0;
      minimum = std::min(minimum, Level.solution[i]);
      maximum = std::max(maximum, Level.solution[i]);
   }
   if (Uniform) *Uniform = minimum IS maximum ? maximum : 0;
   return maximum > 0;
}

// Fit the second moment of the finite, sampled kernel, including at sub-texel widths.  Search the
// weight at distance one.  Its i-squared power is the Gaussian weight at distance i.

inline std::vector<float> gaussian_kernel(const AxisPass &Pass)
{
   const int radius = Pass.radius;
   std::vector<float> weights(2 * radius + 1, 1);
   if (not radius) return weights;

   double low = 0, high = 1;
   for (int iteration = 0; iteration < 48; iteration++) {
      const double q = (low + high) * 0.5;
      double mass = 1, moment = 0;
      for (int i = 1; i <= radius; i++) {
         const double w = std::pow(q, i * i);
         mass += 2 * w;
         moment += 2 * w * i * i;
      }
      if (moment < Pass.variance * mass) low = q;
      else high = q;
   }

   double sum = 0;
   for (int i = -radius; i <= radius; i++) {
      weights[radius + i] = float(std::pow(low, i * i));
      sum += weights[radius + i];
   }
   for (auto &w : weights) w = float(w / sum);
   return weights;
}

template<int Channels, class Storage>
struct GaussianPlane {
   static_assert((Channels IS 1) or (Channels IS 4));
   int width = 0, height = 0;
   int stride_x = 1, stride_y = 1;
   Storage pixels;

   // Each axis starts at stride one and AxisPass can only double it.
   int shift_x = std::countr_zero(unsigned(stride_x)), shift_y = std::countr_zero(unsigned(stride_y));
   float inv_stride_x = 1.0f / stride_x, inv_stride_y = 1.0f / stride_y;

   // Decimation retains centres 0, 2, ... even when the last source row or column is unpaired.
   // Resolve the vertical coordinate once for an entire output scanline.
   auto sampler(int Y) const {
      const int y = Y >> shift_y;
      const float *a = pixels.data() + Channels * y * width;
      const float *b = y + 1 < height ? a + Channels * width : a;
      const float ty = float(Y & (stride_y - 1)) * inv_stride_y;
      return [this, a, b, ty](int X, float *Out) {
         const int x = X >> shift_x;
         const float *top = a + x * Channels;
         if ((stride_x IS 1) and (stride_y IS 1)) {
            std::copy_n(top, Channels, Out);
            return;
         }
         const float *bottom = b + x * Channels;
         const float tx = float(X & (stride_x - 1)) * inv_stride_x;
         const int dx = x + 1 < width ? Channels : 0;
         for (int c = 0; c < Channels; c++) {
            const float u = top[c] + (top[c + dx] - top[c]) * tx;
            const float v = bottom[c] + (bottom[c + dx] - bottom[c]) * tx;
            Out[c] = u + (v - u) * ty;
         }
      };
   }
};

using GaussianLevel = GaussianPlane<4, std::vector<float>>;

// The variance schedule decimates at eight base variances. The largest radius is ceil(3 * sqrt(8)).
inline constexpr int GAUSSIAN_RING_ROWS = 19;

template<int Channels>
size_t ring_floats(int Width, BS::thread_pool<> *Pool)
{
   return size_t(Width) * Channels * GAUSSIAN_RING_ROWS * (Pool ? Pool->get_thread_count() : 1);
}

#ifdef KOTUKU_SSE42
// Accumulate four RGBA texels or sixteen scalar values in parallel.  Sharing each weight across
// outputs preserves the source order of the sum.  Pairing symmetric taps changes quantised colours.

template<int Channels>
inline int gaussian_horizontal(const float * __restrict Source, float * __restrict Dest, int Left, int Right,
   const AxisPass &X, const float *Weights)
{
   if ((Channels IS 1) and (X.factor != 1)) return Left;
   constexpr int block = 16 / Channels;
   const int step = 4 * X.factor;
   int x = Left;
   for (; x + block <= Right; x += block) {
      const float *p = Source + Channels * (x * X.factor - X.radius);
      __m128 a = _mm_setzero_ps(), b = a, c = a, d = a;
      for (int i = 0; i <= 2 * X.radius; i++, p += Channels) {
         const auto w = _mm_set1_ps(Weights[i]);
         a = _mm_add_ps(a, _mm_mul_ps(_mm_loadu_ps(p), w));
         b = _mm_add_ps(b, _mm_mul_ps(_mm_loadu_ps(p + step), w));
         c = _mm_add_ps(c, _mm_mul_ps(_mm_loadu_ps(p + 2 * step), w));
         d = _mm_add_ps(d, _mm_mul_ps(_mm_loadu_ps(p + 3 * step), w));
      }
      _mm_storeu_ps(Dest + Channels * x, a);
      _mm_storeu_ps(Dest + Channels * x + 4, b);
      _mm_storeu_ps(Dest + Channels * x + 8, c);
      _mm_storeu_ps(Dest + Channels * x + 12, d);
   }
   return x;
}
#endif

// The first tap can be anywhere in the ring.  Split at the wrap so each accumulation advances
// by a constant pitch.  Each strip stays in registers until all rows have contributed.

inline void gaussian_vertical(const float * __restrict Ring, float * __restrict Out, int Pitch, int First,
   int Rows, const float *Weights)
{
   int j = 0;
   #ifdef KOTUKU_SSE42
   for (; j + 16 <= Pitch; j += 16) {
      __m128 a = _mm_setzero_ps(), b = a, c = a, d = a;
      auto accumulate = [&](int Start, int End, int Offset) {
         for (int i = Start; i < End; i++) {
            const auto w = _mm_set1_ps(Weights[i]);
            const float *p = Ring + (i + Offset) * Pitch + j;
            a = _mm_add_ps(a, _mm_mul_ps(_mm_loadu_ps(p), w));
            b = _mm_add_ps(b, _mm_mul_ps(_mm_loadu_ps(p + 4), w));
            c = _mm_add_ps(c, _mm_mul_ps(_mm_loadu_ps(p + 8), w));
            d = _mm_add_ps(d, _mm_mul_ps(_mm_loadu_ps(p + 12), w));
         }
      };
      accumulate(0, Rows - First, First);
      accumulate(Rows - First, Rows, First - Rows);
      _mm_storeu_ps(Out + j, a);
      _mm_storeu_ps(Out + j + 4, b);
      _mm_storeu_ps(Out + j + 8, c);
      _mm_storeu_ps(Out + j + 12, d);
   }
   #endif
   if (j IS Pitch) return;

   // Portable path and short tails.  Overwrite the first tap before accumulating into reused storage.
   const float *initial = Ring + First * Pitch;
   for (int k = j; k < Pitch; k++) Out[k] = initial[k] * Weights[0];
   for (int i = 1; i < Rows; i++) {
      const float *row = Ring + ((First + i) % Rows) * Pitch;
      for (int k = j; k < Pitch; k++) Out[k] += row[k] * Weights[i];
   }
}

// Each worker keeps just enough horizontally filtered rows for one vertical footprint.

template<int Channels, class Storage>
inline bool filter_level(const GaussianPlane<Channels, Storage> &Source, GaussianPlane<Channels, Storage> &Dest,
   const AxisPass &X, const AxisPass &Y, BS::thread_pool<> *Pool = nullptr, int MaxAxis = DIFFUSION_MAX_AXIS,
   std::span<float> Rings = {})
{
   const int width = (Source.width + X.factor - 1) / X.factor;
   const int height = (Source.height + Y.factor - 1) / Y.factor;
   const int rows = 2 * Y.radius + 1;
   size_t texels, scratch;
   if ((not diffusion_checked_texels(width, height, texels, MaxAxis)) or
       (not diffusion_checked_texels(width, rows, scratch, MaxAxis))) return false;
   Dest = { width, height, Source.stride_x * X.factor, Source.stride_y * Y.factor, std::move(Dest.pixels) };
   if constexpr (std::is_same_v<Storage, std::span<float>>) {
      if (Dest.pixels.size() < Channels * texels) return false;
      Dest.pixels = Dest.pixels.first(Channels * texels);
   }
   else Dest.pixels.resize(Channels * texels);
   if (not Rings.empty() and ((rows > GAUSSIAN_RING_ROWS) or
       (Rings.size() < ring_floats<Channels>(width, Pool)))) return false;
   const auto wx = gaussian_kernel(X), wy = gaussian_kernel(Y);
   const int pitch = width * Channels;
   const int left = std::min(width, (X.radius + X.factor - 1) / X.factor);
   const int right = (Source.width - X.radius + X.factor - 1) / X.factor;

   diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
      std::unique_ptr<float[]> owned;
      std::span<float> ring;
      if (Rings.empty()) {
         owned = std::make_unique_for_overwrite<float[]>(Channels * scratch);
         ring = { owned.get(), Channels * scratch };
      }
      else {
         const bool worker = Pool and (BS::this_thread::get_pool() IS Pool);
         const size_t index = worker ? BS::this_thread::get_index().value_or(0) : 0;
         ring = Rings.subspan(index * Channels * scratch, Channels * scratch);
      }
      int next = StartY * Y.factor;
      for (int y = StartY; y < EndY; y++) {
         const int first = y * Y.factor;
         for (; next < first + rows; next++) {
            const int sy = std::clamp(next - Y.radius, 0, Source.height - 1);
            const float *src = Source.pixels.data() + Channels * sy * Source.width;
            float *row = ring.data() + (next % rows) * pitch;
            auto border = [&](int Column) {
               float sum[Channels] = {};
               for (int i = -X.radius; i <= X.radius; i++) {
                  const int sx = std::clamp(Column * X.factor + i, 0, Source.width - 1);
                  const float weight = wx[i + X.radius];
                  for (int c = 0; c < Channels; c++) sum[c] += src[Channels * sx + c] * weight;
               }
               std::copy_n(sum, Channels, row + Channels * Column);
            };
            int x = 0;
            for (; x < left; x++) border(x);

            #ifdef KOTUKU_SSE42
            x = gaussian_horizontal<Channels>(src, row, x, right, X, wx.data());
            #endif

            // The odd kernel leaves pairs of taps after the first. Keep the channels together and
            // accumulate each pair in source order, with no edge tests inside the footprint.
            for (; x < right; x++) {
               const float *pixel = src + Channels * (x * X.factor - X.radius);
               float sum[Channels];
               for (int c = 0; c < Channels; c++) sum[c] = pixel[c] * wx[0];
               for (int i = 1; i <= 2 * X.radius; i += 2) {
                  for (int c = 0; c < Channels; c++) {
                     sum[c] += pixel[Channels * i + c] * wx[i];
                     sum[c] += pixel[Channels * (i + 1) + c] * wx[i + 1];
                  }
               }
               std::copy_n(sum, Channels, row + Channels * x);
            }
            for (; x < width; x++) border(x);
         }
         gaussian_vertical(ring.data(), Dest.pixels.data() + y * pitch, pitch, first % rows, rows, wy.data());
      }
   }, Pool);
   return true;
}

// Use a common schedule in variance on the denser axis.  Write each texel once, before discarding
// its lower bracketing level.  Neither the solver nor the filters read the composited destination.

template<int Channels = 4, class Storage = std::vector<float>, typename Output>
int reblur(GaussianPlane<Channels, Storage> Sharp, std::span<const float> Normalised, const Grid &Domain,
   const Output &Write, BS::thread_pool<> *Pool = nullptr, int MaxAxis = DIFFUSION_MAX_AXIS,
   Storage Next = {}, std::span<float> Rings = {}, std::optional<float> UniformBlur = {})
{
   const int width = Sharp.width, height = Sharp.height;
   size_t texels;
   if (not diffusion_checked_texels(width, height, texels, MaxAxis) or (Sharp.pixels.size() != Channels * texels) or
       (not UniformBlur and (Normalised.size() != texels))) return -1;

   const double scale = Domain.scale();
   const double sigma = Domain.cap * scale;
   auto variance = [sigma](float Value) {
      const double s = sigma * Value;
      return s * s;
   };
   float low, high;
   if (UniformBlur) low = high = *UniformBlur;
   else {
      const auto bounds = std::minmax_element(Normalised.begin(), Normalised.end());
      low = *bounds.first;
      high = *bounds.second;
   }
   const double min_variance = variance(low), limit = variance(high);

   // The first pass is the largest.  Borrow the filter's slab or allocate one uninitialised
   // destination for Vector.  Later passes alternate between this storage and the sharp input.
   using Plane = GaussianPlane<Channels, std::span<float>>;
   Plane lower { width, height, Sharp.stride_x, Sharp.stride_y, Sharp.pixels };
   Plane upper { 0, 0, 1, 1, Next };
   std::unique_ptr<float[]> scratch;
   if constexpr (std::is_same_v<Storage, std::span<float>>) {
      if ((limit > 0) and Rings.empty()) return -1;
   }
   else if ((limit > 0) and (Next.size() < Channels * texels)) {
      scratch = std::make_unique_for_overwrite<float[]>(Channels * texels);
      upper.pixels = { scratch.get(), Channels * texels };
   }

   int passes = 0;
   double a = 0;
   float previous = -1;
   do {
      const double b = next_variance(a, limit);
      if (b > a) {
         const AxisPass x(b - a, Domain.scale_x / scale, lower.stride_x);
         const AxisPass y(b - a, Domain.scale_y / scale, lower.stride_y);
         if (not filter_level(lower, upper, x, y, Pool, MaxAxis, Rings)) return -1;
         passes++;
      }

      if ((min_variance IS limit) and (b IS limit)) {
         // A constant field only needs the last level.  Zero variance selects the original sharp pixels.
         const auto &level = b > 0 ? upper : lower;
         diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
            for (int iy = StartY; iy < EndY; iy++) {
               const auto sample = level.sampler(iy);
               for (int ix = 0; ix < width; ix++) {
                  float pixel[Channels];
                  sample(ix, pixel);
                  Write(size_t(iy) * width + ix, pixel);
               }
            }
         }, Pool);
      }
      else if (b >= min_variance) {
         // Round the inclusive threshold down if rounding to float put it in the next interval.
         // Carry it forward as the exclusive lower bound so each texel belongs to exactly one level.
         float threshold = b IS limit ? high : float(std::sqrt(b) / sigma);
         if (variance(threshold) > b) threshold = std::nextafter(threshold, 0.0f);
         // All complete steps have power-of-two widths.  Keep the original division on a truncated
         // final interval, where a rounded reciprocal could change ties or overflow for tiny sigmas.
         const double inv_delta = b < limit ? 1.0 / (b - a) : 0;
         diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
            for (int iy = StartY; iy < EndY; iy++) {
               const auto sample_lower = lower.sampler(iy);
               const auto sample_upper = upper.sampler(iy);
               for (int ix = 0; ix < width; ix++) {
                  const size_t i = size_t(iy) * width + ix;
                  const float value = Normalised[i];
                  if ((value > threshold) or (value <= previous)) continue;
                  const double v = variance(value);
                  float sample[Channels];
                  if (v IS 0) sample_lower(ix, sample);
                  else {
                     sample_upper(ix, sample);
                     if (v < b) {
                        float base[Channels];
                        sample_lower(ix, base);
                        const float t = float(inv_delta ? (v - a) * inv_delta : (v - a) / (b - a));
                        for (int c = 0; c < Channels; c++) sample[c] = base[c] + t * (sample[c] - base[c]);
                     }
                  }
                  Write(i, sample);
               }
            }
         }, Pool);
         previous = threshold;
      }
      std::swap(lower, upper);
      a = b;
   } while (a < limit);
   return passes;
}

} // namespace diffusion
