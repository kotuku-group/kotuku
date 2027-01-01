// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Pointwise adjustments on straight encoded sRGB or scalar filter samples.

#pragma once

#include "channel_colour.h"

namespace colour_grade {

using channel_colour::triplet;

struct params {
   double Hue = 0.0, Saturation = 0.0, Lightness = 0.0;
   double Brightness = 0.0, Contrast = 0.0, Gamma = 1.0;
   double BlackPoint = 0.0, WhitePoint = 1.0, OutputBlack = 0.0, OutputWhite = 1.0;
   PCM PreserveColour = PCM::NONE;
   GCM ColourModel = GCM::HSL;
   double Exposure = 0.0;

   bool levels() const {
      return (BlackPoint != 0.0) or (WhitePoint != 1.0) or (Gamma != 1.0);
   }

   bool tonal() const {
      return (Exposure != 0.0) or levels() or (OutputBlack != 0.0) or (OutputWhite != 1.0) or
         (Brightness != 0.0) or (Contrast != 0.0);
   }

   bool chromatic() const {
      return (Hue != 0.0) or (Saturation != 0.0) or (Lightness != 0.0);
   }
};

//********************************************************************************************************************

inline double eval_tonal(double Value, const params &P, bool ClampUnit, bool HDR = false)
{
   // A flat slope discards the levels result, which can overflow when extrapolating scalar samples.
   if (P.Contrast IS -1.0) {
      const double flat = 0.5 + P.Brightness;
      return ClampUnit ? std::clamp(flat, 0.0, 1.0) : flat;
   }

   if ((P.Exposure != 0) and (Value != 0)) Value *= std::exp2(P.Exposure);
   if (P.levels()) {
      if (P.WhitePoint <= P.BlackPoint) Value = (Value > P.BlackPoint) ? 1.0 : 0.0;
      else if ((not HDR) and (Value <= P.BlackPoint)) Value = 0.0;
      else if ((not HDR) and (Value >= P.WhitePoint)) Value = 1.0;
      else {
         const double span = P.WhitePoint - P.BlackPoint;
         Value = std::isfinite(span) ? (Value - P.BlackPoint) / span :
            (Value * 0.5 - P.BlackPoint * 0.5) / (P.WhitePoint * 0.5 - P.BlackPoint * 0.5);
      }
      if (P.Gamma != 1.0) Value = std::copysign(std::pow(std::abs(Value), 1.0 / P.Gamma), Value);
   }
   else if (ClampUnit) Value = std::clamp(Value, 0.0, 1.0);

   if ((P.OutputBlack != 0.0) or (P.OutputWhite != 1.0)) Value = std::lerp(P.OutputBlack, P.OutputWhite, Value);
   if (P.Contrast != 0.0) Value = (Value - 0.5) * (1.0 + P.Contrast) + 0.5;
   Value += P.Brightness;
   return ClampUnit ? std::clamp(Value, 0.0, 1.0) : Value;
}

inline float grade_scalar(float Sample, const params &P)
{
   if ((not std::isfinite(Sample)) or (not P.tonal())) return Sample;
   return float(eval_tonal(Sample, P, false));
}

inline double grade_channel(double Value, const params &P, bool Linear)
{
   if (Linear) Value = channel_colour::srgb_to_linear(Value);
   Value = eval_tonal(Value, P, true);
   return Linear ? channel_colour::linear_to_srgb(Value) : Value;
}

inline uint8_t quantise(double Value)
{
   return uint8_t(std::lround(255.0 * std::clamp(Value, 0.0, 1.0)));
}

inline void build_tonal_lut(const params &P, bool Linear, std::array<uint8_t, 256> &LUT)
{
   for (size_t i = 0; i < LUT.size(); i++) LUT[i] = quantise(grade_channel(i / 255.0, P, Linear));
}

//********************************************************************************************************************

inline triplet grade_rgb(double R, double G, double B, const params &P, bool Linear)
{
   using namespace channel_colour;
   triplet rgb = { R, G, B };
   if (P.tonal()) {
      if (P.PreserveColour IS PCM::HSY) {
         rgb = hsy_set_luma(R, G, B, eval_tonal(hsy_luma(R, G, B), P, true));
      }
      else if (P.PreserveColour IS PCM::LUMINANCE) {
         for (auto &c : rgb) c = srgb_to_linear(c);
         const double y = 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2];
         const double mapped = eval_tonal(y, P, true);
         if (y > 0.0) {
            const double gain = std::min(mapped / y, 1.0 / std::ranges::max(rgb));
            for (auto &c : rgb) c = linear_to_srgb(c * gain);
         }
         else rgb.fill(linear_to_srgb(mapped));
      }
      else for (auto &c : rgb) c = grade_channel(c, P, Linear);
   }

   if (P.chromatic()) {
      const bool hsy = P.ColourModel IS GCM::HSY;
      auto components = hsy ? encoded_hsy(rgb) : encoded_hsl(rgb);
      components[0] += wrap_hue(P.Hue);
      components[1] = std::min(1.0, components[1] * (1.0 + P.Saturation));
      const auto adjust = [&](double C) {
         return P.Lightness > 0.0 ? C + P.Lightness * (1.0 - C) : C * (1.0 + P.Lightness);
      };

      if (hsy) {
         components[2] = adjust(components[2]);
         to_hsy(components, CGM::CLIP, rgb);
      }
      else {
         to_hsl(components, CGM::CLIP, rgb);
         for (auto &c : rgb) c = adjust(c);
      }
   }
   return rgb;
}

// HDR levels extrapolate at both ends.  Hue rotates linear chroma, and saturation scales it around
// the selected model's neutral axis without constraining the colour to the display gamut.

inline triplet grade_hdr(triplet RGB, const params &P)
{
   using namespace channel_colour;
   auto tonal = [&](double V) { return eval_tonal(V, P, false, true); };
   if (P.tonal()) {
      if (P.PreserveColour IS PCM::LUMINANCE) {
         const double y = 0.2126 * RGB[0] + 0.7152 * RGB[1] + 0.0722 * RGB[2];
         const double mapped = tonal(y);
         if (y != 0) for (auto &c : RGB) c *= mapped / y;
         else RGB.fill(mapped);
      }
      else if (P.PreserveColour IS PCM::HSY) {
         const double y = hsy_luma(RGB[0], RGB[1], RGB[2]);
         const double delta = tonal(y) - y;
         for (auto &c : RGB) c += delta;
      }
      else for (auto &c : RGB) c = tonal(c);
   }
   if (not P.chromatic()) return RGB;
   for (auto &c : RGB) if (not std::isfinite(c)) c = 0;
   const auto [low, high] = std::minmax({ RGB[0], RGB[1], RGB[2] });
   const double chroma = high - low;
   const bool hsy = P.ColourModel IS GCM::HSY;
   const double pivot = hsy ? hsy_luma(RGB[0], RGB[1], RGB[2]) : (low + high) * 0.5;
   if ((P.Hue != 0) and (chroma > 0)) {
      RGB = hue_sector(rgb_hue(RGB, high, chroma) + wrap_hue(P.Hue), chroma, low);
   }
   const double centre = hsy ? hsy_luma(RGB[0], RGB[1], RGB[2]) : pivot;
   for (auto &c : RGB) {
      c = pivot + (c - centre) * (1.0 + P.Saturation);
      c += P.Lightness * ((P.Lightness > 0) ? 1.0 - c : c);
   }
   return RGB;
}

} // namespace colour_grade
