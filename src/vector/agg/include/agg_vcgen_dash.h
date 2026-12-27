// Anti-Grain Geometry - Version 2.4
// Copyright (C) 2002-2005 Maxim Shemanarev (http://www.antigrain.com)
//
// Permission to copy, use, modify, sell and distribute this software
// is granted provided this copyright notice appears in all copies.
// This software is provided "as is" without express or implied
// warranty, and with no claim as to its suitability for any purpose.
// ---
// Generates dashed path segments from an input path and dash pattern. Hooks into conv_dash through conv_adaptor_vcgen.
// In the vector renderer it creates the visible dash contours that are later stroked or rasterised.
// Line dash generator
//
// See Implementation agg_vcgen_dash.cpp

#pragma once

#include "agg_basics.h"
#include "agg_vertex_sequence.h"

namespace agg
{
class vcgen_dash {
   enum max_dashes_e {
      max_dashes = 32
   };

   enum status_e {
      initial,
      ready,
      polyline,
      empty_path,
      stop
   };

public:
   typedef vertex_sequence<vertex_dist, 6> vertex_storage;

   vcgen_dash();

   void remove_all_dashes();
   void add_dash(double dash_len, double gap_len);
   void dash_start(double ds);
   void shorten(double s) { m_shorten = s; }
   constexpr double shorten() const { return m_shorten; }
   constexpr double dash_length() { return m_total_dash_len; }

   // The distance that zero-length dashes are extended along the path.  Without an extent, the dash is a pair of
   // coincident vertices that has no direction and is discarded by the stroke generator.  Leave at zero if the line
   // caps are butted, as the dash is then invisible.

   void zero_dash_extent(double Extent) { m_zero_dash_extent = Extent; }

   // The length of the dash that is output for a subpath that has segments but no length, if the pattern starts with a
   // dash.  Leave at zero to discard empty subpaths.

   void empty_path_extent(double Extent) { m_empty_path_extent = Extent; }

   // Vertex Generator Interface
   void remove_all();
   void add_vertex(double x, double y, unsigned cmd);

   // Vertex Source Interface
   void     rewind(unsigned path_id);
   unsigned vertex(double* x, double* y);

private:
   vcgen_dash(const vcgen_dash&);
   const vcgen_dash& operator = (const vcgen_dash&);
   void calc_dash_start(double ds);

   vertex_storage m_src_vertices;
   const vertex_dist* m_v1;
   const vertex_dist* m_v2;
   double    m_dashes[max_dashes];
   double    m_total_dash_len;
   double    m_curr_rest;
   double    m_dash_start;
   double    m_shorten;
   double    m_curr_dash_start;
   double    m_zero_dash_extent;
   double    m_empty_path_extent;
   unsigned  m_num_dashes;
   unsigned  m_curr_dash;
   unsigned  m_closed;
   bool      m_seam_overlap;
   bool      m_has_segments;
   status_e  m_status;
   unsigned  m_src_vertex;
};

}
