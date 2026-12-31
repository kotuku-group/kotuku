// For Anti-Grain Geometry - Version 2.4
// http://www.antigrain.org
//
// Contribution Created By:
//  Milan Marusinec alias Milano
//  milan@marusinec.sk
//  Copyright (c) 2007-2008
//
// Permission to copy, use, modify, sell and distribute this software
// is granted provided this copyright notice appears in all copies.
// This software is provided "as is" without express or implied
// warranty, and with no claim as to its suitability for any purpose.
// ---
// Shared distance-transform helpers used by the contour and SDF gradient generators.  The 2D Euclidean distance
// transform is separable into 1D passes (Felzenszwalb), so both gradients reuse the same row pass plus a
// cache-blocked transpose to handle columns cheaply.

#pragma once

#include <algorithm>
#include <cmath>
#include <vector>
#include "agg_basics.h"
#include "agg_trans_affine.h"
#include "agg_path_storage.h"
#include "agg_pixfmt_gray.h"
#include "agg_conv_transform.h"
#include "agg_conv_curve.h"
#include "agg_bounding_rect.h"
#include "agg_renderer_base.h"
#include "agg_renderer_primitives.h"
#include "agg_rasterizer_outline.h"
#include "agg_rasterizer_scanline_aa.h"
#include "agg_renderer_scanline.h"
#include "agg_scanline_p.h"

namespace agg
{
   constexpr double infinity = 1E20;

   constexpr int square(int X) { return X * X; }

   // 1D distance transform by Pedro Felzenszwalb.  Operates in-place on a contiguous row; fq, spang and
   // spann are caller-provided scratch buffers of at least length, length + 1 and length entries.

   inline void dt(float *Row, int Length, float *Fq, float *SpanG, int *SpanN)
   {
      for (int q=0; q < Length; q++) Fq[q] = Row[q] + float(square(q));

      SpanN[0] = 0;
      SpanG[0] = -float(infinity);
      SpanG[1] = +float(infinity);

      int k = 0;
      for (int q = 1; q <= Length - 1; q++) {
         float s;
         for (;;) {
            int p = SpanN[k];
            s = (Fq[q] - Fq[p]) / float(2 * (q - p));
            if (s > SpanG[k]) break;
            k--;
         }

         k++;
         SpanN[k] = q;
         SpanG[k] = s;
         SpanG[k + 1] = +float(infinity);
      }

      int j = 0;
      int p = SpanN[0];
      float fp = Fq[p] - float(square(p)); // Recovers the original row value at p
      for (int q = 0; q <= Length - 1; q++) {
         while (SpanG[j + 1] < q) {
            j++;
            p = SpanN[j];
            fp = Fq[p] - float(square(p));
         }
         Row[q] = float(square(q - p)) + fp;
      }
   }

   // Cache-blocked transpose of a src_width * src_height row-major image into dst (src_height * src_width).

   inline void transpose_image(const float *Src, float *Dst, int SrcWidth, int SrcHeight)
   {
      constexpr int block_size = 16;
      for (int yb=0; yb < SrcHeight; yb += block_size) {
         const int ymax = (yb + block_size < SrcHeight) ? yb + block_size : SrcHeight;
         for (int xb=0; xb < SrcWidth; xb += block_size) {
            const int xmax = (xb + block_size < SrcWidth) ? xb + block_size : SrcWidth;
            for (int y=yb; y < ymax; y++) {
               for (int x=xb; x < xmax; x++) Dst[(x * SrcHeight) + y] = Src[(y * SrcWidth) + x];
            }
         }
      }
   }

   struct gradient_distance_field {
      double x, y; // Path origin before scaling and padding
      int width, height;
      std::vector<float> squared;
      std::vector<int8u> inside; // Optional interior mask for signed distances
   };

   // Flatten once for the bounds, fill and outline.  The caller reuses the raster mask for the final ramp indices.

   inline gradient_distance_field outline_distances(path_storage &Path, double Scale, int Margin,
      std::vector<int8u> &Mask, bool Signed)
   {
      conv_curve<path_storage> curves(Path);
      path_storage flat;
      flat.concat_path(curves, 0);

      double x1, y1, x2, y2;
      if (not bounding_rect_single(flat, 0, &x1, &y1, &x2, &y2)) return {};

      const int width = int(std::ceil((x2 - x1) * Scale)) + 1 + 2 * Margin;
      const int height = int(std::ceil((y2 - y1) * Scale)) + 1 + 2 * Margin;
      gradient_distance_field field { x1, y1, width, height, {}, {} };
      Mask.assign(size_t(width) * height, 255);

      rendering_buffer buffer(Mask.data(), width, height, width);
      pixfmt_gray8 pixels(buffer);
      renderer_base<pixfmt_gray8> renderer(pixels);
      trans_affine matrix;
      matrix.translate(-x1, -y1);
      matrix.scale(Scale);
      matrix.translate(Margin, Margin);
      conv_transform<path_storage> transformed(flat, matrix);

      // The fill marks the interior with 1.  Save its sign before the outline replaces edge pixels with 0.

      renderer_scanline_aa_solid<renderer_base<pixfmt_gray8>> solid(renderer);
      rasterizer_scanline_aa<> raster;
      scanline32_p8 line;
      raster.add_path(transformed);
      solid.color(gray8(1, 255));
      render_scanlines(raster, line, solid);

      if (Signed) {
         field.inside.resize(Mask.size());
         for (size_t i=0; i < Mask.size(); i++) field.inside[i] = Mask[i] <= 1;
      }

      renderer_primitives<renderer_base<pixfmt_gray8>> prim(renderer);
      rasterizer_outline<renderer_primitives<renderer_base<pixfmt_gray8>>> outline(prim);
      prim.line_color(gray8(0, 255));
      outline.add_path(transformed);

      auto &image = field.squared;
      image.resize(Mask.size());
      for (size_t i=0; i < Mask.size(); i++) image[i] = (Mask[i] IS 0) ? 0.0f : float(infinity);

      // Transpose for the column pass so both 1D transforms read contiguous rows.

      const int length = std::max(width, height);
      std::vector<float> fq(length), spang(length + 1);
      std::vector<int> spann(length);
      std::vector<float> transposed(image.size());
      transpose_image(image.data(), transposed.data(), width, height);
      for (int x=0; x < width; x++) {
         dt(transposed.data() + x * height, height, fq.data(), spang.data(), spann.data());
      }

      transpose_image(transposed.data(), image.data(), height, width);
      for (int y=0; y < height; y++) dt(image.data() + y * width, width, fq.data(), spang.data(), spann.data());
      return field;
   }
}
