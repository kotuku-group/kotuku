// Anti-Grain Geometry - Version 2.4
// Copyright (C) 2002-2005 Maxim Shemanarev (http://www.antigrain.com)
//
// Permission to copy, use, modify, sell and distribute this software
// is granted provided this copyright notice appears in all copies.
// This software is provided "as is" without express or implied
// warranty, and with no claim as to its suitability for any purpose.
//
// Adaptation for high precision colors has been sponsored by
// Liberty Technology Systems, Inc., visit http://lib-sys.com
//
// Liberty Technology Systems, Inc. is the provider of
// PostScript and PDF technology for software developers.
// ---
// Generates RGBA image spans with nearest, bilinear, and filtered resampling. Hooks into image accessors,
// image_filters, span interpolators, and RGBA pixel formats. In the vector renderer it samples transformed alpha images
// and patterns before compositing them into scene output.

#pragma once

#include <cstring>

#include "agg_basics.h"
#include "agg_color_rgba.h"
#include "agg_span_image_filter.h"
#include "../../../link/simd.h"

#if defined(__GNUC__) or defined(__clang__)
   #define AGG_NOINLINE __attribute__((noinline))
#elif defined(_MSC_VER)
   #define AGG_NOINLINE __declspec(noinline)
#else
   #define AGG_NOINLINE
#endif

namespace agg
{
   // span_image_filter_rgba_nn
   template<class Source, class Interpolator>
   class span_image_filter_rgba_nn : public span_image_filter<Source, Interpolator> {
   public:
      typedef Source source_type;
      typedef typename source_type::color_type color_type;
      typedef Interpolator in_type;
      typedef span_image_filter<source_type, in_type> base_type;
      typedef typename color_type::value_type value_type;
      unsigned char oR, oG, oB, oA;

      enum base_scale_e {
          base_shift = color_type::base_shift,
          base_mask  = color_type::base_mask
      };

      span_image_filter_rgba_nn(source_type &src, in_type &inter) : base_type(src, inter, 0) {
         oR = src.m_src->mPixelOrder.Red;
         oG = src.m_src->mPixelOrder.Green;
         oB = src.m_src->mPixelOrder.Blue;
         oA = src.m_src->mPixelOrder.Alpha;
      }

      void generate(color_type *span, int x, int y, unsigned len) {
         base_type::interpolator().begin(x + base_type::filter_dx_dbl(), y + base_type::filter_dy_dbl(), len);
         do {
            base_type::interpolator().coordinates(&x, &y);
            auto fg_ptr = (const value_type *)base_type::source().span(x >> image_subpixel_shift, y >> image_subpixel_shift, 1);
            span->r = fg_ptr[oR];
            span->g = fg_ptr[oG];
            span->b = fg_ptr[oB];
            span->a = fg_ptr[oA];
            ++span;
            ++base_type::interpolator();

         } while(--len);
      }
   };

   // span_image_filter_rgba_bilinear

   template<class Source, class Interpolator>
   class span_image_filter_rgba_bilinear :  public span_image_filter<Source, Interpolator> {
   public:
      typedef Source source_type;
      typedef typename source_type::color_type color_type;
      typedef typename source_type::order_type order_type;
      typedef Interpolator in_type;
      typedef span_image_filter<source_type, in_type> base_type;
      typedef typename color_type::value_type value_type;
      typedef typename color_type::calc_type calc_type;

      enum base_scale_e {
         base_shift = color_type::base_shift,
         base_mask  = color_type::base_mask
      };

      span_image_filter_rgba_bilinear() {}
      span_image_filter_rgba_bilinear(source_type &src, in_type &inter) :
         base_type(src, inter, 0)
      {}

      void generate(color_type *Span, int X, int Y, unsigned Length) {
         generate(Span, X, Y, Length, [](value_type Red, value_type Green, value_type Blue, value_type Alpha) {
            return color_type(Red, Green, Blue, Alpha);
         });
      }

      template<class Output, class Convert>
      void generate(Output *Span, int X, int Y, unsigned Length, Convert ConvertColour) {
         base_type::interpolator().begin(X + base_type::filter_dx_dbl(), Y + base_type::filter_dy_dbl(), Length);
         calc_type fg[4];
         const value_type *fg_ptr;

         do {
            int x_hr, y_hr;
            base_type::interpolator().coordinates(&x_hr, &y_hr);

            x_hr -= base_type::filter_dx_int();
            y_hr -= base_type::filter_dy_int();

            int x_lr = x_hr >> image_subpixel_shift;
            int y_lr = y_hr >> image_subpixel_shift;

            unsigned weight;

            fg[0] =
            fg[1] =
            fg[2] =
            fg[3] = image_subpixel_scale * image_subpixel_scale / 2;

            x_hr &= image_subpixel_mask;
            y_hr &= image_subpixel_mask;

            fg_ptr = (const value_type*)base_type::source().span(x_lr, y_lr, 2);
            weight = (image_subpixel_scale - x_hr) * (image_subpixel_scale - y_hr);
            fg[0] += weight * *fg_ptr++;
            fg[1] += weight * *fg_ptr++;
            fg[2] += weight * *fg_ptr++;
            fg[3] += weight * *fg_ptr;

            fg_ptr = (const value_type*)base_type::source().next_x();
            weight = x_hr * (image_subpixel_scale - y_hr);
            fg[0] += weight * *fg_ptr++;
            fg[1] += weight * *fg_ptr++;
            fg[2] += weight * *fg_ptr++;
            fg[3] += weight * *fg_ptr;

            fg_ptr = (const value_type*)base_type::source().next_y();
            weight = (image_subpixel_scale - x_hr) * y_hr;
            fg[0] += weight * *fg_ptr++;
            fg[1] += weight * *fg_ptr++;
            fg[2] += weight * *fg_ptr++;
            fg[3] += weight * *fg_ptr;

            fg_ptr = (const value_type*)base_type::source().next_x();
            weight = x_hr * y_hr;
            fg[0] += weight * *fg_ptr++;
            fg[1] += weight * *fg_ptr++;
            fg[2] += weight * *fg_ptr++;
            fg[3] += weight * *fg_ptr;

            *Span++ = ConvertColour(value_type(fg[order_type::R] >> (image_subpixel_shift * 2)),
               value_type(fg[order_type::G] >> (image_subpixel_shift * 2)),
               value_type(fg[order_type::B] >> (image_subpixel_shift * 2)),
               value_type(fg[order_type::A] >> (image_subpixel_shift * 2)));

            ++base_type::interpolator();

         } while(--Length);
      }
   };

   // span_image_filter_rgba_bilinear_clip
   template<class Source, class Interpolator>
   class span_image_filter_rgba_bilinear_clip : public span_image_filter<Source, Interpolator> {
   public:
      typedef Source source_type;
      typedef typename source_type::color_type color_type;
      typedef typename source_type::order_type order_type;
      typedef Interpolator in_type;
      typedef span_image_filter<source_type, in_type> base_type;
      typedef typename color_type::value_type value_type;
      typedef typename color_type::calc_type calc_type;

      enum base_scale_e {
          base_shift = color_type::base_shift,
          base_mask  = color_type::base_mask
      };

      span_image_filter_rgba_bilinear_clip() {}
      span_image_filter_rgba_bilinear_clip(source_type& src, const color_type& back_color, in_type& inter) :
          base_type(src, inter, 0),
          m_back_color(back_color)
      {}
      const color_type& background_color() const { return m_back_color; }
      void background_color(const color_type& v)   { m_back_color = v; }

      void generate(color_type* span, int x, int y, unsigned len) {
         base_type::interpolator().begin(x + base_type::filter_dx_dbl(), y + base_type::filter_dy_dbl(), len);

         calc_type fg[4];
         value_type back_r = m_back_color.r;
         value_type back_g = m_back_color.g;
         value_type back_b = m_back_color.b;
         value_type back_a = m_back_color.a;

         const value_type *fg_ptr;
         int maxx = base_type::source().width() - 1;
         int maxy = base_type::source().height() - 1;

         do {
            int x_hr;
            int y_hr;

            base_type::interpolator().coordinates(&x_hr, &y_hr);

            x_hr -= base_type::filter_dx_int();
            y_hr -= base_type::filter_dy_int();

            int x_lr = x_hr >> image_subpixel_shift;
            int y_lr = y_hr >> image_subpixel_shift;

            unsigned weight;

            if(x_lr >= 0 and y_lr >= 0 and x_lr <  maxx and y_lr <  maxy) {
               fg[0] =
               fg[1] =
               fg[2] =
               fg[3] = image_subpixel_scale * image_subpixel_scale / 2;

               x_hr &= image_subpixel_mask;
               y_hr &= image_subpixel_mask;

               fg_ptr = (const value_type*) base_type::source().row_ptr(y_lr) + (x_lr << 2);

               weight = (image_subpixel_scale - x_hr) * (image_subpixel_scale - y_hr);
               fg[0] += weight * *fg_ptr++;
               fg[1] += weight * *fg_ptr++;
               fg[2] += weight * *fg_ptr++;
               fg[3] += weight * *fg_ptr++;

               weight = x_hr * (image_subpixel_scale - y_hr);
               fg[0] += weight * *fg_ptr++;
               fg[1] += weight * *fg_ptr++;
               fg[2] += weight * *fg_ptr++;
               fg[3] += weight * *fg_ptr++;

               ++y_lr;
               fg_ptr = (const value_type*)base_type::source().row_ptr(y_lr) + (x_lr << 2);

               weight = (image_subpixel_scale - x_hr) * y_hr;
               fg[0] += weight * *fg_ptr++;
               fg[1] += weight * *fg_ptr++;
               fg[2] += weight * *fg_ptr++;
               fg[3] += weight * *fg_ptr++;

               weight = x_hr * y_hr;
               fg[0] += weight * *fg_ptr++;
               fg[1] += weight * *fg_ptr++;
               fg[2] += weight * *fg_ptr++;
               fg[3] += weight * *fg_ptr++;

               fg[0] >>= image_subpixel_shift * 2;
               fg[1] >>= image_subpixel_shift * 2;
               fg[2] >>= image_subpixel_shift * 2;
               fg[3] >>= image_subpixel_shift * 2;
            }
            else {
               if (x_lr < -1 or y_lr < -1 or x_lr > maxx or y_lr > maxy) {
                  fg[order_type::R] = back_r;
                  fg[order_type::G] = back_g;
                  fg[order_type::B] = back_b;
                  fg[order_type::A] = back_a;
               }
               else {
                  fg[0] =
                  fg[1] =
                  fg[2] =
                  fg[3] = image_subpixel_scale * image_subpixel_scale / 2;

                  x_hr &= image_subpixel_mask;
                  y_hr &= image_subpixel_mask;

                  weight = (image_subpixel_scale - x_hr) * (image_subpixel_scale - y_hr);
                  if (x_lr >= 0 and y_lr >= 0 and x_lr <= maxx and y_lr <= maxy) {
                     fg_ptr = (const value_type*)base_type::source().row_ptr(y_lr) + (x_lr << 2);

                     fg[0] += weight * *fg_ptr++;
                     fg[1] += weight * *fg_ptr++;
                     fg[2] += weight * *fg_ptr++;
                     fg[3] += weight * *fg_ptr++;
                  }
                  else {
                     fg[order_type::R] += back_r * weight;
                     fg[order_type::G] += back_g * weight;
                     fg[order_type::B] += back_b * weight;
                     fg[order_type::A] += back_a * weight;
                  }

                  x_lr++;

                  weight = x_hr * (image_subpixel_scale - y_hr);
                  if (x_lr >= 0 and y_lr >= 0 and x_lr <= maxx and y_lr <= maxy) {
                     fg_ptr = (const value_type*)base_type::source().row_ptr(y_lr) + (x_lr << 2);

                     fg[0] += weight * *fg_ptr++;
                     fg[1] += weight * *fg_ptr++;
                     fg[2] += weight * *fg_ptr++;
                     fg[3] += weight * *fg_ptr++;
                  }
                  else {
                     fg[order_type::R] += back_r * weight;
                     fg[order_type::G] += back_g * weight;
                     fg[order_type::B] += back_b * weight;
                     fg[order_type::A] += back_a * weight;
                  }

                  x_lr--;
                  y_lr++;

                  weight = (image_subpixel_scale - x_hr) * y_hr;
                  if (x_lr >= 0 and y_lr >= 0 and x_lr <= maxx and y_lr <= maxy) {
                     fg_ptr = (const value_type*)base_type::source().row_ptr(y_lr) + (x_lr << 2);

                     fg[0] += weight * *fg_ptr++;
                     fg[1] += weight * *fg_ptr++;
                     fg[2] += weight * *fg_ptr++;
                     fg[3] += weight * *fg_ptr++;
                  }
                  else {
                     fg[order_type::R] += back_r * weight;
                     fg[order_type::G] += back_g * weight;
                     fg[order_type::B] += back_b * weight;
                     fg[order_type::A] += back_a * weight;
                  }

                  x_lr++;

                  weight = x_hr * y_hr;
                  if (x_lr >= 0 and y_lr >= 0 and x_lr <= maxx and y_lr <= maxy) {
                     fg_ptr = (const value_type*)base_type::source().row_ptr(y_lr) + (x_lr << 2);

                     fg[0] += weight * *fg_ptr++;
                     fg[1] += weight * *fg_ptr++;
                     fg[2] += weight * *fg_ptr++;
                     fg[3] += weight * *fg_ptr++;
                  }
                  else {
                     fg[order_type::R] += back_r * weight;
                     fg[order_type::G] += back_g * weight;
                     fg[order_type::B] += back_b * weight;
                     fg[order_type::A] += back_a * weight;
                  }

                  fg[0] >>= image_subpixel_shift * 2;
                  fg[1] >>= image_subpixel_shift * 2;
                  fg[2] >>= image_subpixel_shift * 2;
                  fg[3] >>= image_subpixel_shift * 2;
               }
            }

            span->r = (value_type)fg[order_type::R];
            span->g = (value_type)fg[order_type::G];
            span->b = (value_type)fg[order_type::B];
            span->a = (value_type)fg[order_type::A];
            ++span;
            ++base_type::interpolator();

         } while(--len);
      }
   private:
      color_type m_back_color;
   };

    // span_image_filter_rgba_2x2

    template<class Source, class Interpolator>
    class span_image_filter_rgba_2x2 : public span_image_filter<Source, Interpolator> {
    public:
        typedef Source source_type;
        typedef typename source_type::color_type color_type;
        typedef typename source_type::order_type order_type;
        typedef Interpolator in_type;
        typedef span_image_filter<source_type, in_type> base_type;
        typedef typename color_type::value_type value_type;
        typedef typename color_type::calc_type calc_type;

        enum base_scale_e {
            base_shift = color_type::base_shift,
            base_mask  = color_type::base_mask
        };

        span_image_filter_rgba_2x2() {}
        span_image_filter_rgba_2x2(source_type& src, in_type& inter, const image_filter_lut& filter) :
            base_type(src, inter, &filter)
        {}

        void generate(color_type* span, int x, int y, unsigned len) {
            base_type::interpolator().begin(x + base_type::filter_dx_dbl(), y + base_type::filter_dy_dbl(), len);

            calc_type fg[4];

            const value_type *fg_ptr;
            const int16* weight_array = base_type::filter().weight_array() + ((base_type::filter().diameter()/2 - 1) << image_subpixel_shift);

            do {
                int x_hr;
                int y_hr;

                base_type::interpolator().coordinates(&x_hr, &y_hr);

                x_hr -= base_type::filter_dx_int();
                y_hr -= base_type::filter_dy_int();

                int x_lr = x_hr >> image_subpixel_shift;
                int y_lr = y_hr >> image_subpixel_shift;

                unsigned weight;
                fg[0] = fg[1] = fg[2] = fg[3] = image_filter_scale / 2;

                x_hr &= image_subpixel_mask;
                y_hr &= image_subpixel_mask;

                fg_ptr = (const value_type*)base_type::source().span(x_lr, y_lr, 2);
                weight = (weight_array[x_hr + image_subpixel_scale] * weight_array[y_hr + image_subpixel_scale] +
                          image_filter_scale / 2) >> image_filter_shift;
                fg[0] += weight * *fg_ptr++;
                fg[1] += weight * *fg_ptr++;
                fg[2] += weight * *fg_ptr++;
                fg[3] += weight * *fg_ptr;

                fg_ptr = (const value_type*)base_type::source().next_x();
                weight = (weight_array[x_hr] * weight_array[y_hr + image_subpixel_scale] +
                          image_filter_scale / 2) >> image_filter_shift;
                fg[0] += weight * *fg_ptr++;
                fg[1] += weight * *fg_ptr++;
                fg[2] += weight * *fg_ptr++;
                fg[3] += weight * *fg_ptr;

                fg_ptr = (const value_type*)base_type::source().next_y();
                weight = (weight_array[x_hr + image_subpixel_scale] * weight_array[y_hr] +
                          image_filter_scale / 2) >> image_filter_shift;
                fg[0] += weight * *fg_ptr++;
                fg[1] += weight * *fg_ptr++;
                fg[2] += weight * *fg_ptr++;
                fg[3] += weight * *fg_ptr;

                fg_ptr = (const value_type*)base_type::source().next_x();
                weight = (weight_array[x_hr] * weight_array[y_hr] +
                          image_filter_scale / 2) >> image_filter_shift;
                fg[0] += weight * *fg_ptr++;
                fg[1] += weight * *fg_ptr++;
                fg[2] += weight * *fg_ptr++;
                fg[3] += weight * *fg_ptr;

                fg[0] >>= image_filter_shift;
                fg[1] >>= image_filter_shift;
                fg[2] >>= image_filter_shift;
                fg[3] >>= image_filter_shift;

                if(fg[order_type::A] > base_mask)         fg[order_type::A] = base_mask;
                if(fg[order_type::R] > fg[order_type::A]) fg[order_type::R] = fg[order_type::A];
                if(fg[order_type::G] > fg[order_type::A]) fg[order_type::G] = fg[order_type::A];
                if(fg[order_type::B] > fg[order_type::A]) fg[order_type::B] = fg[order_type::A];

                span->r = (value_type)fg[order_type::R];
                span->g = (value_type)fg[order_type::G];
                span->b = (value_type)fg[order_type::B];
                span->a = (value_type)fg[order_type::A];
                ++span;
                ++base_type::interpolator();

            } while(--len);
        }
    };

    // span_image_filter_rgba

   template<class Source, class Interpolator>
   class span_image_filter_rgba : public span_image_filter<Source, Interpolator> {
   private:
      span_image_filter_rgba() {}
   public:
      typedef Source source_type;
      typedef typename source_type::color_type color_type;
      typedef Interpolator in_type;
      typedef span_image_filter<source_type, in_type> base_type;
      typedef typename color_type::value_type value_type;
      unsigned char oR, oG, oB, oA;
      bool alpha_limit;
      uint32_t alpha_mask;

      enum base_scale_e {
         base_shift = color_type::base_shift,
         base_mask  = color_type::base_mask
      };

      span_image_filter_rgba(source_type &Src, in_type &Inter, const image_filter_lut &Filter, bool AlphaLimit,
         bool StraightAlpha = true) : base_type(Src, Inter, &Filter), alpha_limit(AlphaLimit)
      {
         oR = Src.m_src->mPixelOrder.Red;
         oG = Src.m_src->mPixelOrder.Green;
         oB = Src.m_src->mPixelOrder.Blue;
         oA = Src.m_src->mPixelOrder.Alpha;
         alpha_mask = 0;
         if (StraightAlpha and not AlphaLimit) ((uint8_t *)&alpha_mask)[oA] = base_mask;
      }

      void generate(color_type* span, int x, int y, unsigned len) {
         base_type::interpolator().begin(x + base_type::filter_dx_dbl(), y + base_type::filter_dy_dbl(), len);

         unsigned     diameter     = base_type::filter().diameter();
         int          start        = base_type::filter().start();
         const int16* weight_array = base_type::filter().weight_array();

#ifdef KOTUKU_SSE2
         if (diameter IS 2) { // Bilinear: the 2x2 kernel maps onto two _mm_madd_epi16 ops per pixel.
            generate_2x2(span, len, start, weight_array);
            return;
         }
         else if (diameter IS 4) { // Spline16/bicubic/mitchell etc: 4x4 kernel, two madds per row.
            generate_4x4(span, len, start, weight_array);
            return;
         }
#endif

         const uint32_t mask = alpha_mask;
         const bool limit = alpha_limit;
#ifdef KOTUKU_SSE2
         const __m128i order = channel_order();
#endif
         bool weighted = false;

         do {
            base_type::interpolator().coordinates(&x, &y);
            x -= base_type::filter_dx_int();
            y -= base_type::filter_dy_int();

            if (weighted) {
               uint32_t opaque = ~0u;
               sample_weighted(span, x, y, diameter, start, weight_array, &opaque);
               if ((opaque & mask) IS mask) weighted = false;
            }
            else {
#ifdef KOTUKU_SSE2
               weighted = sample_unweighted(span, x, y, diameter, start, weight_array, mask, limit, order);
#else
               weighted = sample_unweighted(span, x, y, diameter, start, weight_array, mask, limit);
#endif
            }
            ++span;
            ++base_type::interpolator();
         } while (--len);
      }

   private:
      // A clipped or clamped source can expose a whole row when no tap falls outside the bitmap.  Otherwise leave
      // padding, clamping and wrapping to the accessor.

      static inline bool contiguous(const source_type &SourcePixels) {
         if constexpr (requires { SourcePixels.contiguous(); }) return SourcePixels.contiguous();
         else return false;
      }

      // Divide weighted straight RGB sums by the unrounded alpha sum using a single double reciprocal instead of
      // three 64-bit integer divisions.  The 2^-45 upward bias exceeds double rounding error while staying below
      // 1 / (255 * Alpha) for all 8-bit filter kernels, keeping rounding bit-exact with (Sum + Alpha / 2) / Alpha.

      inline void store_weighted(color_type *Span, int64_t Red, int64_t Green, int64_t Blue, int64_t Alpha) const {
         const auto a = (Alpha + image_filter_scale / 2) >> image_filter_shift;
         if (a <= 0) {
            *Span = color_type(0, 0, 0, 0);
            return;
         }
         const double inv = (1.0 + 0x1p-45) / double(Alpha);
         const int64_t half = Alpha >> 1;
         const int64_t max_sum = int64_t(base_mask) * Alpha;
         auto channel = [half, max_sum, inv](int64_t Sum) {
            if (Sum <= 0) return value_type(0);
            if (Sum >= max_sum) return value_type(base_mask);
            return value_type(int(double(Sum + half) * inv));
         };
         Span->r = channel(Red);
         Span->g = channel(Green);
         Span->b = channel(Blue);
         Span->a = value_type(std::min<int64_t>(a, base_mask));
      }

      // Alpha-weighted straight-colour resampling for arbitrary kernel diameters.  Kept out of line so the
      // opaque fast paths stay compact and free of stack spills.

      AGG_NOINLINE void sample_weighted(color_type *Span, int X, int Y, unsigned Diameter, int Start,
         const int16 *Weights, uint32_t *Opaque = nullptr)
      {
         const int x_phase = image_subpixel_mask - (X & image_subpixel_mask);
         int y_phase = image_subpixel_mask - (Y & image_subpixel_mask);
         auto &source = base_type::source();
         auto pixel = source.span((X >> image_subpixel_shift) + Start, (Y >> image_subpixel_shift) + Start, Diameter);
         uint32_t opaque = ~0u;
         int64_t red = 0, green = 0, blue = 0, alpha = 0;

         // The mirrored LUT starts one subpixel short of the centre.  For a bilinear sample exactly on a
         // texel, do not leak 1/256 of its neighbour into an otherwise transparent pixel.  Only the
         // bilinear two-tap kernel has an end weight of exactly one subpixel.
         constexpr int step = int(image_filter_scale) / image_subpixel_scale;
         const bool bilinear = (Diameter IS 2) and (Weights[0] IS step);
         const bool aligned_x = bilinear and (x_phase IS image_subpixel_mask);
         const bool aligned_y = bilinear and (y_phase IS image_subpixel_mask);
         const unsigned ch_r = oR, ch_g = oG, ch_b = oB, ch_a = oA;

         for (unsigned row = 0; row < Diameter; ++row, y_phase += image_subpixel_scale) {
            const int wy = aligned_y ? (row ? 0 : image_filter_scale) : Weights[y_phase];
            if (wy != 0) {
               int phase = x_phase;
               auto add = [&](const value_type *Pixel) {
                  if (Opaque) {
                     uint32_t texel;
                     std::memcpy(&texel, Pixel, 4);
                     opaque &= texel;
                  }
                  if (const int a = Pixel[ch_a]) {
                     const int wx = aligned_x ? (phase IS x_phase ? image_filter_scale : 0) : Weights[phase];
                     const int weight = (wy * wx + image_filter_scale / 2) >> image_filter_shift;
                     // Transparent padding reduces coverage without darkening the straight colour.
                     const int64_t w = int64_t(weight) * a;
                     alpha += w;
                     red   += w * Pixel[ch_r];
                     green += w * Pixel[ch_g];
                     blue  += w * Pixel[ch_b];
                  }
                  phase += image_subpixel_scale;
               };

               if (contiguous(source)) {
                  for (unsigned col = 0; col < Diameter; ++col) add(pixel + col * 4);
               }
               else {
                  add(pixel);
                  for (unsigned col = 1; col < Diameter; ++col) add(source.next_x());
               }
            }
            if (row + 1 < Diameter) pixel = source.next_y();
         }

         if (Opaque) *Opaque = opaque;
         store_weighted(Span, red, green, blue, alpha);
      }

      // Unweighted generic kernel for diameters other than 2 and 4 (e.g. Lanczos, Bessel, Sinc).  Returns true
      // when partial straight alpha forced the weighted path so the caller can stay on it for adjacent pixels.

      bool sample_unweighted(color_type *Span, int X, int Y, unsigned Diameter, int Start, const int16 *Weights,
         uint32_t Mask, bool AlphaLimit
#ifdef KOTUKU_SSE2
         , __m128i Order
#endif
      ) {
         const int x_phase = image_subpixel_mask - (X & image_subpixel_mask);
         int y_phase = image_subpixel_mask - (Y & image_subpixel_mask);
         auto &source = base_type::source();
         auto pixel = source.span((X >> image_subpixel_shift) + Start, (Y >> image_subpixel_shift) + Start, Diameter);
         uint32_t opaque = ~0u, combined = 0;
#ifdef KOTUKU_SSE2
         __m128i acc = _mm_set1_epi32(image_filter_scale / 2);
#else
         int fg[4] = { image_filter_scale / 2, image_filter_scale / 2, image_filter_scale / 2, image_filter_scale / 2 };
#endif

         for (unsigned row = 0; row < Diameter; ++row, y_phase += image_subpixel_scale) {
            const int wy = Weights[y_phase];
            int phase = x_phase;
            const bool is_contig = contiguous(source);

#ifdef KOTUKU_SSE2
            unsigned col = 0;
            for (; col + 1 < Diameter; col += 2, phase += image_subpixel_scale * 2) {
               const int w0 = (wy * Weights[phase] + image_filter_scale / 2) >> image_filter_shift;
               const int w1 = (wy * Weights[phase + image_subpixel_scale] + image_filter_scale / 2)
                  >> image_filter_shift;
               int32_t t0, t1;
               if (is_contig) {
                  std::memcpy(&t0, pixel + col * 4, 4);
                  std::memcpy(&t1, pixel + (col + 1) * 4, 4);
               }
               else {
                  std::memcpy(&t0, col ? source.next_x() : pixel, 4);
                  std::memcpy(&t1, source.next_x(), 4);
               }
               opaque &= t0 & t1;
               combined |= t0 | t1;
               const __m128i pair = texel_pair(t0, t1);
               acc = _mm_add_epi32(acc, _mm_madd_epi16(pair, _mm_set1_epi32((w1 << 16) | (w0 & 0xffff))));
            }
            if (col < Diameter) {
               const int w0 = (wy * Weights[phase] + image_filter_scale / 2) >> image_filter_shift;
               int32_t t0;
               if (is_contig) std::memcpy(&t0, pixel + col * 4, 4);
               else std::memcpy(&t0, col ? source.next_x() : pixel, 4);
               opaque &= t0;
               combined |= t0;
               const __m128i pair = texel_pair(t0, 0);
               acc = _mm_add_epi32(acc, _mm_madd_epi16(pair, _mm_set1_epi32(w0 & 0xffff)));
            }
#else
            for (unsigned col = 0; col < Diameter; ++col, phase += image_subpixel_scale) {
               const value_type *tap = is_contig ? (pixel + col * 4) : (col ? source.next_x() : pixel);
               const int weight = (wy * Weights[phase] + image_filter_scale / 2) >> image_filter_shift;
               uint32_t texel;
               std::memcpy(&texel, tap, 4);
               opaque &= texel;
               combined |= texel;
               for (int i = 0; i < 4; ++i) fg[i] += weight * tap[i];
            }
#endif
            if (row + 1 < Diameter) pixel = source.next_y();
         }

         if ((opaque & Mask) != Mask) {
            if ((combined & Mask) IS 0) {
               *Span = color_type(0, 0, 0, 0);
               return false;
            }
            sample_weighted(Span, X, Y, Diameter, Start, Weights);
            return true;
         }

#ifdef KOTUKU_SSE2
         store_clamped(Span, _mm_srai_epi32(acc, image_filter_shift), Order, AlphaLimit);
#else
         for (auto &c : fg) c >>= image_filter_shift;
         store_clamped(Span, fg, AlphaLimit);
#endif
         return false;
      }

      // Clamp the accumulated channel values (already shifted down to pixel range) and write them to the span
      // in destination colour order.

      inline void store_clamped(color_type *span, int (&fg)[4], bool AlphaLimit) const {
         if (fg[0] < 0) fg[0] = 0;
         if (fg[1] < 0) fg[1] = 0;
         if (fg[2] < 0) fg[2] = 0;
         if (fg[3] < 0) fg[3] = 0;

         if (fg[oA] > base_mask) fg[oA] = base_mask;

         if (AlphaLimit) { // Premultiplied colours cannot exceed alpha.
            if (fg[oR] > fg[oA]) fg[oR] = fg[oA];
            if (fg[oG] > fg[oA]) fg[oG] = fg[oA];
            if (fg[oB] > fg[oA]) fg[oB] = fg[oA];
         }
         else {
            if (fg[oR] > base_mask) fg[oR] = base_mask;
            if (fg[oG] > base_mask) fg[oG] = base_mask;
            if (fg[oB] > base_mask) fg[oB] = base_mask;
         }

         span->r = (value_type)fg[oR];
         span->g = (value_type)fg[oG];
         span->b = (value_type)fg[oB];
         span->a = (value_type)fg[oA];
      }

#ifdef KOTUKU_SSE2
      // Build the channel shuffle mask once per span so writes to Span cannot force per-pixel member reloads.

      inline __m128i channel_order() const {
#ifdef KOTUKU_SSE42
         return _mm_setr_epi8(oR, oG, oB, oA, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
#else
         return _mm_setzero_si128();
#endif
      }

      // Interleave two four-byte texels by channel before widening to signed madd lanes.

      static inline __m128i texel_pair(int32_t Left, int32_t Right) {
         const auto bytes = _mm_unpacklo_epi8(_mm_cvtsi32_si128(Left), _mm_cvtsi32_si128(Right));
         return _mm_unpacklo_epi8(bytes, _mm_setzero_si128());
      }

      // Saturate the four lanes to unsigned bytes before applying the source channel order.

      inline void store_clamped(color_type *Span, __m128i Acc, __m128i Order, bool AlphaLimit) const {
         const auto words = _mm_packs_epi32(Acc, Acc);
         const auto bytes = _mm_packus_epi16(words, words);
#ifdef KOTUKU_SSE42
         auto rgba = _mm_shuffle_epi8(bytes, Order);
         if (AlphaLimit) rgba = _mm_min_epu8(rgba, _mm_shuffle_epi8(rgba, _mm_set1_epi8(3)));
         const auto pixel = _mm_cvtsi128_si32(rgba);
         static_assert(sizeof(color_type) IS sizeof(pixel));
         std::memcpy((void *)Span, &pixel, sizeof(pixel));
#else
         (void)Order;
         uint8_t fg[4];
         const auto pixel = _mm_cvtsi128_si32(bytes);
         std::memcpy(fg, &pixel, 4);
         Span->r = AlphaLimit ? std::min(fg[oR], fg[oA]) : fg[oR];
         Span->g = AlphaLimit ? std::min(fg[oG], fg[oA]) : fg[oG];
         Span->b = AlphaLimit ? std::min(fg[oB], fg[oA]) : fg[oB];
         Span->a = fg[oA];
#endif
      }

      // Alpha-weighted 2x2 resampling reusing the four texels already fetched by generate_2x2().
      // Max channel sum is 255 * 255 * 16384 = 1.07e9 < INT32_MAX, so 32-bit accumulation is exact.

      AGG_NOINLINE void sample_alpha_2x2(color_type *Span, int X, int Y, const int16 *Weights,
         int32_t T00, int32_t T01, int32_t T10, int32_t T11) const
      {
         constexpr int step = int(image_filter_scale) / image_subpixel_scale;
         const int x_hr = image_subpixel_mask - (X & image_subpixel_mask);
         const int y_hr = image_subpixel_mask - (Y & image_subpixel_mask);
         const bool bilinear = (Weights[0] IS step);
         const bool aligned_x = bilinear and (x_hr IS image_subpixel_mask);
         const bool aligned_y = bilinear and (y_hr IS image_subpixel_mask);

         const int wx0 = aligned_x ? int(image_filter_scale) : int(Weights[x_hr]);
         const int wx1 = aligned_x ? 0 : int(Weights[x_hr + image_subpixel_scale]);
         const int wy0 = aligned_y ? int(image_filter_scale) : int(Weights[y_hr]);
         const int wy1 = aligned_y ? 0 : int(Weights[y_hr + image_subpixel_scale]);

         const int w00 = (wy0 * wx0 + image_filter_scale / 2) >> image_filter_shift;
         const int w01 = (wy0 * wx1 + image_filter_scale / 2) >> image_filter_shift;
         const int w10 = (wy1 * wx0 + image_filter_scale / 2) >> image_filter_shift;
         const int w11 = (wy1 * wx1 + image_filter_scale / 2) >> image_filter_shift;

         const int alpha_shift = oA * 8;
         const int a00 = w00 * int((uint32_t(T00) >> alpha_shift) & 0xff);
         const int a01 = w01 * int((uint32_t(T01) >> alpha_shift) & 0xff);
         const int a10 = w10 * int((uint32_t(T10) >> alpha_shift) & 0xff);
         const int a11 = w11 * int((uint32_t(T11) >> alpha_shift) & 0xff);
         const int alpha = a00 + a01 + a10 + a11;

         alignas(16) int fg[4];
#ifdef KOTUKU_SSE42
         __m128i acc = _mm_mullo_epi32(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(T00)), _mm_set1_epi32(a00));
         acc = _mm_add_epi32(acc, _mm_mullo_epi32(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(T01)), _mm_set1_epi32(a01)));
         acc = _mm_add_epi32(acc, _mm_mullo_epi32(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(T10)), _mm_set1_epi32(a10)));
         acc = _mm_add_epi32(acc, _mm_mullo_epi32(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(T11)), _mm_set1_epi32(a11)));
         _mm_store_si128((__m128i *)fg, acc);
#else
         uint8_t p00[4], p01[4], p10[4], p11[4];
         std::memcpy(p00, &T00, 4);
         std::memcpy(p01, &T01, 4);
         std::memcpy(p10, &T10, 4);
         std::memcpy(p11, &T11, 4);
         for (int i = 0; i < 4; ++i) fg[i] = a00 * p00[i] + a01 * p01[i] + a10 * p10[i] + a11 * p11[i];
#endif
         store_weighted(Span, fg[oR], fg[oG], fg[oB], alpha);
      }

      // Alpha-weighted 4x4 resampling reusing the 16 texels already fetched by generate_4x4().
      // Normalised diameter-4 kernels have 2D positive weight sum < 25000, so 255 * 255 * sum < INT32_MAX.

      AGG_NOINLINE void sample_alpha_4x4(color_type *Span, int X, int Y, const int16 *Weights,
         const int32_t (&Texels)[16]) const
      {
         const __m128i rounding = _mm_set1_epi32(image_filter_scale / 2);
         const int x_hr = image_subpixel_mask - (X & image_subpixel_mask);
         const int y_hr = image_subpixel_mask - (Y & image_subpixel_mask);

         const int wx0 = Weights[x_hr];
         const int wx1 = Weights[x_hr + image_subpixel_scale];
         const int wx2 = Weights[x_hr + image_subpixel_scale * 2];
         const int wx3 = Weights[x_hr + image_subpixel_scale * 3];
         const __m128i wx = _mm_set_epi32(uint16_t(wx3), uint16_t(wx2), uint16_t(wx1), uint16_t(wx0));

         const int alpha_shift = oA * 8;
         int alpha = 0;
#ifdef KOTUKU_SSE42
         __m128i acc = _mm_setzero_si128();
#else
         int fg[4] = {};
#endif

         for (int row = 0; row < 4; ++row) {
            const int wy = Weights[y_hr + (row << image_subpixel_shift)];
            const __m128i products = _mm_madd_epi16(wx, _mm_set1_epi16(wy));
            const __m128i weights = _mm_srai_epi32(_mm_add_epi32(products, rounding), image_filter_shift);
            alignas(16) int w[4];
            _mm_store_si128((__m128i *)w, weights);

            const int base = row * 4;
            for (int col = 0; col < 4; ++col) {
               const int32_t t = Texels[base + col];
               if (const int a = int((uint32_t(t) >> alpha_shift) & 0xff)) {
                  const int aw = w[col] * a;
                  alpha += aw;
#ifdef KOTUKU_SSE42
                  const auto px = _mm_cvtepu8_epi32(_mm_cvtsi32_si128(t));
                  acc = _mm_add_epi32(acc, _mm_mullo_epi32(px, _mm_set1_epi32(aw)));
#else
                  uint8_t p[4];
                  std::memcpy(p, &t, 4);
                  for (int i = 0; i < 4; ++i) fg[i] += aw * p[i];
#endif
               }
            }
         }

#ifdef KOTUKU_SSE42
         alignas(16) int fg[4];
         _mm_store_si128((__m128i *)fg, acc);
#endif
         store_weighted(Span, fg[oR], fg[oG], fg[oB], alpha);
      }

      // SSE2 specialisation of the 2x2 (bilinear) kernel for 4-byte pixels.  Bit-exact with the generic loop:
      // the four combined weights are computed with the same fixed-point arithmetic, and bilinear LUT weights
      // are non-negative and bounded by image_filter_scale (16384) after normalisation, so each fits a signed
      // 16-bit lane for _mm_madd_epi16.  Texel fetches stay on the source accessor so edge wrapping semantics
      // are unchanged.

      void generate_2x2(color_type *span, unsigned len, int start, const int16 *weight_array) {
         const __m128i rounding = _mm_set1_epi32(image_filter_scale / 2);
         const __m128i order = channel_order();
         const bool limit = alpha_limit;
         const uint32_t mask = alpha_mask;
         auto &source = base_type::source();

         do {
            int x, y;
            base_type::interpolator().coordinates(&x, &y);

            x -= base_type::filter_dx_int();
            y -= base_type::filter_dy_int();

            const int x_lr = x >> image_subpixel_shift;
            const int y_lr = y >> image_subpixel_shift;

            // Texel fetch order matches the generic loop: (0,0), (1,0), then next_y resets x for (0,1), (1,1).

            int32_t t00, t01, t10, t11;
            const auto *row0 = source.span(x_lr + start, y_lr + start, 2);
            std::memcpy(&t00, row0, 4);
            std::memcpy(&t01, contiguous(source) ? (row0 + 4) : source.next_x(), 4);
            const auto *row1 = source.next_y();
            std::memcpy(&t10, row1, 4);
            std::memcpy(&t11, contiguous(source) ? (row1 + 4) : source.next_x(), 4);

            if ((t00 & t01 & t10 & t11 & mask) != mask) {
               if (((t00 | t01 | t10 | t11) & mask) IS 0) *span = color_type(0, 0, 0, 0);
               else sample_alpha_2x2(span, x, y, weight_array, t00, t01, t10, t11);
            }
            else {
               const int x_hr = image_subpixel_mask - (x & image_subpixel_mask);
               const int y_hr = image_subpixel_mask - (y & image_subpixel_mask);

               const int wx0 = weight_array[x_hr];
               const int wx1 = weight_array[x_hr + image_subpixel_scale];
               const int wy0 = weight_array[y_hr];
               const int wy1 = weight_array[y_hr + image_subpixel_scale];

               const int w00 = (wy0 * wx0 + image_filter_scale / 2) >> image_filter_shift;
               const int w01 = (wy0 * wx1 + image_filter_scale / 2) >> image_filter_shift;
               const int w10 = (wy1 * wx0 + image_filter_scale / 2) >> image_filter_shift;
               const int w11 = (wy1 * wx1 + image_filter_scale / 2) >> image_filter_shift;

               // Interleave row pairs per channel so madd produces w_left*left + w_right*right per 32-bit lane.

               const __m128i top = texel_pair(t00, t01);
               const __m128i bottom = texel_pair(t10, t11);

               __m128i acc = _mm_add_epi32(
                  _mm_madd_epi16(top, _mm_set1_epi32((w01 << 16) | (w00 & 0xffff))),
                  _mm_madd_epi16(bottom, _mm_set1_epi32((w11 << 16) | (w10 & 0xffff))));
               acc = _mm_srai_epi32(_mm_add_epi32(acc, rounding), image_filter_shift);
               store_clamped(span, acc, order, limit);
            }
            ++span;
            ++base_type::interpolator();
         } while (--len);
      }

      // SSE2 specialisation of the 4x4 kernel (spline16, bicubic, mitchell, quadric, gaussian) for 4-byte
      // pixels.  Bit-exact with the generic loop: each row's four combined weights use the same fixed-point
      // arithmetic and the row is accumulated with two _mm_madd_epi16 ops.
      // Diameter-4 kernels peak at ~1.0 so combined weights are bounded by
      // ~image_filter_scale (16384) and fit a signed 16-bit lane.  Negative lobes are handled by the signed
      // madd and the negative clamp in store_clamped().  Texel fetches stay on the source accessor so edge
      // wrapping semantics are unchanged.

      void generate_4x4(color_type *span, unsigned len, int start, const int16 *weight_array) {
         const __m128i rounding = _mm_set1_epi32(image_filter_scale / 2);
         const __m128i order = channel_order();
         const bool limit = alpha_limit;
         const uint32_t mask = alpha_mask;
         auto &source = base_type::source();

         auto fetch_row4 = [&](const uint8_t *Row, int32_t &T0, int32_t &T1, int32_t &T2, int32_t &T3) {
            if (contiguous(source)) {
               std::memcpy(&T0, Row, 4);
               std::memcpy(&T1, Row + 4, 4);
               std::memcpy(&T2, Row + 8, 4);
               std::memcpy(&T3, Row + 12, 4);
            }
            else {
               std::memcpy(&T0, Row, 4);
               std::memcpy(&T1, source.next_x(), 4);
               std::memcpy(&T2, source.next_x(), 4);
               std::memcpy(&T3, source.next_x(), 4);
            }
         };

         if (not mask) {
            do {
               int x, y;
               base_type::interpolator().coordinates(&x, &y);

               x -= base_type::filter_dx_int();
               y -= base_type::filter_dy_int();

               const int x_lr = x >> image_subpixel_shift;
               const int y_lr = y >> image_subpixel_shift;

               const int x_hr = image_subpixel_mask - (x & image_subpixel_mask);
               const int y_hr = image_subpixel_mask - (y & image_subpixel_mask);

               const int wx0 = weight_array[x_hr];
               const int wx1 = weight_array[x_hr + image_subpixel_scale];
               const int wx2 = weight_array[x_hr + image_subpixel_scale * 2];
               const int wx3 = weight_array[x_hr + image_subpixel_scale * 3];

               // Pack each signed 16-bit weight in the low half of a 32-bit lane via _mm_set_epi32 to avoid
               // stack-spilled 16-bit insertions on GCC.
               const __m128i wx = _mm_set_epi32(uint16_t(wx3), uint16_t(wx2), uint16_t(wx1), uint16_t(wx0));
               __m128i acc = rounding;

               for (int row = 0; row < 4; row++) {
                  const int wy = weight_array[y_hr + (row << image_subpixel_shift)];

                  const __m128i products = _mm_madd_epi16(wx, _mm_set1_epi16(wy));
                  const __m128i weights = _mm_srai_epi32(_mm_add_epi32(products, rounding), image_filter_shift);
                  const __m128i pairs = _mm_packs_epi32(weights, weights);

                  const auto *row_ptr = (row IS 0) ? source.span(x_lr + start, y_lr + start, 4) : source.next_y();
                  int32_t t0, t1, t2, t3;
                  fetch_row4(row_ptr, t0, t1, t2, t3);

                  const __m128i pair01 = texel_pair(t0, t1);
                  const __m128i pair23 = texel_pair(t2, t3);

                  acc = _mm_add_epi32(acc, _mm_madd_epi16(pair01, _mm_shuffle_epi32(pairs, 0x00)));
                  acc = _mm_add_epi32(acc, _mm_madd_epi16(pair23, _mm_shuffle_epi32(pairs, 0x55)));
               }

               store_clamped(span, _mm_srai_epi32(acc, image_filter_shift), order, limit);
               ++span;
               ++base_type::interpolator();
            } while (--len);
            return;
         }

         do {
            int x, y;
            base_type::interpolator().coordinates(&x, &y);

            x -= base_type::filter_dx_int();
            y -= base_type::filter_dy_int();

            const int x_lr = x >> image_subpixel_shift;
            const int y_lr = y >> image_subpixel_shift;

            int32_t texels[16];
            uint32_t opaque = ~0u, combined = 0;

            for (int row = 0; row < 4; row++) {
               const auto *row_ptr = (row IS 0) ? source.span(x_lr + start, y_lr + start, 4) : source.next_y();
               int32_t t0, t1, t2, t3;
               fetch_row4(row_ptr, t0, t1, t2, t3);
               const int base = row * 4;
               texels[base]     = t0;
               texels[base + 1] = t1;
               texels[base + 2] = t2;
               texels[base + 3] = t3;
               opaque &= t0 & t1 & t2 & t3;
               combined |= t0 | t1 | t2 | t3;
            }

            if ((combined & mask) IS 0) *span = color_type(0, 0, 0, 0);
            else if ((opaque & mask) != mask) sample_alpha_4x4(span, x, y, weight_array, texels);
            else {
               const int x_hr = image_subpixel_mask - (x & image_subpixel_mask);
               const int y_hr = image_subpixel_mask - (y & image_subpixel_mask);

               const int wx0 = weight_array[x_hr];
               const int wx1 = weight_array[x_hr + image_subpixel_scale];
               const int wx2 = weight_array[x_hr + image_subpixel_scale * 2];
               const int wx3 = weight_array[x_hr + image_subpixel_scale * 3];

               const __m128i wx = _mm_set_epi32(uint16_t(wx3), uint16_t(wx2), uint16_t(wx1), uint16_t(wx0));
               __m128i acc = rounding;

               for (int row = 0; row < 4; row++) {
                  const int wy = weight_array[y_hr + (row << image_subpixel_shift)];

                  const __m128i products = _mm_madd_epi16(wx, _mm_set1_epi16(wy));
                  const __m128i weights = _mm_srai_epi32(_mm_add_epi32(products, rounding), image_filter_shift);
                  const __m128i pairs = _mm_packs_epi32(weights, weights);

                  const int base = row * 4;
                  const __m128i pair01 = texel_pair(texels[base], texels[base + 1]);
                  const __m128i pair23 = texel_pair(texels[base + 2], texels[base + 3]);

                  acc = _mm_add_epi32(acc, _mm_madd_epi16(pair01, _mm_shuffle_epi32(pairs, 0x00)));
                  acc = _mm_add_epi32(acc, _mm_madd_epi16(pair23, _mm_shuffle_epi32(pairs, 0x55)));
               }

               store_clamped(span, _mm_srai_epi32(acc, image_filter_shift), order, limit);
            }
            ++span;
            ++base_type::interpolator();
         } while (--len);
      }
#endif
   };

   // span_image_resample_rgba_affine
   template<class Source> class span_image_resample_rgba_affine : public span_image_resample_affine<Source> {
   public:
      typedef Source source_type;
      typedef typename source_type::color_type color_type;
      typedef typename source_type::order_type order_type;
      typedef span_image_resample_affine<source_type> base_type;
      typedef typename base_type::in_type in_type;
      typedef typename color_type::value_type value_type;
      typedef typename color_type::long_type long_type;
      enum base_scale_e {
          base_shift      = color_type::base_shift,
          base_mask       = color_type::base_mask,
          downscale_shift = image_filter_shift
      };

      span_image_resample_rgba_affine() {}
      span_image_resample_rgba_affine(source_type& src, in_type& inter, const image_filter_lut& filter) :
          base_type(src, inter, filter)
      {}

      void generate(color_type* span, int x, int y, unsigned len) {
         base_type::interpolator().begin(x + base_type::filter_dx_dbl(), y + base_type::filter_dy_dbl(), len);

         long_type fg[4];

         int diameter     = base_type::filter().diameter();
         int filter_scale = diameter << image_subpixel_shift;
         int radius_x     = (diameter * base_type::m_rx) >> 1;
         int radius_y     = (diameter * base_type::m_ry) >> 1;
         int len_x_lr     = (diameter * base_type::m_rx + image_subpixel_mask) >> image_subpixel_shift;

         const int16* weight_array = base_type::filter().weight_array();

         do {
            base_type::interpolator().coordinates(&x, &y);

            x += base_type::filter_dx_int() - radius_x;
            y += base_type::filter_dy_int() - radius_y;

            fg[0] = fg[1] = fg[2] = fg[3] = image_filter_scale / 2;

            int y_lr = y >> image_subpixel_shift;
            int y_hr = ((image_subpixel_mask - (y & image_subpixel_mask)) * base_type::m_ry_inv) >> image_subpixel_shift;
            int total_weight = 0;
            int x_lr = x >> image_subpixel_shift;
            int x_hr = ((image_subpixel_mask - (x & image_subpixel_mask)) * base_type::m_rx_inv) >> image_subpixel_shift;

            int x_hr2 = x_hr;
            auto fg_ptr = (const value_type*)base_type::source().span(x_lr, y_lr, len_x_lr);
            for(;;) {
               int weight_y = weight_array[y_hr];
               x_hr = x_hr2;
               for(;;) {
                  int weight = (weight_y * weight_array[x_hr] + image_filter_scale / 2) >> downscale_shift;

                  fg[0] += *fg_ptr++ * weight;
                  fg[1] += *fg_ptr++ * weight;
                  fg[2] += *fg_ptr++ * weight;
                  fg[3] += *fg_ptr++ * weight;
                  total_weight += weight;
                  x_hr  += base_type::m_rx_inv;
                  if(x_hr >= filter_scale) break;
                  fg_ptr = (const value_type*)base_type::source().next_x();
               }
               y_hr += base_type::m_ry_inv;
               if(y_hr >= filter_scale) break;
               fg_ptr = (const value_type*)base_type::source().next_y();
            }

            fg[0] /= total_weight;
            fg[1] /= total_weight;
            fg[2] /= total_weight;
            fg[3] /= total_weight;

            if (fg[0] < 0) fg[0] = 0;
            if (fg[1] < 0) fg[1] = 0;
            if (fg[2] < 0) fg[2] = 0;
            if (fg[3] < 0) fg[3] = 0;

            if (fg[order_type::A] > base_mask)         fg[order_type::A] = base_mask;
            if (fg[order_type::R] > fg[order_type::A]) fg[order_type::R] = fg[order_type::A];
            if (fg[order_type::G] > fg[order_type::A]) fg[order_type::G] = fg[order_type::A];
            if (fg[order_type::B] > fg[order_type::A]) fg[order_type::B] = fg[order_type::A];

            span->r = (value_type)fg[order_type::R];
            span->g = (value_type)fg[order_type::G];
            span->b = (value_type)fg[order_type::B];
            span->a = (value_type)fg[order_type::A];

            ++span;
            ++base_type::interpolator();
         } while(--len);
      }
   };

   // span_image_resample_rgba
   template<class Source, class Interpolator>
   class span_image_resample_rgba : public span_image_resample<Source, Interpolator> {
   public:
      typedef Source source_type;
      typedef typename source_type::color_type color_type;
      typedef typename source_type::order_type order_type;
      typedef Interpolator in_type;
      typedef span_image_resample<source_type, in_type> base_type;
      typedef typename color_type::value_type value_type;
      typedef typename color_type::long_type long_type;
      enum base_scale_e {
          base_shift = color_type::base_shift,
          base_mask  = color_type::base_mask,
          downscale_shift = image_filter_shift
      };

      span_image_resample_rgba() {}
      span_image_resample_rgba(source_type& src, in_type& inter, const image_filter_lut& filter) :
          base_type(src, inter, filter)
      {}

      void generate(color_type* span, int x, int y, unsigned len) {
         base_type::interpolator().begin(x + base_type::filter_dx_dbl(), y + base_type::filter_dy_dbl(), len);
         long_type fg[4];

         int diameter = base_type::filter().diameter();
         int filter_scale = diameter << image_subpixel_shift;

         const int16* weight_array = base_type::filter().weight_array();
         do {
            int rx;
            int ry;
            int rx_inv = image_subpixel_scale;
            int ry_inv = image_subpixel_scale;
            base_type::interpolator().coordinates(&x,  &y);
            base_type::interpolator().local_scale(&rx, &ry);
            base_type::adjust_scale(&rx, &ry);

            rx_inv = image_subpixel_scale * image_subpixel_scale / rx;
            ry_inv = image_subpixel_scale * image_subpixel_scale / ry;

            int radius_x = (diameter * rx) >> 1;
            int radius_y = (diameter * ry) >> 1;
            int len_x_lr = (diameter * rx + image_subpixel_mask) >> image_subpixel_shift;

            x += base_type::filter_dx_int() - radius_x;
            y += base_type::filter_dy_int() - radius_y;

            fg[0] = fg[1] = fg[2] = fg[3] = image_filter_scale / 2;

            int y_lr = y >> image_subpixel_shift;
            int y_hr = ((image_subpixel_mask - (y & image_subpixel_mask)) * ry_inv) >> image_subpixel_shift;
            int total_weight = 0;
            int x_lr  = x >> image_subpixel_shift;
            int x_hr  = ((image_subpixel_mask - (x & image_subpixel_mask)) * rx_inv) >> image_subpixel_shift;
            int x_hr2 = x_hr;
            auto fg_ptr = (const value_type*)base_type::source().span(x_lr, y_lr, len_x_lr);

            for(;;) {
               int weight_y = weight_array[y_hr];
               x_hr = x_hr2;
               for(;;) {
                  int weight = (weight_y * weight_array[x_hr] + image_filter_scale / 2) >> downscale_shift;
                  fg[0] += *fg_ptr++ * weight;
                  fg[1] += *fg_ptr++ * weight;
                  fg[2] += *fg_ptr++ * weight;
                  fg[3] += *fg_ptr++ * weight;
                  total_weight += weight;
                  x_hr  += rx_inv;
                  if(x_hr >= filter_scale) break;
                  fg_ptr = (const value_type*)base_type::source().next_x();
               }
               y_hr += ry_inv;
               if (y_hr >= filter_scale) break;
               fg_ptr = (const value_type*)base_type::source().next_y();
            }

            fg[0] /= total_weight;
            fg[1] /= total_weight;
            fg[2] /= total_weight;
            fg[3] /= total_weight;

            if (fg[0] < 0) fg[0] = 0;
            if (fg[1] < 0) fg[1] = 0;
            if (fg[2] < 0) fg[2] = 0;
            if (fg[3] < 0) fg[3] = 0;

            if (fg[order_type::A] > base_mask)         fg[order_type::A] = base_mask;
            if (fg[order_type::R] > fg[order_type::R]) fg[order_type::R] = fg[order_type::R];
            if (fg[order_type::G] > fg[order_type::G]) fg[order_type::G] = fg[order_type::G];
            if (fg[order_type::B] > fg[order_type::B]) fg[order_type::B] = fg[order_type::B];

            span->r = (value_type)fg[order_type::R];
            span->g = (value_type)fg[order_type::G];
            span->b = (value_type)fg[order_type::B];
            span->a = (value_type)fg[order_type::A];

            ++span;
            ++base_type::interpolator();
         } while(--len);
      }
   };
}

#undef AGG_NOINLINE
