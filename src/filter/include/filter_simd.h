// Copyright Paul Manias (c) 2026.  SPDX-License-Identifier: LGPL-3.0-or-later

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
