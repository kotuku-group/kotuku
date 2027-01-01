// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include "../../link/simd_avx2.h"

inline bool filter_simd_lerp_available()
{
#if defined(_MSC_VER) and defined(__clang__)
   return false; // The MSVC lerp needs FMA, which is outside Clang's baseline target.
#elif defined(_MSC_VER) and defined(KOTUKU_AVX2)
   // The MSVC standard library uses fma for the same-sign branch of std::lerp.
   static const bool available = [] {
      int info[4];
      __cpuid(info, 1);
      return simd_has_avx2() and (info[2] & (1 << 12));
   }();
   return available;
#else
   return true;
#endif
}

#ifdef KOTUKU_AVX2

// Match std::lerp for finite inputs and weights in [0, 1], including opposite signs and exact endpoints.

KOTUKU_TARGET_AVX2 inline __m256d filter_simd_lerp(__m256d A, __m256d B, __m256d T)
{
   const auto zero = _mm256_setzero_pd(), one = _mm256_set1_pd(1);
   const auto low = _mm256_min_pd(A, B), high = _mm256_max_pd(A, B);
   const auto opposite = _mm256_and_pd(_mm256_cmp_pd(low, zero, _CMP_LE_OQ), _mm256_cmp_pd(high, zero, _CMP_GE_OQ));
   const auto weighted = _mm256_add_pd(_mm256_mul_pd(T, B), _mm256_mul_pd(_mm256_sub_pd(one, T), A));
#if defined(_MSC_VER) and !defined(__clang__)
   auto same = _mm256_fmadd_pd(T, _mm256_sub_pd(B, A), A);
#else
   auto same = _mm256_add_pd(A, _mm256_mul_pd(T, _mm256_sub_pd(B, A)));
#endif
   // For 0 <= T <= 1 the same-sign result lies on the A side of B, up to rounding at the endpoint.
   same = _mm256_max_pd(low, _mm256_min_pd(high, same));
   return _mm256_blendv_pd(same, weighted, _mm256_or_pd(opposite, _mm256_cmp_pd(T, one, _CMP_EQ_OQ)));
}

#endif
