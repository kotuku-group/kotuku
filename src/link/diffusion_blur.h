// Scalar constraints and streamed Gaussian reconstruction for diffusion fields.

#pragma once

#include "diffusion_solver.h"
#include <bit>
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
   void sample(int X, int Y, float *Out) const {
      const int x = X >> shift_x, y = Y >> shift_y;
      const float *a = pixels.data() + Channels * (y * width + x);
      if ((stride_x IS 1) and (stride_y IS 1)) {
         std::copy_n(a, Channels, Out);
         return;
      }
      const float tx = float(X & (stride_x - 1)) * inv_stride_x;
      const float ty = float(Y & (stride_y - 1)) * inv_stride_y;
      const int dx = x + 1 < width ? Channels : 0;
      const float *b = y + 1 < height ? a + Channels * width : a;
      for (int c = 0; c < Channels; c++) {
         const float top = a[c] + (a[c + dx] - a[c]) * tx;
         const float bottom = b[c] + (b[c + dx] - b[c]) * tx;
         Out[c] = top + (bottom - top) * ty;
      }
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
      if ((Dest.pixels.size() < Channels * texels) or (rows > GAUSSIAN_RING_ROWS) or
          (Rings.size() < ring_floats<Channels>(width, Pool))) return false;
      Dest.pixels = Dest.pixels.first(Channels * texels);
   }
   else Dest.pixels.resize(Channels * texels);
   const auto wx = gaussian_kernel(X), wy = gaussian_kernel(Y);
   const int pitch = width * Channels;
   const int left = std::min(width, (X.radius + X.factor - 1) / X.factor);
   const int right = (Source.width - X.radius + X.factor - 1) / X.factor;

   diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
      std::vector<float> owned;
      std::span<float> ring;
      if (Rings.empty()) {
         owned.resize(Channels * scratch);
         ring = owned;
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
         float *out = Dest.pixels.data() + y * pitch;
         const float *initial = ring.data() + (first % rows) * pitch;
         for (int j = 0; j < pitch; j++) out[j] = initial[j] * wy[0];
         for (int i = 1; i < rows; i++) {
            const float *row = ring.data() + ((first + i) % rows) * pitch;
            const float weight = wy[i];
            for (int j = 0; j < pitch; j++) out[j] += row[j] * weight;
         }
      }
   }, Pool);
   return true;
}

// Use a common schedule in variance on the denser axis.  Write each texel once, before discarding
// its lower bracketing level.  Neither the solver nor the filters read the composited destination.

template<int Channels = 4, class Storage = std::vector<float>, typename Output>
int reblur(GaussianPlane<Channels, Storage> Lower, std::span<const float> Normalised, const Grid &Domain,
   const Output &Write, BS::thread_pool<> *Pool = nullptr, int MaxAxis = DIFFUSION_MAX_AXIS,
   Storage Next = {}, std::span<float> Rings = {})
{
   const int width = Lower.width, height = Lower.height;
   size_t texels;
   if (not diffusion_checked_texels(width, height, texels, MaxAxis) or (Normalised.size() != texels) or
       (Lower.pixels.size() != Channels * texels)) return -1;

   const double scale = Domain.scale();
   const double sigma = Domain.cap * scale;
   const auto [low, high] = std::minmax_element(Normalised.begin(), Normalised.end());
   const double minimum = sigma * *low, maximum = sigma * *high;
   const double min_variance = minimum * minimum;
   const double limit = maximum * maximum;
   GaussianPlane<Channels, Storage> upper { 0, 0, 1, 1, std::move(Next) };
   int passes = 0;
   double a = 0;
   do {
      const double b = next_variance(a, limit);
      const AxisPass x(b - a, Domain.scale_x / scale, Lower.stride_x);
      const AxisPass y(b - a, Domain.scale_y / scale, Lower.stride_y);
      if (b > a) {
         if (not filter_level(Lower, upper, x, y, Pool, MaxAxis, Rings)) return -1;
         passes++;
      }
      auto write_rows = [&](int StartY, int EndY) {
         for (int iy = StartY; iy < EndY; iy++) {
            for (int ix = 0; ix < width; ix++) {
               const size_t i = size_t(iy) * width + ix;
               const double s = sigma * Normalised[i];
               const double variance = s * s;
               if ((variance > b) or ((a > 0) and (variance <= a))) continue;
               float sample[Channels];
               if (variance IS 0) Lower.sample(ix, iy, sample);
               else {
                  upper.sample(ix, iy, sample);
                  if (variance < b) {
                     float base[Channels];
                     Lower.sample(ix, iy, base);
                     const float t = float(std::clamp((variance - a) / (b - a), 0.0, 1.0));
                     for (int c = 0; c < Channels; c++) sample[c] = base[c] + t * (sample[c] - base[c]);
                  }
               }
               Write(i, sample);
            }
         }
      };
      // Earlier levels still feed the next convolution, but no output pixel samples them yet.
      if (b >= min_variance) diffusion_parallel_rows(height, width, write_rows, Pool);
      std::swap(Lower, upper);
      a = b;
   } while (a < limit);
   return passes;
}

} // namespace diffusion
