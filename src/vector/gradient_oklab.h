// Shared CSS Color 4 OKLab / OKLCH stop interpolation and local-MINDE sRGB gamut mapping, used by both Gradient
// colour tables (painters/gradient.cpp) and GradientMapFX (filter/filter_gradientmap.cpp).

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

// CSS Color 4, Binary Search Gamut Mapping with Local MINDE.
// https://www.w3.org/TR/css-color-4/#binsearch

template<class DISTANCE>
inline agg::rgba map_oklab_to_linear_rgb(const oklab::Lab &Colour, double Alpha, double JND,
   const DISTANCE &Distance)
{
   constexpr double epsilon = 0.0001;

   if (Colour.l >= 1.0) return { 1.0, 1.0, 1.0, Alpha };
   if (Colour.l <= 0.0) return { 0.0, 0.0, 0.0, Alpha };

   auto in_gamut = [](const oklab::LinearRGB &RGB) {
      constexpr double tolerance = 1e-7;
      return (RGB.r >= -tolerance) and (RGB.r <= 1.0 + tolerance) and
             (RGB.g >= -tolerance) and (RGB.g <= 1.0 + tolerance) and
             (RGB.b >= -tolerance) and (RGB.b <= 1.0 + tolerance);
   };
   auto clip = [Alpha](const oklab::LinearRGB &RGB) -> agg::rgba {
      return { std::clamp(RGB.r, 0.0, 1.0), std::clamp(RGB.g, 0.0, 1.0),
         std::clamp(RGB.b, 0.0, 1.0), Alpha };
   };
   const auto rgb = oklab::to_linear_rgb(Colour);
   if (in_gamut(rgb)) return { rgb.r, rgb.g, rgb.b, Alpha };

   auto clipped = clip(rgb);
   if (Distance(Colour, clipped, JND, epsilon) < JND) return clipped;

   const double chroma = std::hypot(Colour.a, Colour.b);
   if (not std::isfinite(chroma)) return clipped;
   double min_chroma = 0.0;
   double max_chroma = chroma;
   bool min_in_gamut = true;
   while (max_chroma - min_chroma > epsilon) {
      const double mid = std::midpoint(min_chroma, max_chroma);
      const double scale = mid / chroma;
      const oklab::Lab current { Colour.l, Colour.a * scale, Colour.b * scale };
      const auto candidate = oklab::to_linear_rgb(current);
      if (min_in_gamut and in_gamut(candidate)) {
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

inline agg::rgba map_oklab_to_linear_rgb(const oklab::Lab &Colour, double Alpha, double JND = 0.02)
{
   return map_oklab_to_linear_rgb(Colour, Alpha, JND, [](const oklab::Lab &Current, const agg::rgba &Clipped,
       double, double) {
      const auto lab = oklab::from_linear_rgb(Clipped.r, Clipped.g, Clipped.b);
      return std::hypot(Current.l - lab.l, Current.a - lab.a, Current.b - lab.b);
   });
}

// Prepare an OKLab / OKLCH segment once, borrowing powerless hues before applying the CSS hue-arc rules.

struct GradientOKSegment {
   oklab::Lab Start, End;
   double StartAlpha, EndAlpha;
   double StartChroma = 0.0, EndChroma = 0.0;
   double StartHue = 0.0, EndHue = 0.0;
   bool Polar;

   GradientOKSegment(const oklab::Lab &First, const oklab::Lab &Last, double FirstAlpha, double LastAlpha,
      GCI Interpolation, GHM HueMethod) :
      Start(First), End(Last), StartAlpha(FirstAlpha), EndAlpha(LastAlpha), Polar(Interpolation IS GCI::OKLCH)
   {
      if (not Polar) return;

      constexpr double half_turn = std::numbers::pi;
      constexpr double turn = half_turn * 2.0;
      constexpr double epsilon = 0.000004; // CSS Color 4 powerless hue threshold for OKLCH.
      auto hue = [turn](const oklab::Lab &Colour) {
         const double angle = std::atan2(Colour.b, Colour.a);
         return (angle < 0.0) ? angle + turn : angle;
      };
      StartChroma = std::hypot(First.a, First.b);
      EndChroma = std::hypot(Last.a, Last.b);
      if ((StartChroma <= epsilon) and (EndChroma <= epsilon)) {
         StartChroma = EndChroma = 0.0;
         return;
      }

      StartHue = hue(First);
      EndHue = hue(Last);
      if ((StartChroma <= epsilon) or (StartAlpha IS 0.0)) StartHue = EndHue;
      else if ((EndChroma <= epsilon) or (EndAlpha IS 0.0)) EndHue = StartHue;
      else {
         const double arc = EndHue - StartHue;
         switch (HueMethod) {
            case GHM::SHORTER:
               if (arc > half_turn) StartHue += turn;
               else if (arc < -half_turn) EndHue += turn;
               break;
            case GHM::LONGER:
               if ((arc > 0.0) and (arc < half_turn)) StartHue += turn;
               else if ((arc <= 0.0) and (arc > -half_turn)) EndHue += turn;
               break;
            case GHM::INCREASING:
               if (arc < 0.0) EndHue += turn;
               break;
            case GHM::DECREASING:
               if (arc > 0.0) StartHue += turn;
               break;
         }
      }
   }

   agg::rgba sample(double Blend) const
   {
      const double alpha = std::lerp(StartAlpha, EndAlpha, Blend);
      // The alpha-weighted fraction interpolates premultiplied components and divides by the resulting alpha.
      const double weight = (alpha IS 0.0) ? Blend : Blend * EndAlpha / alpha;
      const double lightness = std::lerp(Start.l, End.l, weight);
      if (Polar) {
         const double hue = std::lerp(StartHue, EndHue, Blend);
         const double chroma = std::lerp(StartChroma, EndChroma, weight);
         return map_oklab_to_linear_rgb({ lightness, chroma * std::cos(hue), chroma * std::sin(hue) }, alpha);
      }
      return map_oklab_to_linear_rgb(
         { lightness, std::lerp(Start.a, End.a, weight), std::lerp(Start.b, End.b, weight) }, alpha);
   }
};
