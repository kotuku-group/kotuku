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
// Computes contour-distance values for contour-style gradients. Hooks into span_gradient through a gradient function
// object. In the vector renderer it lets gradient fills follow distance from path contours instead of only linear or
// radial metrics.

#pragma once

#include "agg_span_gradient.h"
#include "agg_span_gradient_distance.h"

namespace agg
{
   class gradient_contour {
   private:
      std::vector<int8u> m_buffer;
      int m_lut[256]; // Maps DT greyscale values directly to gradient results
      int m_width, m_height;
      double m_d1; // Ranges from 0 to 254
      double m_d2; // Ranges from 0.001 to 1.0

      void build_lut() {
         for (int i=0; i < 256; i++) m_lut[i] = iround((i * m_d2) + m_d1) << gradient_subpixel_shift;
      }

   public:
      gradient_contour() : m_width(0), m_height(0), m_d1(0), m_d2(1.0) { build_lut(); }

      // Scale is the buffer resolution in pixels per path unit; sampling coordinates must be scaled to match.
      int8u* contour_create(path_storage &ps, double Scale = 1.0);

      void   d1(double d) { m_d1 = d; build_lut(); }
      void   d2(double d) { m_d2 = d; build_lut(); }

      int calculate(int x, int y, int d) const {
         if (!m_buffer.empty()) {
            int px = (x >> agg::gradient_subpixel_shift) % m_width;
            int py = (y >> agg::gradient_subpixel_shift) % m_height;

            if (px < 0) px += m_width;
            if (py < 0) py += m_height;
            return m_lut[m_buffer[(py * m_width) + px]];
         }
         else return 0;
      }
   };

   inline int8u * gradient_contour::contour_create(path_storage &ps, double Scale) {
      if (not (Scale > 0)) Scale = 1.0;
      const auto field = outline_distances(ps, Scale, 0, m_buffer, false);
      if (field.squared.empty()) return nullptr;

      const auto &image = field.squared;
      const int width = field.width, height = field.height;

      // Find min & max of the squared distances; sqrt() is monotonic so the order is preserved and only
      // the two extremes need their root taken.  Pixel values only contribute to min/max if unmasked.

      float min_sq = std::numeric_limits<float>::max();
      float max_sq = std::numeric_limits<float>::min();

      for (int l=0, total=width * height; l < total; l++) {
         if (m_buffer[l] <= 0x01) {
            if (min_sq > image[l]) min_sq = image[l];
            if (max_sq < image[l]) max_sq = image[l];
         }
      }

      // Convert to greyscale in a single fused sqrt + scale pass.  Masked (OOB) pixels get the same
      // treatment; ideally they would be zero but anti-aliasing at the edges doesn't like that.

      if (min_sq IS max_sq) m_buffer.clear();
      else {
         const float min = sqrtf(min_sq);
         const float max = sqrtf(max_sq);
         const float scale = 255.0f / (max - min);
         for (int l=0, total=width * height; l < total; l++) {
            m_buffer[l] = int8u(int((sqrtf(image[l]) - min) * scale));
         }
      }

      m_width  = width;
      m_height = height;

      return m_buffer.data();
   }
}
