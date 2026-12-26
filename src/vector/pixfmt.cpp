// Pixel format support shared by the Vector and Filter modules through the vector_common library.  The transfer
// tables are read-only after static initialisation, so each module may carry its own copy.  This file must not
// reference Vector module globals.

#include "vector.h"
#include "../link/simd_avx2.h"

gamma_table glGamma;
const translucent_table glTranslucent;

//********************************************************************************************************************

void agg::pixfmt_psl::setBitmap(objBitmap &Bitmap, BLM BlendMode) noexcept
{
   if (BlendMode IS BLM::AUTO) {
      if (Bitmap.ColourSpace IS CS::LINEAR_RGB) BlendMode = BLM::LINEAR;
      else BlendMode = Bitmap.BlendMode;
   }

   rawBitmap(Bitmap.Data, Bitmap.Clip.Right, Bitmap.Clip.Bottom, Bitmap.LineWidth, Bitmap.BitsPerPixel,
      *Bitmap.ColourFormat, BlendMode);
}

// Keep the AVX2 intrinsics and all pixel-order instantiations out of the Vector and Filter precompiled headers.

namespace agg {

#ifdef KOTUKU_AVX2
struct pixfmt_psl::avx2_ops {

   // AVX2 paths for the sRGB blend mode, processing eight pixels per iteration.  Each 128-bit lane
   // performs exactly the per-lane steps of the SSE2 kernels, so results are bit-identical.  A
   // scalar peel loop aligns the destination to 32 bytes before the SIMD body so every wide load
   // and store is aligned (span destinations land on arbitrary 4-byte pixel boundaries, where
   // unaligned 32-byte accesses would split cache lines twice as often as the 16-byte SSE2 ones).
   // Selection happens at run time in bind_avx2() via simd_has_avx2().

   // Blends four pixels held in 16-bit lanes; the 256-bit analogue of srgbBlendPair16, with both
   // 128-bit lanes processed independently.

   template <uint8_t oA>
   KOTUKU_TARGET_AVX2 inline static __m256i srgbBlendQuad16(__m256i d, __m256i a, __m256i src16, __m256i amask) noexcept
   {
      const __m256i v255 = _mm256_set1_epi16(255);
      const __m256i zero = _mm256_setzero_si256();
      const __m256i inv  = _mm256_sub_epi16(v255, a);

      // Colour lanes: (d*(255-a) + c*a + 255) >> 8.
      __m256i blended = _mm256_add_epi16(_mm256_mullo_epi16(d, inv), _mm256_mullo_epi16(src16, a));
      blended = _mm256_srli_epi16(_mm256_add_epi16(blended, v255), 8);

      // Alpha lanes: 255 - (((255-a) * (255-d)) >> 8)
      const __m256i q    = _mm256_sub_epi16(v255, d);
      const __m256i ares = _mm256_sub_epi16(v255, _mm256_srli_epi16(_mm256_mullo_epi16(inv, q), 8));
      __m256i res = _mm256_or_si256(_mm256_and_si256(amask, ares), _mm256_andnot_si256(amask, blended));

      // Direct write applies when the source alpha is saturated or the destination alpha is zero.
      const __m256i direct = _mm256_or_si256(src16, _mm256_and_si256(a, amask));
      constexpr int sh = _MM_SHUFFLE(oA, oA, oA, oA);
      const __m256i pa   = _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(d, sh), sh);
      const __m256i cond = _mm256_or_si256(_mm256_cmpeq_epi16(a, v255), _mm256_cmpeq_epi16(pa, zero));
      return _mm256_or_si256(_mm256_and_si256(cond, direct), _mm256_andnot_si256(cond, res));
   }

   // The 256-bit analogue of translucentDest4, for eight destination pixels.

   template <uint8_t oA>
   KOTUKU_TARGET_AVX2 inline static bool translucentDest8(__m256i D8) noexcept
   {
      const __m256i am   = _mm256_set1_epi32(int(uint32_t(0xff) << (oA<<3)));
      const __m256i a    = _mm256_and_si256(D8, am);
      const __m256i edge = _mm256_or_si256(_mm256_cmpeq_epi32(a, _mm256_setzero_si256()), _mm256_cmpeq_epi32(a, am));
      return uint32_t(_mm256_movemask_epi8(edge)) != 0xffffffffu;
   }

   // The 256-bit analogue of srgbCoverPair16: zero source alpha leaves the destination untouched.

   template <uint8_t oA>
   KOTUKU_TARGET_AVX2 inline static __m256i srgbCoverQuad16(__m256i d, __m256i a, __m256i src16, __m256i amask) noexcept
   {
      const __m256i blended = srgbBlendQuad16<oA>(d, a, src16, amask);
      const __m256i skip = _mm256_cmpeq_epi16(a, _mm256_setzero_si256());
      return _mm256_or_si256(_mm256_and_si256(skip, d), _mm256_andnot_si256(skip, blended));
   }

   // Expands eight 8-bit covers into 16-bit lanes replicated across each pixel.  The pair (Lo, Hi)
   // matches the pixel order produced by _mm256_unpacklo/hi_epi8 on the destination vector: Lo
   // carries pixels 0,1 (lane 0) and 4,5 (lane 1); Hi carries pixels 2,3 and 6,7.

   KOTUKU_TARGET_AVX2 inline static void coverLanes16x8(const uint8_t *covers, __m256i &Lo, __m256i &Hi) noexcept
   {
      uint64_t cv;
      std::memcpy(&cv, covers, 8);
      const __m128i zero = _mm_setzero_si128();
      const __m128i cvv  = _mm_unpacklo_epi8(_mm_cvtsi64_si128(int64_t(cv)), zero); // [c0..c7]
      const __m128i t_lo = _mm_unpacklo_epi16(cvv, cvv); // [c0,c0,c1,c1,c2,c2,c3,c3]
      const __m128i t_hi = _mm_unpackhi_epi16(cvv, cvv); // [c4,c4,c5,c5,c6,c6,c7,c7]
      Lo = _mm256_set_m128i(_mm_unpacklo_epi32(t_hi, t_hi), _mm_unpacklo_epi32(t_lo, t_lo));
      Hi = _mm256_set_m128i(_mm_unpackhi_epi32(t_hi, t_hi), _mm_unpackhi_epi32(t_lo, t_lo));
   }

   template <uint8_t oR, uint8_t oG, uint8_t oB, uint8_t oA>
   KOTUKU_TARGET_AVX2 static void srgbBlendSolidHSpan32A(agg::pixfmt_psl *Self, int x, int y, uint32_t len,
      const agg::rgba8 &c, const uint8_t *covers) noexcept
   {
      if (!c.a) return;
      uint8_t *p = Self->mData + (y * Self->mStride) + (x<<2);

      // Scalar peel until the destination reaches 32-byte alignment.
      while (len and (uintptr_t(p) & 31)) {
         uint32_t alpha = (uint32_t(c.a) * (uint32_t(*covers) + 1)) >> 8;
         if (alpha IS 0xff) {
            p[oR] = c.r;
            p[oG] = c.g;
            p[oB] = c.b;
            p[oA] = 0xff;
         }
         else blend32<oR,oG,oB,oA,srgb_blend32>(p, c.r, c.g, c.b, alpha);
         p += 4;
         ++covers;
         --len;
      }

      const __m256i zero  = _mm256_setzero_si256();
      const __m256i src16 = _mm256_broadcastsi128_si256(srcLanes16<oR,oG,oB,oA>(c));
      const __m256i amask = _mm256_broadcastsi128_si256(alphaLaneMask16<oA>());
      const __m256i ca16  = _mm256_set1_epi16(short(c.a));
      const __m256i one16 = _mm256_set1_epi16(1);

      while (len >= 8) {
         const __m256i d8 = _mm256_load_si256((const __m256i *)p);

         if (translucentDest8<oA>(d8)) {
            for (int i=0; i < 8; i++, p += 4, covers++) {
               blend32<oR,oG,oB,oA,srgb_blend32>(p, c.r, c.g, c.b, (uint32_t(c.a) * (uint32_t(*covers) + 1)) >> 8);
            }
            len -= 8;
            continue;
         }

         // Per-pixel alpha: (c.a * (cover+1)) >> 8, replicated across each pixel's lanes.
         __m256i cv_lo, cv_hi;
         coverLanes16x8(covers, cv_lo, cv_hi);
         const __m256i a_lo = _mm256_srli_epi16(_mm256_mullo_epi16(_mm256_add_epi16(cv_lo, one16), ca16), 8);
         const __m256i a_hi = _mm256_srli_epi16(_mm256_mullo_epi16(_mm256_add_epi16(cv_hi, one16), ca16), 8);

         const __m256i r_lo = srgbBlendQuad16<oA>(_mm256_unpacklo_epi8(d8, zero), a_lo, src16, amask);
         const __m256i r_hi = srgbBlendQuad16<oA>(_mm256_unpackhi_epi8(d8, zero), a_hi, src16, amask);
         _mm256_store_si256((__m256i *)p, _mm256_packus_epi16(r_lo, r_hi));

         p += 32;
         covers += 8;
         len -= 8;
      }

      while (len) {
         uint32_t alpha = (uint32_t(c.a) * (uint32_t(*covers) + 1)) >> 8;
         if (alpha IS 0xff) {
            p[oR] = c.r;
            p[oG] = c.g;
            p[oB] = c.b;
            p[oA] = 0xff;
         }
         else blend32<oR,oG,oB,oA,srgb_blend32>(p, c.r, c.g, c.b, alpha);
         p += 4;
         ++covers;
         --len;
      }
   }

   template <uint8_t oR, uint8_t oG, uint8_t oB, uint8_t oA>
   KOTUKU_TARGET_AVX2 static void srgbBlendHLine32A(agg::pixfmt_psl *Self, int x, int y, unsigned len,
      const agg::rgba8 &c, int8u cover) noexcept
   {
      if (!c.a) return;
      uint8_t *p = Self->mData + (y * Self->mStride) + (x<<2);
      const uint32_t alpha = (uint32_t(c.a) * (cover + 1)) >> 8;

      if (alpha IS 0xff) {
         uint32_t v;
         ((uint8_t *)&v)[oR] = c.r;
         ((uint8_t *)&v)[oG] = c.g;
         ((uint8_t *)&v)[oB] = c.b;
         ((uint8_t *)&v)[oA] = c.a;
         fill32(p, len, v);
      }
      else {
         while (len and (uintptr_t(p) & 31)) {
            blend32<oR,oG,oB,oA,srgb_blend32>(p, c.r, c.g, c.b, alpha);
            p += 4;
            --len;
         }

         const __m256i zero  = _mm256_setzero_si256();
         const __m256i src16 = _mm256_broadcastsi128_si256(srcLanes16<oR,oG,oB,oA>(c));
         const __m256i amask = _mm256_broadcastsi128_si256(alphaLaneMask16<oA>());
         const __m256i a16   = _mm256_set1_epi16(short(alpha));

         while (len >= 8) {
            const __m256i d8 = _mm256_load_si256((const __m256i *)p);
            if (translucentDest8<oA>(d8)) {
               for (int i=0; i < 8; i++, p += 4) blend32<oR,oG,oB,oA,srgb_blend32>(p, c.r, c.g, c.b, alpha);
               len -= 8;
               continue;
            }
            const __m256i r_lo = srgbBlendQuad16<oA>(_mm256_unpacklo_epi8(d8, zero), a16, src16, amask);
            const __m256i r_hi = srgbBlendQuad16<oA>(_mm256_unpackhi_epi8(d8, zero), a16, src16, amask);
            _mm256_store_si256((__m256i *)p, _mm256_packus_epi16(r_lo, r_hi));
            p += 32;
            len -= 8;
         }

         while (len) {
            blend32<oR,oG,oB,oA,srgb_blend32>(p, c.r, c.g, c.b, alpha);
            p += 4;
            --len;
         }
      }
   }

   template <uint8_t oR, uint8_t oG, uint8_t oB, uint8_t oA>
   KOTUKU_TARGET_AVX2 static void srgbBlendColorHSpan32A(agg::pixfmt_psl *Self, int x, int y, uint32_t len,
      const agg::rgba8 *colors, const uint8_t *covers, uint8_t cover) noexcept
   {
      uint8_t *p = Self->mData + (y * Self->mStride) + (x<<2);

      while (len and (uintptr_t(p) & 31)) {
         cover32<oR,oG,oB,oA,srgb_blend32>(p, colors->r, colors->g, colors->b, colors->a, covers ? *covers++ : cover);
         p += 4;
         ++colors;
         --len;
      }

      // Inverse channel permutation: destination lane j receives source channel lane_src(j).
      constexpr auto lane_src = [](int j) constexpr {
         return (j IS oR) ? 0 : (j IS oG) ? 1 : (j IS oB) ? 2 : 3;
      };
      constexpr int perm = _MM_SHUFFLE(lane_src(3), lane_src(2), lane_src(1), lane_src(0));
      constexpr int shA  = _MM_SHUFFLE(oA, oA, oA, oA);

      const __m256i zero  = _mm256_setzero_si256();
      const __m256i amask = _mm256_broadcastsi128_si256(alphaLaneMask16<oA>());
      const __m256i one16 = _mm256_set1_epi16(1);
      const __m256i cv16  = _mm256_set1_epi16(short(cover));
#ifdef SKIP_ALPHA_ZERO
      const __m256i v255  = _mm256_set1_epi16(255);
#endif

      while (len >= 8) {
         if (translucentDest8<oA>(_mm256_load_si256((const __m256i *)p))) {
            for (int i=0; i < 8; i++, p += 4, colors++) {
               cover32<oR,oG,oB,oA,srgb_blend32>(p, colors->r, colors->g, colors->b, colors->a,
                  covers ? *covers++ : cover);
            }
            len -= 8;
            continue;
         }

         const __m256i s8 = _mm256_loadu_si256((const __m256i *)colors);

         // Unpack eight source pixels to 16-bit lanes and permute rgba into the destination order.
         __m256i s_lo = _mm256_unpacklo_epi8(s8, zero);
         __m256i s_hi = _mm256_unpackhi_epi8(s8, zero);
         s_lo = _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(s_lo, perm), perm);
         s_hi = _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(s_hi, perm), perm);

         // Source alpha replicated across each pixel's four lanes.
         const __m256i sa_lo = _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(s_lo, shA), shA);
         const __m256i sa_hi = _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(s_hi, shA), shA);

         // Per-pixel cover, replicated across each pixel's four lanes.
         __m256i cv_lo, cv_hi;
         if (covers) {
            coverLanes16x8(covers, cv_lo, cv_hi);
            covers += 8;
         }
         else {
            cv_lo = cv16;
            cv_hi = cv16;
         }

         // Scaled alpha: (a * (cover+1)) >> 8.  Maximum product is 255*256, within 16 bits.
         const __m256i a_lo = _mm256_srli_epi16(_mm256_mullo_epi16(sa_lo, _mm256_add_epi16(cv_lo, one16)), 8);
         const __m256i a_hi = _mm256_srli_epi16(_mm256_mullo_epi16(sa_hi, _mm256_add_epi16(cv_hi, one16)), 8);

#ifdef SKIP_ALPHA_ZERO
         // Group early-outs, mirroring the SSE2 kernel: all eight scaled alphas zero skips the
         // store entirely; all eight saturated allows a direct write of the permuted source.

         if (uint32_t(_mm256_movemask_epi8(_mm256_cmpeq_epi16(_mm256_or_si256(a_lo, a_hi), zero))) IS 0xffffffffu) {
            p += 32;
            colors += 8;
            len -= 8;
            continue;
         }

         if (uint32_t(_mm256_movemask_epi8(_mm256_cmpeq_epi16(_mm256_and_si256(a_lo, a_hi), v255))) IS 0xffffffffu) {
            _mm256_store_si256((__m256i *)p, _mm256_packus_epi16(s_lo, s_hi));
         }
         else {
            const __m256i d8 = _mm256_load_si256((const __m256i *)p);
            const __m256i r_lo = srgbCoverQuad16<oA>(_mm256_unpacklo_epi8(d8, zero), a_lo,
               _mm256_andnot_si256(amask, s_lo), amask);
            const __m256i r_hi = srgbCoverQuad16<oA>(_mm256_unpackhi_epi8(d8, zero), a_hi,
               _mm256_andnot_si256(amask, s_hi), amask);
            _mm256_store_si256((__m256i *)p, _mm256_packus_epi16(r_lo, r_hi));
         }
#else
         const __m256i d8 = _mm256_load_si256((const __m256i *)p);
         const __m256i r_lo = srgbCoverQuad16<oA>(_mm256_unpacklo_epi8(d8, zero), a_lo,
            _mm256_andnot_si256(amask, s_lo), amask);
         const __m256i r_hi = srgbCoverQuad16<oA>(_mm256_unpackhi_epi8(d8, zero), a_hi,
            _mm256_andnot_si256(amask, s_hi), amask);
         _mm256_store_si256((__m256i *)p, _mm256_packus_epi16(r_lo, r_hi));
#endif
         p += 32;
         colors += 8;
         len -= 8;
      }

      while (len) {
         cover32<oR,oG,oB,oA,srgb_blend32>(p, colors->r, colors->g, colors->b, colors->a, covers ? *covers++ : cover);
         p += 4;
         ++colors;
         --len;
      }
   }

   // AVX2 colour span for BLM::GAMMA, processing eight pixels per iteration with gathers from the glGamma tables.
   // Results are identical to blendColorHSpan32T with the gamma cover32 pixels:
   //
   //   * The blend numerator (Ls * a4 + Ld * a5) / 65025 with a4 = 255a and a5 = 255(255-a) is computed as
   //     (Ls * a + Ld * (255-a)) / 255, which is equal as a rational and so has the same floor.  The sum is formed
   //     with one madd_epi16 per channel.
   //   * trunc(X * (1/255.0f)) IS X / 255 for every X <= 4095 * 255 (verified exhaustively), so the division is a
   //     single-precision multiply.
   //   * Gathers read 32 bits per index and mask the result.  Reads past the end of Dir and Inv land in the
   //     following members of gamma_table.
   //
   // A group containing a translucent destination (0 < alpha < 255) is processed by the scalar cover32, as in the
   // sRGB kernels.  A group whose source alphas are all zero is skipped without a store.

   KOTUKU_TARGET_AVX2 inline static __m256i gammaDir8(__m256i Index) noexcept
   {
      const __m256i v = _mm256_i32gather_epi32((const int *)glGamma.Dir, Index, 2);
      return _mm256_and_si256(v, _mm256_set1_epi32(0xffff));
   }

   KOTUKU_TARGET_AVX2 inline static __m256i gammaInv8(__m256i Index) noexcept
   {
      const __m256i v = _mm256_i32gather_epi32((const int *)glGamma.Inv, Index, 1);
      return _mm256_and_si256(v, _mm256_set1_epi32(0xff));
   }

   // Blends one channel: Ls and Ld are the decoded source and destination, Weights holds (a, 255-a) as 16-bit
   // pairs.  Returns the sRGB result in the low byte of each lane.

   KOTUKU_TARGET_AVX2 inline static __m256i gammaChannel8(__m256i Ls, __m256i Ld, __m256i Weights) noexcept
   {
      const __m256i x = _mm256_madd_epi16(_mm256_or_si256(Ls, _mm256_slli_epi32(Ld, 16)), Weights);
      const __m256i q = _mm256_cvttps_epi32(_mm256_mul_ps(_mm256_cvtepi32_ps(x), _mm256_set1_ps(1.0f / 255.0f)));
      return gammaInv8(q);
   }

   template <uint8_t oR, uint8_t oG, uint8_t oB, uint8_t oA>
   KOTUKU_TARGET_AVX2 static void gammaBlendColorHSpan32A(agg::pixfmt_psl *Self, int x, int y, uint32_t len,
      const agg::rgba8 *colors, const uint8_t *covers, uint8_t cover) noexcept
   {
      uint8_t *p = Self->mData + (y * Self->mStride) + (x<<2);

      const __m256i zero = _mm256_setzero_si256();
      const __m256i m8   = _mm256_set1_epi32(0xff);
      const __m256i v255 = _mm256_set1_epi32(0xff);
      const __m256i one  = _mm256_set1_epi32(1);
      const __m256i cv_const = _mm256_set1_epi32(cover);
      const __m256i opaque_alpha = _mm256_set1_epi32(int(uint32_t(0xff) << (oA<<3)));

      while (len >= 8) {
         const __m256i d  = _mm256_loadu_si256((const __m256i *)p);
         const __m256i da = _mm256_and_si256(_mm256_srli_epi32(d, oA<<3), m8);
         const __m256i d_empty = _mm256_cmpeq_epi32(da, zero);
         const __m256i d_edge  = _mm256_or_si256(d_empty, _mm256_cmpeq_epi32(da, v255));

         if (uint32_t(_mm256_movemask_epi8(d_edge)) != 0xffffffffu) {
            for (int i=0; i < 8; i++, p += 4, colors++) {
               cover32<oR,oG,oB,oA,srgb_blend32_gamma>(p, colors->r, colors->g, colors->b, colors->a,
                  covers ? *covers++ : cover);
            }
            len -= 8;
            continue;
         }

         const __m256i s  = _mm256_loadu_si256((const __m256i *)colors);
         const __m256i sa = _mm256_srli_epi32(s, 24);
         const __m256i skip = _mm256_cmpeq_epi32(sa, zero);

         if (uint32_t(_mm256_movemask_epi8(skip)) IS 0xffffffffu) {
            p += 32;
            colors += 8;
            if (covers) covers += 8;
            len -= 8;
            continue;
         }

         __m256i cv;
         if (covers) {
            cv = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i *)covers));
            covers += 8;
         }
         else cv = cv_const;

         // Scaled alpha (a * (cover+1)) >> 8; the product fits 16 bits, so a 16-bit multiply suffices.
         const __m256i a = _mm256_srli_epi32(_mm256_mullo_epi16(sa, _mm256_add_epi32(cv, one)), 8);
         const __m256i direct = _mm256_or_si256(_mm256_cmpeq_epi32(a, v255), d_empty);

         const __m256i sr = _mm256_and_si256(s, m8);
         const __m256i sg = _mm256_and_si256(_mm256_srli_epi32(s, 8), m8);
         const __m256i sb = _mm256_and_si256(_mm256_srli_epi32(s, 16), m8);

         const __m256i copied = _mm256_or_si256(
            _mm256_or_si256(_mm256_slli_epi32(sr, oR<<3), _mm256_slli_epi32(sg, oG<<3)),
            _mm256_or_si256(_mm256_slli_epi32(sb, oB<<3), _mm256_slli_epi32(a, oA<<3)));

         // Opaque sources (images, solid regions of filter output) need no blending.

         if (uint32_t(_mm256_movemask_epi8(_mm256_andnot_si256(skip, direct))) IS 0xffffffffu) {
            _mm256_storeu_si256((__m256i *)p, copied);
            p += 32;
            colors += 8;
            len -= 8;
            continue;
         }

         const __m256i weights = _mm256_or_si256(a, _mm256_slli_epi32(_mm256_sub_epi32(v255, a), 16));
         const __m256i dr = _mm256_and_si256(_mm256_srli_epi32(d, oR<<3), m8);
         const __m256i dg = _mm256_and_si256(_mm256_srli_epi32(d, oG<<3), m8);
         const __m256i db = _mm256_and_si256(_mm256_srli_epi32(d, oB<<3), m8);
         const __m256i rr = gammaChannel8(gammaDir8(sr), gammaDir8(dr), weights);
         const __m256i rg = gammaChannel8(gammaDir8(sg), gammaDir8(dg), weights);
         const __m256i rb = gammaChannel8(gammaDir8(sb), gammaDir8(db), weights);

         const __m256i blended = _mm256_or_si256(
            _mm256_or_si256(_mm256_slli_epi32(rr, oR<<3), _mm256_slli_epi32(rg, oG<<3)),
            _mm256_or_si256(_mm256_slli_epi32(rb, oB<<3), opaque_alpha));

         __m256i res = _mm256_blendv_epi8(blended, copied, direct);
         res = _mm256_blendv_epi8(res, d, skip);
         _mm256_storeu_si256((__m256i *)p, res);

         p += 32;
         colors += 8;
         len -= 8;
      }

      while (len) {
         cover32<oR,oG,oB,oA,srgb_blend32_gamma>(p, colors->r, colors->g, colors->b, colors->a,
            covers ? *covers++ : cover);
         p += 4;
         ++colors;
         --len;
      }
   }

};
#endif

template <uint8_t oR, uint8_t oG, uint8_t oB, uint8_t oA>
void pixfmt_psl::bind_avx2() noexcept
{
#ifdef KOTUKU_AVX2
   if (not simd_has_avx2()) return;
   if (mBlendMode IS BLM::SRGB) {
      fBlendHLine      = &avx2_ops::srgbBlendHLine32A<oR,oG,oB,oA>;
      fBlendSolidHSpan = &avx2_ops::srgbBlendSolidHSpan32A<oR,oG,oB,oA>;
      fBlendColorHSpan = &avx2_ops::srgbBlendColorHSpan32A<oR,oG,oB,oA>;
   }
   else fBlendColorHSpan = &avx2_ops::gammaBlendColorHSpan32A<oR,oG,oB,oA>;
#endif
}

void pixfmt_psl::bind_ops() noexcept
{
   if (mBitsPerPixel IS 32) {
      // Each branch binds the per-pixel and span operations for a <pixel order, blend mode> pair.
      // The span operations are template instantiations with the per-pixel work inlined, so the
      // function pointer indirection is paid once per span rather than once per pixel.

      if (mBlendMode IS BLM::LINEAR) {
         // Source colours are decoded to linear on every write path, including opaque fills and copies.
         constexpr auto encode = &linear_blend32::encode;
         if (mColourFormat.AlphaPos IS 24) {
            if (mColourFormat.BluePos IS 0) {
               set_ops32<2,1,0,3, &linear32BGRA, &linearCopy32BGRA, &linearCover32BGRA, false, encode>(pxBGRA);
            }
            else set_ops32<0,1,2,3, &linear32RGBA, &linearCopy32RGBA, &linearCover32RGBA, false, encode>(pxRGBA);
         }
         else if (mColourFormat.RedPos IS 24) {
            set_ops32<3,1,2,0, &linear32AGBR, &linearCopy32AGBR, &linearCover32AGBR, false, encode>(pxAGBR);
         }
         else set_ops32<1,2,3,0, &linear32ARGB, &linearCopy32ARGB, &linearCover32ARGB, false, encode>(pxARGB);
      }
      else if (mBlendMode IS BLM::NONE) {
         if (mColourFormat.AlphaPos IS 24) {
            if (mColourFormat.BluePos IS 0) set_none_ops32<2,1,0,3, &noneCopy32BGRA, &noneCover32BGRA>(pxBGRA);
            else set_none_ops32<0,1,2,3, &noneCopy32RGBA, &noneCover32RGBA>(pxRGBA);
         }
         else if (mColourFormat.RedPos IS 24) set_none_ops32<3,1,2,0, &noneCopy32AGBR, &noneCover32AGBR>(pxAGBR);
         else set_none_ops32<1,2,3,0, &noneCopy32ARGB, &noneCover32ARGB>(pxARGB);
      }
      else if (mBlendMode IS BLM::SRGB) {
         // The trailing 'true' selects the SSE2 solid-span kernels where available.
         if (mColourFormat.AlphaPos IS 24) {
            if (mColourFormat.BluePos IS 0) {
               set_ops32<2,1,0,3, &srgb32BGRA, &srgbCopy32BGRA, &srgbCover32BGRA, true>(pxBGRA);
            }
            else set_ops32<0,1,2,3, &srgb32RGBA, &srgbCopy32RGBA, &srgbCover32RGBA, true>(pxRGBA);
         }
         else if (mColourFormat.RedPos IS 24) {
            set_ops32<3,1,2,0, &srgb32AGBR, &srgbCopy32AGBR, &srgbCover32AGBR, true>(pxAGBR);
         }
         else set_ops32<1,2,3,0, &srgb32ARGB, &srgbCopy32ARGB, &srgbCover32ARGB, true>(pxARGB);
      }
      else { // BLM::GAMMA
         if (mColourFormat.AlphaPos IS 24) {
            if (mColourFormat.BluePos IS 0) {
               set_gamma_ops32<2,1,0,3, &gamma32BGRA, &gammaCopy32BGRA, &gammaCover32BGRA>(pxBGRA);
            }
            else set_gamma_ops32<0,1,2,3, &gamma32RGBA, &gammaCopy32RGBA, &gammaCover32RGBA>(pxRGBA);
         }
         else if (mColourFormat.RedPos IS 24) {
            set_gamma_ops32<3,1,2,0, &gamma32AGBR, &gammaCopy32AGBR, &gammaCover32AGBR>(pxAGBR);
         }
         else set_gamma_ops32<1,2,3,0, &gamma32ARGB, &gammaCopy32ARGB, &gammaCover32ARGB>(pxARGB);
      }
   }
   else if (mBitsPerPixel IS 24) {
      kt::Log log;
      log.warning("Support for 24-bit bitmaps is deprecated.");
   }
   else if (mBitsPerPixel IS 16) {
      // Deprecated.  16-bit client code should use 32-bit and downscale instead.
      kt::Log log;
      log.warning("Support for 16-bit bitmaps is deprecated.");
   }
   else if (mBitsPerPixel IS 8) {
      // For generating grey-scale alpha masks
      fBlendHLine      = &blendHLine8;
      fBlendSolidHSpan = &blendSolidHSpan8;
      fBlendColorHSpan = &blendColorHSpan8;
      fCopyColorHSpan  = &copyColorHSpan8;
      fBlendPix        = &blend8;
      fCopyPix         = &copy8;
      fCoverPix        = &cover8;
   }
}

} // namespace
