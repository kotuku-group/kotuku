#pragma once

#include "filter.h"
#include "../../link/linear_rgb.h"
#include "../../link/simd.h"

// The caller splits rows at producer edges.  Within a run every row covers every pixel, topmost first.
// RGB components are interchangeable, so only the byte position of alpha matters.

namespace merge_kernels {

struct row {
   const uint8_t *Data;
   float Opacity;
};

using rows = std::span<const row>;
using alpha_table = std::array<uint8_t, 256>;

inline alpha_table alpha_weights(double Opacity)
{
   alpha_table table;
   for (int i = 0; i < 256; ++i) table[i] = uint8_t(std::lround(i * Opacity));
   return table;
}

inline void scale_bytes(uint8_t *Dest, const uint8_t *Source, int Width, int Alpha, const alpha_table &Table)
{
   for (int i = 0; i < Width; ++i, Dest += 4, Source += 4) {
      const auto alpha = Table[Source[Alpha]];
      if (alpha) {
         std::memcpy(Dest, Source, 4);
         Dest[Alpha] = alpha;
      }
      else std::memset(Dest, 0, 4);
   }
}

// A batch resumes from the previous premultiplied sum.  The common case (up to eight layers) needs no
// scratch loads or stores.  Deeper stacks revisit only a small strip before moving to the next batch.

constexpr int STRIP = 128;
constexpr int BATCH = 8;

template<class Kernel>
inline void run(rows Layers, uint8_t *Dest, int Left, int Right, int Alpha)
{
   if (Layers.size() <= BATCH) {
      Kernel::blend(Layers, Dest, Left, Right, Alpha, nullptr, true);
      return;
   }

   alignas(32) typename Kernel::state scratch[STRIP / Kernel::Width];
   for (int x = Left; x < Right; x += STRIP) {
      const int end = std::min(x + STRIP, Right);
      auto rest = Layers;
      bool first = true;
      while (not rest.empty()) {
         const auto batch = rest.first(std::min(rest.size(), size_t(BATCH)));
         rest = rest.subspan(batch.size());
         Kernel::blend(batch, Dest, x, end, Alpha, scratch, first, rest.empty());
         first = false;
      }
   }
}

template<bool HDR, bool Linear = false>
struct scalar {
   static constexpr int Width = 1;
   struct state {
      float RGB[3], A, T;
   };

   static void blend(rows Layers, uint8_t *Dest, int Left, int Right, int Alpha, state *Scratch,
      bool First, bool Last = true)
   {
      const auto lut = Linear ? filter_linear_lut().data() : nullptr;
      for (int x = Left; x < Right; ++x) {
         auto sum = First ? state{ {}, 0, 1 } : Scratch[x - Left];
         for (const auto &layer : Layers) {
            if (sum.T <= 0) break;
            const auto pixel = layer.Data + std::ptrdiff_t(x) * (HDR ? 16 : 4);
            float a;
            if constexpr (HDR) a = std::clamp(finite_hdr(((const float *)pixel)[3]), 0.0f, 1.0f);
            else a = pixel[Alpha] * (1.0f / 255);
            a *= layer.Opacity;
            if (a <= 0) continue;
            const float weight = sum.T * a;
            for (int c = 0; c < 3; ++c) {
               float value;
               if constexpr (HDR) value = finite_hdr(((const float *)pixel)[c]);
               else {
                  const auto byte = pixel[(Alpha + 1 + c) & 3];
                  value = Linear ? lut[byte] : byte * (1.0f / 255);
               }
               sum.RGB[c] += weight * value;
            }
            sum.A += weight;
            sum.T *= 1 - a;
         }

         if (not Last) {
            Scratch[x - Left] = sum;
            continue;
         }
         if constexpr (HDR) {
            const float divisor = sum.A > 0 ? sum.A : 1;
            write_hdr_pixel((float *)Dest + 4 * x, sum.RGB[0] / divisor, sum.RGB[1] / divisor,
               sum.RGB[2] / divisor, sum.A);
         }
         else {
            auto out = Dest + 4 * x;
            const auto alpha = uint8_t(std::min(sum.A, 1.0f) * 255 + 0.5f);
            if (not alpha) {
               std::memset(out, 0, 4);
               continue;
            }
            out[Alpha] = alpha;
            const float scale = 1 / sum.A;
            for (int c = 0; c < 3; ++c) {
               const float v = std::min(sum.RGB[c] * scale, 1.0f);
               out[(Alpha + 1 + c) & 3] = Linear ? glLinearRGB.invert16(uint16_t(v * 65535 + 0.5f)) :
                  uint8_t(v * 255 + 0.5f);
            }
         }
      }
   }

   static void scale(float *Dest, const float *Source, int Count, float Opacity) {
      for (int i = 0; i < Count; ++i, Source += 4, Dest += 4) {
         write_hdr_pixel(Dest, Source[0], Source[1], Source[2], Source[3] * Opacity);
      }
   }
};

#ifdef KOTUKU_SSE42

template<bool Linear>
struct sse42_bytes {
   static constexpr int Width = 4;
   struct state {
      __m128 R, G, B, A, T;
   };

   template<int Shift>
   static __m128 decode(__m128i Pixels, const float *LUT) {
      const auto bytes = _mm_and_si128(_mm_srli_epi32(Pixels, Shift), _mm_set1_epi32(255));
      if constexpr (not Linear) return _mm_mul_ps(_mm_cvtepi32_ps(bytes), _mm_set1_ps(1.0f / 255));
      return _mm_setr_ps(LUT[_mm_extract_epi32(bytes, 0)], LUT[_mm_extract_epi32(bytes, 1)],
         LUT[_mm_extract_epi32(bytes, 2)], LUT[_mm_extract_epi32(bytes, 3)]);
   }

   template<bool Colour>
   static __m128i encode(__m128 Value) {
      const auto factor = _mm_set1_ps(Colour and Linear ? 65535 : 255);
      const auto scaled = _mm_mul_ps(_mm_min_ps(Value, _mm_set1_ps(1)), factor);
      const auto q = _mm_cvttps_epi32(_mm_add_ps(scaled, _mm_set1_ps(0.5f)));
      if constexpr (not Colour or not Linear) return q;
      return _mm_setr_epi32(
         glLinearRGB.invert16(_mm_extract_epi32(q, 0)), glLinearRGB.invert16(_mm_extract_epi32(q, 1)),
         glLinearRGB.invert16(_mm_extract_epi32(q, 2)), glLinearRGB.invert16(_mm_extract_epi32(q, 3)));
   }

   static void blend(rows Layers, uint8_t *Dest, int Left, int Right, int, state *Scratch,
      bool First, bool Last = true)
   {
      const auto lut = Linear ? filter_linear_lut().data() : nullptr;
      const auto zero = _mm_setzero_ps(), one = _mm_set1_ps(1);
      const auto mask = _mm_set1_epi32(int(0xff000000));
      for (int x = Left; x < Right; x += Width) {
         auto out = (__m128i *)(Dest + 4 * x);
         auto sum = First ? state{ zero, zero, zero, zero, one } : Scratch[(x - Left) / Width];
         bool copied = false;
         for (const auto &layer : Layers) {
            if (not _mm_movemask_ps(_mm_cmpgt_ps(sum.T, zero))) break;
            const auto p = _mm_loadu_si128((const __m128i *)(layer.Data + 4 * x));
            if (_mm_testz_si128(p, mask)) continue;
            if (First and Last and (&layer IS Layers.data()) and (layer.Opacity IS 1) and _mm_testc_si128(p, mask)) {
               _mm_storeu_si128(out, p);
               copied = true;
               break;
            }

            const auto coverage = sse42_bytes<false>::template decode<24>(p, nullptr);
            const auto a = _mm_mul_ps(coverage, _mm_set1_ps(layer.Opacity));
            const auto weight = _mm_mul_ps(sum.T, a);
            sum.R = _mm_add_ps(sum.R, _mm_mul_ps(weight, decode<0>(p, lut)));
            sum.G = _mm_add_ps(sum.G, _mm_mul_ps(weight, decode<8>(p, lut)));
            sum.B = _mm_add_ps(sum.B, _mm_mul_ps(weight, decode<16>(p, lut)));
            sum.A = _mm_add_ps(sum.A, weight);
            sum.T = _mm_mul_ps(sum.T, _mm_sub_ps(one, a));
         }

         if (copied) continue;
         if (not Last) {
            Scratch[(x - Left) / Width] = sum;
            continue;
         }
         const auto a = encode<false>(sum.A);
         const auto empty = _mm_cmpeq_epi32(a, _mm_setzero_si128());
         const auto scale = _mm_div_ps(one, _mm_blendv_ps(sum.A, one, _mm_castsi128_ps(empty)));
         const auto r = encode<true>(_mm_mul_ps(sum.R, scale));
         const auto g = encode<true>(_mm_mul_ps(sum.G, scale));
         const auto b = encode<true>(_mm_mul_ps(sum.B, scale));
         const auto rg = _mm_or_si128(r, _mm_slli_epi32(g, 8));
         const auto ba = _mm_or_si128(_mm_slli_epi32(b, 16), _mm_slli_epi32(a, 24));
         _mm_storeu_si128(out, _mm_andnot_si128(empty, _mm_or_si128(rg, ba)));
      }
   }
};

// Keep each HDR pixel in one 128-bit lane.  Replacing A with 1 before weighting accumulates coverage
// alongside premultiplied RGB.  Mask non-finite inputs before multiplying, including in occluded lanes.

struct sse42_hdr {
   static constexpr int Width = 1;
   struct state {
      __m128 Sum, T;
   };

   static __m128 finite(__m128 Pixel) {
      const auto absolute = _mm_andnot_ps(_mm_set1_ps(-0.0f), Pixel);
      const auto limit = _mm_set1_ps(std::numeric_limits<float>::max());
      return _mm_and_ps(Pixel, _mm_cmple_ps(absolute, limit));
   }

   static __m128 alpha(__m128 Pixel) {
      return _mm_shuffle_ps(Pixel, Pixel, _MM_SHUFFLE(3, 3, 3, 3));
   }

   static void scale(float *Dest, const float *Source, int Count, float Opacity) {
      const auto factor = _mm_set1_ps(Opacity);
      int i = 0;
      for (; i + Width <= Count; i += Width) {
         const auto p = _mm_loadu_ps(Source + 4 * i);
         const auto a = _mm_mul_ps(alpha(p), factor);
         const auto result = _mm_and_ps(_mm_blend_ps(p, a, 8), _mm_cmpgt_ps(a, _mm_setzero_ps()));
         _mm_storeu_ps(Dest + 4 * i, result);
      }
   }

   static void blend(rows Layers, uint8_t *Dest, int Left, int Right, int, state *Scratch,
      bool First, bool Last = true)
   {
      const auto zero = _mm_setzero_ps(), one = _mm_set1_ps(1);
      for (int x = Left; x < Right; x += Width) {
         auto sum = First ? state{ zero, one } : Scratch[(x - Left) / Width];
         for (const auto &layer : Layers) {
            if (not _mm_movemask_ps(_mm_cmpgt_ps(sum.T, zero))) break;
            const auto p = finite(_mm_loadu_ps((const float *)layer.Data + 4 * x));
            const auto coverage = _mm_min_ps(one, _mm_max_ps(zero, alpha(p)));
            const auto a = _mm_mul_ps(coverage, _mm_set1_ps(layer.Opacity));
            if (not _mm_movemask_ps(_mm_cmpgt_ps(a, zero))) continue;
            const auto weight = _mm_mul_ps(sum.T, a);
            sum.Sum = _mm_add_ps(sum.Sum, _mm_mul_ps(weight, _mm_blend_ps(p, one, 8)));
            sum.T = _mm_mul_ps(sum.T, _mm_sub_ps(one, a));
         }
         if (not Last) {
            Scratch[(x - Left) / Width] = sum;
            continue;
         }
         const auto a = alpha(sum.Sum);
         const auto positive = _mm_cmpgt_ps(a, zero);
         const auto colour = finite(_mm_div_ps(sum.Sum, _mm_blendv_ps(one, a, positive)));
         const auto out = _mm_blend_ps(colour, _mm_min_ps(a, one), 8);
         _mm_storeu_ps((float *)Dest + 4 * x, _mm_and_ps(out, positive));
      }
   }
};

#endif

#ifdef KOTUKU_AVX2

// Each 32-bit gather entry represents the same 16 linear codes as rgb_to_linear::invert16.
inline const int *inverse_table()
{
   static const auto table = [] {
      std::array<int, 4096> values;
      for (int i = 0; i < 4096; ++i) values[i] = glLinearRGB.invert16(uint16_t(i << 4));
      return values;
   }();
   return table.data();
}

template<bool Linear>
struct avx2_bytes {
   static constexpr int Width = 8;
   struct state {
      __m256 R, G, B, A, T;
   };

   template<int Shift>
   KOTUKU_TARGET_AVX2 static __m256 decode(__m256i Pixels, const float *LUT) {
      const auto bytes = _mm256_and_si256(_mm256_srli_epi32(Pixels, Shift), _mm256_set1_epi32(255));
      if constexpr (not Linear) return _mm256_mul_ps(_mm256_cvtepi32_ps(bytes), _mm256_set1_ps(1.0f / 255));
      return _mm256_i32gather_ps(LUT, bytes, 4);
   }

   template<bool Colour>
   KOTUKU_TARGET_AVX2 static __m256i encode(__m256 Value) {
      const auto factor = _mm256_set1_ps(Colour and Linear ? 65535 : 255);
      const auto scaled = _mm256_mul_ps(_mm256_min_ps(Value, _mm256_set1_ps(1)), factor);
      const auto q = _mm256_cvttps_epi32(_mm256_add_ps(scaled, _mm256_set1_ps(0.5f)));
      if constexpr (not Colour or not Linear) return q;
      return _mm256_i32gather_epi32(inverse_table(), _mm256_srli_epi32(q, 4), 4);
   }

   KOTUKU_TARGET_AVX2 static void blend(rows Layers, uint8_t *Dest, int Left, int Right, int, state *Scratch,
      bool First, bool Last = true)
   {
      const auto lut = Linear ? filter_linear_lut().data() : nullptr;
      const auto zero = _mm256_setzero_ps(), one = _mm256_set1_ps(1);
      const auto mask = _mm256_set1_epi32(int(0xff000000));
      for (int x = Left; x < Right; x += Width) {
         auto out = (__m256i *)(Dest + 4 * x);
         auto sum = First ? state{ zero, zero, zero, zero, one } : Scratch[(x - Left) / Width];
         bool copied = false;
         for (const auto &layer : Layers) {
            if (not _mm256_movemask_ps(_mm256_cmp_ps(sum.T, zero, _CMP_GT_OQ))) break;
            const auto p = _mm256_loadu_si256((const __m256i *)(layer.Data + 4 * x));
            if (_mm256_testz_si256(p, mask)) continue;
            if (First and Last and (&layer IS Layers.data()) and (layer.Opacity IS 1) and _mm256_testc_si256(p, mask)) {
               _mm256_storeu_si256(out, p);
               copied = true;
               break;
            }

            const auto coverage = avx2_bytes<false>::template decode<24>(p, nullptr);
            const auto a = _mm256_mul_ps(coverage, _mm256_set1_ps(layer.Opacity));
            const auto weight = _mm256_mul_ps(sum.T, a);
            sum.R = _mm256_add_ps(sum.R, _mm256_mul_ps(weight, decode<0>(p, lut)));
            sum.G = _mm256_add_ps(sum.G, _mm256_mul_ps(weight, decode<8>(p, lut)));
            sum.B = _mm256_add_ps(sum.B, _mm256_mul_ps(weight, decode<16>(p, lut)));
            sum.A = _mm256_add_ps(sum.A, weight);
            sum.T = _mm256_mul_ps(sum.T, _mm256_sub_ps(one, a));
         }

         if (copied) continue;
         if (not Last) {
            Scratch[(x - Left) / Width] = sum;
            continue;
         }
         const auto a = encode<false>(sum.A);
         const auto empty = _mm256_cmpeq_epi32(a, _mm256_setzero_si256());
         const auto scale = _mm256_div_ps(one, _mm256_blendv_ps(sum.A, one, _mm256_castsi256_ps(empty)));
         const auto r = encode<true>(_mm256_mul_ps(sum.R, scale));
         const auto g = encode<true>(_mm256_mul_ps(sum.G, scale));
         const auto b = encode<true>(_mm256_mul_ps(sum.B, scale));
         const auto rg = _mm256_or_si256(r, _mm256_slli_epi32(g, 8));
         const auto ba = _mm256_or_si256(_mm256_slli_epi32(b, 16), _mm256_slli_epi32(a, 24));
         _mm256_storeu_si256(out, _mm256_andnot_si256(empty, _mm256_or_si256(rg, ba)));
      }
   }
};

// Keep each HDR pixel in one 128-bit lane.  Replacing A with 1 before weighting accumulates coverage
// alongside premultiplied RGB.  Mask non-finite inputs before multiplying, including in occluded lanes.

struct avx2_hdr {
   static constexpr int Width = 2;
   struct state {
      __m256 Sum, T;
   };

   KOTUKU_TARGET_AVX2 static __m256 finite(__m256 Pixel) {
      const auto absolute = _mm256_andnot_ps(_mm256_set1_ps(-0.0f), Pixel);
      const auto limit = _mm256_set1_ps(std::numeric_limits<float>::max());
      return _mm256_and_ps(Pixel, _mm256_cmp_ps(absolute, limit, _CMP_LE_OQ));
   }

   KOTUKU_TARGET_AVX2 static __m256 alpha(__m256 Pixel) {
      return _mm256_shuffle_ps(Pixel, Pixel, _MM_SHUFFLE(3, 3, 3, 3));
   }

   KOTUKU_TARGET_AVX2 static void scale(float *Dest, const float *Source, int Count, float Opacity) {
      const auto factor = _mm256_set1_ps(Opacity);
      int i = 0;
      for (; i + Width <= Count; i += Width) {
         const auto p = _mm256_loadu_ps(Source + 4 * i);
         const auto a = _mm256_mul_ps(alpha(p), factor);
         const auto positive = _mm256_cmp_ps(a, _mm256_setzero_ps(), _CMP_GT_OQ);
         const auto result = _mm256_and_ps(_mm256_blend_ps(p, a, 0x88), positive);
         _mm256_storeu_ps(Dest + 4 * i, result);
      }
      sse42_hdr::scale(Dest + 4 * i, Source + 4 * i, Count - i, Opacity);
   }

   KOTUKU_TARGET_AVX2 static void blend(rows Layers, uint8_t *Dest, int Left, int Right, int, state *Scratch,
      bool First, bool Last = true)
   {
      const auto zero = _mm256_setzero_ps(), one = _mm256_set1_ps(1);
      for (int x = Left; x < Right; x += Width) {
         auto sum = First ? state{ zero, one } : Scratch[(x - Left) / Width];
         for (const auto &layer : Layers) {
            if (not _mm256_movemask_ps(_mm256_cmp_ps(sum.T, zero, _CMP_GT_OQ))) break;
            const auto p = finite(_mm256_loadu_ps((const float *)layer.Data + 4 * x));
            const auto coverage = _mm256_min_ps(one, _mm256_max_ps(zero, alpha(p)));
            const auto a = _mm256_mul_ps(coverage, _mm256_set1_ps(layer.Opacity));
            if (not _mm256_movemask_ps(_mm256_cmp_ps(a, zero, _CMP_GT_OQ))) continue;
            const auto weight = _mm256_mul_ps(sum.T, a);
            sum.Sum = _mm256_add_ps(sum.Sum, _mm256_mul_ps(weight, _mm256_blend_ps(p, one, 0x88)));
            sum.T = _mm256_mul_ps(sum.T, _mm256_sub_ps(one, a));
         }
         if (not Last) {
            Scratch[(x - Left) / Width] = sum;
            continue;
         }
         const auto a = alpha(sum.Sum);
         const auto positive = _mm256_cmp_ps(a, zero, _CMP_GT_OQ);
         const auto colour = finite(_mm256_div_ps(sum.Sum, _mm256_blendv_ps(one, a, positive)));
         const auto out = _mm256_blend_ps(colour, _mm256_min_ps(a, one), 0x88);
         _mm256_storeu_ps((float *)Dest + 4 * x, _mm256_and_ps(out, positive));
      }
   }
};

#endif

// SIMD byte kernels use the high byte for coverage.  Other layouts and partial vectors use the reference loop.

template<class Kernel, bool HDR, bool Linear = false>
inline void composite(rows Layers, uint8_t *Dest, int Left, int Right, int Alpha)
{
   const int end = (HDR or (Alpha IS 3)) ? Right - (Right - Left) % Kernel::Width : Left;
   if (Left < end) run<Kernel>(Layers, Dest, Left, end, Alpha);
   if (end < Right) run<scalar<HDR, Linear>>(Layers, Dest, end, Right, Alpha);
}

using compositor = void (*)(rows, uint8_t *, int, int, int);
using scaler = void (*)(float *, const float *, int, float);

struct kernels {
   compositor Merge;
   scaler Scale;
};

inline kernels select(bool HDR, bool Linear)
{
#if defined(KOTUKU_AVX2)
   if (simd_has_avx2()) {
      if (HDR) return { composite<avx2_hdr, true>, avx2_hdr::scale };
      return { Linear ? composite<avx2_bytes<true>, false, true> :
         composite<avx2_bytes<false>, false>, nullptr };
   }
#endif
#ifdef KOTUKU_SSE42
   if (HDR) return { composite<sse42_hdr, true>, sse42_hdr::scale };
   return { Linear ? composite<sse42_bytes<true>, false, true> :
      composite<sse42_bytes<false>, false>, nullptr };
#else
   if (HDR) return { run<scalar<true>>, scalar<true>::scale };
   return { Linear ? run<scalar<false, true>> : run<scalar<false>>, nullptr };
#endif
}

} // namespace merge_kernels
