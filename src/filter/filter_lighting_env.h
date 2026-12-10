// Scene-independent environment filtering in the caller's working colour space.  Each texel holds premultiplied
// RGB and a zero fourth component, matching the LightingFX matcap layout.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <new>
#include <numbers>
#include <span>
#include <utility>

#ifndef IS
#define IS ==
#endif

namespace lighting_env {

using direction = std::array<float, 3>;
using texel = std::array<float, 4>;
using matrix = std::array<float, 9>;

constexpr matrix IDENTITY = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
constexpr int MAX_BLUR_LEVELS = 7;
constexpr int DIFFUSE_WIDTH = 32, DIFFUSE_HEIGHT = 16;

struct env_level {
   int Width = 0, Height = 0;
   std::size_t Offset = 0; // In floats, four per texel
};

struct env_pyramid {
   std::unique_ptr<float[]> Texels;
   std::array<env_level, MAX_BLUR_LEVELS + 1> Levels;
   std::size_t FloatCount = 0;
   int LevelCount = 0;    // Specular levels, including level zero
   int DiffuseLevel = -1;
   bool Equirectangular = false;
   bool Rotated = false;
   matrix Rotation = IDENTITY;
};

struct env_options {
   bool Equirectangular = false;
   bool NeedsPyramid = false;
   bool NeedsDiffuse = false;
   double Brightness = 1.0;
   double Saturation = 1.0;

   bool operator==(const env_options &) const = default;
};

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

inline void set_rotation(env_pyramid &Env, double Degrees, double AxisX = 0, double AxisY = 1, double AxisZ = 0)
{
   Env.Rotation = Env.Equirectangular ? make_axis_angle_matrix(AxisX, AxisY, AxisZ, Degrees) :
      make_axis_angle_matrix(0, 0, 1, Degrees);
   Env.Rotated = Env.Rotation != IDENTITY;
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

inline texel bilinear(const env_pyramid &Env, int Index, const std::array<float, 2> &UV, bool Wrap)
{
   const auto &level = Env.Levels[Index];
   const int last_x = level.Width - 1, last_y = level.Height - 1;
   const double x = Wrap ? double(UV[0]) * level.Width - 0.5 :
      std::min(double(UV[0] * float(last_x)), double(last_x));
   const double y = Wrap ? std::clamp(double(UV[1]) * level.Height - 0.5, 0.0, double(last_y)) :
      std::min(double(UV[1] * float(last_y)), double(last_y));
   const int left = Wrap ? int(std::floor(x)) : int(x), y0 = int(y);
   const int x0 = (left < 0) ? last_x : left;
   const int x1 = (x0 < last_x) ? x0 + 1 : (Wrap ? 0 : last_x);
   const int y1 = std::min(y0 + 1, last_y);
   const float fx = float(x - left), fy = float(y - y0);

   const float *data = Env.Texels.get() + level.Offset;
   const float *t00 = data + texel_offset(x0, y0, level.Width), *t01 = data + texel_offset(x1, y0, level.Width);
   const float *t10 = data + texel_offset(x0, y1, level.Width), *t11 = data + texel_offset(x1, y1, level.Width);
   texel result{};
   for (int c=0; c < 3; ++c) {
      const float top = t00[c] + ((t01[c] - t00[c]) * fx);
      const float bottom = t10[c] + ((t11[c] - t10[c]) * fx);
      result[c] = top + ((bottom - top) * fy);
   }
   return result;
}

inline texel trilinear(const env_pyramid &Env, const std::array<float, 2> &UV, bool Wrap, float Blur)
{
   if ((not (Blur > 0)) or (Env.LevelCount IS 1)) return bilinear(Env, 0, UV, Wrap);
   const float lod = std::min(Blur, 1.0f) * float(Env.LevelCount - 1);
   const int lo = int(lod);
   auto result = bilinear(Env, lo, UV, Wrap);
   const float fraction = lod - float(lo);
   if (fraction > 0) {
      const auto hi = bilinear(Env, lo + 1, UV, Wrap);
      for (int c=0; c < 3; ++c) result[c] = std::lerp(result[c], hi[c], fraction);
   }
   return result;
}

//********************************************************************************************************************
// Area reduction covers the entire source at odd sizes, giving each output box the same footprint.

inline void downsample(const env_level &Source, const env_level &Target, const float *Input, float *Output)
{
   const double scale_x = double(Source.Width) / Target.Width, scale_y = double(Source.Height) / Target.Height;
   for (int y=0; y < Target.Height; ++y) {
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

inline void gaussian_pass(const float *Input, float *Output, int Width, int Height, bool Horizontal, bool Wrap)
{
   constexpr std::array<double, 5> weights = { 1, 4, 6, 4, 1 };
   const int extent = Horizontal ? Width : Height;
   const auto stride = Horizontal ? std::size_t(4) : std::size_t(Width) * 4;
   for (int y=0; y < Height; ++y) {
      for (int x=0; x < Width; ++x, Output += 4) {
         const int centre = Horizontal ? x : y;
         const auto line = Input + (Horizontal ? texel_offset(0, y, Width) : x * std::size_t(4));
         std::array<double, 3> sum{};
         for (int tap=-2; tap <= 2; ++tap) {
            int at = centre + tap;
            if (Wrap) {
               at %= extent;
               if (at < 0) at += extent;
            }
            else at = std::clamp(at, 0, extent - 1);
            const auto pixel = line + at * stride;
            for (int c=0; c < 3; ++c) sum[c] += pixel[c] * weights[tap + 2];
         }
         for (int c=0; c < 3; ++c) Output[c] = float(sum[c] * (1.0 / 16.0));
         Output[3] = 0;
      }
   }
}

// At high latitudes a fixed angular footprint spans more of the row.  Blend towards the row's longitude average
// in proportion to the loss in circumference, preserving the average colour of each latitude.

inline void blend_poles(const env_level &Level, float *Data)
{
   for (int y=0; y < Level.Height; ++y) {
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
// Integrate cosine-weighted radiance over the hemisphere.  Each input quadrature cell is weighted by its solid
// angle.  The map stores the cosine-weighted mean, so a constant input retains its colour.  Sphere sources have
// only an XY projection, which is mirrored onto the back hemisphere for the convolution.

inline direction spherical_direction(double U, double V)
{
   const double longitude = (U - 0.5) * (2.0 * std::numbers::pi), polar = V * std::numbers::pi;
   const double radius = std::sin(polar);
   return { float(radius * std::sin(longitude)), float(-std::cos(polar)), float(radius * std::cos(longitude)) };
}

inline void build_diffuse(env_pyramid &Env, int Source)
{
   constexpr int columns = 16, rows = 8;
   struct radiance_sample {
      direction Dir;
      texel Colour;
      double SolidAngle;
   };
   std::array<radiance_sample, columns * rows> samples;
   for (int y=0; y < rows; ++y) {
      const double weight = std::cos(y * (std::numbers::pi / rows)) - std::cos((y + 1) * (std::numbers::pi / rows));
      const float v = (y + 0.5f) / rows;
      for (int x=0; x < columns; ++x) {
         const float u = (x + 0.5f) / columns;
         const auto dir = spherical_direction(u, v);
         const auto uv = Env.Equirectangular ? std::array{ u, v } : sphere_uv(dir);
         samples[y * columns + x] = { dir, bilinear(Env, Source, uv, Env.Equirectangular), weight };
      }
   }

   auto out = Env.Texels.get() + Env.Levels[Env.DiffuseLevel].Offset;
   for (int y=0; y < DIFFUSE_HEIGHT; ++y) {
      for (int x=0; x < DIFFUSE_WIDTH; ++x, out += 4) {
         const auto n = spherical_direction((x + 0.5) / DIFFUSE_WIDTH, (y + 0.5) / DIFFUSE_HEIGHT);
         std::array<double, 3> sum{};
         double total = 0;
         for (const auto &sample : samples) {
            const auto &d = sample.Dir;
            const float cosine = n[0] * d[0] + n[1] * d[1] + n[2] * d[2];
            const double weight = std::max(0.0f, cosine) * sample.SolidAngle;
            for (int c=0; c < 3; ++c) sum[c] += weight * sample.Colour[c];
            total += weight;
         }
         for (int c=0; c < 3; ++c) out[c] = float(sum[c] / total);
         out[3] = 0;
      }
   }
}

} // namespace detail

//********************************************************************************************************************
// Upload fills level zero with tightly packed, finite, non-negative RGB and a zero fourth float per texel.
// The float limit covers the whole pyramid and its temporary work buffer.  On failure Env retains its contents.

template <class UPLOAD>
inline bool build_env_pyramid(env_pyramid &Env, int Width, int Height, const env_options &Options,
   std::size_t FloatLimit, UPLOAD Upload)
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
   if (Options.NeedsDiffuse) {
      constexpr auto size = std::size_t(DIFFUSE_WIDTH) * DIFFUSE_HEIGHT * 4;
      if (size > max_floats - count) return false;
      next.DiffuseLevel = next.LevelCount;
      next.Levels[next.DiffuseLevel] = { DIFFUSE_WIDTH, DIFFUSE_HEIGHT, count };
      count += size;
   }

   const auto &largest = next.Levels[1];
   const auto work_size = (next.LevelCount > 1) ? std::size_t(largest.Width) * largest.Height * 4 : 0;
   if (work_size > max_floats - count) return false;
   next.Texels.reset(new (std::nothrow) float[count]);
   if (not next.Texels) return false;
   auto data = next.Texels.get();
   Upload(std::span(data, base_size));
   if (Options.Brightness IS 0) std::fill_n(data, base_size, 0.0f);
   else if ((Options.Brightness != 1) or (Options.Saturation != 1)) {
      constexpr double max_channel = std::numeric_limits<float>::max();
      for (std::size_t i=0; i < base_size; i += 4) {
         const double luma = (Options.Saturation IS 1) ? 0 :
            (0.2126 * data[i]) + (0.7152 * data[i + 1]) + (0.0722 * data[i + 2]);
         for (int c=0; c < 3; ++c) {
            const double delta = data[i + c] - luma;
            const double channel = luma + Options.Saturation * delta;
            double exposed = std::max(0.0, channel) * Options.Brightness;
            if ((channel > max_channel) and (not std::isfinite(channel)) and (Options.Brightness < 1)) {
               exposed = luma * Options.Brightness + (Options.Saturation * Options.Brightness) * delta;
            }
            data[i + c] = float(std::min(exposed, max_channel));
         }
      }
   }

   if (work_size) {
      std::unique_ptr<float[]> work(new (std::nothrow) float[work_size]);
      if (not work) return false;
      for (int i=1; i < next.LevelCount; ++i) {
         const auto &source = next.Levels[i - 1], &target = next.Levels[i];
         auto out = data + target.Offset;
         detail::downsample(source, target, data + source.Offset, out);
         detail::gaussian_pass(out, work.get(), target.Width, target.Height, true, next.Equirectangular);
         detail::gaussian_pass(work.get(), out, target.Width, target.Height, false, false);
         if (next.Equirectangular) detail::blend_poles(target, out);
      }
   }
   if (next.DiffuseLevel >= 0) detail::build_diffuse(next, diffuse_source);

   next.FloatCount = count;
   Env = std::move(next);
   return true;
}

inline bool build_env_pyramid(env_pyramid &Env, std::span<const float> Source, int Width, int Height,
   const env_options &Options = {})
{
   if ((Width <= 0) or (Height <= 0) or (std::size_t(Height) > Source.size() / 4 / std::size_t(Width))) return false;
   return build_env_pyramid(Env, Width, Height, Options, std::numeric_limits<std::size_t>::max(),
      [&](std::span<float> Level) {
         std::copy_n(Source.data(), Level.size(), Level.data());
      });
}

//********************************************************************************************************************
// Callers pass the unit surface normal to sphere and diffuse lookup.  Panorama lookup takes a unit direction,
// which is the reflection vector for specular lighting.  Rotation is applied at lookup, independent of filtering.

inline texel sample_env_sphere(const env_pyramid &Env, const direction &Normal, float Blur = 0)
{
   if ((not Env.LevelCount) or (not detail::finite_direction(Normal))) return {};
   auto normal = Normal;
   if (Env.Rotated) {
      const auto &m = Env.Rotation;
      normal[0] = m[0] * Normal[0] + m[1] * Normal[1];
      normal[1] = m[3] * Normal[0] + m[4] * Normal[1];
   }
   return detail::trilinear(Env, detail::sphere_uv(normal), false, Blur);
}

inline texel sample_env_equirect(const env_pyramid &Env, const direction &Direction, float Blur = 0)
{
   if ((not Env.LevelCount) or (not detail::finite_direction(Direction))) return {};
   const auto dir = Env.Rotated ? detail::rotate(Env.Rotation, Direction) : Direction;
   return detail::trilinear(Env, detail::equirect_uv(dir), true, Blur);
}

inline texel sample_env_diffuse(const env_pyramid &Env, const direction &Normal)
{
   if ((Env.DiffuseLevel < 0) or (not detail::finite_direction(Normal))) return {};
   const auto dir = Env.Rotated ? detail::rotate(Env.Rotation, Normal) : Normal;
   return detail::bilinear(Env, Env.DiffuseLevel, detail::equirect_uv(dir), true);
}

} // namespace lighting_env
