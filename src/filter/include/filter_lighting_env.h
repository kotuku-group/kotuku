// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Scene-independent environment filtering in the caller's working colour space.  Each texel holds premultiplied
// RGB and a zero fourth component, matching the LightingFX matcap layout.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <numbers>
#include <span>
#include <type_traits>
#include <utility>

#ifndef IS
#define IS ==
#endif

namespace lighting_env {

using direction = std::array<float, 3>;
using texel = std::array<float, 4>;
using matrix = std::array<float, 9>;

// The nine SH terms are written in Cartesian form: constant, x, y, z, x²-z², y²-z², xy, xz, yz.
using diffuse_sh = std::array<texel, 9>;

constexpr matrix IDENTITY = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
constexpr int MAX_BLUR_LEVELS = 7;

struct env_level {
   int Width = 0, Height = 0;
   std::size_t Offset = 0; // In floats, four per texel
};

struct rgba8_view;

struct env_pyramid {
   std::unique_ptr<float[]> OwnedTexels;
   float *Texels = nullptr; // OwnedTexels or scratch storage held for the draw
   const rgba8_view *Source = nullptr; // Alternative to Texels for a sharp, draw-local effect result
   std::array<env_level, MAX_BLUR_LEVELS> Levels;
   std::size_t FloatCount = 0;
   int LevelCount = 0;    // Specular levels, including level zero
   bool HasDiffuse = false;
   texel DiffusePeak{};
   diffuse_sh Diffuse{}, DrawDiffuse{};
   bool Equirectangular = false;
   bool Rotated = false;
   matrix Rotation = IDENTITY;

   bool allocate_texels(std::size_t Count) {
      OwnedTexels.reset(new (std::nothrow) float[Count]);
      Texels = OwnedTexels.get();
      return Texels != nullptr;
   }
};

struct env_options {
   bool Equirectangular = false;
   bool NeedsPyramid = false;
   bool NeedsDiffuse = false;
   double Brightness = 1.0;
   double Saturation = 1.0;

   // A sharp lookup only reads level zero.  Diffuse options must match because they also enable irradiance shading.
   constexpr bool satisfies(const env_options &Requested) const {
      return (Equirectangular IS Requested.Equirectangular) and (Brightness IS Requested.Brightness) and
         (Saturation IS Requested.Saturation) and (NeedsDiffuse IS Requested.NeedsDiffuse) and
         (NeedsPyramid or (not Requested.NeedsPyramid));
   }
};

//********************************************************************************************************************
// Apply exposure before interpolation so that a sharp lookup matches the base level of a float pyramid.

inline void expose_texel(float *Pixel, const env_options &Options)
{
   if (Options.Brightness IS 0) {
      std::fill_n(Pixel, 4, 0.0f);
      return;
   }
   if ((Options.Brightness IS 1) and (Options.Saturation IS 1)) return;
   constexpr double max_channel = std::numeric_limits<float>::max();
   const double luma = (Options.Saturation IS 1) ? 0 :
      (0.2126 * Pixel[0]) + (0.7152 * Pixel[1]) + (0.0722 * Pixel[2]);
   for (int c=0; c < 3; ++c) {
      const double delta = Pixel[c] - luma;
      const double channel = luma + Options.Saturation * delta;
      double exposed = std::max(0.0, channel) * Options.Brightness;
      if ((channel > max_channel) and (not std::isfinite(channel)) and (Options.Brightness < 1)) {
         exposed = luma * Options.Brightness + (Options.Saturation * Options.Brightness) * delta;
      }
      Pixel[c] = float(std::min(exposed, max_channel));
   }
}

// A straight RGBA8 subregion of a producer that remains live until shading finishes.

struct rgba8_view {
   const uint8_t *Data;
   int Stride;
   uint8_t Red, Green, Blue, Alpha;
   env_options Options;
   std::array<float, 256> Colour;

   texel read(int X, int Y) const {
      const auto pixel = Data + std::ptrdiff_t(Y) * Stride + std::ptrdiff_t(X) * 4;
      const float level = float(pixel[Alpha]) * (1.0f / 255.0f);
      texel result{ Colour[pixel[Red]] * level, Colour[pixel[Green]] * level, Colour[pixel[Blue]] * level, 0 };
      expose_texel(result.data(), Options);
      return result;
   }
};

//********************************************************************************************************************
// Leave room for height and shading buffers if a float copy would take over half the available space.
// A sharp lookup only needs level zero.  The caller holds the view and its pixels until shading finishes.

inline bool try_bind_sharp_view(env_pyramid &Env, const rgba8_view &View, int Width, int Height, std::size_t FloatLimit)
{
   if (View.Options.NeedsPyramid or View.Options.NeedsDiffuse or (Width <= 0) or (Height <= 0)) return false;
   if (std::size_t(Width) * Height * 4 <= FloatLimit / 2) return false;

   Env = {};
   Env.Source = &View;
   Env.Levels[0] = { Width, Height, 0 };
   Env.LevelCount = 1;
   Env.Equirectangular = View.Options.Equirectangular;
   return true;
}

//********************************************************************************************************************

inline matrix make_axis_angle_matrix(double AxisX, double AxisY, double AxisZ, double Degrees)
{
   if (not (std::isfinite(AxisX) and std::isfinite(AxisY) and std::isfinite(AxisZ) and std::isfinite(Degrees))) {
      return IDENTITY;
   }

   const double angle = std::remainder(Degrees, 360.0) * (std::numbers::pi / 180.0);
   const double scale = std::max({ std::abs(AxisX), std::abs(AxisY), std::abs(AxisZ) });
   if ((angle IS 0) or (scale IS 0)) return IDENTITY;

   const double sx = AxisX / scale, sy = AxisY / scale, sz = AxisZ / scale;
   const double length = std::sqrt(sx * sx + sy * sy + sz * sz);
   const double x = sx / length, y = sy / length, z = sz / length;
   const double c = std::cos(angle), s = std::sin(angle), t = 1.0 - c;
   return {
      float(c + x * x * t),     float(x * y * t - z * s), float(x * z * t + y * s),
      float(y * x * t + z * s), float(c + y * y * t),     float(y * z * t - x * s),
      float(z * x * t - y * s), float(z * y * t + x * s), float(c + z * z * t)
   };
}

inline direction reflection_direction(const direction &Normal)
{
   const float twice_z = 2.0f * Normal[2];
   return { twice_z * Normal[0], twice_z * Normal[1], twice_z * Normal[2] - 1.0f };
}

//********************************************************************************************************************

namespace detail {

inline bool finite_direction(const direction &Direction)
{
   return std::isfinite(Direction[0]) and std::isfinite(Direction[1]) and std::isfinite(Direction[2]);
}

inline direction rotate(const matrix &M, const direction &D)
{
   return {
      M[0] * D[0] + M[1] * D[1] + M[2] * D[2],
      M[3] * D[0] + M[4] * D[1] + M[5] * D[2],
      M[6] * D[0] + M[7] * D[1] + M[8] * D[2]
   };
}

inline std::size_t texel_offset(int X, int Y, int Width)
{
   return (std::size_t(Y) * Width + X) * 4;
}

inline std::array<float, 2> sphere_uv(const direction &Normal)
{
   return { std::clamp((Normal[0] * 0.5f) + 0.5f, 0.0f, 1.0f),
      std::clamp((Normal[1] * 0.5f) + 0.5f, 0.0f, 1.0f) };
}

inline std::array<float, 2> equirect_uv(const direction &Direction)
{
   constexpr float PI = std::numbers::pi_v<float>;
   return { std::atan2(Direction[0], Direction[2]) * (0.5f / PI) + 0.5f,
      std::acos(std::clamp(-Direction[1], -1.0f, 1.0f)) * (1.0f / PI) };
}

// The sphere uses the existing matcap's edge coordinates.  Panorama texel centres are offset by half a texel so
// both sides of the longitude seam interpolate the same pair.  Latitude clamps to the first and last rows.

template <bool WRAP, class COORD = float>
inline texel bilinear(const env_pyramid &Env, int Index, const std::array<float, 2> &UV)
{
   const auto &level = Env.Levels[Index];
   if constexpr (std::is_same_v<COORD, float>) {
      // Unusually wide or tall levels can exceed float's half-texel precision at the seam.
      if ((level.Width >= (1 << 23)) or (level.Height >= (1 << 23))) return bilinear<WRAP, double>(Env, Index, UV);
   }
   const int last_x = level.Width - 1, last_y = level.Height - 1;
   const COORD x = WRAP ? COORD(UV[0]) * COORD(level.Width) - COORD(0.5) : COORD(UV[0]) * COORD(last_x);
   const COORD y = WRAP ? std::clamp(COORD(UV[1]) * COORD(level.Height) - COORD(0.5), COORD(0), COORD(last_y)) :
      COORD(UV[1]) * COORD(last_y);
   const int left = WRAP ? int(std::floor(x)) : int(x), y0 = int(y);
   const int x0 = (WRAP and (left < 0)) ? last_x : left;
   const int x1 = (x0 < last_x) ? x0 + 1 : (WRAP ? 0 : last_x);
   const int y1 = std::min(y0 + 1, last_y);
   const float fx = float(x - left), fy = float(y - y0);

   const auto blend = [fx, fy](const auto &A, const auto &B, const auto &C, const auto &D) {
      texel result;
      for (int c=0; c < 4; ++c) {
         const float top = A[c] + ((B[c] - A[c]) * fx);
         const float bottom = C[c] + ((D[c] - C[c]) * fx);
         result[c] = top + ((bottom - top) * fy);
      }
      return result;
   };
   if (const auto source = Env.Source) {
      return blend(source->read(x0, y0), source->read(x1, y0), source->read(x0, y1), source->read(x1, y1));
   }
   const float *data = Env.Texels + level.Offset;
   return blend(data + texel_offset(x0, y0, level.Width), data + texel_offset(x1, y0, level.Width),
      data + texel_offset(x0, y1, level.Width), data + texel_offset(x1, y1, level.Width));
}

template <bool WRAP>
inline texel trilinear(const env_pyramid &Env, const std::array<float, 2> &UV, float Blur)
{
   if (not (Blur > 0)) return bilinear<WRAP>(Env, 0, UV);
   const float lod = std::min(Blur, 1.0f) * float(Env.LevelCount - 1);
   const int lo = int(lod);
   auto result = bilinear<WRAP>(Env, lo, UV);
   const float fraction = lod - float(lo);
   if (fraction > 0) {
      const auto hi = bilinear<WRAP>(Env, lo + 1, UV);
      for (int c=0; c < 4; ++c) result[c] += (hi[c] - result[c]) * fraction;
   }
   return result;
}

//********************************************************************************************************************
// Area reduction covers the entire source at odd sizes, giving each output box the same footprint.

inline void downsample(const env_level &Source, const env_level &Target, const float *Input, float *Output,
   int Start, int End)
{
   Output += texel_offset(0, Start, Target.Width);
   if ((Source.Width / 2 IS Target.Width) and (Source.Width % 2 IS 0) and
       (Source.Height / 2 IS Target.Height) and (Source.Height % 2 IS 0)) {
      const auto stride = std::size_t(Source.Width) * 4;
      const float *top = Input + std::size_t(Start) * 2 * stride;
      for (int y=Start; y < End; ++y, top += 2 * stride) {
         const auto bottom = top + stride;
         for (int x=0; x < Target.Width; ++x, Output += 4) {
            const auto a = top + std::size_t(x) * 8;
            const auto b = bottom + std::size_t(x) * 8;
            for (int c=0; c < 4; ++c) {
               // Average relative to the first tap so constant texels stay exact and HDR sums cannot overflow.
               const float base = a[c];
               Output[c] = base + (((a[c + 4] - base) * 0.25f + (b[c] - base) * 0.25f) +
                  (b[c + 4] - base) * 0.25f);
            }
         }
      }
      return;
   }

   const double scale_x = double(Source.Width) / Target.Width, scale_y = double(Source.Height) / Target.Height;
   for (int y=Start; y < End; ++y) {
      const double top = y * scale_y, bottom = std::min((y + 1) * scale_y, double(Source.Height));
      for (int x=0; x < Target.Width; ++x, Output += 4) {
         const double left = x * scale_x, right = std::min((x + 1) * scale_x, double(Source.Width));
         std::array<double, 3> sum{};
         for (int sy=int(top); sy < int(std::ceil(bottom)); ++sy) {
            const double wy = std::min(bottom, double(sy + 1)) - std::max(top, double(sy));
            for (int sx=int(left); sx < int(std::ceil(right)); ++sx) {
               const double wx = std::min(right, double(sx + 1)) - std::max(left, double(sx));
               const auto pixel = Input + texel_offset(sx, sy, Source.Width);
               for (int c=0; c < 3; ++c) sum[c] += pixel[c] * wx * wy;
            }
         }
         const double area = (right - left) * (bottom - top);
         for (int c=0; c < 3; ++c) Output[c] = float(sum[c] / area);
         Output[3] = 0;
      }
   }
}

inline void gaussian_texel(const float *A, const float *B, const float *C, const float *D, const float *E, float *Out)
{
   // The 1:4:6:4:1 weights sum to 16.  Centre the sum to preserve a constant texel exactly.
   for (int c=0; c < 4; ++c) {
      const float centre = C[c];
      Out[c] = centre + (((A[c] - centre) * 0.0625f + (E[c] - centre) * 0.0625f) +
         ((B[c] - centre) * 0.25f + (D[c] - centre) * 0.25f));
   }
}

template <bool WRAP>
inline void gaussian_horizontal(const float *Input, float *Output, int Width, int Start, int End)
{
   const auto stride = std::size_t(Width) * 4;
   Input += std::size_t(Start) * stride;
   Output += std::size_t(Start) * stride;
   if (Width IS 1) {
      std::copy_n(Input, std::size_t(End - Start) * stride, Output);
      return;
   }

   const auto edge = [Width](int X) {
      if constexpr (WRAP) return X < 0 ? X + Width : (X >= Width ? X - Width : X);
      else return std::clamp(X, 0, Width - 1);
   };
   for (int y=Start; y < End; ++y, Input += stride) {
      const auto border = [&](int X) {
         gaussian_texel(Input + std::size_t(edge(X - 2)) * 4, Input + std::size_t(edge(X - 1)) * 4,
            Input + std::size_t(X) * 4, Input + std::size_t(edge(X + 1)) * 4, Input + std::size_t(edge(X + 2)) * 4,
            Output);
      };
      int x = 0;
      for (; x < 2; ++x, Output += 4) border(x);
      for (; x < Width - 2; ++x, Output += 4) {
         const auto centre = Input + std::size_t(x) * 4;
         gaussian_texel(centre - 8, centre - 4, centre, centre + 4, centre + 8, Output);
      }
      for (; x < Width; ++x, Output += 4) border(x);
   }
}

inline void gaussian_vertical(const float *Input, float *Output, int Width, int Height, int Start, int End)
{
   const auto stride = std::size_t(Width) * 4;
   Output += std::size_t(Start) * stride;
   for (int y=Start; y < End; ++y, Output += stride) {
      const auto a = Input + std::size_t(std::max(0, y - 2)) * stride;
      const auto b = Input + std::size_t(std::max(0, y - 1)) * stride;
      const auto c = Input + std::size_t(y) * stride;
      const auto d = Input + std::size_t(std::min(y + 1, Height - 1)) * stride;
      const auto e = Input + std::size_t(std::min(y + 2, Height - 1)) * stride;
      for (std::size_t x=0; x < stride; x += 4) {
         gaussian_texel(a + x, b + x, c + x, d + x, e + x, Output + x);
      }
   }
}

// At high latitudes a fixed angular footprint spans more of the row.  Blend towards the row's longitude average
// in proportion to the loss in circumference, preserving the average colour of each latitude.

inline void blend_poles(const env_level &Level, float *Data, int Start, int End)
{
   for (int y=Start; y < End; ++y) {
      const double latitude = ((y + 0.5) / Level.Height - 0.5) * std::numbers::pi;
      const double weight = 1.0 - std::cos(latitude);
      auto row = Data + texel_offset(0, y, Level.Width);
      std::array<double, 3> mean{};
      for (int x=0; x < Level.Width; ++x) {
         for (int c=0; c < 3; ++c) mean[c] += row[std::size_t(x) * 4 + c];
      }
      for (auto &value : mean) value /= Level.Width;
      for (int x=0; x < Level.Width; ++x) {
         auto pixel = row + std::size_t(x) * 4;
         for (int c=0; c < 3; ++c) pixel[c] = float(std::lerp(double(pixel[c]), mean[c], weight));
      }
   }
}

//********************************************************************************************************************
// Project radiance onto the first three SH bands using solid-angle quadrature.  The normalised cosine kernel
// scales those bands by 1, 2/3 and 1/4.  Sphere sources use the XY projection on both hemispheres.

inline direction spherical_direction(double U, double V)
{
   const double longitude = (U - 0.5) * (2.0 * std::numbers::pi), polar = V * std::numbers::pi;
   const double radius = std::sin(polar);
   return { float(radius * std::sin(longitude)), float(-std::cos(polar)), float(radius * std::cos(longitude)) };
}

template <bool WRAP>
inline void build_diffuse(env_pyramid &Env, int Source)
{
   constexpr int columns = 16, rows = 8;
   // The omitted longitude factor cancels when normalising the sum of the cell areas.
   constexpr double inv_area = 1.0 / (2 * columns);
   struct radiance_sample {
      direction Dir;
      texel Colour;
      double Weight;
   };
   std::array<radiance_sample, columns * rows> samples;
   for (int y=0; y < rows; ++y) {
      const double weight = (std::cos(y * (std::numbers::pi / rows)) -
         std::cos((y + 1) * (std::numbers::pi / rows))) * inv_area;
      const float v = (y + 0.5f) / rows;
      for (int x=0; x < columns; ++x) {
         const float u = (x + 0.5f) / columns;
         const auto dir = spherical_direction(u, v);
         const auto uv = WRAP ? std::array{ u, v } : sphere_uv(dir);
         samples[y * columns + x] = { dir, bilinear<WRAP>(Env, Source, uv), weight };
      }
   }

   const auto &reference = samples.front().Colour;
   std::array<double, 3> mean_delta{};
   texel peak{};
   for (const auto &sample : samples) {
      for (int c=0; c < 3; ++c) {
         mean_delta[c] += (double(sample.Colour[c]) - reference[c]) * sample.Weight;
         peak[c] = std::max(peak[c], sample.Colour[c]);
      }
   }

   std::array<double, 3> mean;
   std::array<double, 3> inv_peak;
   for (int c=0; c < 3; ++c) {
      mean[c] = double(reference[c]) + mean_delta[c];
      inv_peak[c] = (peak[c] > 0) ? 1.0 / double(peak[c]) : 0;
   }

   // Centre the radiance to remove quadrature bias in the higher bands for a constant environment.
   // Peak-normalised coefficients stay in float range even when exposure saturates the source.
   std::array<std::array<double, 3>, 8> moments{};
   for (const auto &sample : samples) {
      const double x = sample.Dir[0], y = sample.Dir[1], z = sample.Dir[2];
      const double trace = (x*x + y*y + z*z) / 3;
      // The projected cosine kernel is 1 + 2t + (5/8)(3t² - 1), where t is N·D.
      const std::array basis { 2*x, 2*y, 2*z, (15.0 / 8) * (x*x - trace), (15.0 / 8) * (y*y - trace),
         (15.0 / 4) * x*y, (15.0 / 4) * x*z, (15.0 / 4) * y*z };
      for (int c=0; c < 3; ++c) {
         const double value = ((double(sample.Colour[c]) - mean[c]) * inv_peak[c]) * sample.Weight;
         for (std::size_t i=0; i < basis.size(); ++i) moments[i][c] += basis[i] * value;
      }
   }

   for (int c=0; c < 3; ++c) {
      Env.Diffuse[0][c] = float(mean[c] * inv_peak[c]);
      for (std::size_t i=0; i < moments.size(); ++i) Env.Diffuse[i + 1][c] = float(moments[i][c]);
   }
   Env.DiffusePeak = peak;
   Env.DrawDiffuse = Env.Diffuse;
   Env.HasDiffuse = true;
}

inline diffuse_sh rotate_diffuse(const diffuse_sh &SH, const matrix &R)
{
   // For a lookup at R*N, transform the linear vector by R^T and the quadratic form by R^T*Q*R.
   const std::array<direction, 3> columns{ direction{ R[0], R[3], R[6] }, { R[1], R[4], R[7] },
      { R[2], R[5], R[8] } };
   const auto dot = [](const direction &A, const direction &B) {
      return A[0] * B[0] + A[1] * B[1] + A[2] * B[2];
   };
   diffuse_sh result{};
   result[0] = SH[0];
   for (int c=0; c < 3; ++c) {
      const direction linear{ SH[1][c], SH[2][c], SH[3][c] };
      const float xx = SH[4][c], yy = SH[5][c], zz = -xx - yy;
      const float xy = SH[6][c] * 0.5f, xz = SH[7][c] * 0.5f, yz = SH[8][c] * 0.5f;
      const matrix q{ xx, xy, xz, xy, yy, yz, xz, yz, zz };
      const auto qx = rotate(q, columns[0]), qy = rotate(q, columns[1]), qz = rotate(q, columns[2]);
      for (int i=0; i < 3; ++i) result[i + 1][c] = dot(columns[i], linear);
      result[4][c] = dot(columns[0], qx);
      result[5][c] = dot(columns[1], qy);
      result[6][c] = 2 * dot(columns[0], qy);
      result[7][c] = 2 * dot(columns[0], qz);
      result[8][c] = 2 * dot(columns[1], qz);
   }
   return result;
}

} // namespace detail

inline void set_rotation(env_pyramid &Env, double Degrees, double AxisX = 0, double AxisY = 1, double AxisZ = 0)
{
   const auto rotation = Env.Equirectangular ? make_axis_angle_matrix(AxisX, AxisY, AxisZ, Degrees) :
      make_axis_angle_matrix(0, 0, 1, Degrees);
   if (rotation IS Env.Rotation) return;
   Env.Rotation = rotation;
   Env.Rotated = rotation != IDENTITY;
   if (Env.HasDiffuse) Env.DrawDiffuse = Env.Rotated ? detail::rotate_diffuse(Env.Diffuse, rotation) : Env.Diffuse;
}

//********************************************************************************************************************
// Allocate provides disjoint pyramid and work buffers, limited together by FloatLimit.  Upload fills the assigned
// rows of level zero with finite, non-negative RGB0.  ForRows joins its disjoint batches before returning.
// On allocation or validation failure Env retains its contents.

template <class ALLOCATE, class UPLOAD, class FOR_ROWS>
inline bool build_env_pyramid(env_pyramid &Env, int Width, int Height, const env_options &Options,
   std::size_t FloatLimit, ALLOCATE Allocate, UPLOAD Upload, FOR_ROWS ForRows)
{
   constexpr auto address_limit = std::size_t(std::numeric_limits<std::ptrdiff_t>::max()) / sizeof(float);
   const auto max_floats = std::min(address_limit, FloatLimit);
   if ((Width <= 0) or (Height <= 0) or (std::size_t(Height) > max_floats / 4 / std::size_t(Width))) return false;
   if (not (std::isfinite(Options.Brightness) and Options.Brightness >= 0 and
       std::isfinite(Options.Saturation) and Options.Saturation >= 0)) return false;
   const auto base_size = std::size_t(Width) * Height * 4;

   env_pyramid next;
   next.Equirectangular = Options.Equirectangular;
   next.Levels[0] = { Width, Height, 0 };
   next.LevelCount = 1;
   auto count = base_size;
   int diffuse_source = 0;
   if (Options.NeedsPyramid or Options.NeedsDiffuse) {
      while ((next.LevelCount < MAX_BLUR_LEVELS) and (std::max(Width, Height) > 4)) {
         Width = Width / 2 + Width % 2;
         Height = Height / 2 + Height % 2;
         const auto size = std::size_t(Width) * Height * 4;
         if (size > max_floats - count) return false;
         if ((Width >= 16) and (Height >= 8)) diffuse_source = next.LevelCount;
         next.Levels[next.LevelCount++] = { Width, Height, count };
         count += size;
      }
   }
   const auto &largest = next.Levels[1];
   const auto work_size = (next.LevelCount > 1) ? std::size_t(largest.Width) * largest.Height * 4 : 0;
   if (work_size > max_floats - count) return false;
   float *work = nullptr;
   if (not Allocate(next, count, work, work_size)) return false;
   const auto data = next.Texels;
   const auto &base = next.Levels[0];
   ForRows(base.Width, base.Height, [&](int Start, int End) {
      const auto first = detail::texel_offset(0, Start, base.Width);
      const auto size = detail::texel_offset(0, End - Start, base.Width);
      Upload(std::span(data + first, size), Start, End);
      if (Options.Brightness IS 0) std::fill_n(data + first, size, 0.0f);
      else if ((Options.Brightness != 1) or (Options.Saturation != 1)) {
         for (std::size_t i=first; i < first + size; i += 4) expose_texel(data + i, Options);
      }
   });

   for (int i=1; i < next.LevelCount; ++i) {
      const auto &source = next.Levels[i - 1], &target = next.Levels[i];
      auto out = data + target.Offset;
      ForRows(target.Width, target.Height, [&](int Start, int End) {
         detail::downsample(source, target, data + source.Offset, out, Start, End);
      });
      ForRows(target.Width, target.Height, [&](int Start, int End) {
         if (next.Equirectangular) detail::gaussian_horizontal<true>(out, work, target.Width, Start, End);
         else detail::gaussian_horizontal<false>(out, work, target.Width, Start, End);
      });
      ForRows(target.Width, target.Height, [&](int Start, int End) {
         detail::gaussian_vertical(work, out, target.Width, target.Height, Start, End);
         if (next.Equirectangular) detail::blend_poles(target, out, Start, End);
      });
   }
   if (Options.NeedsDiffuse) {
      if (next.Equirectangular) detail::build_diffuse<true>(next, diffuse_source);
      else detail::build_diffuse<false>(next, diffuse_source);
   }

   next.FloatCount = count;
   Env = std::move(next);
   return true;
}

inline bool build_env_pyramid(env_pyramid &Env, std::span<const float> Source, int Width, int Height,
   const env_options &Options = {})
{
   if ((Width <= 0) or (Height <= 0) or (std::size_t(Height) > Source.size() / 4 / std::size_t(Width))) return false;
   std::unique_ptr<float[]> work_storage;
   const auto allocate = [&](env_pyramid &Next, std::size_t Count, float *&Work, std::size_t WorkSize) {
      if (not Next.allocate_texels(Count)) return false;
      if (WorkSize) {
         work_storage.reset(new (std::nothrow) float[WorkSize]);
         Work = work_storage.get();
         if (not Work) return false;
      }
      return true;
   };
   const auto upload = [&](std::span<float> Rows, int Start, int) {
      std::copy_n(Source.data() + detail::texel_offset(0, Start, Width), Rows.size(), Rows.data());
   };
   const auto for_rows = [](int, int Height, const auto &Work) { Work(0, Height); };
   return build_env_pyramid(Env, Width, Height, Options, std::numeric_limits<std::size_t>::max(), allocate, upload,
      for_rows);
}

//********************************************************************************************************************
// Unchecked lookup for shading: the environment is prepared and the directions have been normalised.

namespace detail {

inline texel sample_sphere(const env_pyramid &Env, const direction &Normal, float Blur)
{
   auto normal = Normal;
   if (Env.Rotated) {
      const auto &m = Env.Rotation;
      normal[0] = m[0] * Normal[0] + m[1] * Normal[1];
      normal[1] = m[3] * Normal[0] + m[4] * Normal[1];
   }
   return trilinear<false>(Env, sphere_uv(normal), Blur);
}

inline texel sample_equirect(const env_pyramid &Env, const direction &Direction, float Blur)
{
   const auto dir = Env.Rotated ? rotate(Env.Rotation, Direction) : Direction;
   return trilinear<true>(Env, equirect_uv(dir), Blur);
}

inline texel sample_diffuse(const env_pyramid &Env, const direction &Normal)
{
   const auto &sh = Env.DrawDiffuse;
   const float x = Normal[0], y = Normal[1], z = Normal[2], zz = z * z;
   const float xx_zz = x * x - zz, yy_zz = y * y - zz;
   const float xy = x * y, xz = x * z, yz = y * z;
   texel result;
   for (int c=0; c < 4; ++c) {
      const float irradiance = sh[0][c] + x * sh[1][c] + y * sh[2][c] + z * sh[3][c] +
         xx_zz * sh[4][c] + yy_zz * sh[5][c] + xy * sh[6][c] + xz * sh[7][c] + yz * sh[8][c];
      result[c] = std::clamp(irradiance, 0.0f, 1.0f) * Env.DiffusePeak[c];
   }
   return result;
}

} // namespace detail

inline texel sample_env_sphere(const env_pyramid &Env, const direction &Normal, float Blur = 0)
{
   if ((not Env.LevelCount) or (not detail::finite_direction(Normal))) return {};
   return detail::sample_sphere(Env, Normal, Blur);
}

inline texel sample_env_equirect(const env_pyramid &Env, const direction &Direction, float Blur = 0)
{
   if ((not Env.LevelCount) or (not detail::finite_direction(Direction))) return {};
   return detail::sample_equirect(Env, Direction, Blur);
}

inline texel sample_env_diffuse(const env_pyramid &Env, const direction &Normal)
{
   if ((not Env.HasDiffuse) or (not detail::finite_direction(Normal))) return {};
   return detail::sample_diffuse(Env, Normal);
}

} // namespace lighting_env
