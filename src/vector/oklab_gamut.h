#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include "oklab.h"

// IEC 61966-2-1 sRGB decode, mirrored for negative components in extended sRGB.

inline double extended_srgb_to_linear(double Value)
{
   const double magnitude = std::abs(Value);
   if (magnitude <= 0.04045) return Value / 12.92;
   return std::copysign(std::pow((magnitude + 0.055) / 1.055, 2.4), Value);
}

inline double extended_linear_to_srgb(double V)
{
   const double sign = (V < 0) ? -1.0 : 1.0;
   V = std::abs(V);
   if (V <= 0.0031308) return sign * 12.92 * V;
   return sign * (1.055 * pow(V, 1.0 / 2.4) - 0.055);
}

namespace oklab {

inline bool in_srgb_gamut(const LinearRGB &RGB)
{
   constexpr double tolerance = 1e-7;
   return (RGB.r >= -tolerance) and (RGB.r <= 1.0 + tolerance) and
          (RGB.g >= -tolerance) and (RGB.g <= 1.0 + tolerance) and
          (RGB.b >= -tolerance) and (RGB.b <= 1.0 + tolerance);
}

// CSS Color 4, Binary Search Gamut Mapping with Local MINDE.
// https://www.w3.org/TR/css-color-4/#binsearch

template<class RGBA, class DISTANCE>
inline RGBA map_out_of_gamut(const Lab &Colour, const LinearRGB &Initial, double Alpha, double JND,
   const DISTANCE &Distance)
{
   constexpr double epsilon = 0.0001;
   auto clip = [Alpha](const LinearRGB &RGB) -> RGBA {
      return { std::clamp(RGB.r, 0.0, 1.0), std::clamp(RGB.g, 0.0, 1.0),
         std::clamp(RGB.b, 0.0, 1.0), Alpha };
   };
   auto clipped = clip(Initial);
   if (Distance(Colour, clipped, JND, epsilon) < JND) return clipped;

   const double chroma = std::hypot(Colour.a, Colour.b);
   if (not std::isfinite(chroma)) return clipped;
   double min_chroma = 0.0;
   double max_chroma = chroma;
   bool min_in_gamut = true;
   while (max_chroma - min_chroma > epsilon) {
      const double mid = std::midpoint(min_chroma, max_chroma);
      const double scale = mid / chroma;
      const Lab current { Colour.l, Colour.a * scale, Colour.b * scale };
      const auto candidate = to_linear_rgb(current);
      if (min_in_gamut and in_srgb_gamut(candidate)) {
         min_chroma = mid;
         continue;
      }

      clipped = clip(candidate);
      const double difference = Distance(current, clipped, JND, epsilon);
      if (difference < JND) {
         if (JND - difference < epsilon) return clipped;
         min_in_gamut = false;
         min_chroma = mid;
      }
      else max_chroma = mid;
   }
   return clipped;
}

} // namespace oklab

// Keep the common in-gamut conversion small enough to inline in pixel loops.

template<class RGBA, class DISTANCE>
inline RGBA map_oklab_to_linear_rgb(const oklab::Lab &Colour, double Alpha, double JND,
   const DISTANCE &Distance)
{
   if (Colour.l >= 1.0) return { 1.0, 1.0, 1.0, Alpha };
   if (Colour.l <= 0.0) return { 0.0, 0.0, 0.0, Alpha };

   const auto rgb = oklab::to_linear_rgb(Colour);
   if (oklab::in_srgb_gamut(rgb)) return { rgb.r, rgb.g, rgb.b, Alpha };

   return oklab::map_out_of_gamut<RGBA>(Colour, rgb, Alpha, JND, Distance);
}

template<class RGBA>
inline RGBA map_oklab_to_linear_rgb(const oklab::Lab &Colour, double Alpha, double JND = 0.02)
{
   return map_oklab_to_linear_rgb<RGBA>(Colour, Alpha, JND, [](const oklab::Lab &Current, const RGBA &Clipped,
       double, double) {
      const auto lab = oklab::from_linear_rgb(Clipped.r, Clipped.g, Clipped.b);
      return std::hypot(Current.l - lab.l, Current.a - lab.a, Current.b - lab.b);
   });
}
