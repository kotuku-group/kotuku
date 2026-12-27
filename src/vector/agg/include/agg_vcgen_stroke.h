// Anti-Grain Geometry - Version 2.4
// Copyright (C) 2002-2005 Maxim Shemanarev (http://www.antigrain.com)
//
// Permission to copy, use, modify, sell and distribute this software
// is granted provided this copyright notice appears in all copies.
// This software is provided "as is" without express or implied
// warranty, and with no claim as to its suitability for any purpose.
// ---
// Generates stroked outline vertices from centreline paths. Hooks into conv_stroke through conv_adaptor_vcgen and
// math_stroke. In the vector renderer it applies stroke width, caps, joins, and miter rules as geometry.
//
// See Implementation agg_vcgen_stroke.cpp

#pragma once

#include "agg_math_stroke.h"

namespace agg
{
   class vcgen_stroke {
      enum status_e {
         initial,
         ready,
         cap1,
         cap2,
         outline1,
         close_first,
         outline2,
         out_vertices,
         end_poly1,
         end_poly2,
         stop
      };

   public:
      typedef vertex_sequence<vertex_dist, 6> vertex_storage;
      typedef pod_bvector<point_d, 6>         coord_storage;

      vcgen_stroke();

      void line_cap(VLC LineCap)     { m_stroker.line_cap(LineCap); }
      void line_join(VLJ LineJoin)   { m_stroker.line_join(LineJoin); }
      void inner_join(VIJ InnerJoin) { m_stroker.inner_join(InnerJoin); }

      VLC line_cap()   const { return m_stroker.line_cap(); }
      VLJ line_join()  const { return m_stroker.line_join(); }
      VIJ inner_join() const { return m_stroker.inner_join(); }

      void width(double w) { m_stroker.width(w); }
      void miter_limit(double ml) { m_stroker.miter_limit(ml); }
      void miter_limit_theta(double t) { m_stroker.miter_limit_theta(t); }
      void inner_miter_limit(double ml) { m_stroker.inner_miter_limit(ml); }
      void approximation_scale(double as) { m_stroker.approximation_scale(as); }

      double width() const { return m_stroker.width(); }
      double miter_limit() const { return m_stroker.miter_limit(); }
      double inner_miter_limit() const { return m_stroker.inner_miter_limit(); }
      double approximation_scale() const { return m_stroker.approximation_scale(); }

      void shorten(double s) { m_shorten = s; }
      double shorten() const { return m_shorten; }

      // The length given to a subpath that has segments but no length, so that its line caps are drawn.  Leave at zero
      // to discard empty subpaths, and always if the line caps are butted.

      void empty_path_extent(double Extent) { m_empty_path_extent = Extent; }

      // Vertex Generator Interface
      void remove_all();
      void add_vertex(double x, double y, unsigned cmd);

      // Vertex Source Interface
      void     rewind(unsigned path_id);
      unsigned vertex(double* x, double* y);

   private:
      vcgen_stroke(const vcgen_stroke&);
      const vcgen_stroke& operator = (const vcgen_stroke&);

      math_stroke<coord_storage> m_stroker;
      vertex_storage             m_src_vertices;
      coord_storage              m_out_vertices;
      double                     m_shorten;
      double                     m_empty_path_extent;
      unsigned                   m_closed;
      bool                       m_has_segments;
      status_e                   m_status;
      status_e                   m_prev_status;
      unsigned                   m_src_vertex;
      unsigned                   m_out_vertex;
   };
}
