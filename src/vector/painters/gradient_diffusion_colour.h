// Shared conversion between straight sRGB records and premultiplied diffusion constraints.

#pragma once

#include <kotuku/modules/vector.h>
#include "../../link/linear_rgb.h"
#include "../oklab_gamut.h"

namespace diffusion {

inline bool valid_curve(const MeshControl &Curve) noexcept
{
   return std::isfinite(Curve.StartX) and std::isfinite(Curve.StartY) and
      std::isfinite(Curve.X1) and std::isfinite(Curve.Y1) and
      std::isfinite(Curve.X2) and std::isfinite(Curve.Y2) and
      std::isfinite(Curve.EndX) and std::isfinite(Curve.EndY);
}

// A point cannot constrain the field. A closed cubic can still have non-zero length.

inline bool is_zero_curve(const MeshControl &Curve) noexcept
{
   return (Curve.StartX IS Curve.X1) and (Curve.StartY IS Curve.Y1) and
      (Curve.StartX IS Curve.X2) and (Curve.StartY IS Curve.Y2) and
      (Curve.StartX IS Curve.EndX) and (Curve.StartY IS Curve.EndY);
}

inline bool valid_colour(const FRGB &Colour) noexcept
{
   return std::isfinite(Colour.Red) and std::isfinite(Colour.Green) and
      std::isfinite(Colour.Blue) and std::isfinite(Colour.Alpha);
}

inline bool valid_blur(double Value) noexcept
{
   return std::isfinite(Value) and (Value >= 0.0);
}

inline FRGB clamp_colour(const FRGB &Colour) noexcept
{
   return FRGB(std::clamp(Colour.Red, 0.0f, 1.0f), std::clamp(Colour.Green, 0.0f, 1.0f),
      std::clamp(Colour.Blue, 0.0f, 1.0f), std::clamp(Colour.Alpha, 0.0f, 1.0f));
}

inline void prepare_rgb(FRGB Colour, VCS Space, float (&Out)[4]) noexcept
{
   if (Space IS VCS::LINEAR_RGB) rgb_to_linear::convert(Colour);
   Out[0] = Colour.Red * Colour.Alpha;
   Out[1] = Colour.Green * Colour.Alpha;
   Out[2] = Colour.Blue * Colour.Alpha;
   Out[3] = Colour.Alpha;
}

// Convert straight sRGB endpoints before premultiplication.  Keep signed a and b through the entire Poisson solve.

inline void prepare_colour(FRGB Colour, VCS Space, GCI Interpolation, float (&Out)[4]) noexcept
{
   if (Interpolation IS GCI::OKLAB) {
      const auto lab = oklab::from_linear_rgb(extended_srgb_to_linear(Colour.Red),
         extended_srgb_to_linear(Colour.Green), extended_srgb_to_linear(Colour.Blue));
      Out[0] = float(lab.l * Colour.Alpha);
      Out[1] = float(lab.a * Colour.Alpha);
      Out[2] = float(lab.b * Colour.Alpha);
      Out[3] = Colour.Alpha;
   }
   else prepare_rgb(Colour, Space, Out);
}

inline void interpolate(const float (&Start)[4], const float (&End)[4], double T, float (&Out)[4]) noexcept
{
   for (int c = 0; c < 4; c++) Out[c] = float(Start[c] + ((End[c] - Start[c]) * T));
}

} // namespace diffusion
