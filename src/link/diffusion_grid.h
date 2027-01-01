// Diffusion grid and per-axis Gaussian support, shared by the fill and the field builder.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

constexpr int DIFFUSION_GUARD_TEXELS = 3;
constexpr int DIFFUSION_MIN_MAJOR    = 128;
constexpr int DIFFUSION_MIN_MINOR    = 16;
constexpr int DIFFUSION_MAX_AXIS     = 2048;

namespace diffusion {

inline constexpr size_t DIFFUSION_PARALLEL_MIN_TEXELS = 65536;
// Scalar Laplace half-sweeps do much less work per texel than the weighted and RGBA kernels.
inline constexpr size_t DIFFUSION_SCALAR_SWEEP_MIN_TEXELS = 131072;

inline bool parallel_grid(int Width, int Height) noexcept
{
   return (Height >= 64) and (size_t(Width) * size_t(Height) >= DIFFUSION_PARALLEL_MIN_TEXELS);
}

struct Grid {
   int width, height; // Inner dimensions, excluding padding
   int pad_x = DIFFUSION_GUARD_TEXELS, pad_y = DIFFUSION_GUARD_TEXELS;
   double scale_x = 0, scale_y = 0; // Solve texels per authored unit
   double cap = 0;

   int padded_width() const { return width + 2 * pad_x; }
   int padded_height() const { return height + 2 * pad_y; }
   double scale() const { return std::max(scale_x, scale_y); }
};

// Variances are in base texels on the denser axis.  Bound the last level by the requested maximum.
// A stride-s linear reconstruction tent has discrete variance (s*s - 1)/6.  Doubling the stride
// adds half a source texel squared, so subtract that from the prefilter variance before decimation.

inline double next_variance(double Previous, double Limit)
{
   return std::min(Previous > 0 ? Previous * 2 : 1.0, Limit);
}

struct AxisPass {
   double variance;
   int radius, factor;

   AxisPass(double Delta, double Ratio, int Stride) {
      variance = Delta * (Ratio / Stride) * (Ratio / Stride);
      radius = int(std::ceil(3 * std::sqrt(variance)));
      factor = variance >= 8 ? 2 : 1;
      if (factor > 1) variance -= 0.5;
   }
};

inline int blur_support(double Limit, double Ratio)
{
   int stride = 1, support = 0;
   for (double v = 0; v < Limit;) {
      const double next = next_variance(v, Limit);
      const AxisPass pass(next - v, Ratio, stride);
      support += stride * pass.radius;
      stride *= pass.factor;
      v = next;
   }
   return support + stride - 1;
}

// Width and Height are the local extents measured in authored blur units.  Search density first.
// If even the minimum grid overflows, search in texels so a finite DBL_MAX endpoint is safe.

inline Grid resolve_grid(int Major, double FootprintX, double FootprintY, double Width,
   double Height, double Maximum, int MaxAxis = DIFFUSION_MAX_AXIS)
{
   auto inner = [&](int Size) {
      if (FootprintX >= FootprintY) {
         return Grid { Size, std::max(DIFFUSION_MIN_MINOR, int(std::round(Size * (FootprintY / FootprintX)))) };
      }
      return Grid { std::max(DIFFUSION_MIN_MINOR, int(std::round(Size * (FootprintX / FootprintY)))), Size };
   };
   if (Maximum <= 0) return inner(Major);

   auto fit = [&](int Size, double Limit, Grid &Result) {
      auto grid = inner(Size);
      constexpr double max_scale = std::numeric_limits<double>::max();
      grid.scale_x = std::min(grid.width / Width, max_scale);
      grid.scale_y = std::min(grid.height / Height, max_scale);
      const double scale = grid.scale();
      grid.cap = std::min(Maximum, Limit / scale);
      const double sigma = grid.cap * scale;
      grid.pad_x += blur_support(sigma * sigma, grid.scale_x / scale);
      grid.pad_y += blur_support(sigma * sigma, grid.scale_y / scale);
      if ((grid.padded_width() > MaxAxis) or (grid.padded_height() > MaxAxis)) return false;
      Result = grid;
      return true;
   };

   Grid result = inner(DIFFUSION_MIN_MAJOR);
   int lo = DIFFUSION_MIN_MAJOR, hi = Major;
   if (fit(hi, MaxAxis, result)) return result;
   if (fit(lo, MaxAxis, result)) {
      while (lo + 1 < hi) {
         const int mid = (lo + hi) / 2;
         if (fit(mid, MaxAxis, result)) lo = mid;
         else hi = mid;
      }
   }
   else {
      double low = 0, high = MaxAxis;
      for (int i = 0; i < 48; i++) {
         const double mid = (low + high) * 0.5;
         if (fit(lo, mid, result)) low = mid;
         else high = mid;
      }
   }
   return result;
}

} // namespace diffusion
