// Horizon-based ambient occlusion of a height field.  The field may include a halo around the region to be shaded.
// Pixels whose full sampling footprints agree produce identical results regardless of crop or row scheduling.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace heightfield_ao {

constexpr double MAX_AO_RADIUS = 128.0;

struct field {
   const float *Heights;    // First valid pixel, in alpha-level units.  May point into a padded allocation.
   std::ptrdiff_t Stride;   // Distance between row starts, in floats
   int Width, Height;
   float *Output;          // Width * Height; independent of the input buffer
   int SceneX, SceneY;      // Scene coordinates of the first valid pixel
};

namespace detail {

constexpr int DIRECTIONS = 8, STEPS = 8;

inline double phase(std::uint32_t Bits)
{
   return double(Bits) * 0x1p-32;
}

// Work with offsets from the pixel centre.  Adding the fraction to the clip-local position before splitting
// the coordinate could round it differently after a crop.

inline float sample_height(const field &Field, int X, int Y, double Dx, double Dy)
{
   const int ix = int(std::floor(Dx)), iy = int(std::floor(Dy));
   const int x0 = X + std::clamp(ix, -X, Field.Width - 1 - X);
   const int x1 = X + std::clamp(ix + 1, -X, Field.Width - 1 - X);
   const int y0 = Y + std::clamp(iy, -Y, Field.Height - 1 - Y);
   const int y1 = Y + std::clamp(iy + 1, -Y, Field.Height - 1 - Y);
   const float fx = float(Dx - ix), fy = float(Dy - iy);
   const auto row0 = Field.Heights + y0 * Field.Stride;
   const auto row1 = Field.Heights + y1 * Field.Stride;
   return std::lerp(std::lerp(row0[x0], row0[x1], fx), std::lerp(row1[x0], row1[x1], fx), fy);
}

inline float pixel_ao(const field &Field, int X, int Y, double LevelSlope, double Radius, double Strength)
{
   // Fixed-point R2 increments are the reciprocals of the plastic constant and its square.  Unsigned arithmetic
   // wraps the phase naturally and keeps the pattern stable at negative and large scene coordinates.

   constexpr std::uint32_t a = 3242174889u, b = 2447445414u;
   const std::uint32_t scene_x = std::uint32_t(Field.SceneX) + std::uint32_t(X);
   const std::uint32_t scene_y = std::uint32_t(Field.SceneY) + std::uint32_t(Y);
   const double angle = phase(0x80000000u + a * scene_x + b * scene_y) * (2.0 * std::numbers::pi / DIRECTIONS);
   const double radial_phase = phase(0x80000000u + b * scene_x - a * scene_y);
   const double c = std::cos(angle), s = std::sin(angle);
   constexpr double diagonal = std::numbers::sqrt2 / 2;
   const std::array<double, DIRECTIONS> ray_x{ c, (c - s) * diagonal, -s, -(c + s) * diagonal,
      -c, -(c - s) * diagonal, s, (c + s) * diagonal };
   const std::array<double, DIRECTIONS> ray_y{ s, (c + s) * diagonal, c, (c - s) * diagonal,
      -s, -(c + s) * diagonal, -c, -(c - s) * diagonal };

   std::array<double, STEPS> radii, weights;
   for (int step=0; step < STEPS; ++step) {
      const double t = (step + radial_phase) / STEPS;
      radii[step] = 1.0 + (Radius - 1.0) * t * t;
      const double fraction = radii[step] / Radius;
      weights[step] = 1.0 - fraction * fraction;
   }

   const double centre = Field.Heights[Y * Field.Stride + X];
   double sum = 0;
   for (int ray=0; ray < DIRECTIONS; ++ray) {
      double horizon = 0;
      for (int step=0; step < STEPS; ++step) {
         const double radius = radii[step];
         const double height = sample_height(Field, X, Y, radius * ray_x[ray], radius * ray_y[ray]);
         const double rise = (height - centre) * LevelSlope;
         if (rise > 0) {
            const double inverse_slope = radius / rise;
            const double weighted_sine = weights[step] / std::sqrt(1.0 + inverse_slope * inverse_slope);
            horizon = std::max(horizon, weighted_sine);
         }
      }
      sum += horizon;
   }
   return float(std::clamp(1.0 - Strength * (sum / DIRECTIONS), 0.0, 1.0));
}

} // namespace detail

//********************************************************************************************************************
// ForRows(Count, Work) calls Work(Start, End) over disjoint spans covering [0, Count) and joins before returning.
// Field.Heights contains finite values.  Absent or disabled tracing writes neutral occlusion.

template <class FOR_ROWS>
inline void compute_heightfield_ao(const field &Field, double LevelSlope, double RadiusPx, double Strength,
   FOR_ROWS ForRows)
{
   if ((not Field.Output) or (Field.Width <= 0) or (Field.Height <= 0)) return;
   const double radius = std::min(RadiusPx, MAX_AO_RADIUS);
   if ((not Field.Heights) or (Field.Stride < Field.Width) or
       (not (radius > 1.0 and LevelSlope > 0 and Strength > 0)) or
       (not (std::isfinite(LevelSlope) and std::isfinite(RadiusPx) and std::isfinite(Strength)))) {
      std::fill_n(Field.Output, std::size_t(Field.Width) * Field.Height, 1.0f);
      return;
   }

   ForRows(Field.Height, [&](int Start, int End) {
      for (int y=Start; y < End; ++y) {
         auto out = Field.Output + std::size_t(y) * Field.Width;
         for (int x=0; x < Field.Width; ++x) out[x] = detail::pixel_ao(Field, x, y, LevelSlope, radius, Strength);
      }
   });
}

} // namespace heightfield_ao
