//----------------------------------------------------------------------------
// Anti-Grain Geometry - Version 2.4
// Copyright (C) 2002-2005 Maxim Shemanarev (http://www.antigrain.com)
//
// Permission to copy, use, modify, sell and distribute this software
// is granted provided this copyright notice appears in all copies.
// This software is provided "as is" without express or implied
// warranty, and with no claim as to its suitability for any purpose.

// Line dash generator

#include <math.h>
#include "agg_vcgen_dash.h"
#include "agg_shorten_path.h"

namespace agg
{
   vcgen_dash::vcgen_dash() :
        m_src_vertices(),
        m_total_dash_len(0.0),
        m_dash_start(0.0),
        m_shorten(0.0),
        m_curr_dash_start(0.0),
        m_zero_dash_extent(0.0),
        m_empty_path_extent(0.0),
        m_num_dashes(0),
        m_curr_dash(0),
        m_closed(0),
        m_seam_overlap(false),
        m_has_segments(false),
        m_status(initial),
        m_src_vertex(0)
    {
    }

   void vcgen_dash::remove_all_dashes() {
      m_total_dash_len  = 0.0;
      m_num_dashes      = 0;
      m_curr_dash_start = 0.0;
      m_curr_dash       = 0;
   }

   void vcgen_dash::add_dash(double dash_len, double gap_len) {
      if (m_num_dashes < max_dashes) {
         if ((dash_len >= 0) and (gap_len >= 0)) {
            m_total_dash_len += dash_len + gap_len;
            m_dashes[m_num_dashes++] = dash_len;
            m_dashes[m_num_dashes++] = gap_len;
         }
      }
   }

   void vcgen_dash::dash_start(double ds) {
      m_dash_start = ds;
      calc_dash_start(fabs(ds));
   }

   void vcgen_dash::calc_dash_start(double ds) {
      m_curr_dash = 0;
      m_curr_dash_start = 0.0;
      while (ds > 0.0) {
         // At an exact boundary start on the next entry, including a zero-length dash.
         if (ds >= m_dashes[m_curr_dash]) {
            ds -= m_dashes[m_curr_dash];
            ++m_curr_dash;
            m_curr_dash_start = 0.0;
            if (m_curr_dash >= m_num_dashes) m_curr_dash = 0;
         }
         else {
            m_curr_dash_start = ds;
            ds = 0.0;
         }
      }
   }

   void vcgen_dash::remove_all() {
      m_status = initial;
      m_src_vertices.remove_all();
      m_closed = 0;
      m_seam_overlap = false;
      m_has_segments = false;
   }

   void vcgen_dash::add_vertex(double x, double y, unsigned cmd) {
      m_status = initial;
      if (is_move_to(cmd)) m_src_vertices.modify_last(vertex_dist(x, y));
      else {
         m_has_segments = true;
         if (is_vertex(cmd)) m_src_vertices.add(vertex_dist(x, y));
         else m_closed = get_close_flag(cmd);
      }
   }

   void vcgen_dash::rewind(unsigned) {
      if (m_status IS initial) {
         m_src_vertices.close(m_closed != 0);
         shorten_path(m_src_vertices, m_shorten, m_closed);
      }
      m_status = ready;
      m_src_vertex = 0;
      m_seam_overlap = false;
   }

   unsigned vcgen_dash::vertex(double *x, double *y) {
      unsigned cmd = path_cmd_move_to;
      while (!is_stop(cmd)) {
         switch (m_status) {
            case initial:
               rewind(0);

            case ready:
               if ((m_num_dashes >= 2) and (m_src_vertices.size() IS 1) and m_has_segments and
                   (m_empty_path_extent > 0.0)) {
                  if (m_dash_start >= 0.0) calc_dash_start(m_dash_start);

                  // A zero-length gap starts the next dash at the same point.
                  if (((m_curr_dash & 1) IS 0) or (m_dashes[m_curr_dash] IS 0.0)) {
                     m_status = empty_path;
                     *x = m_src_vertices[0].x;
                     *y = m_src_vertices[0].y;
                     return path_cmd_move_to;
                  }
               }

               if ((m_num_dashes < 2) or (m_src_vertices.size() < 2)) {
                  cmd = path_cmd_stop;
                  break;
               }

               m_status     = polyline;
               m_src_vertex = 1;
               m_v1         = &m_src_vertices[0];
               m_v2         = &m_src_vertices[1];
               m_curr_rest  = m_v1->dist;

               *x = m_v1->x;
               *y = m_v1->y;

               if (m_dash_start >= 0.0) calc_dash_start(m_dash_start);

               return path_cmd_move_to;

            case polyline: {
               double dash_rest = m_dashes[m_curr_dash] - m_curr_dash_start;
               unsigned cmd = (m_curr_dash & 1) ? path_cmd_move_to : path_cmd_line_to;

               if (m_curr_rest > dash_rest) {
                  m_curr_rest -= dash_rest;
                  const bool zero_dash = ((m_curr_dash & 1) IS 0) and (m_dashes[m_curr_dash] <= 0.0);
                  ++m_curr_dash;
                  if (m_curr_dash >= m_num_dashes) m_curr_dash = 0;
                  m_curr_dash_start = 0.0;

                  *x = m_v2->x - (m_v2->x - m_v1->x) * m_curr_rest / m_v1->dist;
                  *y = m_v2->y - (m_v2->y - m_v1->y) * m_curr_rest / m_v1->dist;

                  if (zero_dash) {
                     *x += (m_v2->x - m_v1->x) * m_zero_dash_extent / m_v1->dist;
                     *y += (m_v2->y - m_v1->y) * m_zero_dash_extent / m_v1->dist;
                  }

                  if (m_seam_overlap and (m_curr_dash & 1)) m_status = stop;
               }
               else {
                  m_curr_dash_start += m_curr_rest;

                  *x = m_v2->x;
                  *y = m_v2->y;

                  ++m_src_vertex;
                  m_v1 = m_v2;
                  m_curr_rest = m_v1->dist;

                  if (m_closed) {
                     if (m_src_vertex > m_src_vertices.size()) {
                        // A visible dash can straddle a closed contour's seam.  Continue it through the start
                        // vertex once so the downstream stroke generator sees a continuous sub-path there.

                        if ((not m_seam_overlap) and ((m_curr_dash & 1) IS 0) and
                            (m_curr_dash_start < m_dashes[m_curr_dash])) {
                           m_seam_overlap = true;
                           m_src_vertex = 1;
                           m_v2 = &m_src_vertices[m_src_vertex];
                        }
                        else m_status = stop;
                     }
                     else m_v2 = &m_src_vertices[ (m_src_vertex >= m_src_vertices.size()) ? 0 : m_src_vertex ];
                  }
                  else if (m_src_vertex >= m_src_vertices.size()) m_status = stop;
                  else m_v2 = &m_src_vertices[m_src_vertex];
               }
               return cmd;
            }

            case empty_path:
               m_status = stop;
               *x = m_src_vertices[0].x + m_empty_path_extent;
               *y = m_src_vertices[0].y;
               return path_cmd_line_to;

            case stop:
               cmd = path_cmd_stop;
               break;
         }
      }
      return path_cmd_stop;
   }
}
