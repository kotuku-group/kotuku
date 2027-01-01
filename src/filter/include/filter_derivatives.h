// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include "../../link/simd_avx2.h"
#include "filter.h"

#include <cstring>
#include <optional>

enum class filter_derivative_boundary { FLAT, ZERO };

//********************************************************************************************************************
// SIMD row extractors for RGBA8 -> float scalar masks (SSE2, AVX2, NEON, scalar).  Used by filter_scalar_source::prepare.

namespace filter_mask_simd {

inline void extract_alpha_scalar(const uint8_t *Src, float *Dest, int Count, int AlphaByte)
{
   for (int x = 0; x < Count; x++) Dest[x] = float(Src[std::ptrdiff_t(x) * 4 + AlphaByte]) / 255.0f;
}

inline void extract_channel_straight_scalar(const uint8_t *Src, float *Dest, int Count, int ChByte, int AlphaByte)
{
   for (int x = 0; x < Count; x++) {
      const uint8_t *p = Src + std::ptrdiff_t(x) * 4;
      Dest[x] = p[AlphaByte] ? float(p[ChByte]) / 255.0f : 0.0f;
   }
}

inline void extract_channel_premul_scalar(const uint8_t *Src, float *Dest, int Count, int ChByte, int AlphaByte)
{
   for (int x = 0; x < Count; x++) {
      const uint8_t *p = Src + std::ptrdiff_t(x) * 4;
      const uint8_t a = p[AlphaByte];
      Dest[x] = a ? std::min(1.0f, float(p[ChByte]) / float(a)) : 0.0f;
   }
}

inline void extract_luma_linear_scalar(const uint8_t *Src, float *Dest, int Count, int RByte, int GByte, int BByte,
   int AlphaByte)
{
   constexpr float inv255 = 1.0f / 255.0f;
   for (int x = 0; x < Count; x++) {
      const uint8_t *p = Src + std::ptrdiff_t(x) * 4;
      Dest[x] = p[AlphaByte] ?
         (0.2126f * float(p[RByte]) + 0.7152f * float(p[GByte]) + 0.0722f * float(p[BByte])) * inv255 : 0.0f;
   }
}

inline void extract_luma_lut_scalar(const uint8_t *Src, float *Dest, int Count, int RByte, int GByte, int BByte,
   int AlphaByte, const float *LUT)
{
   for (int x = 0; x < Count; x++) {
      const uint8_t *p = Src + std::ptrdiff_t(x) * 4;
      Dest[x] = p[AlphaByte] ? (0.2126f * LUT[p[RByte]] + 0.7152f * LUT[p[GByte]] + 0.0722f * LUT[p[BByte]]) : 0.0f;
   }
}

#ifdef KOTUKU_SSE2

inline void extract_alpha_sse2(const uint8_t *Src, float *Dest, int Count, int AlphaPos)
{
   const __m128 v255 = _mm_set1_ps(255.0f);
   const __m128i shift = _mm_cvtsi32_si128(AlphaPos);
   const __m128i mask = _mm_set1_epi32(0xff);
   int x = 0;
   for (; x + 4 <= Count; x += 4) {
      const __m128i p = _mm_loadu_si128((const __m128i *)(Src + std::ptrdiff_t(x) * 4));
      const __m128i a = _mm_and_si128(_mm_srl_epi32(p, shift), mask);
      _mm_storeu_ps(Dest + x, _mm_div_ps(_mm_cvtepi32_ps(a), v255));
   }
   if (x < Count) extract_alpha_scalar(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x, AlphaPos >> 3);
}

inline void extract_channel_straight_sse2(const uint8_t *Src, float *Dest, int Count, int ChPos, int AlphaPos)
{
   const __m128 v255 = _mm_set1_ps(255.0f);
   const __m128i ch_shift = _mm_cvtsi32_si128(ChPos);
   const __m128i a_shift = _mm_cvtsi32_si128(AlphaPos);
   const __m128i mask = _mm_set1_epi32(0xff);
   const __m128i zero = _mm_setzero_si128();
   int x = 0;
   for (; x + 4 <= Count; x += 4) {
      const __m128i p = _mm_loadu_si128((const __m128i *)(Src + std::ptrdiff_t(x) * 4));
      const __m128i ch = _mm_and_si128(_mm_srl_epi32(p, ch_shift), mask);
      const __m128i a = _mm_and_si128(_mm_srl_epi32(p, a_shift), mask);
      const __m128 val = _mm_div_ps(_mm_cvtepi32_ps(ch), v255);
      const __m128 empty = _mm_castsi128_ps(_mm_cmpeq_epi32(a, zero));
      _mm_storeu_ps(Dest + x, _mm_andnot_ps(empty, val));
   }
   if (x < Count) {
      extract_channel_straight_scalar(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x, ChPos >> 3, AlphaPos >> 3);
   }
}

inline void extract_channel_premul_sse2(const uint8_t *Src, float *Dest, int Count, int ChPos, int AlphaPos)
{
   const __m128 one = _mm_set1_ps(1.0f);
   const __m128i ch_shift = _mm_cvtsi32_si128(ChPos);
   const __m128i a_shift = _mm_cvtsi32_si128(AlphaPos);
   const __m128i mask = _mm_set1_epi32(0xff);
   const __m128i zero = _mm_setzero_si128();
   int x = 0;
   for (; x + 4 <= Count; x += 4) {
      const __m128i p = _mm_loadu_si128((const __m128i *)(Src + std::ptrdiff_t(x) * 4));
      const __m128i ch = _mm_and_si128(_mm_srl_epi32(p, ch_shift), mask);
      const __m128i a = _mm_and_si128(_mm_srl_epi32(p, a_shift), mask);
      const __m128 fa = _mm_max_ps(_mm_cvtepi32_ps(a), one);
      const __m128 val = _mm_min_ps(one, _mm_div_ps(_mm_cvtepi32_ps(ch), fa));
      const __m128 empty = _mm_castsi128_ps(_mm_cmpeq_epi32(a, zero));
      _mm_storeu_ps(Dest + x, _mm_andnot_ps(empty, val));
   }
   if (x < Count) {
      extract_channel_premul_scalar(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x, ChPos >> 3, AlphaPos >> 3);
   }
}

inline void extract_luma_linear_sse2(const uint8_t *Src, float *Dest, int Count, int RPos, int GPos, int BPos,
   int AlphaPos)
{
   const __m128 kr = _mm_set1_ps(0.2126f / 255.0f);
   const __m128 kg = _mm_set1_ps(0.7152f / 255.0f);
   const __m128 kb = _mm_set1_ps(0.0722f / 255.0f);
   const __m128i r_shift = _mm_cvtsi32_si128(RPos), g_shift = _mm_cvtsi32_si128(GPos);
   const __m128i b_shift = _mm_cvtsi32_si128(BPos), a_shift = _mm_cvtsi32_si128(AlphaPos);
   const __m128i mask = _mm_set1_epi32(0xff), zero = _mm_setzero_si128();
   int x = 0;
   for (; x + 4 <= Count; x += 4) {
      const __m128i p = _mm_loadu_si128((const __m128i *)(Src + std::ptrdiff_t(x) * 4));
      const __m128 r = _mm_cvtepi32_ps(_mm_and_si128(_mm_srl_epi32(p, r_shift), mask));
      const __m128 g = _mm_cvtepi32_ps(_mm_and_si128(_mm_srl_epi32(p, g_shift), mask));
      const __m128 b = _mm_cvtepi32_ps(_mm_and_si128(_mm_srl_epi32(p, b_shift), mask));
      const __m128i a = _mm_and_si128(_mm_srl_epi32(p, a_shift), mask);
      const __m128 luma = _mm_add_ps(_mm_add_ps(_mm_mul_ps(r, kr), _mm_mul_ps(g, kg)), _mm_mul_ps(b, kb));
      const __m128 empty = _mm_castsi128_ps(_mm_cmpeq_epi32(a, zero));
      _mm_storeu_ps(Dest + x, _mm_andnot_ps(empty, luma));
   }
   if (x < Count) {
      extract_luma_linear_scalar(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x,
         RPos >> 3, GPos >> 3, BPos >> 3, AlphaPos >> 3);
   }
}

#endif // KOTUKU_SSE2

#ifdef KOTUKU_AVX2

KOTUKU_TARGET_AVX2 inline void extract_alpha_avx2(const uint8_t *Src, float *Dest, int Count, int AlphaPos)
{
   const __m256 v255 = _mm256_set1_ps(255.0f);
   const __m128i shift = _mm_cvtsi32_si128(AlphaPos);
   const __m256i mask = _mm256_set1_epi32(0xff);
   int x = 0;
   for (; x + 8 <= Count; x += 8) {
      const __m256i p = _mm256_loadu_si256((const __m256i *)(Src + std::ptrdiff_t(x) * 4));
      const __m256i a = _mm256_and_si256(_mm256_srl_epi32(p, shift), mask);
      _mm256_storeu_ps(Dest + x, _mm256_div_ps(_mm256_cvtepi32_ps(a), v255));
   }
   if (x < Count) extract_alpha_sse2(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x, AlphaPos);
}

KOTUKU_TARGET_AVX2 inline void extract_channel_straight_avx2(const uint8_t *Src, float *Dest, int Count, int ChPos,
   int AlphaPos)
{
   const __m256 v255 = _mm256_set1_ps(255.0f);
   const __m128i ch_shift = _mm_cvtsi32_si128(ChPos);
   const __m128i a_shift = _mm_cvtsi32_si128(AlphaPos);
   const __m256i mask = _mm256_set1_epi32(0xff);
   const __m256i zero = _mm256_setzero_si256();
   int x = 0;
   for (; x + 8 <= Count; x += 8) {
      const __m256i p = _mm256_loadu_si256((const __m256i *)(Src + std::ptrdiff_t(x) * 4));
      const __m256i ch = _mm256_and_si256(_mm256_srl_epi32(p, ch_shift), mask);
      const __m256i a = _mm256_and_si256(_mm256_srl_epi32(p, a_shift), mask);
      const __m256 val = _mm256_div_ps(_mm256_cvtepi32_ps(ch), v255);
      const __m256 empty = _mm256_castsi256_ps(_mm256_cmpeq_epi32(a, zero));
      _mm256_storeu_ps(Dest + x, _mm256_andnot_ps(empty, val));
   }
   if (x < Count) extract_channel_straight_sse2(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x, ChPos, AlphaPos);
}

KOTUKU_TARGET_AVX2 inline void extract_channel_premul_avx2(const uint8_t *Src, float *Dest, int Count, int ChPos,
   int AlphaPos)
{
   const __m256 one = _mm256_set1_ps(1.0f);
   const __m128i ch_shift = _mm_cvtsi32_si128(ChPos);
   const __m128i a_shift = _mm_cvtsi32_si128(AlphaPos);
   const __m256i mask = _mm256_set1_epi32(0xff);
   const __m256i zero = _mm256_setzero_si256();
   int x = 0;
   for (; x + 8 <= Count; x += 8) {
      const __m256i p = _mm256_loadu_si256((const __m256i *)(Src + std::ptrdiff_t(x) * 4));
      const __m256i ch = _mm256_and_si256(_mm256_srl_epi32(p, ch_shift), mask);
      const __m256i a = _mm256_and_si256(_mm256_srl_epi32(p, a_shift), mask);
      const __m256 fa = _mm256_max_ps(_mm256_cvtepi32_ps(a), one);
      const __m256 val = _mm256_min_ps(one, _mm256_div_ps(_mm256_cvtepi32_ps(ch), fa));
      const __m256 empty = _mm256_castsi256_ps(_mm256_cmpeq_epi32(a, zero));
      _mm256_storeu_ps(Dest + x, _mm256_andnot_ps(empty, val));
   }
   if (x < Count) extract_channel_premul_sse2(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x, ChPos, AlphaPos);
}

KOTUKU_TARGET_AVX2 inline void extract_luma_linear_avx2(const uint8_t *Src, float *Dest, int Count, int RPos,
   int GPos, int BPos, int AlphaPos)
{
   const __m256 kr = _mm256_set1_ps(0.2126f / 255.0f);
   const __m256 kg = _mm256_set1_ps(0.7152f / 255.0f);
   const __m256 kb = _mm256_set1_ps(0.0722f / 255.0f);
   const __m128i r_shift = _mm_cvtsi32_si128(RPos), g_shift = _mm_cvtsi32_si128(GPos);
   const __m128i b_shift = _mm_cvtsi32_si128(BPos), a_shift = _mm_cvtsi32_si128(AlphaPos);
   const __m256i mask = _mm256_set1_epi32(0xff), zero = _mm256_setzero_si256();
   int x = 0;
   for (; x + 8 <= Count; x += 8) {
      const __m256i p = _mm256_loadu_si256((const __m256i *)(Src + std::ptrdiff_t(x) * 4));
      const __m256 r = _mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srl_epi32(p, r_shift), mask));
      const __m256 g = _mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srl_epi32(p, g_shift), mask));
      const __m256 b = _mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srl_epi32(p, b_shift), mask));
      const __m256i a = _mm256_and_si256(_mm256_srl_epi32(p, a_shift), mask);
      const __m256 luma = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(r, kr), _mm256_mul_ps(g, kg)),
         _mm256_mul_ps(b, kb));
      const __m256 empty = _mm256_castsi256_ps(_mm256_cmpeq_epi32(a, zero));
      _mm256_storeu_ps(Dest + x, _mm256_andnot_ps(empty, luma));
   }
   if (x < Count) extract_luma_linear_sse2(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x, RPos, GPos, BPos, AlphaPos);
}

KOTUKU_TARGET_AVX2 inline void extract_luma_lut_avx2(const uint8_t *Src, float *Dest, int Count, int RPos, int GPos,
   int BPos, int AlphaPos, const float *LUT)
{
   const __m256 kr = _mm256_set1_ps(0.2126f);
   const __m256 kg = _mm256_set1_ps(0.7152f);
   const __m256 kb = _mm256_set1_ps(0.0722f);
   const __m128i r_shift = _mm_cvtsi32_si128(RPos), g_shift = _mm_cvtsi32_si128(GPos);
   const __m128i b_shift = _mm_cvtsi32_si128(BPos), a_shift = _mm_cvtsi32_si128(AlphaPos);
   const __m256i mask = _mm256_set1_epi32(0xff), zero = _mm256_setzero_si256();
   int x = 0;
   for (; x + 8 <= Count; x += 8) {
      const __m256i p = _mm256_loadu_si256((const __m256i *)(Src + std::ptrdiff_t(x) * 4));
      const __m256 r = _mm256_i32gather_ps(LUT, _mm256_and_si256(_mm256_srl_epi32(p, r_shift), mask), 4);
      const __m256 g = _mm256_i32gather_ps(LUT, _mm256_and_si256(_mm256_srl_epi32(p, g_shift), mask), 4);
      const __m256 b = _mm256_i32gather_ps(LUT, _mm256_and_si256(_mm256_srl_epi32(p, b_shift), mask), 4);
      const __m256i a = _mm256_and_si256(_mm256_srl_epi32(p, a_shift), mask);
      const __m256 luma = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(r, kr), _mm256_mul_ps(g, kg)),
         _mm256_mul_ps(b, kb));
      const __m256 empty = _mm256_castsi256_ps(_mm256_cmpeq_epi32(a, zero));
      _mm256_storeu_ps(Dest + x, _mm256_andnot_ps(empty, luma));
   }
   if (x < Count) {
      extract_luma_lut_scalar(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x,
         RPos >> 3, GPos >> 3, BPos >> 3, AlphaPos >> 3, LUT);
   }
}

#endif // KOTUKU_AVX2

#ifdef KOTUKU_NEON

#ifdef KOTUKU_NEON64

inline void extract_alpha_neon(const uint8_t *Src, float *Dest, int Count, int AlphaPos)
{
   const float32x4_t v255 = vdupq_n_f32(255.0f);
   const int32x4_t shift = vdupq_n_s32(-AlphaPos);
   const uint32x4_t mask = vdupq_n_u32(0xffu);
   int x = 0;
   for (; x + 4 <= Count; x += 4) {
      const uint32x4_t p = vreinterpretq_u32_u8(vld1q_u8(Src + std::ptrdiff_t(x) * 4));
      const uint32x4_t a = vandq_u32(vshlq_u32(p, shift), mask);
      vst1q_f32(Dest + x, vdivq_f32(vcvtq_f32_u32(a), v255));
   }
   if (x < Count) extract_alpha_scalar(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x, AlphaPos >> 3);
}

inline void extract_channel_straight_neon(const uint8_t *Src, float *Dest, int Count, int ChPos, int AlphaPos)
{
   const float32x4_t v255 = vdupq_n_f32(255.0f);
   const int32x4_t ch_shift = vdupq_n_s32(-ChPos);
   const int32x4_t a_shift = vdupq_n_s32(-AlphaPos);
   const uint32x4_t mask = vdupq_n_u32(0xffu);
   const uint32x4_t zero = vdupq_n_u32(0);
   int x = 0;
   for (; x + 4 <= Count; x += 4) {
      const uint32x4_t p = vreinterpretq_u32_u8(vld1q_u8(Src + std::ptrdiff_t(x) * 4));
      const uint32x4_t ch = vandq_u32(vshlq_u32(p, ch_shift), mask);
      const uint32x4_t a = vandq_u32(vshlq_u32(p, a_shift), mask);
      const float32x4_t val = vdivq_f32(vcvtq_f32_u32(ch), v255);
      const uint32x4_t empty = vceqq_u32(a, zero);
      vst1q_f32(Dest + x, vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(val), empty)));
   }
   if (x < Count) {
      extract_channel_straight_scalar(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x, ChPos >> 3, AlphaPos >> 3);
   }
}

#endif // KOTUKU_NEON64

#ifdef KOTUKU_NEON64
inline void extract_channel_premul_neon(const uint8_t *Src, float *Dest, int Count, int ChPos, int AlphaPos)
{
   const float32x4_t one = vdupq_n_f32(1.0f);
   const int32x4_t ch_shift = vdupq_n_s32(-ChPos);
   const int32x4_t a_shift = vdupq_n_s32(-AlphaPos);
   const uint32x4_t mask = vdupq_n_u32(0xffu);
   const uint32x4_t zero = vdupq_n_u32(0);
   int x = 0;
   for (; x + 4 <= Count; x += 4) {
      const uint32x4_t p = vreinterpretq_u32_u8(vld1q_u8(Src + std::ptrdiff_t(x) * 4));
      const uint32x4_t ch = vandq_u32(vshlq_u32(p, ch_shift), mask);
      const uint32x4_t a = vandq_u32(vshlq_u32(p, a_shift), mask);
      const float32x4_t fa = vmaxq_f32(vcvtq_f32_u32(a), one);
      const float32x4_t val = vminq_f32(one, vdivq_f32(vcvtq_f32_u32(ch), fa));
      const uint32x4_t empty = vceqq_u32(a, zero);
      vst1q_f32(Dest + x, vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(val), empty)));
   }
   if (x < Count) {
      extract_channel_premul_scalar(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x, ChPos >> 3, AlphaPos >> 3);
   }
}
#endif // KOTUKU_NEON64

inline void extract_luma_linear_neon(const uint8_t *Src, float *Dest, int Count, int RPos, int GPos, int BPos,
   int AlphaPos)
{
   const float32x4_t kr = vdupq_n_f32(0.2126f / 255.0f);
   const float32x4_t kg = vdupq_n_f32(0.7152f / 255.0f);
   const float32x4_t kb = vdupq_n_f32(0.0722f / 255.0f);
   const int32x4_t r_shift = vdupq_n_s32(-RPos), g_shift = vdupq_n_s32(-GPos);
   const int32x4_t b_shift = vdupq_n_s32(-BPos), a_shift = vdupq_n_s32(-AlphaPos);
   const uint32x4_t mask = vdupq_n_u32(0xffu), zero = vdupq_n_u32(0);
   int x = 0;
   for (; x + 4 <= Count; x += 4) {
      const uint32x4_t p = vreinterpretq_u32_u8(vld1q_u8(Src + std::ptrdiff_t(x) * 4));
      const float32x4_t r = vcvtq_f32_u32(vandq_u32(vshlq_u32(p, r_shift), mask));
      const float32x4_t g = vcvtq_f32_u32(vandq_u32(vshlq_u32(p, g_shift), mask));
      const float32x4_t b = vcvtq_f32_u32(vandq_u32(vshlq_u32(p, b_shift), mask));
      const uint32x4_t a = vandq_u32(vshlq_u32(p, a_shift), mask);
      const float32x4_t luma = vmlaq_f32(vmlaq_f32(vmulq_f32(r, kr), g, kg), b, kb);
      const uint32x4_t empty = vceqq_u32(a, zero);
      vst1q_f32(Dest + x, vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(luma), empty)));
   }
   if (x < Count) {
      extract_luma_linear_scalar(Src + std::ptrdiff_t(x) * 4, Dest + x, Count - x,
         RPos >> 3, GPos >> 3, BPos >> 3, AlphaPos >> 3);
   }
}

#endif // KOTUKU_NEON

} // namespace filter_mask_simd

//********************************************************************************************************************
// The sampler's coordinates are relative to Left and Top in the source view.  A numerical source borrows its
// original rows.  Extracted image rows belong to the current draw's working surfaces.

struct filter_scalar_source {
   filter_float_sampler Pixels = {};
   std::optional<filter_tap_resolver> Resolver;
   FEM Edge = FEM::TRANSPARENT;
   int Left = 0, Top = 0;
   bool AllFinite = false; // Only extracted RGBA8 channels are guaranteed to have no missing samples.

   ERR prepare(extFilterEffect *Effect, const filter_surface_view &Source, const filter_step *Producer,
      MCH Channel, FEM EdgeMode)
   {
      *this = {};
      if (not active_filter_step(Effect)) return ERR::InvalidState;
      if ((Source.Format != filter_surface_format::SCALAR_F32) and (Source.Format != filter_surface_format::RGBA8)) {
         return ERR::NoSupport;
      }

      // Use the producer's extent even for transparent addressing.  RGBA8 rows are padded with clear pixels,
      // which are valid heights inside the producer but must count as missing outside it.

      const auto region = filter_input_region(Effect, Source, Producer, FEM::CLAMP);
      if ((not Source.Data) or (not region.valid())) return ERR::Okay;

      const auto &render = *Effect->Filter->Render;
      // Transparent addressing also uses the rotated domain to recognise missing taps in the bounding-box corners.
      if (filter_resolves_taps(render.Transform, FEM::CLAMP)) {
         auto domain = Producer ? Producer->Subregion : render.FilterRegion;
         domain.shrinking(render.FilterRegion);
         if (not domain.valid()) return ERR::Okay;
         Resolver = filter_region_resolver(render.Transform, domain,
            render.VectorClip.left - Source.OriginX - region.left, render.VectorClip.top - Source.OriginY - region.top,
            EdgeMode, Source.Format);
      }

      Edge = EdgeMode;
      Left = region.left;
      Top = region.top;
      const int width = region.width(), height = region.height();
      if (Source.Format IS filter_surface_format::SCALAR_F32) {
         Pixels = { Source.row(Top) + std::ptrdiff_t(Left) * sizeof(float), Source.Stride, 1, 0, 0, width, height };
         return ERR::Okay;
      }

      if (not Source.Bitmap) return ERR::InvalidState;
      float *data;
      if (auto error = get_filter_scratch(Effect, size_t(width) * height, data); error != ERR::Okay) return error;

      const auto &format = *Source.Bitmap->ColourFormat;
      const int r_pos = format.RedPos, g_pos = format.GreenPos, b_pos = format.BluePos, a_pos = format.AlphaPos;
      const bool straight = Source.Alpha IS filter_alpha::STRAIGHT;
      const bool srgb_luma = (Channel IS MCH::LUMINANCE) and (Source.Encoding IS CS::SRGB);
#ifdef KOTUKU_AVX2
      const bool use_avx2 = simd_has_avx2();
#endif

      if (Channel IS MCH::ALPHA) {
         filter_rows(width, 0, height, [&](int Start, int End) {
            for (int y = Start; y < End; y++) {
               const auto src = Source.row(y + Top) + std::ptrdiff_t(Left) * 4;
               auto dest = data + std::ptrdiff_t(y) * width;
#ifdef KOTUKU_AVX2
               if (use_avx2) filter_mask_simd::extract_alpha_avx2(src, dest, width, a_pos);
               else filter_mask_simd::extract_alpha_sse2(src, dest, width, a_pos);
#elif defined(KOTUKU_SSE2)
               filter_mask_simd::extract_alpha_sse2(src, dest, width, a_pos);
#elif defined(KOTUKU_NEON64)
               filter_mask_simd::extract_alpha_neon(src, dest, width, a_pos);
#else
               filter_mask_simd::extract_alpha_scalar(src, dest, width, a_pos >> 3);
#endif
            }
         });
      }
      else if (Channel != MCH::LUMINANCE) {
         const int ch_pos = (Channel IS MCH::RED) ? r_pos : ((Channel IS MCH::GREEN) ? g_pos : b_pos);
         filter_rows(width, 0, height, [&](int Start, int End) {
            for (int y = Start; y < End; y++) {
               const auto src = Source.row(y + Top) + std::ptrdiff_t(Left) * 4;
               auto dest = data + std::ptrdiff_t(y) * width;
               if (straight) {
#ifdef KOTUKU_AVX2
                  if (use_avx2) filter_mask_simd::extract_channel_straight_avx2(src, dest, width, ch_pos, a_pos);
                  else filter_mask_simd::extract_channel_straight_sse2(src, dest, width, ch_pos, a_pos);
#elif defined(KOTUKU_SSE2)
                  filter_mask_simd::extract_channel_straight_sse2(src, dest, width, ch_pos, a_pos);
#elif defined(KOTUKU_NEON64)
                  filter_mask_simd::extract_channel_straight_neon(src, dest, width, ch_pos, a_pos);
#else
                  filter_mask_simd::extract_channel_straight_scalar(src, dest, width, ch_pos >> 3, a_pos >> 3);
#endif
               }
               else {
#ifdef KOTUKU_AVX2
                  if (use_avx2) filter_mask_simd::extract_channel_premul_avx2(src, dest, width, ch_pos, a_pos);
                  else filter_mask_simd::extract_channel_premul_sse2(src, dest, width, ch_pos, a_pos);
#elif defined(KOTUKU_SSE2)
                  filter_mask_simd::extract_channel_premul_sse2(src, dest, width, ch_pos, a_pos);
#elif defined(KOTUKU_NEON64)
                  filter_mask_simd::extract_channel_premul_neon(src, dest, width, ch_pos, a_pos);
#else
                  filter_mask_simd::extract_channel_premul_scalar(src, dest, width, ch_pos >> 3, a_pos >> 3);
#endif
               }
            }
         });
      }
      else if (straight and (not srgb_luma)) {
         filter_rows(width, 0, height, [&](int Start, int End) {
            for (int y = Start; y < End; y++) {
               const auto src = Source.row(y + Top) + std::ptrdiff_t(Left) * 4;
               auto dest = data + std::ptrdiff_t(y) * width;
#ifdef KOTUKU_AVX2
               if (use_avx2) filter_mask_simd::extract_luma_linear_avx2(src, dest, width, r_pos, g_pos, b_pos, a_pos);
               else filter_mask_simd::extract_luma_linear_sse2(src, dest, width, r_pos, g_pos, b_pos, a_pos);
#elif defined(KOTUKU_SSE2)
               filter_mask_simd::extract_luma_linear_sse2(src, dest, width, r_pos, g_pos, b_pos, a_pos);
#elif defined(KOTUKU_NEON)
               filter_mask_simd::extract_luma_linear_neon(src, dest, width, r_pos, g_pos, b_pos, a_pos);
#else
               filter_mask_simd::extract_luma_linear_scalar(src, dest, width,
                  r_pos >> 3, g_pos >> 3, b_pos >> 3, a_pos >> 3);
#endif
            }
         });
      }
      else if (straight) {
         std::array<float, 256> lut_f;
         for (size_t i = 0; i < lut_f.size(); i++) {
            lut_f[i] = float(filter_srgb_to_linear_unclamped(double(i) / 255.0));
         }
         filter_rows(width, 0, height, [&](int Start, int End) {
            for (int y = Start; y < End; y++) {
               const auto src = Source.row(y + Top) + std::ptrdiff_t(Left) * 4;
               auto dest = data + std::ptrdiff_t(y) * width;
#ifdef KOTUKU_AVX2
               if (use_avx2) {
                  filter_mask_simd::extract_luma_lut_avx2(src, dest, width, r_pos, g_pos, b_pos, a_pos, lut_f.data());
               }
               else {
                  filter_mask_simd::extract_luma_lut_scalar(src, dest, width,
                     r_pos >> 3, g_pos >> 3, b_pos >> 3, a_pos >> 3, lut_f.data());
               }
#else
               filter_mask_simd::extract_luma_lut_scalar(src, dest, width,
                  r_pos >> 3, g_pos >> 3, b_pos >> 3, a_pos >> 3, lut_f.data());
#endif
            }
         });
      }
      else {
         const filter_map_view map = { Source, {
            .Kind = filter_input_kind::SCALAR_MAP,
            .XChannel = map_channel(Channel),
            .Transfer = filter_map_transfer::LINEAR,
            .TransparentFallback = true
         } };
         filter_rows(width, 0, height, [&](int Start, int End) {
            for (int y = Start; y < End; y++) {
               const auto src = Source.row(y + Top) + std::ptrdiff_t(Left) * 4;
               auto dest = data + std::ptrdiff_t(y) * width;
               for (int x = 0; x < width; x++) dest[x] = map.rgba_sample(src + std::ptrdiff_t(x) * 4, nullptr)[0];
            }
         });
      }

      Pixels = { (const uint8_t *)data, int(width * sizeof(float)), 1, 0, 0, width, height };
      AllFinite = true;
      return ERR::Okay;
   }

   // Read a covered sample directly, or apply the source's edge mode for an addressed tap.

   const float * centre(int64_t X, int64_t Y) const {
      if (Resolver and (not Resolver->inside(X, Y))) return nullptr;
      return Pixels.pixel(X, Y);
   }

   const float * addressed_pixel(int64_t X, int64_t Y) const {
      if (not Resolver) return Pixels.pixel(X, Y, Edge);
      if (Resolver->resolve(X, Y, Pixels.Left, Pixels.Top, Pixels.Right, Pixels.Bottom)) return Pixels.pixel(X, Y);
      return nullptr;
   }

   double tap(int64_t X, int64_t Y, double Fallback) const {
      const auto value = addressed_pixel(X, Y);
      return value ? *value : Fallback;
   }

   // Replace missing taps before interpolation so each keeps its original weight.  Integer positions only read
   // their own pixel.

   double bilinear(double X, double Y, double Fallback) const {
      if (not filter_addressable(X, Y)) return Fallback;
      const auto x = int64_t(std::floor(X)), y = int64_t(std::floor(Y));
      const double tx = X - double(x), ty = Y - double(y);
      auto row = [&](int64_t Row) {
         const auto left = tap(x, Row, Fallback);
         return tx ? std::fma(tx, tap(x + 1, Row, Fallback) - left, left) : left;
      };
      const auto top = row(y);
      return ty ? std::fma(ty, row(y + 1) - top, top) : top;
   }
};

//********************************************************************************************************************
// The derivative of a height field.  A missing centre under FLAT gives an invalid zero result.

struct filter_derivative {
   double Height = 0, DX = 0, DY = 0;
   bool Valid = false;
};

//********************************************************************************************************************
// Prepared once per draw.  Transform maps client user coordinates to device pixels.  UnitX and UnitY are resolved
// in user units, with NaN selecting the default spacing.  sample() returns the gradient in client user coordinates.

struct filter_derivatives {
   struct axis_step {
      int Pos = 1, Neg = -1, Margin = 1;
      double FracPos = 0, FracNeg = 0;

      void prepare(double Step) {
         Pos = int(std::floor(Step));
         Neg = int(std::floor(-Step));
         FracPos = Step - Pos;
         FracNeg = -Step - Neg;
         Margin = std::max(std::abs(Pos), std::abs(Neg));
      }
   };

   agg::trans_affine Transform;
   double StepXX = 1, StepXY = 0, StepYX = 0, StepYY = 1;
   double SpacingX = 1, SpacingY = 1;
   double InvSpacingX = 1, InvSpacingY = 1;
   axis_step Horizontal, Vertical;
   bool IntegerGrid = true;
   bool AxisAligned = false, IntegerStep = false;

   ERR prepare(const agg::trans_affine &Matrix, double UnitX, double UnitY)
   {
      const double det = Matrix.determinant();
      if ((not finite_transform(Matrix)) or (not std::isfinite(det)) or (det IS 0)) return ERR::InvalidValue;

      const bool default_x = std::isnan(UnitX), default_y = std::isnan(UnitY);
      if (((not default_x) and ((not std::isfinite(UnitX)) or (UnitX <= 0))) or
          ((not default_y) and ((not std::isfinite(UnitY)) or (UnitY <= 0)))) return ERR::OutOfRange;

      Transform = Matrix;
      Horizontal = {};
      Vertical = {};
      AxisAligned = IntegerStep = false;
      IntegerGrid = default_x and default_y;
      if (IntegerGrid) return ERR::Okay;

      SpacingX = default_x ? 1.0 / std::hypot(Matrix.sx, Matrix.shy) : UnitX;
      SpacingY = default_y ? 1.0 / std::hypot(Matrix.shx, Matrix.sy) : UnitY;
      StepXX = Matrix.sx * SpacingX;
      StepXY = Matrix.shy * SpacingX;
      StepYX = Matrix.shx * SpacingY;
      StepYY = Matrix.sy * SpacingY;
      if ((not std::isfinite(SpacingX)) or (not std::isfinite(SpacingY)) or
          (not filter_addressable(StepXX, StepXY)) or (not filter_addressable(StepYX, StepYY)) or
          ((StepXX IS 0) and (StepXY IS 0)) or ((StepYX IS 0) and (StepYY IS 0))) return ERR::OutOfRange;

      // Reflected or exchanged unit axes use the same device stencil because the kernels are symmetric.
      IntegerGrid = (((std::abs(StepXX) IS 1) and (StepXY IS 0) and (StepYX IS 0) and (std::abs(StepYY) IS 1)) or
                     ((std::abs(StepXY) IS 1) and (StepXX IS 0) and (StepYY IS 0) and (std::abs(StepYX) IS 1)));
      if (IntegerGrid) return ERR::Okay;

      InvSpacingX = 1.0 / SpacingX;
      InvSpacingY = 1.0 / SpacingY;

      // Larger steps are addressable by the general sampler but cannot fit inside a row or column.
      constexpr double limit = std::numeric_limits<int>::max() - 1;
      AxisAligned = (StepXY IS 0) and (StepYX IS 0) and (std::abs(StepXX) <= limit) and (std::abs(StepYY) <= limit);
      if (AxisAligned) {
         Horizontal.prepare(StepXX);
         Vertical.prepare(StepYY);
         IntegerStep = (Horizontal.FracPos IS 0) and (Vertical.FracPos IS 0);
         if (not IntegerStep) {
            // Both rows and columns can read the next sample, even when only one axis is fractional.
            Horizontal.Margin++;
            Vertical.Margin++;
         }
      }
      return ERR::Okay;
   }

   std::pair<double, double> reach(FDM Kernel) const
   {
      if (IntegerGrid) return { 1.0, 1.0 };
      const double xx = std::abs(StepXX), xy = std::abs(StepXY), yx = std::abs(StepYX), yy = std::abs(StepYY);
      if (Kernel IS FDM::CENTRAL) return { std::ceil(std::max(xx, yx)) + 1.0, std::ceil(std::max(xy, yy)) + 1.0 };
      return { std::ceil(xx + yx) + 1.0, std::ceil(xy + yy) + 1.0 };
   }

   static std::array<double, 2> gradient(FDM Kernel, auto Tap)
   {
      const double dx = Tap(1, 0) - Tap(-1, 0);
      const double dy = Tap(0, 1) - Tap(0, -1);
      if (Kernel IS FDM::CENTRAL) return { dx * 0.5, dy * 0.5 };

      const double tl = Tap(-1, -1), tr = Tap(1, -1), bl = Tap(-1, 1), br = Tap(1, 1);
      const double outer = (Kernel IS FDM::SOBEL) ? 1.0 / 8.0 : 3.0 / 32.0;
      const double middle = (Kernel IS FDM::SOBEL) ? 2.0 / 8.0 : 10.0 / 32.0;
      return { middle * dx + outer * ((tr - tl) + (br - bl)), middle * dy + outer * ((bl - tl) + (br - tr)) };
   }

   // Interpolate only along the displaced axes.  Replace missing values before applying any weights.

   std::array<double, 2> fractional(const float *Centre, int Stride, FDM Kernel, auto Read, auto Mix) const
   {
      auto row = [&](int DY) {
         return (const float *)((const uint8_t *)Centre + std::ptrdiff_t(DY) * Stride);
      };
      return gradient(Kernel, [&](int DX, int DY) {
         auto horizontal = [&](const float *Row) {
            if (not DX) return Read(*Row);
            const int offset = (DX > 0) ? Horizontal.Pos : Horizontal.Neg;
            const double tx = (DX > 0) ? Horizontal.FracPos : Horizontal.FracNeg;
            return Mix(Read(Row[offset]), Read(Row[offset + 1]), tx);
         };
         if (not DY) return horizontal(Centre);
         const int offset = (DY > 0) ? Vertical.Pos : Vertical.Neg;
         const double ty = (DY > 0) ? Vertical.FracPos : Vertical.FracNeg;
         return Mix(horizontal(row(offset)), horizontal(row(offset + 1)), ty);
      });
   }

   // ResolveCentre applies edge addressing to the centre as well as to the neighbours.  Sample neighbours
   // around the original coordinate so that wrapping and reflection apply to every tap independently.  FLAT
   // uses the centre height for missing taps.  ZERO treats any missing sample as zero, including the centre.

   filter_derivative sample(const filter_scalar_source &Source, int X, int Y, FDM Kernel,
      filter_derivative_boundary Boundary = filter_derivative_boundary::FLAT, bool ResolveCentre = false) const
   {
      const int64_t x = int64_t(X) - Source.Left, y = int64_t(Y) - Source.Top;
      const auto centre = ResolveCentre ? Source.addressed_pixel(x, y) : Source.centre(x, y);
      const bool zero_boundary = Boundary IS filter_derivative_boundary::ZERO;
      if ((not centre) and (not zero_boundary)) return {};
      const double height = centre ? *centre + 0.0 : 0.0;
      const double fallback = zero_boundary ? 0.0 : height;

      auto result = [&](const std::array<double, 2> &Slope) -> filter_derivative {
         const auto [dx, dy] = Slope;
         if (IntegerGrid) {
            // The transpose of the user-to-device transform converts the device gradient to user space.
            return { height, Transform.sx * dx + Transform.shy * dy, Transform.shx * dx + Transform.sy * dy, true };
         }
         // A subnormal spacing can have an infinite reciprocal even for a flat surface.
         return { height, std::isfinite(InvSpacingX) ? dx * InvSpacingX : dx / SpacingX,
            std::isfinite(InvSpacingY) ? dy * InvSpacingY : dy / SpacingY, true };
      };

      const auto &pixels = Source.Pixels;
      if ((IntegerGrid or AxisAligned) and centre and (not Source.Resolver) and (pixels.Components IS 1) and
          (x - Horizontal.Margin >= pixels.Left) and (x + Horizontal.Margin < pixels.Right) and
          (y - Vertical.Margin >= pixels.Top) and (y + Vertical.Margin < pixels.Bottom)) {
         auto row = [&](int DY) {
            return (const float *)((const uint8_t *)centre + std::ptrdiff_t(DY) * pixels.Stride);
         };
         auto interior = [&](auto Read) {
            if (IntegerGrid or IntegerStep) {
               return gradient(Kernel, [&](int DX, int DY) {
                  return Read(row(DY * Vertical.Pos)[DX * Horizontal.Pos]);
               });
            }

            return fractional(centre, pixels.Stride, Kernel, Read, [](double A, double B, double T) {
               return std::fma(T, B - A, A);
            });
         };
         if (Source.AllFinite) return result(interior([](float Value) { return double(Value); }));
         return result(interior([&](float Value) { return std::isfinite(Value) ? double(Value) : fallback; }));
      }

      if (IntegerGrid) {
         return result(gradient(Kernel, [&](int DX, int DY) { return Source.tap(x + DX, y + DY, fallback); }));
      }
      return result(gradient(Kernel, [&](int DX, int DY) {
         return Source.bilinear(double(x) + DX * StepXX + DY * StepYX, double(y) + DX * StepXY + DY * StepYY,
            fallback);
      }));
   }

   // Batch finite fractional stencils so the compiler can vectorise the independent interpolations.  Keep
   // double precision through the gradient as even small slope errors can move a refracted ray by a pixel.

   void sample_row(const filter_scalar_source &Source, int X, int Y, int Count, FDM Kernel, auto Emit) const
   {
      const auto &pixels = Source.Pixels;
      const int64_t x = int64_t(X) - Source.Left, y = int64_t(Y) - Source.Top;
      int i = 0;
      if (AxisAligned and (not IntegerStep) and Source.AllFinite and (not Source.Resolver) and
          (pixels.Components IS 1) and (y - Vertical.Margin >= pixels.Top) and (y + Vertical.Margin < pixels.Bottom) and
          std::isfinite(InvSpacingX) and std::isfinite(InvSpacingY)) {
         const int64_t first = int64_t(pixels.Left) + Horizontal.Margin - x;
         const int64_t end = std::min<int64_t>(Count, int64_t(pixels.Right) - Horizontal.Margin - x);
         for (; (i < first) and (i < Count); i++) Emit(i, sample(Source, X + i, Y, Kernel));

         constexpr int batch = 32;
         for (; i <= end - batch; i += batch) {
            const auto centre = (const float *)(pixels.Data + y * pixels.Stride) + (x + i);
            double dx[batch], dy[batch];
            for (int j = 0; j < batch; j++) {
               const auto slope = fractional(centre + j, pixels.Stride, Kernel,
                  [](float Value) { return double(Value); },
                  [](double A, double B, double T) { return A + T * (B - A); });
               dx[j] = slope[0] * InvSpacingX;
               dy[j] = slope[1] * InvSpacingY;
            }
            for (int j = 0; j < batch; j++) Emit(i + j, filter_derivative { centre[j], dx[j], dy[j], true });
         }
      }
      for (; i < Count; i++) Emit(i, sample(Source, X + i, Y, Kernel));
   }
};
