// Scalar centre constraints and streamed Gaussian reconstruction for GradientDiffusion.

#pragma once

#include "gradient_diffusion_solver.h"
#include <bit>

namespace diffusion {

// Field keys fold the high bits after each FNV-1a step so paired sign changes cannot cancel.

struct FieldFingerprint {
   uint64_t value = 0xcbf29ce484222325ULL;

   void mix(uint64_t Bits) noexcept {
      value = (value ^ Bits) * 0x100000001b3ULL;
      value ^= value >> 32;
   }

   void number(double Value) noexcept {
      mix(std::bit_cast<uint64_t>(Value IS 0.0 ? 0.0 : Value));
   }
};

inline uint64_t blur_fingerprint(uint64_t Geometry, const Grid &Domain, std::span<const DiffusionCurveRecord> Curves)
{
   constexpr uint64_t version = 1;
   FieldFingerprint hash { Geometry };
   hash.mix(version);
   hash.mix(Domain.pad_x);
   hash.mix(Domain.pad_y);
   hash.number(Domain.scale_x);
   hash.number(Domain.scale_y);
   hash.number(Domain.cap);
   for (const auto &curve : Curves) {
      hash.number(curve.BlurStart);
      hash.number(curve.BlurEnd);
   }
   return hash.value;
}

// Use the zero-initialised RHS as coverage scratch.  Reset it before the Laplace solve.

inline void add_constraint(DiffusionSolverLevel<1> &Level, size_t Index, float Weight, double Start,
   double End, double Fraction, double Cap)
{
   const double sigma = std::lerp(Start, End, Fraction);
   Level.solution[Index] += Weight * float(std::min(sigma, Cap) / Cap);
   Level.rhs[Index] += Weight;
}

// Report a positive uniform value only if all covered texels agree, including explicit zero constraints.
inline bool fix_constraints(DiffusionSolverLevel<1> &Level, float *Uniform = nullptr)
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

struct GaussianLevel {
   int width, height;
   int stride_x, stride_y;
   std::vector<float> pixels;

   // Decimation retains centres 0, 2, ... even when the last source row or column is unpaired.
   void sample(int X, int Y, float *Out) const {
      const int x = X / stride_x, y = Y / stride_y;
      const float *a = pixels.data() + 4 * (y * width + x);
      if ((stride_x IS 1) and (stride_y IS 1)) {
         std::copy_n(a, 4, Out);
         return;
      }
      const float tx = float(X % stride_x) / stride_x, ty = float(Y % stride_y) / stride_y;
      const int dx = x + 1 < width ? 4 : 0;
      const float *b = y + 1 < height ? a + 4 * width : a;
      for (int c = 0; c < 4; c++) {
         const float top = a[c] + (a[c + dx] - a[c]) * tx;
         const float bottom = b[c] + (b[c + dx] - b[c]) * tx;
         Out[c] = top + (bottom - top) * ty;
      }
   }
};

// Each worker keeps just enough horizontally filtered rows for one vertical footprint.

inline bool filter_level(const GaussianLevel &Source, GaussianLevel &Dest, const AxisPass &X, const AxisPass &Y,
   BS::thread_pool<> *Pool)
{
   const int width = (Source.width + X.factor - 1) / X.factor;
   const int height = (Source.height + Y.factor - 1) / Y.factor;
   const int rows = 2 * Y.radius + 1;
   size_t texels, scratch;
   if ((not diffusion_checked_texels(width, height, texels)) or
       (not diffusion_checked_texels(width, rows, scratch))) return false;
   Dest = { width, height, Source.stride_x * X.factor, Source.stride_y * Y.factor, {} };
   Dest.pixels.resize(4 * texels);
   const auto wx = gaussian_kernel(X), wy = gaussian_kernel(Y);
   const int pitch = width * 4;

   diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
      std::vector<float> ring(4 * scratch);
      int next = StartY * Y.factor;
      for (int y = StartY; y < EndY; y++) {
         const int first = y * Y.factor;
         for (; next < first + rows; next++) {
            const int sy = std::clamp(next - Y.radius, 0, Source.height - 1);
            const float *src = Source.pixels.data() + 4 * sy * Source.width;
            float *row = ring.data() + (next % rows) * pitch;
            for (int x = 0; x < width; x++) {
               float sum[4] = {};
               for (int i = -X.radius; i <= X.radius; i++) {
                  const int sx = std::clamp(x * X.factor + i, 0, Source.width - 1);
                  const float weight = wx[i + X.radius];
                  for (int c = 0; c < 4; c++) sum[c] += src[4 * sx + c] * weight;
               }
               std::copy_n(sum, 4, row + 4 * x);
            }
         }
         float *out = Dest.pixels.data() + y * pitch;
         for (int i = 0; i < rows; i++) {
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

template <typename Output>
int reblur(GaussianLevel Lower, std::span<const float> Normalised, const Grid &Domain, const Output &Write,
   BS::thread_pool<> *Pool = nullptr)
{
   const int width = Lower.width, height = Lower.height;
   const double scale = Domain.scale();
   const double sigma = Domain.cap * scale;
   const double maximum = sigma * *std::max_element(Normalised.begin(), Normalised.end());
   const double limit = maximum * maximum;
   int passes = 0;
   double a = 0;
   do {
      const double b = next_variance(a, limit);
      const AxisPass x(b - a, Domain.scale_x / scale, Lower.stride_x);
      const AxisPass y(b - a, Domain.scale_y / scale, Lower.stride_y);
      GaussianLevel upper;
      if (b > a) {
         if (not filter_level(Lower, upper, x, y, Pool)) return -1;
         passes++;
      }
      diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
         for (int iy = StartY; iy < EndY; iy++) {
            for (int ix = 0; ix < width; ix++) {
               const size_t i = size_t(iy) * width + ix;
               const double s = sigma * Normalised[i];
               const double variance = s * s;
               if ((variance > b) or ((a > 0) and (variance <= a))) continue;
               float sample[4];
               if (variance IS 0) Lower.sample(ix, iy, sample);
               else {
                  upper.sample(ix, iy, sample);
                  if (variance < b) {
                     float base[4];
                     Lower.sample(ix, iy, base);
                     const float t = float(std::clamp((variance - a) / (b - a), 0.0, 1.0));
                     for (int c = 0; c < 4; c++) sample[c] = base[c] + t * (sample[c] - base[c]);
                  }
               }
               Write(i, sample);
            }
         }
      }, Pool);
      Lower = std::move(upper);
      a = b;
   } while (a < limit);
   return passes;
}

} // namespace diffusion
