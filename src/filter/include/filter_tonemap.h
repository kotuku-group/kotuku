// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <kotuku/modules/filter.h>
#include "../../link/linear_rgb.h"

namespace tone_map {

using rgb = std::array<double, 3>;
using rgba = std::array<float, 4>;

// The display and inter-effect bitmap paths share the same 16-bit linear to sRGB lookup.

inline uint8_t encode(float Linear)
{
   return glLinearRGB.invert16(uint16_t(std::clamp(Linear, 0.0f, 1.0f) * 65535.0f + 0.5f));
}

// Krzysztof Narkowicz's per-channel ACES filmic fit.

inline double aces(double X)
{
   return X * (2.51 * X + 0.03) / (X * (2.43 * X + 0.59) + 0.14);
}

// AgX base look for linear sRGB.  The polynomial approximates the contrast curve in log2 space.
// Use differences for the inset and inverse matrices so that neutral inputs stay exactly neutral.

inline double agx_contrast(double Value)
{
   constexpr double min_ev = -12.47393, range = 16.5;
   if (Value <= 0) return 0;
   const double x = std::clamp((std::log2(Value) - min_ev) / range, 0.0, 1.0);
   return std::max(0.0, (((((15.5 * x - 40.14) * x + 31.96) * x - 6.868) * x + 0.4298) * x + 0.1191) * x - 0.00232);
}

inline rgb agx(const rgb &Colour)
{
   const auto [r, g, b] = Colour;
   const auto x = agx_contrast(r + 0.07843360 * (g - r) + 0.07922375 * (b - r));
   const auto y = agx_contrast(g + 0.04232824 * (r - g) + 0.07916613 * (b - g));
   const auto z = agx_contrast(b + 0.04237565 * (r - b) + 0.07843360 * (g - b));
   auto linear = [](double Value) { return std::pow(std::max(Value, 0.0), 2.2); };
   return {
      linear(x - 0.09803317 * (y - x) - 0.09904083 * (z - x)),
      linear(y - 0.05290349 * (x - y) - 0.09895080 * (z - y)),
      linear(z - 0.05297756 * (x - z) - 0.09803317 * (y - z))
   };
}

// Khronos PBR Neutral shoulder, without the black-level offset.  The linear section preserves material
// colours up to 0.8.  Above it, scale all channels together and move saturated highlights towards white.

inline rgb pbr_neutral(rgb Colour)
{
   constexpr double start = 0.8, d = 1 - start;
   const double peak = std::max({ Colour[0], Colour[1], Colour[2] });
   if (peak <= start) return Colour;
   const double mapped = 1 - d * d / (peak - start + d);
   const double saturation = 1 / (1 + 0.15 * (peak - mapped));
   for (auto &c : Colour) c = std::lerp(mapped, c * (mapped / peak), saturation);
   return Colour;
}

struct transform {
   TMO Operator;
   double Gain;
   double WhitePoint;

   // Beyond this range all non-zero float inputs already saturate or round to zero.  Bound the gain
   // so even the squared terms of the ACES fit stay finite at the limits of the exposure field.
   transform(TMO Operator, double Exposure, double WhitePoint) :
      Operator(Operator), Gain(std::exp2(std::clamp(Exposure, -256.0, 256.0))), WhitePoint(WhitePoint) {}

   rgba operator()(float Red, float Green, float Blue, float Alpha) const {
      if ((not std::isfinite(Alpha)) or (Alpha <= 0)) return {};
      auto expose = [this](float C) { return (std::isfinite(C) and (C > 0)) ? C * Gain : 0.0; };
      rgb colour = { expose(Red), expose(Green), expose(Blue) };
      switch (Operator) {
         case TMO::CLAMP: break;
         case TMO::REINHARD: {
            const double l = 0.2126 * colour[0] + 0.7152 * colour[1] + 0.0722 * colour[2];
            const double scale = (WhitePoint > 0 ? 1 + (l / WhitePoint) / WhitePoint : 1) / (1 + l);
            for (auto &c : colour) if (c > 0) c *= scale;
            break;
         }
         case TMO::ACES:
            for (auto &c : colour) c = aces(c);
            break;
         case TMO::AGX: colour = agx(colour); break;
         case TMO::PBR_NEUTRAL: colour = pbr_neutral(colour); break;
      }
      auto unit = [](double C) { return float(std::clamp(C, 0.0, 1.0)); };
      return { unit(colour[0]), unit(colour[1]), unit(colour[2]), std::min(Alpha, 1.0f) };
   }
};

} // namespace tone_map
