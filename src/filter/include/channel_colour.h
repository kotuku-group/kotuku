// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Straight sRGB colour-model conversions for ChannelFX.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include <kotuku/modules/filter.h>

namespace channel_colour {

using triplet = std::array<double, 3>;

constexpr double GAMUT_EPSILON = 1e-5;

// ChannelFX carries out-of-gamut components through its colour models, so it uses the unclamped transfer curve.  The
// encoder returns exactly 1.0 for white so that round trips do not drift below the top byte value.

inline double srgb_to_linear(double Value)
{
   return filter_srgb_to_linear_unclamped(Value);
}

inline double linear_to_srgb(double Value)
{
   if (Value IS 1.0) return 1.0;
   return filter_linear_to_srgb_unclamped(Value);
}

inline constexpr auto glSRGBUnit = [] {
   std::array<double, 256> table;
   for (int i = 0; i < 256; i++) table[i] = i / 255.0;
   return table;
}();

inline const auto glSRGBDecode = [] {
   std::array<double, 256> table;
   for (int i = 0; i < 256; i++) table[i] = srgb_to_linear(i / 255.0);
   return table;
}();

inline double wrap_hue(double Hue)
{
   // fmod preserves the remainder even for angles too large to subtract whole turns accurately.
   double remainder = std::fmod(Hue, 360.0);
   if (remainder < 0.0) remainder += 360.0;
   return ((remainder IS 0.0) or (remainder >= 360.0)) ? 0.0 : remainder;
}

//********************************************************************************************************************
// Inverse transforms leave the output untouched on failure.  Limit unit channels before converting or quantising
// them.  In ERROR mode, clamp only the small overshoots allowed by the round-trip tolerance.

inline bool finite_sample(double &Value, CGM Mode)
{
   if (std::isfinite(Value)) return true;
   if (Mode IS CGM::ERROR) return false;
   Value = 0.0;
   return true;
}

inline bool unit_sample(double &Value, CGM Mode)
{
   if (not finite_sample(Value, Mode)) return false;
   if ((Mode IS CGM::ERROR) and ((Value < -GAMUT_EPSILON) or (Value > 1.0 + GAMUT_EPSILON))) return false;
   Value = std::clamp(Value, 0.0, 1.0);
   return true;
}

inline bool unit_rgb(triplet &RGB, CGM Mode)
{
   for (auto &channel : RGB) {
      if (not unit_sample(channel, Mode)) return false;
   }
   return true;
}

//********************************************************************************************************************
// Forward transforms take straight sRGB bytes.  Only RGB uses the effect's chosen encoding.

inline triplet from_rgb(uint8_t R, uint8_t G, uint8_t B, bool Linear)
{
   if (Linear) return { glSRGBDecode[R], glSRGBDecode[G], glSRGBDecode[B] };
   return { glSRGBUnit[R], glSRGBUnit[G], glSRGBUnit[B] };
}

inline bool to_rgb(triplet Components, bool Linear, CGM Mode, triplet &RGB)
{
   if (not unit_rgb(Components, Mode)) return false;
   if (Linear) {
      for (auto &channel : Components) channel = linear_to_srgb(channel);
   }
   RGB = Components;
   return true;
}

//********************************************************************************************************************

inline double rgb_hue(const triplet &RGB, double Maximum, double Chroma)
{
   const auto [r, g, b] = RGB;
   if (Maximum IS r) return wrap_hue(60.0 * ((g - b) / Chroma));
   if (Maximum IS g) return 60.0 * ((b - r) / Chroma + 2.0);
   return 60.0 * ((r - g) / Chroma + 4.0);
}

inline triplet encoded_hsl(const triplet &RGB)
{
   const auto [minimum, maximum] = std::minmax({ RGB[0], RGB[1], RGB[2] });
   const double chroma = maximum - minimum;
   const double lightness = (maximum + minimum) * 0.5;
   if (chroma IS 0.0) return { 0.0, 0.0, lightness };

   const double range = (lightness <= 0.5) ? maximum + minimum : (1.0 - maximum) + (1.0 - minimum);
   return { rgb_hue(RGB, maximum, chroma), std::clamp(chroma / range, 0.0, 1.0), lightness };
}

inline triplet from_hsl(uint8_t R, uint8_t G, uint8_t B)
{
   return encoded_hsl(from_rgb(R, G, B, false));
}

inline triplet encoded_hsv(const triplet &rgb)
{
   const auto [minimum, maximum] = std::minmax({ rgb[0], rgb[1], rgb[2] });
   const double chroma = maximum - minimum;
   if (chroma IS 0.0) return { 0.0, 0.0, maximum };

   return { rgb_hue(rgb, maximum, chroma), chroma / maximum, maximum };
}

inline triplet from_hsv(uint8_t R, uint8_t G, uint8_t B)
{
   return encoded_hsv(from_rgb(R, G, B, false));
}

inline triplet hue_sector(double Hue, double Chroma, double Offset)
{
   const double sector = wrap_hue(Hue) / 60.0;
   const double high = Chroma + Offset;
   const double middle = Chroma * (1.0 - std::abs(std::fmod(sector, 2.0) - 1.0)) + Offset;
   switch (int(sector)) {
      case 0: return { high, middle, Offset };
      case 1: return { middle, high, Offset };
      case 2: return { Offset, high, middle };
      case 3: return { Offset, middle, high };
      case 4: return { middle, Offset, high };
      default: return { high, Offset, middle };
   }
}

inline bool to_hsl(triplet Components, CGM Mode, triplet &RGB)
{
   auto [h, s, l] = Components;
   if ((not finite_sample(h, Mode)) or (not unit_sample(s, Mode)) or (not unit_sample(l, Mode))) return false;
   const double chroma = 2.0 * std::min(l, 1.0 - l) * s;
   RGB = hue_sector(h, chroma, l - 0.5 * chroma);
   return true;
}

inline bool to_hsv(triplet Components, CGM Mode, triplet &RGB)
{
   auto [h, s, v] = Components;
   if ((not finite_sample(h, Mode)) or (not unit_sample(s, Mode)) or (not unit_sample(v, Mode))) return false;
   const double chroma = v * s;
   RGB = hue_sector(h, chroma, v - chroma);
   return true;
}

//********************************************************************************************************************
// Rec. 601 luma on encoded sRGB.  A neutral input has exactly its own luma.

constexpr double HSY_WR = 0.299, HSY_WG = 0.587, HSY_WB = 0.114;

inline double hsy_luma(double R, double G, double B)
{
   if ((R IS G) and (G IS B)) return R;
   return HSY_WR * R + HSY_WG * G + HSY_WB * B;
}

inline triplet encoded_hsy(const triplet &RGB)
{
   const auto [r, g, b] = RGB;
   const auto [minimum, maximum] = std::minmax({ r, g, b });
   if (minimum IS maximum) return { 0.0, 0.0, r };

   // Relative saturation measures how far the colour lies towards the first face of the RGB cube.
   const double y = hsy_luma(r, g, b);
   if ((y <= 0.0) or (y >= 1.0)) return { 0.0, 0.0, std::clamp(y, 0.0, 1.0) };
   const double s = std::max((y - minimum) / y, (maximum - y) / (1.0 - y));
   return { rgb_hue(RGB, maximum, maximum - minimum), std::clamp(s, 0.0, 1.0), y };
}

inline triplet from_hsy(uint8_t R, uint8_t G, uint8_t B)
{
   return encoded_hsy(from_rgb(R, G, B, false));
}

inline bool to_hsy(triplet Components, CGM Mode, triplet &RGB)
{
   auto [h, s, y] = Components;
   if ((not finite_sample(h, Mode)) or (not unit_sample(s, Mode)) or (not unit_sample(y, Mode))) return false;
   if ((s IS 0.0) or (y IS 0.0) or (y IS 1.0)) {
      RGB = { y, y, y };
      return true;
   }

   RGB = hue_sector(h, 1.0, 0.0);
   const double cusp = hsy_luma(RGB[0], RGB[1], RGB[2]);
   const double chroma = s * ((y <= cusp) ? y / cusp : (1.0 - y) / (1.0 - cusp));
   for (auto &c : RGB) c = std::clamp(y + chroma * (c - cusp), 0.0, 1.0);
   return true;
}

// Keep absolute chroma until a channel would leave gamut, then shorten the vector from neutral at the new luma.

inline triplet hsy_set_luma(double R, double G, double B, double TargetY)
{
   const double target = std::clamp(TargetY, 0.0, 1.0);
   const double y = hsy_luma(R, G, B);
   const auto [minimum, maximum] = std::minmax({ R, G, B });
   double scale = 1.0;
   if (y - minimum > target) scale = target / (y - minimum);
   else if (maximum - y > 1.0 - target) scale = (1.0 - target) / (maximum - y);

   triplet rgb = { R, G, B };
   for (auto &c : rgb) c = std::clamp(target + scale * (c - y), 0.0, 1.0);
   return rgb;
}

//********************************************************************************************************************
// CIE 1976 Lab uses XYZ normalised to the D65 2° white point of the sRGB primaries.

constexpr double WHITE_X = 0.3127 / 0.3290;
constexpr double WHITE_Z = 0.3583 / 0.3290;
constexpr double LAB_EPSILON = 216.0 / 24389.0;
constexpr double LAB_KAPPA = 24389.0 / 27.0;
constexpr double LAB_DELTA = 6.0 / 29.0;

inline double lab_curve(double Value)
{
   return (Value > LAB_EPSILON) ? std::cbrt(Value) : (LAB_KAPPA * Value + 16.0) / 116.0;
}

inline double inverse_lab_curve(double Value)
{
   return (Value > LAB_DELTA) ? Value * Value * Value : (116.0 * Value - 16.0) / LAB_KAPPA;
}

inline triplet linear_lab(const triplet &RGB)
{
   const auto [r, g, b] = RGB;

   // Each normalised XYZ component equals the linear grey level on the neutral axis.  Use that identity
   // directly so the chromatic components and black and white endpoints are exact.
   if ((r IS g) and (g IS b)) {
      if (r IS 1.0) return { 100.0, 0.0, 0.0 };
      const double lightness = (r <= LAB_EPSILON) ? LAB_KAPPA * r : 116.0 * lab_curve(r) - 16.0;
      return { lightness, 0.0, 0.0 };
   }

   const double x = 0.4123907992659593 * r + 0.3575843393838780 * g + 0.1804807884018343 * b;
   const double y = 0.2126390058715102 * r + 0.7151686787677560 * g + 0.0721923153607337 * b;
   const double z = 0.0193308187155918 * r + 0.1191947797946260 * g + 0.9505321522496607 * b;
   const double fx = lab_curve(x / WHITE_X), fy = lab_curve(y), fz = lab_curve(z / WHITE_Z);
   return { 116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz) };
}

inline triplet from_lab(uint8_t R, uint8_t G, uint8_t B)
{
   return linear_lab(from_rgb(R, G, B, true));
}

inline bool to_lab(triplet Components, CGM Mode, triplet &RGB)
{
   for (auto &component : Components) {
      if (not finite_sample(component, Mode)) return false;
   }

   const auto [l, a, b] = Components;
   const double fy = (l + 16.0) / 116.0;
   const double y = inverse_lab_curve(fy);
   if ((a IS 0.0) and (b IS 0.0)) return to_rgb({ y, y, y }, true, Mode, RGB);

   const double x = WHITE_X * inverse_lab_curve(fy + a / 500.0);
   const double z = WHITE_Z * inverse_lab_curve(fy - b / 200.0);
   return to_rgb({
        3.2409699419045226 * x - 1.5373831775700939 * y - 0.4986107602930034 * z,
       -0.9692436362808796 * x + 1.8759675015077204 * y + 0.0415550574071756 * z,
        0.0556300796969936 * x - 0.2039769588889765 * y + 1.0569715142428784 * z
      }, true, Mode, RGB);
}

} // namespace channel_colour
