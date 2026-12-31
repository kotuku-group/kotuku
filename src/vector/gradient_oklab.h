// Shared CSS Color 4 OKLab / OKLCH stop interpolation and local-MINDE sRGB gamut mapping, used by both Gradient
// colour tables (painters/gradient_colours.cpp) and GradientMapFX (filter/filter_gradientmap.cpp).

#pragma once

#include "oklab_gamut.h"

template<class DISTANCE>
inline agg::rgba map_oklab_to_linear_rgb(const oklab::Lab &Colour, double Alpha, double JND,
   const DISTANCE &Distance)
{
   return map_oklab_to_linear_rgb<agg::rgba>(Colour, Alpha, JND, Distance);
}

inline agg::rgba map_oklab_to_linear_rgb(const oklab::Lab &Colour, double Alpha, double JND = 0.02)
{
   return map_oklab_to_linear_rgb<agg::rgba>(Colour, Alpha, JND);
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
