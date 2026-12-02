// Gamut-preserving OKLCH colour variation for procedural texture filters.

#pragma once

#include <algorithm>
#include <cmath>
#include "../vector/oklab.h"

namespace filter_oklch {

// A colour in polar OKLab (OKLCH).  H is in radians and is meaningless when Neutral is true.

struct lch {
   double L, C, H;
   bool Neutral;
};

inline double srgb_to_linear(double Value)
{
   const double v = std::clamp(Value, 0.0, 1.0);
   return (v <= 0.04045) ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4);
}

inline double linear_to_srgb(double Value)
{
   const double v = std::clamp(Value, 0.0, 1.0);
   return (v <= 0.0031308) ? (v * 12.92) : ((std::pow(v, 1.0 / 2.4) * 1.055) - 0.055);
}

//********************************************************************************************************************
// OKLCH conversion of a straight linear RGB colour.

inline lch from_linear(double R, double G, double B)
{
   const auto lab = oklab::from_linear_rgb(R, G, B);
   const double c = std::hypot(lab.a, lab.b);
   if (c < 1e-6) return { lab.l, 0.0, 0.0, true };
   return { lab.l, c, std::atan2(lab.b, lab.a), false };
}

inline bool in_gamut(const oklab::LinearRGB &Colour)
{
   return (Colour.r >= 0.0) and (Colour.r <= 1.0) and (Colour.g >= 0.0) and (Colour.g <= 1.0) and
      (Colour.b >= 0.0) and (Colour.b <= 1.0);
}

// Applies additive OKLCH offsets to Base and returns straight linear RGB within [0, 1].  Lightness is clamped to
// [0, 1] and chroma to >= 0.  Neutral colours keep zero chroma unless HueVaried, in which case they take the seeded
// hue HueUnit * 2pi so that tinted greys scatter evenly.  Out-of-gamut results reduce chroma at fixed lightness and
// hue by bisection.

inline oklab::LinearRGB adjust(const lch &Base, double DL, double DC, double DH, double HueUnit,
   bool HueVaried)
{
   constexpr double TWO_PI = 6.283185307179586;
   const double l = std::clamp(Base.L + DL, 0.0, 1.0);
   double c, h;
   if (Base.Neutral) {
      if (HueVaried) {
         c = std::max(0.0, Base.C + DC);
         h = HueUnit * TWO_PI;
      }
      else c = h = 0.0;
   }
   else {
      c = std::max(0.0, Base.C + DC);
      h = Base.H + (DH * (TWO_PI / 360.0));
   }

   const double ca = std::cos(h), sa = std::sin(h);
   auto result = oklab::to_linear_rgb({ l, c * ca, c * sa });
   if (not in_gamut(result)) {
      double lo = 0.0, hi = c;
      for (int i=0; i < 8; i++) {
         const double mid = (lo + hi) * 0.5;
         if (in_gamut(oklab::to_linear_rgb({ l, mid * ca, mid * sa }))) lo = mid;
         else hi = mid;
      }
      result = oklab::to_linear_rgb({ l, lo * ca, lo * sa });
      result.r = std::clamp(result.r, 0.0, 1.0);
      result.g = std::clamp(result.g, 0.0, 1.0);
      result.b = std::clamp(result.b, 0.0, 1.0);
   }
   return result;
}

} // namespace filter_oklch
