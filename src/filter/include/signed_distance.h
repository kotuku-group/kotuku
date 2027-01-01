// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Euclidean distance transforms over packed, row-major fields. Pixel centres have integer coordinates.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#ifndef IS
#define IS ==
#endif

#include "../../link/simd_avx2.h"

namespace signed_distance {

constexpr float INF_SENTINEL = 1e20f;

// Mask reads by a result lie within these Chebyshev distances of the range, in pixels.  A binary result reads the side
// of its nearest opposite pixel, which lies within half a pixel of the range.  An anti-aliased result that is closer
// than the range has its nearest straddling seed within RANGE + SEED_SLACK.  Its edge search reaches
// PROJECTION_PASSES neighbourhoods up to PROJECTION_STEP pixels apart, and each reconstruction reads the mask within
// STENCIL pixels of its patch.  Results that would read further are clamped to the range.

constexpr int PROJECTION_STEP = 12, PROJECTION_PASSES = 2;
constexpr int SEED_SLACK = 4, STENCIL = 5;
constexpr int BINARY_REACH = 1;
constexpr int ANTI_ALIASED_REACH = SEED_SLACK + 1 + PROJECTION_PASSES * (PROJECTION_STEP + 1) + STENCIL;

enum class mode { SIGNED, INSIDE, OUTSIDE, UNSIGNED };
enum class precision { BINARY, ANTI_ALIASED };

struct nearest_seed {
   int X = -1, Y = -1;
   bool Tied = false;
};

struct gradient {
   float X = 0, Y = 0;
};

struct workspace_budget {
   size_t Remaining;
   size_t Workers;
   bool Exhausted = false;

   bool claim(size_t Count, size_t ElementBytes) {
      if (Count > Remaining / ElementBytes) {
         Exhausted = true;
         return false;
      }
      Remaining -= Count * ElementBytes;
      return true;
   }
};

// Dispatchers call Work(Begin, End) on disjoint blocks covering [0, Count), and wait for all blocks before returning.

struct serial_dispatch {
   template <class Function>
   void operator()(int Count, const Function &Work) const { Work(0, Count); }
};

namespace detail {

constexpr double INFINITY_D = std::numeric_limits<double>::infinity();

struct line_seed {
   int Index = -1, Alternate = -1;
};

constexpr uint32_t NO_SEED = std::numeric_limits<uint32_t>::max();

struct seed_pair {
   int X = -1, Y = -1;
   // Bitmap coordinates fit in 16 bits. Pack the alternate to avoid a second image-sized position buffer.
   uint32_t Alternate = NO_SEED;

   bool tied() const { return Alternate != NO_SEED; }
   int alt_x() const { return int(Alternate & 0xffffu); }
   int alt_y() const { return int(Alternate >> 16); }
};

struct envelope {
   std::vector<int> Seeds;
   std::vector<double> Breaks;

   explicit envelope(int Length) : Seeds(Length), Breaks(size_t(Length) + 1) {}

   template <class Input, class Output>
   void transform(int Length, const Input &Sample, const Output &Store)
   {
      int last = -1;
      Breaks[0] = -INFINITY_D;
      for (int q = 0; q < Length; ++q) {
         const double value = Sample(q);
         if (not std::isfinite(value) or value >= INF_SENTINEL) continue;

         double crossing = -INFINITY_D;
         while (last >= 0) {
            const int r = Seeds[last];
            // Factoring q² - r² avoids subtracting large, nearly equal squared coordinates.
            crossing = (double(q) + r) * 0.5 + (value - Sample(r)) / (2.0 * (q - r));
            if (crossing >= Breaks[last]) break;
            --last;
         }
         Seeds[++last] = q;
         Breaks[last] = crossing;
      }

      if (last < 0) {
         for (int p = 0; p < Length; ++p) Store(p, INF_SENTINEL, line_seed{});
         return;
      }

      Breaks[last + 1] = INFINITY_D;
      int k = 0;
      for (int p = 0; p < Length; ++p) {
         while (Breaks[k + 1] < p) ++k;
         const int r = Seeds[k];
         const double dx = double(p) - r;
         const int alternate = Breaks[k + 1] IS p ? Seeds[k + 1] : -1;
         Store(p, dx * dx + Sample(r), line_seed{ r, alternate });
      }
   }
};

inline size_t area(int Width, int Height)
{
   // Match the bitmap dimension limit and leave room for the widest per-pixel buffer on a 32-bit host.
   constexpr int max_side = 65535;
   constexpr size_t max_pixels = size_t(std::numeric_limits<std::ptrdiff_t>::max()) / sizeof(seed_pair);
   if (Width <= 0 or Height <= 0 or Width > max_side or Height > max_side or
       size_t(Width) > max_pixels / size_t(Height)) return 0;
   return size_t(Width) * Height;
}

constexpr int TILE = 32;

inline int tile_count(int Length) { return 1 + (Length - 1) / TILE; }

// Blocked 32 x 32 transpose kernels (scalar, SSE2, AVX2, NEON).  Src holds a tile at (x0, y0) with row stride
// SrcStride; Dst holds the transposed tile at (y0, x0) with row stride DstStride.

template <class Real>
inline void transpose_tile_scalar(const Real *Src, int SrcStride, Real *Dst, int DstStride, int TileW, int TileH)
{
   for (int y = 0; y < TileH; ++y) {
      const Real *src_row = Src + size_t(y) * SrcStride;
      for (int x = 0; x < TileW; ++x) Dst[size_t(x) * DstStride + y] = src_row[x];
   }
}

#ifdef KOTUKU_SSE2

inline void transpose_tile_f32_sse2(const float *Src, int SrcStride, float *Dst, int DstStride, int TileW, int TileH)
{
   const int w4 = TileW & ~3, h4 = TileH & ~3;
   for (int y = 0; y < h4; y += 4) {
      const float *s0 = Src + size_t(y) * SrcStride;
      const float *s1 = s0 + SrcStride;
      const float *s2 = s1 + SrcStride;
      const float *s3 = s2 + SrcStride;
      for (int x = 0; x < w4; x += 4) {
         __m128 r0 = _mm_loadu_ps(s0 + x);
         __m128 r1 = _mm_loadu_ps(s1 + x);
         __m128 r2 = _mm_loadu_ps(s2 + x);
         __m128 r3 = _mm_loadu_ps(s3 + x);
         _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
         float *d = Dst + size_t(x) * DstStride + y;
         _mm_storeu_ps(d, r0);
         _mm_storeu_ps(d + DstStride, r1);
         _mm_storeu_ps(d + size_t(DstStride) * 2, r2);
         _mm_storeu_ps(d + size_t(DstStride) * 3, r3);
      }
      for (int x = w4; x < TileW; ++x) {
         float *d = Dst + size_t(x) * DstStride + y;
         d[0] = s0[x];
         d[1] = s1[x];
         d[2] = s2[x];
         d[3] = s3[x];
      }
   }
   for (int y = h4; y < TileH; ++y) {
      const float *src_row = Src + size_t(y) * SrcStride;
      for (int x = 0; x < TileW; ++x) Dst[size_t(x) * DstStride + y] = src_row[x];
   }
}

inline void transpose_tile_f64_sse2(const double *Src, int SrcStride, double *Dst, int DstStride, int TileW, int TileH)
{
   const int w2 = TileW & ~1, h2 = TileH & ~1;
   for (int y = 0; y < h2; y += 2) {
      const double *s0 = Src + size_t(y) * SrcStride;
      const double *s1 = s0 + SrcStride;
      for (int x = 0; x < w2; x += 2) {
         const __m128d r0 = _mm_loadu_pd(s0 + x);
         const __m128d r1 = _mm_loadu_pd(s1 + x);
         double *d = Dst + size_t(x) * DstStride + y;
         _mm_storeu_pd(d, _mm_unpacklo_pd(r0, r1));
         _mm_storeu_pd(d + DstStride, _mm_unpackhi_pd(r0, r1));
      }
      if (w2 < TileW) {
         double *d = Dst + size_t(w2) * DstStride + y;
         d[0] = s0[w2];
         d[1] = s1[w2];
      }
   }
   if (h2 < TileH) {
      const double *src_row = Src + size_t(h2) * SrcStride;
      for (int x = 0; x < TileW; ++x) Dst[size_t(x) * DstStride + h2] = src_row[x];
   }
}

#endif // KOTUKU_SSE2

#ifdef KOTUKU_AVX2

KOTUKU_TARGET_AVX2 inline void transpose_tile_f32_avx2(const float *Src, int SrcStride, float *Dst, int DstStride,
   int TileW, int TileH)
{
   const int w8 = TileW & ~7, h8 = TileH & ~7;
   for (int y = 0; y < h8; y += 8) {
      const float *s0 = Src + size_t(y) * SrcStride;
      const float *s1 = s0 + SrcStride;
      const float *s2 = s1 + SrcStride;
      const float *s3 = s2 + SrcStride;
      const float *s4 = s3 + SrcStride;
      const float *s5 = s4 + SrcStride;
      const float *s6 = s5 + SrcStride;
      const float *s7 = s6 + SrcStride;
      for (int x = 0; x < w8; x += 8) {
         const __m256 r0 = _mm256_loadu_ps(s0 + x);
         const __m256 r1 = _mm256_loadu_ps(s1 + x);
         const __m256 r2 = _mm256_loadu_ps(s2 + x);
         const __m256 r3 = _mm256_loadu_ps(s3 + x);
         const __m256 r4 = _mm256_loadu_ps(s4 + x);
         const __m256 r5 = _mm256_loadu_ps(s5 + x);
         const __m256 r6 = _mm256_loadu_ps(s6 + x);
         const __m256 r7 = _mm256_loadu_ps(s7 + x);

         const __m256 t0 = _mm256_unpacklo_ps(r0, r1);
         const __m256 t1 = _mm256_unpackhi_ps(r0, r1);
         const __m256 t2 = _mm256_unpacklo_ps(r2, r3);
         const __m256 t3 = _mm256_unpackhi_ps(r2, r3);
         const __m256 t4 = _mm256_unpacklo_ps(r4, r5);
         const __m256 t5 = _mm256_unpackhi_ps(r4, r5);
         const __m256 t6 = _mm256_unpacklo_ps(r6, r7);
         const __m256 t7 = _mm256_unpackhi_ps(r6, r7);

         const __m256 q0 = _mm256_shuffle_ps(t0, t2, _MM_SHUFFLE(1, 0, 1, 0));
         const __m256 q1 = _mm256_shuffle_ps(t0, t2, _MM_SHUFFLE(3, 2, 3, 2));
         const __m256 q2 = _mm256_shuffle_ps(t1, t3, _MM_SHUFFLE(1, 0, 1, 0));
         const __m256 q3 = _mm256_shuffle_ps(t1, t3, _MM_SHUFFLE(3, 2, 3, 2));
         const __m256 q4 = _mm256_shuffle_ps(t4, t6, _MM_SHUFFLE(1, 0, 1, 0));
         const __m256 q5 = _mm256_shuffle_ps(t4, t6, _MM_SHUFFLE(3, 2, 3, 2));
         const __m256 q6 = _mm256_shuffle_ps(t5, t7, _MM_SHUFFLE(1, 0, 1, 0));
         const __m256 q7 = _mm256_shuffle_ps(t5, t7, _MM_SHUFFLE(3, 2, 3, 2));

         float *d = Dst + size_t(x) * DstStride + y;
         _mm256_storeu_ps(d, _mm256_permute2f128_ps(q0, q4, 0x20));
         _mm256_storeu_ps(d + DstStride, _mm256_permute2f128_ps(q1, q5, 0x20));
         _mm256_storeu_ps(d + size_t(DstStride) * 2, _mm256_permute2f128_ps(q2, q6, 0x20));
         _mm256_storeu_ps(d + size_t(DstStride) * 3, _mm256_permute2f128_ps(q3, q7, 0x20));
         _mm256_storeu_ps(d + size_t(DstStride) * 4, _mm256_permute2f128_ps(q0, q4, 0x31));
         _mm256_storeu_ps(d + size_t(DstStride) * 5, _mm256_permute2f128_ps(q1, q5, 0x31));
         _mm256_storeu_ps(d + size_t(DstStride) * 6, _mm256_permute2f128_ps(q2, q6, 0x31));
         _mm256_storeu_ps(d + size_t(DstStride) * 7, _mm256_permute2f128_ps(q3, q7, 0x31));
      }
      if (w8 < TileW) {
         transpose_tile_f32_sse2(Src + size_t(y) * SrcStride + w8, SrcStride,
            Dst + size_t(w8) * DstStride + y, DstStride, TileW - w8, 8);
      }
   }
   if (h8 < TileH) {
      transpose_tile_f32_sse2(Src + size_t(h8) * SrcStride, SrcStride, Dst + h8, DstStride, TileW, TileH - h8);
   }
}

KOTUKU_TARGET_AVX2 inline void transpose_tile_f64_avx2(const double *Src, int SrcStride, double *Dst, int DstStride,
   int TileW, int TileH)
{
   const int w4 = TileW & ~3, h4 = TileH & ~3;
   for (int y = 0; y < h4; y += 4) {
      const double *s0 = Src + size_t(y) * SrcStride;
      const double *s1 = s0 + SrcStride;
      const double *s2 = s1 + SrcStride;
      const double *s3 = s2 + SrcStride;
      for (int x = 0; x < w4; x += 4) {
         const __m256d r0 = _mm256_loadu_pd(s0 + x);
         const __m256d r1 = _mm256_loadu_pd(s1 + x);
         const __m256d r2 = _mm256_loadu_pd(s2 + x);
         const __m256d r3 = _mm256_loadu_pd(s3 + x);

         const __m256d t0 = _mm256_unpacklo_pd(r0, r1);
         const __m256d t1 = _mm256_unpackhi_pd(r0, r1);
         const __m256d t2 = _mm256_unpacklo_pd(r2, r3);
         const __m256d t3 = _mm256_unpackhi_pd(r2, r3);

         double *d = Dst + size_t(x) * DstStride + y;
         _mm256_storeu_pd(d, _mm256_permute2f128_pd(t0, t2, 0x20));
         _mm256_storeu_pd(d + DstStride, _mm256_permute2f128_pd(t1, t3, 0x20));
         _mm256_storeu_pd(d + size_t(DstStride) * 2, _mm256_permute2f128_pd(t0, t2, 0x31));
         _mm256_storeu_pd(d + size_t(DstStride) * 3, _mm256_permute2f128_pd(t1, t3, 0x31));
      }
      if (w4 < TileW) {
         transpose_tile_f64_sse2(Src + size_t(y) * SrcStride + w4, SrcStride,
            Dst + size_t(w4) * DstStride + y, DstStride, TileW - w4, 4);
      }
   }
   if (h4 < TileH) {
      transpose_tile_f64_sse2(Src + size_t(h4) * SrcStride, SrcStride, Dst + h4, DstStride, TileW, TileH - h4);
   }
}

#endif // KOTUKU_AVX2

#ifdef KOTUKU_NEON

inline void transpose_tile_f32_neon(const float *Src, int SrcStride, float *Dst, int DstStride, int TileW, int TileH)
{
   const int w4 = TileW & ~3, h4 = TileH & ~3;
   for (int y = 0; y < h4; y += 4) {
      const float *s0 = Src + size_t(y) * SrcStride;
      const float *s1 = s0 + SrcStride;
      const float *s2 = s1 + SrcStride;
      const float *s3 = s2 + SrcStride;
      for (int x = 0; x < w4; x += 4) {
         const float32x4_t r0 = vld1q_f32(s0 + x);
         const float32x4_t r1 = vld1q_f32(s1 + x);
         const float32x4_t r2 = vld1q_f32(s2 + x);
         const float32x4_t r3 = vld1q_f32(s3 + x);
         const float32x4x2_t t01 = vtrnq_f32(r0, r1);
         const float32x4x2_t t23 = vtrnq_f32(r2, r3);
         float *d = Dst + size_t(x) * DstStride + y;
         vst1q_f32(d, vcombine_f32(vget_low_f32(t01.val[0]), vget_low_f32(t23.val[0])));
         vst1q_f32(d + DstStride, vcombine_f32(vget_low_f32(t01.val[1]), vget_low_f32(t23.val[1])));
         vst1q_f32(d + size_t(DstStride) * 2, vcombine_f32(vget_high_f32(t01.val[0]), vget_high_f32(t23.val[0])));
         vst1q_f32(d + size_t(DstStride) * 3, vcombine_f32(vget_high_f32(t01.val[1]), vget_high_f32(t23.val[1])));
      }
      for (int x = w4; x < TileW; ++x) {
         float *d = Dst + size_t(x) * DstStride + y;
         d[0] = s0[x];
         d[1] = s1[x];
         d[2] = s2[x];
         d[3] = s3[x];
      }
   }
   for (int y = h4; y < TileH; ++y) {
      const float *src_row = Src + size_t(y) * SrcStride;
      for (int x = 0; x < TileW; ++x) Dst[size_t(x) * DstStride + y] = src_row[x];
   }
}

#ifdef KOTUKU_NEON64
inline void transpose_tile_f64_neon(const double *Src, int SrcStride, double *Dst, int DstStride, int TileW, int TileH)
{
   const int w2 = TileW & ~1, h2 = TileH & ~1;
   for (int y = 0; y < h2; y += 2) {
      const double *s0 = Src + size_t(y) * SrcStride;
      const double *s1 = s0 + SrcStride;
      for (int x = 0; x < w2; x += 2) {
         const float64x2_t r0 = vld1q_f64(s0 + x);
         const float64x2_t r1 = vld1q_f64(s1 + x);
         double *d = Dst + size_t(x) * DstStride + y;
         vst1q_f64(d, vtrn1q_f64(r0, r1));
         vst1q_f64(d + DstStride, vtrn2q_f64(r0, r1));
      }
      if (w2 < TileW) {
         double *d = Dst + size_t(w2) * DstStride + y;
         d[0] = s0[w2];
         d[1] = s1[w2];
      }
   }
   if (h2 < TileH) {
      const double *src_row = Src + size_t(h2) * SrcStride;
      for (int x = 0; x < TileW; ++x) Dst[size_t(x) * DstStride + h2] = src_row[x];
   }
}
#endif // KOTUKU_NEON64

#endif // KOTUKU_NEON

template <class Real, class Dispatch>
inline void transpose_2d(const Real *Src, Real *Dst, int Width, int Height, const Dispatch &Run)
{
   const int tiles_x = tile_count(Width);
   const int tiles_y = tile_count(Height);
#ifdef KOTUKU_AVX2
   const bool use_avx2 = simd_has_avx2();
#endif
   Run(tiles_y, [&](int Begin, int End) {
      for (int by = Begin; by < End; ++by) {
         const int y0 = by * TILE, tile_h = std::min(TILE, Height - y0);
         for (int bx = 0; bx < tiles_x; ++bx) {
            const int x0 = bx * TILE, tile_w = std::min(TILE, Width - x0);
            const Real *src_tile = Src + size_t(y0) * Width + x0;
            Real *dst_tile = Dst + size_t(x0) * Height + y0;
            if constexpr (std::is_same_v<Real, float>) {
#ifdef KOTUKU_AVX2
               if (use_avx2) transpose_tile_f32_avx2(src_tile, Width, dst_tile, Height, tile_w, tile_h);
               else transpose_tile_f32_sse2(src_tile, Width, dst_tile, Height, tile_w, tile_h);
#elif defined(KOTUKU_SSE2)
               transpose_tile_f32_sse2(src_tile, Width, dst_tile, Height, tile_w, tile_h);
#elif defined(KOTUKU_NEON)
               transpose_tile_f32_neon(src_tile, Width, dst_tile, Height, tile_w, tile_h);
#else
               transpose_tile_scalar(src_tile, Width, dst_tile, Height, tile_w, tile_h);
#endif
            }
            else {
#ifdef KOTUKU_AVX2
               if (use_avx2) transpose_tile_f64_avx2(src_tile, Width, dst_tile, Height, tile_w, tile_h);
               else transpose_tile_f64_sse2(src_tile, Width, dst_tile, Height, tile_w, tile_h);
#elif defined(KOTUKU_SSE2)
               transpose_tile_f64_sse2(src_tile, Width, dst_tile, Height, tile_w, tile_h);
#elif defined(KOTUKU_NEON64)
               transpose_tile_f64_neon(src_tile, Width, dst_tile, Height, tile_w, tile_h);
#else
               transpose_tile_scalar(src_tile, Width, dst_tile, Height, tile_w, tile_h);
#endif
            }
         }
      }
   });
}

template <class Real = double>
struct transform_buffers {
   std::vector<Real> Rows, Columns;
   std::vector<line_seed> RowSeeds;
   std::vector<seed_pair> ColumnSeeds;

   template <class Dispatch, class Input>
   void run_passes(int Width, int Height, bool Argmin, const Dispatch &Run, const Input &Sample)
   {
      const size_t count = size_t(Width) * Height;
      Rows.resize(count);
      Columns.resize(count);
      if (Argmin) {
         RowSeeds.resize(count);
         ColumnSeeds.resize(count);
      }

      Run(Height, [&](int Begin, int End) {
         envelope work(Width);
         for (int y = Begin; y < End; ++y) {
            const size_t row = size_t(y) * Width;
            work.transform(Width, [&](int X) { return Sample(row + X); },
               [&](int X, double Squared, line_seed Seed) {
                  Rows[row + X] = Real(Squared);
                  if (Argmin) RowSeeds[row + X] = Seed;
               });
         }
      });

      transpose_2d(Rows.data(), Columns.data(), Width, Height, Run);

      Run(Width, [&](int Begin, int End) {
         envelope work(Height);
         for (int x = Begin; x < End; ++x) {
            const size_t column = size_t(x) * Height;
            work.transform(Height, [&](int Y) { return double(Columns[column + Y]); },
               [&](int Y, double Squared, line_seed Seed) {
                  Rows[column + Y] = Real(Squared);
                  if (Argmin) {
                     seed_pair nearest;
                     if (Seed.Index >= 0) {
                        const auto horizontal = RowSeeds[size_t(Seed.Index) * Width + x];
                        nearest = { horizontal.Index, Seed.Index };
                        if (Seed.Alternate >= 0) {
                           const int other_x = RowSeeds[size_t(Seed.Alternate) * Width + x].Index;
                           nearest.Alternate = (uint32_t(Seed.Alternate) << 16) | uint32_t(other_x);
                        }
                        else if (horizontal.Alternate >= 0) {
                           nearest.Alternate = (uint32_t(Seed.Index) << 16) | uint32_t(horizontal.Alternate);
                        }
                     }
                     ColumnSeeds[column + Y] = nearest;
                  }
               });
         }
      });
   }

   template <class Dispatch, class Input>
   void transform_row_major(int Width, int Height, const Dispatch &Run, const Input &Sample)
   {
      run_passes(Width, Height, false, Run, Sample);
      transpose_2d(Rows.data(), Columns.data(), Height, Width, Run);
   }

   template <class Dispatch, class Input, class Output>
   void transform(int Width, int Height, bool Argmin, const Dispatch &Run, const Input &Sample, const Output &Store)
   {
      run_passes(Width, Height, Argmin, Run, Sample);

      // Transpose back in blocks and consume the result directly in the caller's output.
      Run(tile_count(Height), [&](int Begin, int End) {
         for (int by = Begin; by < End; ++by) {
            const int y0 = by * TILE, y1 = y0 + std::min(TILE, Height - y0);
            for (int bx = 0; bx < tile_count(Width); ++bx) {
               const int x0 = bx * TILE, x1 = x0 + std::min(TILE, Width - x0);
               for (int y = y0; y < y1; ++y) {
                  for (int x = x0; x < x1; ++x) {
                     const size_t column = size_t(x) * Height + y;
                     Store(x, y, double(Rows[column]), Argmin ? ColumnSeeds[column] : seed_pair{});
                  }
               }
            }
         }
      });
   }
};

} // namespace detail

// Non-finite values and values at or above INF_SENTINEL are missing seeds. Ties choose the first seed, ordered by
// row then column in 2D. A line with no seeds emits INF_SENTINEL and index -1. Input and output may share storage.

inline bool edt_1d_argmin(std::span<const float> Input, std::span<float> Squared, std::span<int> Indices)
{
   if (Input.size() > size_t(std::numeric_limits<int>::max()) or Squared.size() != Input.size() or
       (not Indices.empty() and Indices.size() != Input.size())) return false;
   if (Input.empty()) return true;
   const int length = int(Input.size());
   detail::envelope work(length);
   // Keep the costs stable during evaluation even if the output aliases the input.
   const std::vector<float> costs(Input.begin(), Input.end());
   work.transform(length, [&](int P) { return costs[P]; }, [&](int P, double Value, detail::line_seed Seed) {
      Squared[P] = float(Value);
      if (not Indices.empty()) Indices[P] = Seed.Index;
   });
   return true;
}

inline bool edt_1d(std::span<const float> Input, std::span<float> Squared)
{
   return edt_1d_argmin(Input, Squared, {});
}

template <class Dispatch = serial_dispatch>
inline bool edt_2d_argmin(std::span<const float> Input, int Width, int Height, std::span<float> Squared,
   std::span<nearest_seed> Seeds, const Dispatch &Run = {})
{
   const size_t count = detail::area(Width, Height);
   if (not count or Input.size() != count or Squared.size() != count or
       (not Seeds.empty() and Seeds.size() != count)) return false;
   detail::transform_buffers work;
   work.transform(Width, Height, not Seeds.empty(), Run, [&](size_t I) { return Input[I]; },
      [&](int X, int Y, double Value, detail::seed_pair Seed) {
         const size_t i = size_t(Y) * Width + X;
         Squared[i] = float(Value);
         if (not Seeds.empty()) Seeds[i] = { Seed.X, Seed.Y, Seed.tied() };
      });
   return true;
}

template <class Dispatch = serial_dispatch>
inline bool edt_squared_2d(std::span<const float> Input, int Width, int Height, std::span<float> Squared,
   const Dispatch &Run = {})
{
   return edt_2d_argmin(Input, Width, Height, Squared, {}, Run);
}

// Invert the area of a unit square cut by a straight edge with outward unit normal (NX, NY).

inline double gustavson_edge_df(double NX, double NY, double Coverage)
{
   double major = std::abs(NX), minor = std::abs(NY);
   if (major < minor) std::swap(major, minor);
   const double alpha = std::clamp(Coverage, 0.0, 1.0);
   if (major < 1e-5) return 0.5 - alpha;
   const double corner = minor / (2 * major);
   if (alpha < corner) return 0.5 * (major + minor) - std::sqrt(2 * major * minor * alpha);
   if (alpha <= 1 - corner) return (0.5 - alpha) * major;
   return std::sqrt(2 * major * minor * (1 - alpha)) - 0.5 * (major + minor);
}

namespace detail {

constexpr uint8_t INSIDE = 1, STRADDLING = 2, PARTIAL = 4;
constexpr std::array<int, 4> STEP_X{ -1, 1, 0, 0 }, STEP_Y{ 0, 0, -1, 1 };

struct mask_view {
   std::span<const float> Values;
   int Width, Height;
   double Threshold, Missing;

   bool contains(int X, int Y) const { return X >= 0 and Y >= 0 and X < Width and Y < Height; }
   size_t index(int X, int Y) const { return size_t(Y) * Width + X; }

   double sample(size_t I) const
   {
      const float value = Values[I];
      return std::isfinite(value) ? double(value) : Missing;
   }

   double clamped(int X, int Y) const
   {
      return sample(index(std::clamp(X, 0, Width - 1), std::clamp(Y, 0, Height - 1)));
   }
};

// A local contour can be a point with an outward normal, or a graph v = f(u) with degree at most four.
// For a graph, U is tangent to the dominant pixel axis, V points to the outside, and |u| <= Extent.

enum class edge_model : uint8_t { NONE, POINT, TANGENT, SCALAR, COVERAGE };

struct edge {
   float X = 0, Y = 0, NX = 0, NY = 0;
   float Offset = 0, Slope = 0, Curve = 0, Extent = 0;
   edge_model Model = edge_model::NONE;
   float Cubic = 0, Quartic = 0;

   double height(double U) const { return ((Quartic * U + Cubic) * U + Curve) * U * U + Slope * U + Offset; }
   double slope(double U) const { return ((4 * Quartic * U + 3 * Cubic) * U + 2 * Curve) * U + Slope; }
   double curvature(double U) const { return (12 * Quartic * U + 6 * Cubic) * U + 2 * Curve; }
};

inline bool coverage_graph(const mask_view &Mask, int X, int Y, bool AcrossX, double Normal, edge &Edge)
{
   const int sign = Normal < 0 ? -1 : 1;
   const int u_x = not AcrossX, u_y = AcrossX;
   const int v_x = AcrossX ? sign : 0, v_y = AcrossX ? 0 : sign;
   constexpr int depth = STENCIL;

   // Sum the coverage along the dominant normal axis. Monotonic columns with solid and empty ends ensure that the
   // sums measure one edge, including where it passes through more than one partially covered pixel.
   const auto column = [&](int U) {
      const int x = X + U * u_x, y = Y + U * u_y;
      if (not Mask.contains(x - depth * v_x, y - depth * v_y) or
          not Mask.contains(x + depth * v_x, y + depth * v_y)) return INFINITY_D;
      double previous = 1, sum = -depth - 0.5;
      for (int v = -depth; v <= depth; ++v) {
         const double a = Mask.sample(Mask.index(x + v * v_x, y + v * v_y));
         if (a < 0 or a > previous or (v IS -depth and a != 1) or (v IS depth and a != 0)) return INFINITY_D;
         sum += a;
         previous = a;
      }
      return sum;
   };

   const double left = column(-1), centre = column(0), right = column(1);
   if (not std::isfinite(left + centre + right)) return false;

   double slope = (right - left) * 0.5, curve = (right + left) * 0.5 - centre, cubic = 0, quartic = 0;
   if (std::abs(curve) > 0.35 or std::abs(slope) > 1.25) return false;

   // Interpolate the column averages with a quadratic, or a quartic when two more reliable columns are available.
   // Deconvolve the unit box by removing the contribution of its second and fourth moments (1/12 and 1/80).
   const double far_left = column(-2), far_right = column(2);
   if (std::isfinite(far_left + far_right)) {
      const double odd = far_right - far_left, even = far_right + far_left - 2 * centre;
      const double c3 = (odd - 4 * slope) / 12, c4 = (even - 8 * curve) / 24;
      if (std::abs(c3) <= 0.07 and std::abs(c4) <= 0.035) {
         cubic = c3;
         quartic = c4;
         slope -= 1.25 * cubic;
         curve -= 1.5 * quartic;
      }
   }
   const double offset = centre - curve / 12 - quartic / 80;
   if (std::abs(offset) > 1.5) return false;
   Edge = { 0, 0, float(v_x), float(v_y), float(offset), float(slope), float(curve), 1.25f, edge_model::COVERAGE,
      float(cubic), float(quartic) };
   return true;
}

inline bool scalar_graph(const mask_view &Mask, int X, int Y, double NX, double NY, edge &Edge)
{
   const bool across_x = std::abs(NX) >= std::abs(NY);
   const int sign = (across_x ? NX : NY) < 0 ? -1 : 1;
   const int u_x = not across_x, u_y = across_x;
   const int v_x = across_x ? sign : 0, v_y = across_x ? 0 : sign;
   std::array<double, 3> heights;
   for (int u = -1; u <= 1; ++u) {
      const int x = X + u * u_x, y = Y + u * u_y;
      if (not Mask.contains(x, y)) return false;
      const double centre = Mask.sample(Mask.index(x, y));
      const int direction = centre >= Mask.Threshold ? 1 : -1;
      double last = centre;
      bool found = false;
      for (int j = 1; j <= 2; ++j) {
         const int v = j * direction;
         if (not Mask.contains(x + v * v_x, y + v * v_y)) break;
         const double next = Mask.sample(Mask.index(x + v * v_x, y + v * v_y));
         if ((next >= Mask.Threshold) != (last >= Mask.Threshold)) {
            heights[u + 1] = v - direction + direction * (Mask.Threshold - last) / (next - last);
            found = true;
            break;
         }
         last = next;
      }
      if (not found) return false;
   }
   const double slope = (heights[2] - heights[0]) * 0.5;
   const double curve = (heights[2] + heights[0]) * 0.5 - heights[1];
   if (std::abs(slope) > 1.25 or std::abs(curve) > 0.35) return false;
   Edge = { 0, 0, float(v_x), float(v_y), float(heights[1]), float(slope), float(curve), 1.0f, edge_model::SCALAR };
   return true;
}

inline edge reconstruct_edge(const mask_view &Mask, std::span<const uint8_t> Flags, int X, int Y)
{
   const auto i = Mask.index(X, Y);
   const double centre = Mask.sample(i);
   const bool inside = Flags[i] & INSIDE;
   const bool straddling = Flags[i] & STRADDLING;
   const bool partial = Flags[i] & PARTIAL;

   bool partial_crossing = partial;
   double cross_x = 0, cross_y = 0, crossing = INFINITY_D;

   for (int k = 0; k < 4; ++k) {
      const int x = X + STEP_X[k], y = Y + STEP_Y[k];
      if (not Mask.contains(x, y)) continue;
      const size_t j = Mask.index(x, y);
      if (bool(Flags[j] & INSIDE) IS inside) continue;

      const double neighbour = Mask.sample(j);
      if (neighbour > 0 and neighbour < 1) partial_crossing = true;
      const double t = (Mask.Threshold - centre) / (neighbour - centre);
      if (t < crossing) {
         crossing = t;
         cross_x = STEP_X[k];
         cross_y = STEP_Y[k];
      }
   }
   const double nw = Mask.clamped(X - 1, Y - 1), ne = Mask.clamped(X + 1, Y - 1);
   const double sw = Mask.clamped(X - 1, Y + 1), se = Mask.clamped(X + 1, Y + 1);
   const double gx = (3 * ((nw - ne) + (sw - se)) + 10 * (Mask.clamped(X - 1, Y) - Mask.clamped(X + 1, Y))) / 32;
   const double gy = (3 * ((nw - sw) + (ne - se)) + 10 * (Mask.clamped(X, Y - 1) - Mask.clamped(X, Y + 1))) / 32;
   const double length = std::hypot(gx, gy);
   const double nx = length > 0 ? gx / length : (inside ? cross_x : -cross_x);
   const double ny = length > 0 ? gy / length : (inside ? cross_y : -cross_y);

   edge result;
   if (Mask.Threshold IS 0.5 and partial_crossing and length > 1e-5) {
      const bool across_x = std::abs(nx) >= std::abs(ny);
      const bool primary = coverage_graph(Mask, X, Y, across_x, across_x ? nx : ny, result);
      if (primary and std::abs(result.Slope) < 0.8f) return result;
      edge other;
      if (coverage_graph(Mask, X, Y, not across_x, across_x ? ny : nx, other) and
          (not primary or std::abs(other.Slope) < std::abs(result.Slope))) return other;
      if (primary) return result;
   }
   if (straddling and length > 1e-5 and (partial_crossing or Mask.Threshold != 0.5) and
       scalar_graph(Mask, X, Y, nx, ny, result)) return result;

   if (Mask.Threshold IS 0.5 and partial and (length >= 0.45 or length < 1e-5)) {
      const double offset = gustavson_edge_df(nx, ny, centre);
      return { float(-offset * nx), float(-offset * ny), float(nx), float(ny), 0, 0, 0, 0, edge_model::POINT };
   }

   if (straddling) {
      if (Mask.Threshold IS 0.5 and not partial_crossing) {
         return { float(0.5 * cross_x), float(0.5 * cross_y), float(nx), float(ny), 0, 0, 0, 0, edge_model::POINT };
      }

      // An axial crossing is bracketed even when a shallow field or a corner makes the Scharr extrapolation unstable.
      const double x = crossing * cross_x, y = crossing * cross_y;
      if (length <= 1e-5) return { float(x), float(y), float(nx), float(ny), 0, 0, 0, 0, edge_model::POINT };
      const bool across_x = std::abs(nx) >= std::abs(ny);
      const double sign = (across_x ? nx : ny) < 0 ? -1 : 1;
      const double slope = across_x ? -ny / std::abs(nx) : -nx / std::abs(ny);
      const double offset = sign * (across_x ? x : y) - slope * (across_x ? y : x);
      return { 0, 0, float(across_x ? sign : 0), float(across_x ? 0 : sign), float(offset),
         float(slope), 0, 0.75f, edge_model::TANGENT };
   }
   return {};
}

struct edge_hit {
   double Squared = INFINITY_D, Score = INFINITY_D, Parameter = 0;
   double DX = 0, DY = 0, NX = 0, NY = 0;
   bool Tied = false, NormalValid = false;

   void consider(double X, double Y, const edge &Edge)
   {
      if (Edge.Model IS edge_model::NONE) return;
      double dx = X - Edge.X, dy = Y - Edge.Y, nx = Edge.NX, ny = Edge.NY;
      bool normal_valid = false;
      double parameter = 0, penalty = 0;
      if (Edge.Extent > 0) {
         const bool across_x = Edge.NX != 0;
         const double u = across_x ? Y : X, v = X * nx + Y * ny;
         const double slope = Edge.Slope, extent = Edge.Extent;
         double t = std::clamp((u + slope * (v - Edge.Offset)) / (1 + slope * slope), -extent, extent);
         if (std::abs(Edge.Curve) + std::abs(Edge.Cubic) + std::abs(Edge.Quartic) > 1e-7) {
            for (int i = 0; i < 4; ++i) {
               const double h = Edge.height(t) - v, dh = Edge.slope(t);
               const double denominator = 1 + dh * dh + Edge.curvature(t) * h;
               if (denominator <= 0) break;
               const double next = std::clamp(t - (t - u + h * dh) / denominator, -extent, extent);
               if (std::abs(next - t) < 1e-7) break;
               t = next;
            }
            // The projection can cease to be convex on the inside of a tight curve.
            const auto cost = [&](double T) {
               const double du = u - T, dv = v - Edge.height(T);
               return du * du + dv * dv;
            };
            if (const double negative = cost(-extent); negative < cost(t)) t = -extent;
            if (cost(extent) < cost(t)) t = extent;
         }
         const double du = u - t, dv = v - Edge.height(t);
         const double tangent = Edge.slope(t);
         normal_valid = std::abs(t) < extent;
         parameter = t;
         // Overlapping fits are most reliable near their centre. Keep the measured distance independent of this
         // preference, and avoid letting a distant extrapolation win by a fraction of a pixel.
         if (Edge.Model IS edge_model::COVERAGE and (Edge.Curve != 0 or Edge.Cubic != 0 or Edge.Quartic != 0)) {
            const double t2 = t * t;
            const double fit_error = Edge.Cubic IS 0 and Edge.Quartic IS 0 ? 0.01 : 0;
            penalty = (1 + std::abs(dv)) * (0.10 * t2 * t2 + fit_error);
         }
         dx = across_x ? dv * nx : du;
         dy = across_x ? du : dv * ny;
         if (across_x) ny = -tangent;
         else nx = -tangent;
      }

      const double squared = dx * dx + dy * dy, score = squared + penalty;
      if (std::abs(score - Score) <= 1e-10) {
         const double sx = dx - DX, sy = dy - DY;
         if (sx * sx + sy * sy > 1e-8) Tied = true;
      }
      else if (score < Score) {
         Squared = squared;
         Score = score;
         Parameter = parameter;
         DX = dx;
         DY = dy;
         NX = nx;
         NY = ny;
         Tied = false;
         NormalValid = normal_valid;
      }
   }
};

struct edge_table {
   std::vector<int> Indices;
   std::vector<size_t> Rows;
   std::unique_ptr<edge[]> Edges;

   const edge * find(const mask_view &Mask, int X, int Y) const
   {
      if (not Mask.contains(X, Y)) return nullptr;
      const int i = Indices[Mask.index(X, Y)];
      return i >= 0 ? &Edges[Rows[Y] + i] : nullptr;
   }
};

inline edge_hit nearest_edge(const mask_view &Mask, const edge_table &Edges, int X, int Y, seed_pair Seed,
   bool Inside)
{
   edge_hit fitted, scalar, fallback;
   int fit_x = Seed.X, fit_y = Seed.Y;
   const auto consider = [&](int QX, int QY) {
      const auto edge = Edges.find(Mask, QX, QY);
      if (not edge) return;
      if (edge->Model IS edge_model::COVERAGE) {
         const double previous = fitted.Score;
         fitted.consider(X - QX, Y - QY, *edge);
         if (fitted.Score < previous) {
            fit_x = QX;
            fit_y = QY;
         }
      }
      else if (edge->Model IS edge_model::SCALAR) scalar.consider(X - QX, Y - QY, *edge);
      else fallback.consider(X - QX, Y - QY, *edge);
   };

   const auto neighbourhood = [&](int QX, int QY) {
      consider(QX, QY);
      for (int k = 0; k < 4; ++k) consider(QX + STEP_X[k], QY + STEP_Y[k]);
   };
   consider(X, Y);
   neighbourhood(Seed.X, Seed.Y);
   if (Seed.tied()) neighbourhood(Seed.alt_x(), Seed.alt_y());
   if (not std::isfinite(fitted.Squared)) {
      // Hard crossings on multiple sides of one pixel have independent midpoints (e.g. a one-pixel-wide strip).
      const double centre = Mask.sample(Mask.index(X, Y));
      if ((Mask.Threshold IS 0.5) and (centre IS 0 or centre IS 1) and
          (std::abs(X - Seed.X) + std::abs(Y - Seed.Y) <= 1)) {
         for (int k = 0; k < 4; ++k) {
            const int qx = X + STEP_X[k], qy = Y + STEP_Y[k];
            if (not Mask.contains(qx, qy)) continue;
            const double neighbour = Mask.sample(Mask.index(qx, qy));
            if (neighbour IS 1 - centre) {
               const float sign = Inside ? 1.0f : -1.0f;
               const float dx = float(STEP_X[k]), dy = float(STEP_Y[k]);
               fallback.consider(0, 0,
                  edge{ 0.5f * dx, 0.5f * dy, dx * sign, dy * sign, 0, 0, 0, 0, edge_model::POINT });
            }
         }
      }
      const double compare = std::sqrt(fallback.Squared) + 0.1;
      return scalar.Squared <= compare * compare ? scalar : fallback;
   }

   // Integer Voronoi cells can put the initial seed several pixels along the edge from the true foot. If projection
   // lands on a patch endpoint, use its osculating circle (or tangent for a flat edge) to find a nearby fitted patch.
   // Only the locally supported patch contributes to the measured distance.
   for (int pass = 0; pass < PROJECTION_PASSES and std::abs(fitted.Parameter) > 0.4; ++pass) {
      const auto &patch = *Edges.find(Mask, fit_x, fit_y);
      const bool across_x = patch.NX != 0;
      const double u = across_x ? Y - fit_y : X - fit_x;
      const double v = (X - fit_x) * patch.NX + (Y - fit_y) * patch.NY;
      const double slope = patch.Slope, length2 = 1 + slope * slope;
      double du = (u + slope * (v - patch.Offset)) / length2;
      double dv = patch.Offset + du * slope;
      if (std::abs(patch.Curve) > 1e-5) {
         const double radius = length2 * std::sqrt(length2) / (2 * patch.Curve);
         const double cu = -slope * radius / std::sqrt(length2);
         const double cv = patch.Offset + radius / std::sqrt(length2);
         const double radial = std::hypot(u - cu, v - cv);
         if (radial < 1e-5) break;
         const double scale = std::abs(radius) / radial;
         du = cu + (u - cu) * scale;
         dv = cv + (v - cv) * scale;
      }
      if (std::abs(du) > PROJECTION_STEP or std::abs(dv) > PROJECTION_STEP) break;
      const int qx = fit_x + int(std::round(across_x ? dv * patch.NX : du));
      const int qy = fit_y + int(std::round(across_x ? du : dv * patch.NY));
      neighbourhood(qx, qy);
   }

   // Within the reconstruction error of a fallback crossing, prefer a patch supported by integrated coverage.
   const auto &other = fallback.Squared < scalar.Squared ? fallback : scalar;
   const double compare = std::sqrt(other.Squared) + 0.25;
   return fitted.Squared <= compare * compare ? fitted : other;
}

inline float distance_value(double Magnitude, double Range, bool Normalised, bool Negate)
{
   const double distance = std::min(Magnitude, Range);
   const float value = float(Normalised ? distance / Range : distance);
   return Negate ? -value : value;
}

inline void store_distance(float *Distance, gradient *Gradient, double Magnitude, double Range, mode Mode, bool Inside,
   const edge_hit &Hit, bool Normalised)
{
   if (Distance) *Distance = distance_value(Magnitude, Range, Normalised, Inside and Mode IS mode::SIGNED);
   if (not Gradient or Magnitude >= Range or Hit.Tied) return;

   if (Hit.NormalValid or Magnitude <= 1e-6) {
      const double length = std::hypot(Hit.NX, Hit.NY);
      if (length > 0) {
         const double scale = Inside and Mode != mode::SIGNED ? -1 / length : 1 / length;
         *Gradient = { float(Hit.NX * scale), float(Hit.NY * scale) };
      }
   }
   else {
      const double scale = Inside and Mode IS mode::SIGNED ? -1 / Magnitude : 1 / Magnitude;
      *Gradient = { float(Hit.DX * scale), float(Hit.DY * scale) };
   }
}

inline void classify_mask_row_scalar(const float *Mask, int Count, float Threshold, uint8_t *Sides)
{
   for (int i = 0; i < Count; ++i) {
      const float value = Mask[i];
      Sides[i] = (std::isfinite(value) and value >= Threshold) ? INSIDE : 0;
   }
}

#ifdef KOTUKU_SSE2

inline __m128i classify_mask_4_sse2(const float *Src, __m128 Thresh, __m128i AbsMask, __m128i InfMask)
{
   const __m128 v = _mm_loadu_ps(Src);
   const __m128i bits = _mm_and_si128(_mm_castps_si128(v), AbsMask);
   const __m128i finite = _mm_cmpgt_epi32(InfMask, bits);
   const __m128i ge = _mm_castps_si128(_mm_cmpge_ps(v, Thresh));
   return _mm_and_si128(finite, ge);
}

inline void classify_mask_row_sse2(const float *Mask, int Count, float Threshold, uint8_t *Sides)
{
   const __m128 thresh = _mm_set1_ps(Threshold);
   const __m128i abs_mask = _mm_set1_epi32(0x7fffffff);
   const __m128i inf_mask = _mm_set1_epi32(0x7f800000);
   const __m128i ones = _mm_set1_epi8(char(INSIDE));
   int i = 0;
   for (; i + 16 <= Count; i += 16) {
      const __m128i m0 = classify_mask_4_sse2(Mask + i, thresh, abs_mask, inf_mask);
      const __m128i m1 = classify_mask_4_sse2(Mask + i + 4, thresh, abs_mask, inf_mask);
      const __m128i m2 = classify_mask_4_sse2(Mask + i + 8, thresh, abs_mask, inf_mask);
      const __m128i m3 = classify_mask_4_sse2(Mask + i + 12, thresh, abs_mask, inf_mask);
      const __m128i packed = _mm_packs_epi16(_mm_packs_epi32(m0, m1), _mm_packs_epi32(m2, m3));
      _mm_storeu_si128((__m128i *)(Sides + i), _mm_and_si128(packed, ones));
   }
   if (i < Count) classify_mask_row_scalar(Mask + i, Count - i, Threshold, Sides + i);
}

#endif // KOTUKU_SSE2

#ifdef KOTUKU_AVX2

KOTUKU_TARGET_AVX2 inline __m256i classify_mask_8_avx2(const float *Src, __m256 Thresh, __m256i AbsMask,
   __m256i InfMask)
{
   const __m256 v = _mm256_loadu_ps(Src);
   const __m256i bits = _mm256_and_si256(_mm256_castps_si256(v), AbsMask);
   const __m256i finite = _mm256_cmpgt_epi32(InfMask, bits);
   const __m256i ge = _mm256_castps_si256(_mm256_cmp_ps(v, Thresh, _CMP_GE_OQ));
   return _mm256_and_si256(finite, ge);
}

KOTUKU_TARGET_AVX2 inline void classify_mask_row_avx2(const float *Mask, int Count, float Threshold, uint8_t *Sides)
{
   const __m256 thresh = _mm256_set1_ps(Threshold);
   const __m256i abs_mask = _mm256_set1_epi32(0x7fffffff);
   const __m256i inf_mask = _mm256_set1_epi32(0x7f800000);
   const __m256i ones = _mm256_set1_epi8(char(INSIDE));
   const __m256i perm = _mm256_setr_epi32(0, 4, 1, 5, 2, 6, 3, 7);
   int i = 0;
   for (; i + 32 <= Count; i += 32) {
      const __m256i m0 = classify_mask_8_avx2(Mask + i, thresh, abs_mask, inf_mask);
      const __m256i m1 = classify_mask_8_avx2(Mask + i + 8, thresh, abs_mask, inf_mask);
      const __m256i m2 = classify_mask_8_avx2(Mask + i + 16, thresh, abs_mask, inf_mask);
      const __m256i m3 = classify_mask_8_avx2(Mask + i + 24, thresh, abs_mask, inf_mask);
      const __m256i p01 = _mm256_packs_epi32(m0, m1);
      const __m256i p23 = _mm256_packs_epi32(m2, m3);
      const __m256i packed = _mm256_permutevar8x32_epi32(_mm256_packs_epi16(p01, p23), perm);
      _mm256_storeu_si256((__m256i *)(Sides + i), _mm256_and_si256(packed, ones));
   }
   if (i < Count) classify_mask_row_sse2(Mask + i, Count - i, Threshold, Sides + i);
}

#endif // KOTUKU_AVX2

#ifdef KOTUKU_NEON

inline uint32x4_t classify_mask_4_neon(const float *Src, float32x4_t Thresh, uint32x4_t AbsMask, uint32x4_t InfMask)
{
   const float32x4_t v = vld1q_f32(Src);
   const uint32x4_t bits = vandq_u32(vreinterpretq_u32_f32(v), AbsMask);
   const uint32x4_t finite = vcltq_u32(bits, InfMask);
   const uint32x4_t ge = vcgeq_f32(v, Thresh);
   return vandq_u32(finite, ge);
}

inline void classify_mask_row_neon(const float *Mask, int Count, float Threshold, uint8_t *Sides)
{
   const float32x4_t thresh = vdupq_n_f32(Threshold);
   const uint32x4_t abs_mask = vdupq_n_u32(0x7fffffffu);
   const uint32x4_t inf_mask = vdupq_n_u32(0x7f800000u);
   const uint8x16_t ones = vdupq_n_u8(INSIDE);
   int i = 0;
   for (; i + 16 <= Count; i += 16) {
      const uint32x4_t m0 = classify_mask_4_neon(Mask + i, thresh, abs_mask, inf_mask);
      const uint32x4_t m1 = classify_mask_4_neon(Mask + i + 4, thresh, abs_mask, inf_mask);
      const uint32x4_t m2 = classify_mask_4_neon(Mask + i + 8, thresh, abs_mask, inf_mask);
      const uint32x4_t m3 = classify_mask_4_neon(Mask + i + 12, thresh, abs_mask, inf_mask);
      const uint16x8_t p01 = vcombine_u16(vmovn_u32(m0), vmovn_u32(m1));
      const uint16x8_t p23 = vcombine_u16(vmovn_u32(m2), vmovn_u32(m3));
      const uint8x16_t packed = vcombine_u8(vmovn_u16(p01), vmovn_u16(p23));
      vst1q_u8(Sides + i, vandq_u8(packed, ones));
   }
   if (i < Count) classify_mask_row_scalar(Mask + i, Count - i, Threshold, Sides + i);
}

#endif // KOTUKU_NEON

inline void classify_mask_row(const float *Mask, int Count, float Threshold, uint8_t *Sides)
{
#ifdef KOTUKU_AVX2
   if (simd_has_avx2()) {
      classify_mask_row_avx2(Mask, Count, Threshold, Sides);
      return;
   }
#endif
#ifdef KOTUKU_SSE2
   classify_mask_row_sse2(Mask, Count, Threshold, Sides);
#elif defined(KOTUKU_NEON)
   classify_mask_row_neon(Mask, Count, Threshold, Sides);
#else
   classify_mask_row_scalar(Mask, Count, Threshold, Sides);
#endif
}

inline void binary_finish_row_scalar(const float *Squared, const uint8_t *Sides, float *Distance, int Count,
   float Range, uint8_t TargetSide, bool Negate)
{
   const float sign = Negate ? -1.0f : 1.0f;
   for (int i = 0; i < Count; ++i) {
      if (Sides[i] != TargetSide) continue;
      Distance[i] = std::min(std::sqrt(Squared[i]) - 0.5f, Range) * sign;
   }
}

#ifdef KOTUKU_SSE2

inline void binary_finish_row_sse2(const float *Squared, const uint8_t *Sides, float *Distance, int Count,
   float Range, uint8_t TargetSide, bool Negate)
{
   const __m128 half = _mm_set1_ps(0.5f);
   const __m128 vrange = _mm_set1_ps(Range);
   const __m128 sign_bit = _mm_set1_ps(Negate ? -0.0f : 0.0f);
   const __m128i zero = _mm_setzero_si128();
   const __m128i vtarget = _mm_set1_epi32(TargetSide);
   int i = 0;
   for (; i + 4 <= Count; i += 4) {
      __m128 val = _mm_min_ps(_mm_sub_ps(_mm_sqrt_ps(_mm_loadu_ps(Squared + i)), half), vrange);
      val = _mm_xor_ps(val, sign_bit);
      uint32_t s4;
      std::memcpy(&s4, Sides + i, 4);
      __m128i s = _mm_cvtsi32_si128(int(s4));
      s = _mm_unpacklo_epi8(s, zero);
      s = _mm_unpacklo_epi16(s, zero);
      const __m128 mask = _mm_castsi128_ps(_mm_cmpeq_epi32(s, vtarget));
      const __m128 old = _mm_loadu_ps(Distance + i);
      _mm_storeu_ps(Distance + i, _mm_or_ps(_mm_and_ps(mask, val), _mm_andnot_ps(mask, old)));
   }
   if (i < Count) binary_finish_row_scalar(Squared + i, Sides + i, Distance + i, Count - i, Range, TargetSide, Negate);
}

#endif // KOTUKU_SSE2

#ifdef KOTUKU_AVX2

KOTUKU_TARGET_AVX2 inline void binary_finish_row_avx2(const float *Squared, const uint8_t *Sides, float *Distance,
   int Count, float Range, uint8_t TargetSide, bool Negate)
{
   const __m256 half = _mm256_set1_ps(0.5f);
   const __m256 vrange = _mm256_set1_ps(Range);
   const __m256 sign_bit = _mm256_set1_ps(Negate ? -0.0f : 0.0f);
   const __m256i vtarget = _mm256_set1_epi32(TargetSide);
   int i = 0;
   for (; i + 8 <= Count; i += 8) {
      __m256 val = _mm256_min_ps(_mm256_sub_ps(_mm256_sqrt_ps(_mm256_loadu_ps(Squared + i)), half), vrange);
      val = _mm256_xor_ps(val, sign_bit);
      const __m128i s8 = _mm_loadl_epi64((const __m128i *)(Sides + i));
      const __m256i s = _mm256_cvtepu8_epi32(s8);
      const __m256 mask = _mm256_castsi256_ps(_mm256_cmpeq_epi32(s, vtarget));
      const __m256 old = _mm256_loadu_ps(Distance + i);
      _mm256_storeu_ps(Distance + i, _mm256_blendv_ps(old, val, mask));
   }
   if (i < Count) binary_finish_row_sse2(Squared + i, Sides + i, Distance + i, Count - i, Range, TargetSide, Negate);
}

#endif // KOTUKU_AVX2

#ifdef KOTUKU_NEON64

inline void binary_finish_row_neon(const float *Squared, const uint8_t *Sides, float *Distance, int Count,
   float Range, uint8_t TargetSide, bool Negate)
{
   const float32x4_t half = vdupq_n_f32(0.5f);
   const float32x4_t vrange = vdupq_n_f32(Range);
   const uint32x4_t vtarget = vdupq_n_u32(TargetSide);
   int i = 0;
   for (; i + 4 <= Count; i += 4) {
      float32x4_t val = vminq_f32(vsubq_f32(vsqrtq_f32(vld1q_f32(Squared + i)), half), vrange);
      if (Negate) val = vnegq_f32(val);
      uint32_t s4;
      std::memcpy(&s4, Sides + i, 4);
      const uint8x8_t s8 = vreinterpret_u8_u32(vdup_n_u32(s4));
      const uint32x4_t s32 = vmovl_u16(vget_low_u16(vmovl_u8(s8)));
      const uint32x4_t mask = vceqq_u32(s32, vtarget);
      const float32x4_t old = vld1q_f32(Distance + i);
      vst1q_f32(Distance + i, vbslq_f32(mask, val, old));
   }
   if (i < Count) binary_finish_row_scalar(Squared + i, Sides + i, Distance + i, Count - i, Range, TargetSide, Negate);
}

#endif // KOTUKU_NEON64

inline void binary_finish_row(const float *Squared, const uint8_t *Sides, float *Distance, int Count, float Range,
   uint8_t TargetSide, bool Negate)
{
#ifdef KOTUKU_AVX2
   if (simd_has_avx2()) {
      binary_finish_row_avx2(Squared, Sides, Distance, Count, Range, TargetSide, Negate);
      return;
   }
#endif
#ifdef KOTUKU_SSE2
   binary_finish_row_sse2(Squared, Sides, Distance, Count, Range, TargetSide, Negate);
#elif defined(KOTUKU_NEON64)
   binary_finish_row_neon(Squared, Sides, Distance, Count, Range, TargetSide, Negate);
#else
   binary_finish_row_scalar(Squared, Sides, Distance, Count, Range, TargetSide, Negate);
#endif
}

} // namespace detail

// Computes distances in render pixels. The domain ends at the field bounds. Callers can supply padding to model
// transparent pixels beyond the input. Non-finite mask samples are outside. Either output span can be empty when
// only the other is needed. The spans must not alias the mask or each other. A zero range produces zero output.
// Normalised output divides by the range before narrowing to float, including for subnormal ranges.

template <class Dispatch = serial_dispatch>
inline bool compute_signed_distance(std::span<const float> Mask, int Width, int Height, double Threshold, double Range,
   mode Mode, precision Precision, std::span<float> Distance, std::span<gradient> Gradient = {},
   const Dispatch &Run = {}, workspace_budget *Budget = nullptr, bool Normalised = false)
{
   using namespace detail;
   const size_t count = area(Width, Height);
   if (not count or Mask.size() != count or (Distance.empty() and Gradient.empty()) or
       (not Distance.empty() and Distance.size() != count) or
       (not Gradient.empty() and Gradient.size() != count) or
       not std::isfinite(Threshold) or not std::isfinite(Range) or Range < 0) return false;
   if (Mode != mode::SIGNED and Mode != mode::INSIDE and Mode != mode::OUTSIDE and Mode != mode::UNSIGNED) return false;
   if (Precision != precision::BINARY and Precision != precision::ANTI_ALIASED) return false;

   std::fill(Distance.begin(), Distance.end(), 0);
   std::fill(Gradient.begin(), Gradient.end(), gradient{});
   if (Range IS 0) return true;

   // Round the SIMD comparison threshold up to the first qualifying float. Keep double precision for interpolation
   // and keep the synthetic missing value finite even if Threshold is below the range of finite float samples.
   constexpr double max_sample = std::numeric_limits<float>::max();
   constexpr float float_inf = std::numeric_limits<float>::infinity();
   float cutoff = (Threshold > max_sample) ? float_inf :
      ((Threshold < -max_sample) ? -float_inf : float(Threshold));
   if (double(cutoff) < Threshold and std::isfinite(cutoff)) cutoff = std::nextafter(cutoff, float_inf);
   const double crossing = std::max(Threshold, std::nextafter(-max_sample, -INFINITY_D));
   const double missing = std::min(0.0, std::nextafter(crossing, -INFINITY_D));
   const mask_view mask{ Mask, Width, Height, crossing, missing };
   const bool aa = Precision IS precision::ANTI_ALIASED;
   if (Budget and not Budget->claim(count, sizeof(uint8_t))) return false;
   std::vector<uint8_t> sides(count);
   Run(Height, [&](int Begin, int End) {
      const size_t offset = size_t(Begin) * Width;
      classify_mask_row(Mask.data() + offset, int(size_t(End - Begin) * Width), cutoff, sides.data() + offset);
   });

   const bool first_inside = sides.front() & INSIDE;
   const bool uniform = std::all_of(sides.begin(), sides.end(), [&](uint8_t Side) { return Side IS sides.front(); });
   if (uniform) {
      const bool active = first_inside ? Mode != mode::OUTSIDE : Mode != mode::INSIDE;
      const float distance = active ?
         distance_value(Range, Range, Normalised, first_inside and Mode IS mode::SIGNED) : 0;
      std::fill(Distance.begin(), Distance.end(), distance);
      return true;
   }

   // Unweighted horizontal squared distances are exact in float up to Width = 4096. With Range <= 4095, every
   // unclamped binary 2D distance is also exact. Anti-aliased distances use the seed locations instead.
   const bool float_exact = (Width <= 4096) and (Height <= 4096) and (aa or Range <= 4095.0);
   const bool argmin = aa or not Gradient.empty();
   if (Budget) {
      const size_t transform_bytes = 2 * (float_exact ? sizeof(float) : sizeof(double)) +
         (argmin ? sizeof(line_seed) + sizeof(seed_pair) : 0);
      const size_t envelope_bytes = size_t(std::max(Width, Height)) * (sizeof(int) + sizeof(double)) + sizeof(double);
      if (not Budget->claim(count, transform_bytes) or not Budget->claim(Budget->Workers, envelope_bytes)) return false;
   }

   std::vector<uint8_t> flags;
   edge_table edges;
   if (aa) {
      if (Budget and (not Budget->claim(count, sizeof(uint8_t) + sizeof(int)) or
          not Budget->claim(size_t(Height) + 1, sizeof(size_t)))) return false;
      flags.resize(count);
      edges.Indices.resize(count, -1);
      edges.Rows.resize(size_t(Height) + 1);
      Run(Height, [&](int Begin, int End) {
         for (int y = Begin; y < End; ++y) for (int x = 0; x < Width; ++x) {
            const size_t i = mask.index(x, y);
            const double sample = mask.sample(i);
            flags[i] = sides[i] | ((sample > 0 and sample < 1) ? PARTIAL : 0);
            for (int k = 0; k < 4; ++k) {
               const int qx = x + STEP_X[k], qy = y + STEP_Y[k];
               if (mask.contains(qx, qy) and sides[mask.index(qx, qy)] != sides[i]) {
                  flags[i] |= STRADDLING;
                  break;
               }
            }
         }
      });

      // Only straddling pixels and partial pixels next to them can produce a reconstructed edge.
      Run(Height, [&](int Begin, int End) {
         for (int y = Begin; y < End; ++y) {
            size_t candidates = 0;
            for (int x = 0; x < Width; ++x) {
               const size_t i = mask.index(x, y);
               bool candidate = flags[i] & STRADDLING;
               if (not candidate and (flags[i] & PARTIAL)) {
                  for (int k = 0; k < 4; ++k) {
                     const int qx = x + STEP_X[k], qy = y + STEP_Y[k];
                     if (mask.contains(qx, qy) and (flags[mask.index(qx, qy)] & STRADDLING)) {
                        candidate = true;
                        break;
                     }
                  }
               }
               if (candidate) {
                  edges.Indices[i] = 0;
                  ++candidates;
               }
            }
            edges.Rows[y + 1] = candidates;
         }
      });

      // Reserve one contiguous block for candidate edges before reconstruction. Each row owns its part of the block.
      for (int y = 0; y < Height; ++y) edges.Rows[y + 1] += edges.Rows[y];
      const size_t candidates = edges.Rows.back();
      if (Budget and not Budget->claim(candidates, sizeof(edge))) return false;
      edges.Edges.reset(new (std::nothrow) edge[candidates]);
      if (not edges.Edges) {
         if (Budget) Budget->Exhausted = true;
         return false;
      }
      Run(Height, [&](int Begin, int End) {
         for (int y = Begin; y < End; ++y) {
            auto row = edges.Edges.get() + edges.Rows[y];
            int index = 0;
            for (int x = 0; x < Width; ++x) {
               auto &entry = edges.Indices[mask.index(x, y)];
               if (entry < 0) continue;
               const auto edge = reconstruct_edge(mask, flags, x, y);
               if (edge.Model IS edge_model::NONE) entry = -1;
               else {
                  entry = index;
                  row[index++] = edge;
               }
            }
         }
      });
   }

   const auto run_transforms = [&](auto &Work) {
      for (bool inside : { false, true }) {
         if (inside ? Mode IS mode::OUTSIDE : Mode IS mode::INSIDE) continue;
         const auto sample_seed = [&](size_t I) -> float {
            if (bool(sides[I]) IS inside) return INF_SENTINEL;
            if (aa and not (flags[I] & STRADDLING)) return INF_SENTINEL;
            return 0;
         };
         if constexpr (std::is_same_v<std::decay_t<decltype(Work)>, transform_buffers<float>>) {
            if (not aa and Gradient.empty() and not Normalised) {
               Work.transform_row_major(Width, Height, Run, sample_seed);
               const uint8_t target_side = inside ? INSIDE : 0;
               const bool negate = inside and (Mode IS mode::SIGNED);
               Run(Height, [&](int Begin, int End) {
                  for (int y = Begin; y < End; ++y) {
                     const size_t row = size_t(y) * Width;
                     binary_finish_row(Work.Columns.data() + row, sides.data() + row, Distance.data() + row, Width,
                        float(Range), target_side, negate);
                  }
               });
               continue;
            }
         }
         Work.transform(Width, Height, argmin, Run, sample_seed,
            [&](int X, int Y, double Squared, seed_pair Seed) {
               const size_t i = mask.index(X, Y);
               if (bool(sides[i]) != inside) return;
               auto distance = Distance.empty() ? nullptr : &Distance[i];
               auto gradient = Gradient.empty() ? nullptr : &Gradient[i];
               if (aa) {
                  const auto hit = nearest_edge(mask, edges, X, Y, Seed, inside);
                  store_distance(distance, gradient, std::sqrt(hit.Squared), Range, Mode, inside, hit, Normalised);
               }
               else {
                  const double length = std::sqrt(Squared);
                  const double magnitude = length - 0.5;
                  if (distance) {
                     *distance = distance_value(magnitude, Range, Normalised, inside and Mode IS mode::SIGNED);
                  }
                  if (gradient and magnitude < Range and not Seed.tied()) {
                     const double scale = inside and Mode IS mode::SIGNED ? -1 / length : 1 / length;
                     *gradient = { float((X - Seed.X) * scale), float((Y - Seed.Y) * scale) };
                  }
               }
            });
      }
   };

   if (float_exact) {
      transform_buffers<float> work;
      run_transforms(work);
   }
   else {
      transform_buffers<double> work;
      run_transforms(work);
   }
   return true;
}

} // namespace signed_distance
