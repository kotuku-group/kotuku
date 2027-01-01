// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <array>
#include <numbers>
#include <span>
#include "filter_blur_sampling.h"

namespace radial_blur {

enum class mode { ZOOM, SPIN };

constexpr int MAX_SAMPLES = 257;

struct displacement {
   double XX, XY, YX, YY;

   agg::point_d at(double X, double Y) const {
      return { (XX * X) + (XY * Y), (YX * X) + (YY * Y) };
   }
};

struct kernel {
   std::array<displacement, MAX_SAMPLES> Taps;
   int Count = 0;
   double CentreX = 0, CentreY = 0; // Scene sample indices, where pixel centres are integers.
   double ReachX = 0, ReachY = 0;
};

struct geometry {
   std::array<agg::point_d, 4> Corners;
   agg::trans_affine Generator;
   double CentreX, CentreY;
   double MaxRadius, Stretch = 1.0;
   double RadiusX, RadiusY; // Maximum transformed radius of a spin orbit.
   bool Spin;
};

// The full logical region fixes the relation between sweep and tap count for every redraw.

inline ERR prepare(geometry &Result, mode Mode, const agg::point_d &Centre,
   const TClipRectangle<double> &Region, const agg::trans_affine &ToScene, bool Sweeps = true)
{
   if ((not std::isfinite(Centre.x)) or (not std::isfinite(Centre.y)) or
       (not finite_region(Region)) or (not finite_transform(ToScene))) return ERR::InvalidValue;
   if ((Mode != mode::ZOOM) and (Mode != mode::SPIN)) return ERR::OutOfRange;
   if (not Region.valid()) return ERR::NothingDone;
   Result.Spin = Mode IS mode::SPIN;
   Result.Stretch = 1.0;

   const agg::trans_affine linear{ ToScene.sx, ToScene.shy, ToScene.shx, ToScene.sy, 0, 0 };
   auto inverse = linear;
   if (not invert_filter_transform(inverse)) return ERR::InvalidValue;

   double cx = Centre.x, cy = Centre.y;
   ToScene.transform(&cx, &cy);
   if ((not std::isfinite(cx)) or (not std::isfinite(cy))) return ERR::OutOfRange;
   Result.CentreX = cx - 0.5;
   Result.CentreY = cy - 0.5;
   if (not Sweeps) return ERR::Okay;

   size_t corner_count = 0;
   double max_radius = 0;
   for (double x : { Region.left, Region.right }) {
      for (double y : { Region.top, Region.bottom }) {
         auto &corner = Result.Corners[corner_count++];
         corner = { x, y };
         ToScene.transform(&corner.x, &corner.y);
         corner.x -= 0.5;
         corner.y -= 0.5;
         if (not filter_addressable(corner.x, corner.y)) return ERR::OutOfRange;
         const double radius = Result.Spin ? std::hypot(x - Centre.x, y - Centre.y) :
            std::hypot(corner.x - Result.CentreX, corner.y - Result.CentreY);
         max_radius = std::max(max_radius, radius);
      }
   }

   Result.MaxRadius = max_radius;
   if (Result.Spin) {
      // The operator norm of the linear transform is the maximum device stretch in any direction.
      Result.Stretch = std::hypot(linear.sx + linear.sy, linear.shy - linear.shx) * 0.5 +
         std::hypot(linear.sx - linear.sy, linear.shy + linear.shx) * 0.5;
      Result.RadiusX = max_radius * std::hypot(linear.sx, linear.shx);
      Result.RadiusY = max_radius * std::hypot(linear.shy, linear.sy);
      // AGG composes in application order. Conjugate the quarter-turn generator into scene space.
      Result.Generator = inverse * agg::trans_affine{ 0, 1, -1, 0, 0, 0 } * linear;
      if (not finite_transform(Result.Generator)) return ERR::OutOfRange;
   }
   return std::isfinite(Result.MaxRadius * Result.Stretch) ? ERR::Okay : ERR::OutOfRange;
}

inline ERR build_taps(kernel &Result, const geometry &Geometry, double Strength)
{
   Result.CentreX = Geometry.CentreX;
   Result.CentreY = Geometry.CentreY;
   if (Strength IS 0.0) {
      Result.Taps[0] = {};
      Result.Count = 1;
      return ERR::Okay;
   }

   const double sweep = Geometry.Spin ? Strength * (std::numbers::pi / 180.0) : Strength;
   const double path_length = (sweep * Geometry.MaxRadius) * Geometry.Stretch;
   if (not std::isfinite(path_length)) return ERR::OutOfRange;
   const int count = int(std::ceil(std::clamp(path_length, 3.0, double(MAX_SAMPLES)))) | 1;
   const auto &generator = Geometry.Generator;

   for (int i = 0; i < count; ++i) {
      const double step = sweep * (double(i - count / 2) / count);
      auto &tap = Result.Taps[i];
      if (Geometry.Spin) {
         const double sine = std::sin(step), half_sine = std::sin(step * 0.5);
         const double cos_minus_one = -2.0 * half_sine * half_sine;
         tap = { cos_minus_one + sine * generator.sx, sine * generator.shx,
            sine * generator.shy, cos_minus_one + sine * generator.sy };
      }
      else tap = { step, 0, 0, step };
   }
   Result.Count = count;
   return ERR::Okay;
}

inline ERR build_kernel(kernel &Result, mode Mode, double Strength, const agg::point_d &Centre,
   const TClipRectangle<double> &Region, const agg::trans_affine &ToScene)
{
   Result.Count = 0;
   Result.ReachX = Result.ReachY = 0;
   if (not std::isfinite(Strength)) return ERR::InvalidValue;
   if ((Strength < 0) or (Strength > ((Mode IS mode::SPIN) ? 360.0 : 1.0))) return ERR::OutOfRange;
   geometry geometry;
   if (auto error = prepare(geometry, Mode, Centre, Region, ToScene, Strength != 0.0);
       error != ERR::Okay) return error;
   if (auto error = build_taps(Result, geometry, Strength); error != ERR::Okay) return error;
   if (Result.Count IS 1) return ERR::Okay;

   for (const auto &tap : std::span(Result.Taps).first(Result.Count)) {
      for (const auto &corner : geometry.Corners) {
         const auto delta = tap.at(corner.x - Result.CentreX, corner.y - Result.CentreY);
         if (not filter_addressable(corner.x + delta.x, corner.y + delta.y)) return ERR::OutOfRange;
         Result.ReachX = std::max(Result.ReachX, std::abs(delta.x));
         Result.ReachY = std::max(Result.ReachY, std::abs(delta.y));
      }
   }
   Result.ReachX += 1.0;
   Result.ReachY += 1.0;
   return ERR::Okay;
}

// The continuous sweep encloses all midpoint schedules of all mapped values. In spin mode, the longest chord is
// 2 sin(half the maximum tap angle / 2) times the radius, which also bounds its projection after the affine transform.

inline ERR mapped_kernel(kernel &Result, const geometry &Geometry, double Strength)
{
   if (auto error = build_taps(Result, Geometry, Strength); error != ERR::Okay) return error;
   if (Result.Count IS 1) return ERR::Okay;

   double x = 0.0, y = 0.0;
   if (Geometry.Spin) {
      const double chord = 2.0 * std::sin(Strength * (std::numbers::pi / 720.0));
      x = chord * Geometry.RadiusX;
      y = chord * Geometry.RadiusY;
   }
   else {
      for (const auto &corner : Geometry.Corners) {
         x = std::max(x, std::abs(corner.x - Geometry.CentreX) * (Strength * 0.5));
         y = std::max(y, std::abs(corner.y - Geometry.CentreY) * (Strength * 0.5));
      }
   }
   for (const auto &corner : Geometry.Corners) {
      if ((not filter_addressable(corner.x - x, corner.y - y)) or
          (not filter_addressable(corner.x + x, corner.y + y))) return ERR::OutOfRange;
   }
   Result.ReachX = x + 1.0;
   Result.ReachY = y + 1.0;
   return ERR::Okay;
}

// Read premultiplied byte channels or native float fields in scene-index coordinates. Keep valid corner weights
// across the shutter average, including transparent zero. The caller owns source capture and colour conversion.

template<class Channel, size_t N>
inline std::array<float, N> evaluate(const kernel &Kernel, const filter_blur::source<Channel, N> &Source, int X, int Y)
{
   const double dx = X - Kernel.CentreX, dy = Y - Kernel.CentreY;
   if ((Kernel.Count IS 1) or ((dx IS 0) and (dy IS 0) and (Kernel.Count > 0))) {
      return filter_blur::read<false>(Source, X, Y).result();
   }

   filter_blur::sample<N> result{ {}, 0.0 };
   for (int i = 0; i < Kernel.Count; ++i) {
      const auto delta = Kernel.Taps[i].at(dx, dy);
      const double sx = X + delta.x, sy = Y + delta.y;
      if (not filter_addressable(sx, sy)) {
         result.Weight += 1.0; // Same transparent contribution as a missing source tap.
         continue;
      }
      const double base_x = std::floor(sx), base_y = std::floor(sy);
      const auto stencil = filter_blur::bilinear(sx - base_x, sy - base_y);
      result.add(filter_blur::interpolate<false, true>(Source, int64_t(base_x), int64_t(base_y), stencil), 1.0);
   }
   return result.result();
}

} // namespace radial_blur
