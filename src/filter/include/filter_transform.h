// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include "filter.h"

// AGG composes transforms in application order.  Inverse maps absolute scene sample indices, whose pixel centres
// are integers.  ToUser and FromUser map the same indices to and from continuous client coordinates.

struct transform_geometry {
   agg::trans_affine Inverse, ToUser, FromUser, InverseLinear;
   agg::point_d Pivot{}, Offset{}, DeviceOffset{};
   double UnitX = 1, UnitY = 1;
   bool Translation = false, Nearest = false;

   bool init(const filter_render_context &, const agg::trans_affine &, const std::array<double, 6> &,
      const std::optional<agg::point_d> &, VSM, bool Mapped = false);
};

//********************************************************************************************************************
// Re-anchor the scanline at fixed scene positions, so a smaller capture rectangle gives the same sample
// coordinates.  Each block advances by two additions per pixel.

template<class WRITE>
inline void draw_static_transform(int OriginX, int OriginY, const TClipRectangle<int> &Output,
   const transform_geometry &Geometry, const filter_tap_scan_budget *Budget, const WRITE &Write)
{
   const auto &inverse = Geometry.Inverse;
   filter_rows(Output.width(), Output.top, Output.bottom, [&](int Start, int End) {
      for (int y = Start; y < End; y++) {
         if (Budget and Budget->exhausted()) break;
         for (int x = Output.left; x < Output.right;) {
            constexpr int block = 64;
            const int scene_x = OriginX + x;
            const int phase = int(uint32_t(scene_x) % block);
            double sx = double(scene_x) - phase, sy = double(OriginY + y);
            inverse.transform(&sx, &sy);
            for (int i = 0; i < phase; i++) {
               sx += inverse.sx;
               sy += inverse.shy;
            }
            const int end = std::min(Output.right, x + block - phase);
            for (; x < end; x++, sx += inverse.sx, sy += inverse.shy) Write(x, y, sx, sy);
         }
      }
   }, Geometry.Nearest ? 1 : 4);
}
