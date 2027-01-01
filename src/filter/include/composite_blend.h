// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Standalone compositing of straight RGBA in the active working colour space.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include "../../link/srgb_transfer.h"

#ifndef IS
#define IS ==
#endif

namespace composite_blend {

// Kernel selectors are independent of the filter object API.
enum class OP {
   OVER, IN, OUT, ATOP, XOR, ARITHMETIC, SCREEN, MULTIPLY, LIGHTEN, DARKEN, INVERT_RGB, INVERT, CONTRAST, DODGE,
   BURN, HARD_LIGHT, SOFT_LIGHT, DIFFERENCE, EXCLUSION, PLUS, MINUS, OVERLAY,
   LINEAR_BURN, LINEAR_DODGE, VIVID_LIGHT, LINEAR_LIGHT, PIN_LIGHT, HUE, SATURATION, COLOUR, LUMINOSITY,
   HARD_MIX, DIVIDE, DARKER_COLOUR, LIGHTER_COLOUR, CLEAR, COPY, DEST, DEST_OVER, DEST_IN, DEST_OUT, DEST_ATOP
};

enum class CAM { STANDARD, PRESERVE_MIX, PRESERVE_INPUT, OPAQUE };

struct rgba {
   float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
};

struct arithmetic_coefficients {
   double k1 = 0.0, k2 = 0.0, k3 = 0.0, k4 = 0.0;

   double apply(double Src, double Mix) const noexcept
   {
      return k1 * Src * Mix + k2 * Src + k3 * Mix + k4;
   }
};

inline constexpr auto glSRGBDecode = [] {
   std::array<float, 256> table{};
   for (unsigned i=0; i < table.size(); ++i) table[i] = float(i) / 255.0f;
   return table;
}();

inline const auto glLinearDecode = [] {
   std::array<float, 256> table{};
   for (unsigned i=0; i < table.size(); ++i) table[i] = float(srgb_transfer::to_linear(double(i) / 255.0));
   return table;
}();

template<bool Linear>
inline float decode(uint8_t Value) noexcept
{
   if constexpr (Linear) return glLinearDecode[Value];
   else return glSRGBDecode[Value];
}

template<bool Linear>
inline uint8_t encode(float Value) noexcept
{
   // Widen before adding the half so the float just below 0.5 rounds down.
   const float bounded = std::clamp(Value, 0.0f, 1.0f);
   if constexpr (Linear) {
      static const auto table = [] {
         std::array<uint8_t, 4096> bytes{};
         for (unsigned i=0; i < bytes.size(); ++i) bytes[i] = srgb_transfer::encode_linear_bucket(i);
         return bytes;
      }();
      return table[uint16_t(double(bounded * 65535.0f) + 0.5) >> 4];
   }
   else return uint8_t(double(bounded * 255.0f) + 0.5);
}

// W3C Compositing and Blending Level 1 §10.2 uses these coefficients in the active RGB space.

inline float lum(float R, float G, float B) noexcept
{
   return 0.30f * R + 0.59f * G + 0.11f * B;
}

inline void clip_colour(float &R, float &G, float &B) noexcept
{
   const float lightness = lum(R, G, B);
   const auto [low, high] = std::minmax({ R, G, B });

   if ((low < 0.0f) and (lightness > low)) {
      const float scale = lightness / (lightness - low);
      R = lightness + (R - lightness) * scale;
      G = lightness + (G - lightness) * scale;
      B = lightness + (B - lightness) * scale;
   }
   if ((high > 1.0f) and (high > lightness)) {
      const float scale = (1.0f - lightness) / (high - lightness);
      R = lightness + (R - lightness) * scale;
      G = lightness + (G - lightness) * scale;
      B = lightness + (B - lightness) * scale;
   }
   R = std::clamp(R, 0.0f, 1.0f);
   G = std::clamp(G, 0.0f, 1.0f);
   B = std::clamp(B, 0.0f, 1.0f);
}

inline void set_lum(float &R, float &G, float &B, float L) noexcept
{
   const float delta = L - lum(R, G, B);
   R += delta;
   G += delta;
   B += delta;
   clip_colour(R, G, B);
}

inline float sat(float R, float G, float B) noexcept
{
   const auto [low, high] = std::minmax({ R, G, B });
   return high - low;
}

inline void set_sat(float &R, float &G, float &B, float S) noexcept
{
   const auto [low, high] = std::minmax({ R, G, B });
   if (high > low) {
      const float range = high - low;
      R = ((R - low) / range) * S;
      G = ((G - low) / range) * S;
      B = ((B - low) / range) * S;
   }
   else R = G = B = 0.0f;
}

namespace detail {

template<OP> inline constexpr bool glUnsupportedOperator = false;

} // namespace detail

// Clamp controls the modes whose image output is bounded but whose height counterpart keeps the signed range.
template<OP Op, bool Clamp = true, typename Float>
inline Float blend_channel(Float Cb, Float Cs) noexcept
{
   using enum OP;
   constexpr Float zero = 0, half = 0.5, one = 1, two = 2;

   if constexpr (Op IS MULTIPLY) return Cb * Cs;
   else if constexpr (Op IS SCREEN) return Cb + Cs - Cb * Cs;
   else if constexpr (Op IS DARKEN) return std::min(Cb, Cs);
   else if constexpr (Op IS LIGHTEN) return std::max(Cb, Cs);
   else if constexpr (Op IS OVERLAY) return blend_channel<HARD_LIGHT, Clamp>(Cs, Cb);
   else if constexpr (Op IS HARD_LIGHT) {
      return (Cs <= half) ? (two * Cb * Cs) : (one - two * (one - Cb) * (one - Cs));
   }
   else if constexpr (Op IS SOFT_LIGHT) {
      if (Cs <= half) return Cb - (one - two * Cs) * Cb * (one - Cb);
      const Float d = (Cb <= Float(0.25)) ? (((Float(16) * Cb - Float(12)) * Cb + Float(4)) * Cb) : std::sqrt(Cb);
      return Cb + (two * Cs - one) * (d - Cb);
   }
   else if constexpr (Op IS DODGE) {
      if (Cb <= zero) return zero;
      if (Cs >= one) return one;
      return std::min(one, Cb / (one - Cs));
   }
   else if constexpr (Op IS BURN) {
      if (Cb >= one) return one;
      if (Cs <= zero) return zero;
      return one - std::min(one, (one - Cb) / Cs);
   }
   else if constexpr (Op IS DIFFERENCE) return std::abs(Cb - Cs);
   else if constexpr (Op IS EXCLUSION) return Cb + Cs - two * Cb * Cs;
   else if constexpr (Op IS LINEAR_BURN) {
      const Float result = Cb + Cs - one;
      if constexpr (Clamp) return std::max(zero, result);
      else return result;
   }
   else if constexpr (Op IS LINEAR_DODGE) {
      const Float result = Cb + Cs;
      if constexpr (Clamp) return std::min(one, result);
      else return result;
   }
   else if constexpr (Op IS VIVID_LIGHT) {
      return (Cs <= half) ? blend_channel<BURN>(Cb, two * Cs) : blend_channel<DODGE>(Cb, two * Cs - one);
   }
   else if constexpr (Op IS LINEAR_LIGHT) {
      const Float result = Cb + two * Cs - one;
      if constexpr (Clamp) return std::clamp(result, zero, one);
      else return result;
   }
   else if constexpr (Op IS PIN_LIGHT) {
      return (Cs < half) ? std::min(Cb, two * Cs) : std::max(Cb, two * Cs - one);
   }
   else if constexpr (Op IS HARD_MIX) return (Cb + Cs >= one) ? one : zero;
   else if constexpr (Op IS DIVIDE) {
      if (Cb <= zero) return zero;
      if (Cs <= zero) return one;
      if constexpr (Clamp) return std::min(one, Cb / Cs);
      else return Cb / Cs;
   }
   else if constexpr (Op IS MINUS) return std::max(zero, Cb - Cs);
   else if constexpr (Op IS CONTRAST) return half + two * (Cb - half) * (Cs - half);
   else if constexpr (Op IS INVERT) return one - Cb;
   else if constexpr (Op IS INVERT_RGB) return (one - Cb) * Cs;
   else static_assert(detail::glUnsupportedOperator<Op>, "Operator has no channel blend");
}

template<OP Op>
inline void blend_non_separable(float CbR, float CbG, float CbB, float CsR, float CsG, float CsB,
   float &OutR, float &OutG, float &OutB) noexcept
{
   using enum OP;
   const float backdrop_lum = lum(CbR, CbG, CbB);
   const float source_lum = lum(CsR, CsG, CsB);
   if constexpr (Op IS HUE) {
      set_sat(CsR, CsG, CsB, sat(CbR, CbG, CbB));
      set_lum(CsR, CsG, CsB, backdrop_lum);
   }
   else if constexpr (Op IS SATURATION) {
      set_sat(CbR, CbG, CbB, sat(CsR, CsG, CsB));
      set_lum(CbR, CbG, CbB, backdrop_lum);
   }
   else if constexpr (Op IS COLOUR) set_lum(CsR, CsG, CsB, backdrop_lum);
   else if constexpr (Op IS LUMINOSITY) set_lum(CbR, CbG, CbB, source_lum);
   else static_assert((Op IS DARKER_COLOUR) or (Op IS LIGHTER_COLOUR));

   const bool use_source = (Op IS HUE) or (Op IS COLOUR) or
      ((Op IS DARKER_COLOUR) and (source_lum < backdrop_lum)) or
      ((Op IS LIGHTER_COLOUR) and (source_lum > backdrop_lum));
   OutR = use_source ? CsR : CbR;
   OutG = use_source ? CsG : CbG;
   OutB = use_source ? CsB : CbB;
}

namespace detail {

template<OP Op>
inline constexpr bool porter_duff = ((Op >= OP::OVER) and (Op <= OP::XOR)) or
   ((Op >= OP::CLEAR) and (Op <= OP::DEST_ATOP));

template<OP Op>
inline constexpr bool non_separable = ((Op >= OP::HUE) and (Op <= OP::LUMINOSITY)) or
   (Op IS OP::DARKER_COLOUR) or (Op IS OP::LIGHTER_COLOUR);

template<OP Op, typename Float>
inline std::pair<Float, Float> porter_duff_factors(Float As, Float Ab) noexcept
{
   using enum OP;
   if constexpr (Op IS CLEAR)          return { 0, 0 };
   else if constexpr (Op IS COPY)      return { 1, 0 };
   else if constexpr (Op IS DEST)      return { 0, 1 };
   else if constexpr (Op IS OVER)      return { 1, 1 - As };
   else if constexpr (Op IS DEST_OVER) return { 1 - Ab, 1 };
   else if constexpr (Op IS IN)        return { Ab, 0 };
   else if constexpr (Op IS DEST_IN)   return { 0, As };
   else if constexpr (Op IS OUT)       return { 1 - Ab, 0 };
   else if constexpr (Op IS DEST_OUT)  return { 0, 1 - As };
   else if constexpr (Op IS ATOP)      return { Ab, 1 - As };
   else if constexpr (Op IS DEST_ATOP) return { 1 - Ab, As };
   else if constexpr (Op IS XOR)       return { 1 - Ab, 1 - As };
}

template<bool HDR = false>
inline rgba straight(double R, double G, double B, double Alpha) noexcept
{
   const float alpha = float(Alpha);
   if (alpha <= 0.0f) return {};
   if constexpr (HDR) return { float(R / Alpha), float(G / Alpha), float(B / Alpha), alpha };
   return { float(std::clamp(R / Alpha, 0.0, 1.0)), float(std::clamp(G / Alpha, 0.0, 1.0)),
      float(std::clamp(B / Alpha, 0.0, 1.0)), alpha };
}

inline rgba weighted_mix(const rgba &Src, const rgba &Mix, float SrcWeight, float MixWeight, float Alpha) noexcept
{
   if (Alpha <= 0.0f) return {};
   if (SrcWeight <= 0.0f) return { Mix.r, Mix.g, Mix.b, Alpha };
   if (MixWeight <= 0.0f) return { Src.r, Src.g, Src.b, Alpha };
   const float weight = SrcWeight / (SrcWeight + MixWeight);
   return { std::lerp(Mix.r, Src.r, weight), std::lerp(Mix.g, Src.g, weight),
      std::lerp(Mix.b, Src.b, weight), Alpha };
}

template<OP Op>
inline rgba blend_colour(const rgba &Src, const rgba &Mix) noexcept
{
   if constexpr (non_separable<Op>) {
      rgba blended;
      blend_non_separable<Op>(Mix.r, Mix.g, Mix.b, Src.r, Src.g, Src.b, blended.r, blended.g, blended.b);
      return blended;
   }
   else return { blend_channel<Op>(Mix.r, Src.r), blend_channel<Op>(Mix.g, Src.g), blend_channel<Op>(Mix.b, Src.b) };
}

} // namespace detail

// Source-over colour blending for a premultiplied working buffer, such as a ScatterFX band.  Only the
// overlapping contribution uses straight colours.  The rest of each pixel stays premultiplied.

template<OP Op>
inline void blend_over_premultiplied(float *Dest, const float *Src) noexcept
{
   const float as = Src[3], ab = Dest[3];
   if (as <= 0.0f) return;
   if (ab <= 0.0f) {
      std::copy_n(Src, 4, Dest);
      return;
   }

   const auto unpremultiply = [](const float *Pixel, float Alpha) {
      // A double reciprocal stays finite even when the float alpha is subnormal.
      const double inverse = 1.0 / Alpha;
      const auto channel = [&](int Index) { return std::clamp(float(Pixel[Index] * inverse), 0.0f, 1.0f); };
      return rgba { channel(0), channel(1), channel(2), Alpha };
   };
   const auto blended = detail::blend_colour<Op>(unpremultiply(Src, as), unpremultiply(Dest, ab));
   const float inverse_s = 1.0f - as, inverse_b = 1.0f - ab, overlap = as * ab;
   const float rgb[] = { blended.r, blended.g, blended.b };
   for (int c=0; c < 3; c++) Dest[c] = (inverse_s * Dest[c]) + (inverse_b * Src[c]) + (overlap * rgb[c]);
   Dest[3] = as + ab - overlap;
}

template<OP Op>
inline constexpr bool alpha_mode_supported = (not detail::porter_duff<Op>) and (Op != OP::PLUS) and
   (Op != OP::ARITHMETIC);

// The arithmetic coefficients are used only by ARITHMETIC.  Alpha policies apply to colour blend modes.
template<OP Op, CAM AlphaMode = CAM::STANDARD, bool HDR = false>
inline rgba evaluate(const rgba &Src, const rgba &Mix, const arithmetic_coefficients &K = {}) noexcept
{
   using enum OP;
   constexpr bool standard = AlphaMode IS CAM::STANDARD;
   const float as = Src.a, ab = Mix.a;

   if constexpr (detail::porter_duff<Op>) {
      static_assert(standard);
      if constexpr (Op IS ATOP) return detail::weighted_mix(Src, Mix, as, 1.0f - as, ab);
      else if constexpr (Op IS DEST_ATOP) return detail::weighted_mix(Src, Mix, 1.0f - ab, ab, as);
      else {
         const auto [fs, fb] = detail::porter_duff_factors<Op>(as, ab);
         const float src_weight = as * fs, mix_weight = ab * fb;
         return detail::weighted_mix(Src, Mix, src_weight, mix_weight, src_weight + mix_weight);
      }
   }
   else if constexpr (Op IS PLUS) {
      static_assert(standard);
      const auto add = [&](float Cs, float Cb) { return Cs * double(as) + Cb * double(ab); };
      return detail::straight<HDR>(add(Src.r, Mix.r), add(Src.g, Mix.g), add(Src.b, Mix.b),
         std::min(1.0, double(as) + ab));
   }
   else if constexpr (Op IS ARITHMETIC) {
      static_assert(standard);
      const auto arithmetic = [&](float Cs, float Cb) { return K.apply(Cs * double(as), Cb * double(ab)); };
      return detail::straight<HDR>(arithmetic(Src.r, Mix.r), arithmetic(Src.g, Mix.g), arithmetic(Src.b, Mix.b),
         std::clamp(K.apply(as, ab), 0.0, 1.0));
   }
   else if constexpr (standard and (Op IS MINUS)) {
      const auto subtract = [&](float Cs, float Cb) { return Cb * double(ab) - Cs * double(as); };
      return detail::straight<HDR>(subtract(Src.r, Mix.r), subtract(Src.g, Mix.g), subtract(Src.b, Mix.b),
         as + double(ab) * (1.0 - as));
   }
   else {
      rgba blended;
      if constexpr (HDR and (Op IS MINUS)) blended = { Mix.r - Src.r, Mix.g - Src.g, Mix.b - Src.b };
      else blended = detail::blend_colour<Op>(Src, Mix);
      if constexpr (AlphaMode IS CAM::OPAQUE) return { blended.r, blended.g, blended.b, 1.0f };
      else if constexpr (AlphaMode IS CAM::PRESERVE_MIX) return detail::weighted_mix(blended, Mix, as, 1.0f - as, ab);
      else if constexpr (AlphaMode IS CAM::PRESERVE_INPUT) {
         return detail::weighted_mix(blended, Src, ab, 1.0f - ab, as);
      }
      else if constexpr (Op IS CONTRAST) {
         // Legacy contrast scales the backdrop's distance from mid-grey by the source's signed strength.
         return detail::weighted_mix(blended, { 0.5f, 0.5f, 0.5f, ab }, as, 1.0f - as, ab);
      }
      else {
         const float alpha = as + ab * (1.0f - as);
         const rgba mixed = detail::weighted_mix(blended, Mix, as, 1.0f - as, ab);
         // The legacy invert modes use source alpha as a mask.  Source-only areas contribute black.
         if constexpr ((Op IS INVERT) or (Op IS INVERT_RGB)) {
            return detail::weighted_mix({}, mixed, as * (1.0f - ab), ab, alpha);
         }
         else return detail::weighted_mix(Src, mixed, as * (1.0f - ab), ab, alpha);
      }
   }
}

// Interpolate premultiplied colour and alpha, then return straight colour.

inline rgba apply_amount(const rgba &Mix, const rgba &Result, float Amount) noexcept
{
   if (Amount <= 0.0f) return (Mix.a > 0.0f) ? Mix : rgba{};
   if (Amount >= 1.0f) return (Result.a > 0.0f) ? Result : rgba{};
   const float mix_weight = Mix.a * (1.0f - Amount), result_weight = Result.a * Amount;
   return detail::weighted_mix(Result, Mix, result_weight, mix_weight, mix_weight + result_weight);
}

template<OP Op>
inline constexpr bool height_supported = (not detail::non_separable<Op>) and
   (Op != OP::INVERT) and (Op != OP::INVERT_RGB) and (Op != OP::CONTRAST);

// Height inputs are signed and unbounded.  Keep double intermediates for large float samples.

template<OP Op> requires height_supported<Op>
inline double evaluate_height(double Src, double Mix, const arithmetic_coefficients &K = {}) noexcept
{
   using enum OP;
   if constexpr (Op IS ARITHMETIC) return K.apply(Src, Mix);
   else if constexpr (Op IS CLEAR) return 0.0;
   else if constexpr ((Op IS COPY) or (Op IS DEST_ATOP)) return Src;
   else if constexpr ((Op IS DEST) or (Op IS ATOP)) return Mix;
   else if constexpr (detail::porter_duff<Op>) {
      const auto [fs, fb] = detail::porter_duff_factors<Op>(Src, Mix);
      return fs * Src + fb * Mix;
   }
   else if constexpr (Op IS PLUS) return Src + Mix;
   else if constexpr (Op IS MINUS) return Mix - Src;
   else if constexpr ((Op IS SOFT_LIGHT) or (Op IS DODGE) or (Op IS BURN) or (Op IS VIVID_LIGHT)) {
      return blend_channel<Op>(std::clamp(Mix, 0.0, 1.0), std::clamp(Src, 0.0, 1.0));
   }
   else return blend_channel<Op, false>(Mix, Src);
}

} // namespace composite_blend
