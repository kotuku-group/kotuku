// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Horizon-based ambient occlusion of a height field.  The field may include a halo around the region to be shaded.
// Pixels whose full sampling footprints agree produce identical results regardless of crop or row scheduling.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <type_traits>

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

template <class REAL>
inline REAL phase(std::uint32_t Bits)
{
   if constexpr (std::is_same_v<REAL, float>) return float(Bits >> 8) * 0x1p-24f;
   else return double(Bits) * 0x1p-32;
}

// Work with offsets from the pixel centre.  Adding the fraction to the clip-local position before splitting
// the coordinate could round it differently after a crop.

template <bool CLAMP, class REAL>
inline float sample_height(const field &Field, int X, int Y, REAL Dx, REAL Dy)
{
   const REAL floor_x = std::floor(Dx), floor_y = std::floor(Dy);
   int x0 = int(floor_x), x1 = x0 + 1;
   int y0 = int(floor_y), y1 = y0 + 1;
   if constexpr (CLAMP) {
      x0 = std::clamp(x0, -X, Field.Width - 1 - X);
      x1 = std::clamp(x1, -X, Field.Width - 1 - X);
      y0 = std::clamp(y0, -Y, Field.Height - 1 - Y);
      y1 = std::clamp(y1, -Y, Field.Height - 1 - Y);
   }
   const float fx = float(Dx - floor_x), fy = float(Dy - floor_y);
   const auto row0 = Field.Heights + (Y + y0) * Field.Stride + X;
   const auto row1 = Field.Heights + (Y + y1) * Field.Stride + X;
   const float top = row0[x0] + (row0[x1] - row0[x0]) * fx;
   const float bottom = row1[x0] + (row1[x1] - row1[x0]) * fx;
   return top + (bottom - top) * fy;
}

template <bool CLAMP, class REAL>
inline float pixel_ao(const field &Field, int X, int Y, REAL LevelSlope, REAL Radius, REAL Falloff, REAL Strength)
{
   // Fixed-point R2 increments are the reciprocals of the plastic constant and its square.  Unsigned arithmetic
   // wraps the phase naturally and keeps the pattern stable at negative and large scene coordinates.

   constexpr std::uint32_t a = 3242174889u, b = 2447445414u;
   const std::uint32_t scene_x = std::uint32_t(Field.SceneX) + std::uint32_t(X);
   const std::uint32_t scene_y = std::uint32_t(Field.SceneY) + std::uint32_t(Y);
   constexpr REAL angle_step = (2 * std::numbers::pi_v<REAL>) / DIRECTIONS;
   const REAL angle = phase<REAL>(0x80000000u + a * scene_x + b * scene_y) * angle_step;
   const REAL radial_phase = phase<REAL>(0x80000000u + b * scene_x - a * scene_y);
   const REAL c = std::cos(angle), s = std::sin(angle);
   constexpr REAL diagonal = std::numbers::sqrt2_v<REAL> / 2;
   const std::array<REAL, DIRECTIONS> ray_x{ c, (c - s) * diagonal, -s, -(c + s) * diagonal,
      -c, -(c - s) * diagonal, s, (c + s) * diagonal };
   const std::array<REAL, DIRECTIONS> ray_y{ s, (c + s) * diagonal, c, (c - s) * diagonal,
      -s, -(c + s) * diagonal, -c, -(c - s) * diagonal };

   constexpr bool single_precision = std::is_same_v<REAL, float>;
   std::array<REAL, STEPS> radii, weights, squared_radii, squared_weights;
   for (int step=0; step < STEPS; ++step) {
      const REAL t = (step + radial_phase) / STEPS;
      const REAL t_squared = t * t;
      const REAL radius = 1 + (Radius - 1) * t_squared;
      // Factor 1 - (r/R)^2 to retain small weights when the radius is close to one pixel.
      const REAL edge = Falloff * (1 - t_squared); // 1 - r/R
      const REAL weight = edge * (2 - edge);
      radii[step] = radius;
      weights[step] = weight;
      if constexpr (single_precision) {
         squared_radii[step] = radius * radius;
         squared_weights[step] = weight * weight;
      }
   }

   const REAL centre = Field.Heights[Y * Field.Stride + X];
   REAL sum = 0;
   for (int ray=0; ray < DIRECTIONS; ++ray) {
      REAL horizon = 0, squared_horizon = 0;
      for (int step=0; step < STEPS; ++step) {
         const REAL weight = weights[step];
         if (weight <= horizon) break; // Later weights can only decrease.
         const REAL radius = radii[step];
         const REAL height = sample_height<CLAMP>(Field, X, Y, radius * ray_x[ray], radius * ray_y[ray]);
         const REAL rise = (height - centre) * LevelSlope;
         if (rise <= 0) continue;
         if constexpr (single_precision) {
            const float squared_rise = rise * rise;
            // Compare squared sines before paying for a square root and division.
            if (squared_rise * (squared_weights[step] - squared_horizon) > squared_horizon * squared_radii[step]) {
               const float sine = rise / std::sqrt(squared_radii[step] + squared_rise);
               horizon = std::max(horizon, weight * sine);
               squared_horizon = horizon * horizon;
            }
         }
         else {
            const double inverse_slope = radius / rise;
            horizon = std::max(horizon, weight / std::hypot(1.0, inverse_slope));
         }
      }
      sum += horizon;
   }
   return float(std::clamp(1 - Strength * (sum / DIRECTIONS), REAL(0), REAL(1)));
}

} // namespace detail

//********************************************************************************************************************
// ForRows(Count, Work) calls Work(Start, End) over disjoint spans covering [0, Count) and joins before returning.
// Field.Heights contains finite alpha levels in [0, 255].  Absent or disabled tracing writes neutral occlusion.

template <class FOR_ROWS>
inline void compute_heightfield_ao_region(const field &Field, double LevelSlope, double RadiusPx, double Strength,
   FOR_ROWS ForRows, int X, int Y, int Width, int Height)
{
   if ((not Field.Output) or (Field.Width <= 0) or (Field.Height <= 0)) return;
   const double radius = std::min(RadiusPx, MAX_AO_RADIUS);
   if ((not Field.Heights) or (Field.Stride < Field.Width) or
       (not (radius > 1.0 and LevelSlope > 0 and Strength > 0)) or
       (not (std::isfinite(LevelSlope) and std::isfinite(RadiusPx) and std::isfinite(Strength)))) {
      std::fill_n(Field.Output, std::size_t(Width) * Height, 1.0f);
      return;
   }

   const int border = int(std::ceil(radius));
   const int left = std::min(border, X + Width);
   const int right = std::clamp(Field.Width - 1 - border, left, X + Width);
   const double falloff = (radius - 1) / radius;
   const auto trace = [&]<class REAL>(REAL Slope, REAL Radius, REAL Falloff, REAL Gain) {
      ForRows(Height, [&](int Start, int End) {
         for (int y=Y + Start; y < Y + End; ++y) {
            auto out = Field.Output + std::size_t(y - Y) * Width;
            int x = X;
            if (y >= border and y < Field.Height - 1 - border) {
               for (; x < left; ++x) out[x - X] = detail::pixel_ao<true>(Field, x, y, Slope, Radius, Falloff, Gain);
               for (; x < right; ++x) out[x - X] = detail::pixel_ao<false>(Field, x, y, Slope, Radius, Falloff, Gain);
            }
            for (; x < X + Width; ++x) out[x - X] = detail::pixel_ao<true>(Field, x, y, Slope, Radius, Falloff, Gain);
         }
      });
   };

   // The upper slope bound keeps squared rises finite for alpha-level heights.  Use double for extreme settings
   // where very small rises may matter or where a large strength would amplify float rounding.
   if ((LevelSlope >= 0x1p-32) and (LevelSlope <= 0x1p55) and (Strength <= 0x1p16)) {
      trace(float(LevelSlope), float(radius), float(falloff), float(Strength));
   }
   else trace(LevelSlope, radius, falloff, Strength);
}

template <class FOR_ROWS>
inline void compute_heightfield_ao(const field &Field, double LevelSlope, double RadiusPx, double Strength,
   FOR_ROWS ForRows)
{
   compute_heightfield_ao_region(Field, LevelSlope, RadiusPx, Strength, ForRows, 0, 0, Field.Width, Field.Height);
}

} // namespace heightfield_ao
