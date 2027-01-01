// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

// Filter pixels sample the half-open primitive region at their centres.  Each affine coordinate is monotonic along
// a scanline, so its accepted range can be found using the same comparisons as an individual pixel test.

struct filter_row_span {
   int Left, Right;
};

template<class Fn>
static filter_row_span filter_clip_axis(int Size, double Low, double High, bool Increasing, const Fn &Project)
{
   if (not (Low < High)) return { 0, 0 };
   const double left = Project(0), right = Project(Size - 1);
   auto first = [&](const auto &Test) {
      if (Test(left)) return 0;
      if (not Test(right)) return Size;
      int lo = 1, hi = Size - 1;
      while (lo < hi) {
         const int mid = lo + (hi - lo) / 2;
         if (Test(Project(mid))) hi = mid;
         else lo = mid + 1;
      }
      return lo;
   };

   if (Increasing) {
      return { first([&](double P) { return P >= Low; }), first([&](double P) { return P >= High; }) };
   }
   return { first([&](double P) { return P < High; }), first([&](double P) { return P < Low; }) };
}

struct filter_region_clip {
   agg::trans_affine Transform;
   TClipRectangle<double> Region;
   int Width;
   int SceneX, SceneY;
   bool AxisAligned;
   filter_row_span XSpan{}, YSpan{};

   filter_region_clip(const agg::trans_affine &Inverse, const TClipRectangle<double> &Bounds, int Width, int Height,
      int SceneX, int SceneY) : Transform(Inverse), Region(Bounds), Width(Width), SceneX(SceneX), SceneY(SceneY),
      AxisAligned((Inverse.shx IS 0.0) and (Inverse.shy IS 0.0)) {
      if (AxisAligned) {
         XSpan = filter_clip_axis(Width, Region.left, Region.right, Transform.sx >= 0.0,
            [&](int X) { return (centre(X, SceneX) * Transform.sx) + Transform.tx; });
         YSpan = filter_clip_axis(Height, Region.top, Region.bottom, Transform.sy >= 0.0,
            [&](int Y) { return (centre(Y, SceneY) * Transform.sy) + Transform.ty; });
      }
   }

   static double centre(int Pixel, int Origin) { return double(int64_t(Origin) + Pixel) + 0.5; }

   static double project(double X, double Scale, double Row, double Translation) {
      return ((X * Scale) + Row) + Translation;
   }

   filter_row_span span(int Y) const {
      if (AxisAligned) return ((Y >= YSpan.Left) and (Y < YSpan.Right)) ? XSpan : filter_row_span{ 0, 0 };

      const double qy = centre(Y, SceneY);
      const double row_x = qy * Transform.shx, row_y = qy * Transform.sy;
      const auto x_span = filter_clip_axis(Width, Region.left, Region.right, Transform.sx >= 0.0,
         [&](int X) { return project(centre(X, SceneX), Transform.sx, row_x, Transform.tx); });
      const auto y_span = filter_clip_axis(Width, Region.top, Region.bottom, Transform.shy >= 0.0,
         [&](int X) { return project(centre(X, SceneX), Transform.shy, row_y, Transform.ty); });
      const int left = std::max(x_span.Left, y_span.Left);
      return { left, std::max(left, std::min(x_span.Right, y_span.Right)) };
   }

   template<class Fn>
   void sample_row(int Y, filter_row_span Span, const Fn &Visit) const {
      const double qy = centre(Y, SceneY);
      if (AxisAligned) {
         const double py = (qy * Transform.sy) + Transform.ty;
         for (int x = Span.Left; x < Span.Right; x++) {
            Visit(x, (centre(x, SceneX) * Transform.sx) + Transform.tx, py);
         }
      }
      else {
         const double row_x = qy * Transform.shx, row_y = qy * Transform.sy;
         for (int x = Span.Left; x < Span.Right; x++) {
            const double qx = centre(x, SceneX);
            Visit(x, project(qx, Transform.sx, row_x, Transform.tx), project(qx, Transform.shy, row_y, Transform.ty));
         }
      }
   }
};
