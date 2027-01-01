// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include "../../link/simd_avx2.h"
#include "filter.h"
#include "composite_blend.h"
#include "filter_simd.h"

namespace composite_blend {

// Numerical masks on the output grid need no coordinate conversion or edge addressing.

inline bool aligned_mask(const filter_map_view &Mask, int X, int Y, const TClipRectangle<int> &Valid)
{
   const auto &src = Mask.Source;
   return src.Data and (src.Format IS filter_surface_format::SCALAR_F32) and (src.OriginX IS X) and
      (src.OriginY IS Y) and (src.Valid.as_array() IS Valid.as_array()) and
      (Mask.Contract.Interpolation IS filter_interpolation::NEAREST);
}

inline float mask_value(float Value)
{
   return std::isfinite(Value) ? std::clamp(Value, 0.0f, 1.0f) : 0.0f;
}

#ifdef KOTUKU_SSE42

// Four straight sRGB pixels per vector, with alpha in the high byte.  The first three channels are interchangeable
// for these separable operators.  Keep the same rounding points as evaluate() and apply_amount().

inline __m128 mix_channels(__m128 A, __m128 B, __m128 Weight)
{
   const auto zero = _mm_setzero_ps(), one = _mm_set1_ps(1);
   const auto difference = _mm_sub_ps(B, A);
#if defined(_MSC_VER) and !defined(__clang__) and defined(KOTUKU_AVX2)
   auto value = _mm_fmadd_ps(Weight, difference, A);
#else
   auto value = _mm_add_ps(A, _mm_mul_ps(Weight, difference));
#endif
   // std::lerp uses the weighted sum when an endpoint is zero.
   value = _mm_blendv_ps(value, _mm_mul_ps(A, _mm_sub_ps(one, Weight)), _mm_cmpeq_ps(B, zero));
   return _mm_blendv_ps(value, B, _mm_cmpeq_ps(Weight, one));
}

inline __m128 ratio(__m128 A, __m128 Sum)
{
   return _mm_div_ps(A, _mm_blendv_ps(Sum, _mm_set1_ps(1), _mm_cmpeq_ps(Sum, _mm_setzero_ps())));
}

inline __m128i encode_four(__m128 Value)
{
   const auto scaled = _mm_mul_ps(_mm_min_ps(Value, _mm_set1_ps(1)), _mm_set1_ps(255));
   const auto rounded = _mm_cvttps_epi32(_mm_add_ps(scaled, _mm_set1_ps(0.5f)));
   return _mm_and_si128(rounded, _mm_castps_si128(_mm_cmpge_ps(scaled, _mm_set1_ps(0.5f))));
}

template<int Shift>
inline __m128 decode_four(__m128i Pixels)
{
   const auto bytes = _mm_and_si128(_mm_srli_epi32(Pixels, Shift), _mm_set1_epi32(255));
   return _mm_div_ps(_mm_cvtepi32_ps(bytes), _mm_set1_ps(255));
}

// PLUS accumulates premultiplied channels and divides in double precision.

inline __m128 plus_four(__m128 S, __m128 B, __m128 As, __m128 Ab)
{
   auto pair = [](__m128d X, __m128d Y, __m128d AX, __m128d AY) {
      auto alpha = _mm_min_pd(_mm_set1_pd(1), _mm_add_pd(AX, AY));
      alpha = _mm_blendv_pd(alpha, _mm_set1_pd(1), _mm_cmpeq_pd(alpha, _mm_setzero_pd()));
      const auto sum = _mm_add_pd(_mm_mul_pd(X, AX), _mm_mul_pd(Y, AY));
      return _mm_cvtpd_ps(_mm_min_pd(_mm_set1_pd(1), _mm_div_pd(sum, alpha)));
   };
   auto high = [](__m128 V) { return _mm_cvtps_pd(_mm_movehl_ps(V, V)); };
   const auto lo = pair(_mm_cvtps_pd(S), _mm_cvtps_pd(B), _mm_cvtps_pd(As), _mm_cvtps_pd(Ab));
   return _mm_movelh_ps(lo, pair(high(S), high(B), high(As), high(Ab)));
}

template<OP Op>
inline void composite_row(uint8_t *Dest, const uint8_t *Src, const uint8_t *Mix, const float *Mask,
   float Amount, int Width)
{
   const auto one = _mm_set1_ps(1), zero = _mm_setzero_ps();
   for (int x = 0; x + 4 <= Width; x += 4) {
      const auto src = _mm_loadu_si128((const __m128i *)(Src + 4 * x));
      const auto mix = _mm_loadu_si128((const __m128i *)(Mix + 4 * x));
      auto dest = (__m128i *)(Dest + 4 * x);
      auto strength = _mm_set1_ps(Amount);
      if (Mask) {
         auto v = _mm_loadu_ps(Mask + x);
         v = _mm_and_ps(v, _mm_cmple_ps(v, _mm_set1_ps(std::numeric_limits<float>::max())));
         strength = _mm_mul_ps(strength, _mm_min_ps(one, _mm_max_ps(zero, v)));
      }
      const bool empty = (Op != OP::COPY) and _mm_testz_si128(src, _mm_set1_epi32(int(0xff000000)));
      if (empty or (_mm_movemask_ps(_mm_cmpeq_ps(strength, zero)) IS 15)) {
         _mm_storeu_si128(dest, _mm_andnot_si128(_mm_cmpeq_epi32(_mm_srli_epi32(mix, 24), _mm_setzero_si128()), mix));
         continue;
      }

      const bool opaque = _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_srli_epi32(_mm_and_si128(src, mix), 24),
         _mm_set1_epi32(255))) IS 65535;
      const auto as = opaque ? one : decode_four<24>(src);
      const auto ab = opaque ? one : decode_four<24>(mix);
      auto alpha = _mm_add_ps(as, _mm_mul_ps(ab, _mm_sub_ps(one, as)));
      if constexpr (Op IS OP::COPY) alpha = as;
      if constexpr (Op IS OP::PLUS) alpha = _mm_min_ps(one, _mm_add_ps(as, ab));
      const auto sw = _mm_mul_ps(as, _mm_sub_ps(one, ab));
      const auto source_weight = opaque ? zero : ratio(sw, _mm_add_ps(sw, ab));
      const auto over_weight = opaque ? one : ratio(as, alpha);
      const auto rw = _mm_mul_ps(alpha, strength);
      const auto final_alpha = _mm_add_ps(rw, _mm_mul_ps(ab, _mm_sub_ps(one, strength)));
      const auto weight = opaque ? strength : ratio(rw, final_alpha);
      const bool full = _mm_movemask_ps(_mm_cmpeq_ps(strength, one)) IS 15;

      auto channel = [&]<int Shift>() {
         const auto s = decode_four<Shift>(src), b = decode_four<Shift>(mix);
         __m128 value;
         if constexpr (Op IS OP::COPY) value = s;
         else if constexpr (Op IS OP::OVER) value = opaque ? s : mix_channels(b, s, over_weight);
         else if constexpr (Op IS OP::PLUS) value = plus_four(s, b, as, ab);
         else {
            if constexpr (Op IS OP::SCREEN) value = _mm_sub_ps(_mm_add_ps(b, s), _mm_mul_ps(b, s));
            else if constexpr (Op IS OP::MULTIPLY) value = _mm_mul_ps(b, s);
            else if constexpr (Op IS OP::LIGHTEN) value = _mm_max_ps(b, s);
            else if constexpr (Op IS OP::DARKEN) value = _mm_min_ps(b, s);
            else static_assert(detail::glUnsupportedOperator<Op>);
            if (not opaque) value = mix_channels(mix_channels(b, value, as), s, source_weight);
         }
         return _mm_slli_epi32(encode_four(full ? value : mix_channels(b, value, weight)), Shift);
      };
      const auto a = encode_four(final_alpha);
      auto rgb = _mm_or_si128(channel.template operator()<0>(), channel.template operator()<8>());
      rgb = _mm_or_si128(rgb, channel.template operator()<16>());
      rgb = _mm_andnot_si128(_mm_cmpeq_epi32(a, _mm_setzero_si128()), rgb);
      _mm_storeu_si128(dest, _mm_or_si128(rgb, _mm_slli_epi32(a, 24)));
   }
}

#endif

} // namespace composite_blend
