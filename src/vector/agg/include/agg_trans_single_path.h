// Anti-Grain Geometry - Version 2.4
// Copyright (C) 2002-2005 Maxim Shemanarev (http://www.antigrain.com)
//
// Permission to copy, use, modify, sell and distribute this software
// is granted provided this copyright notice appears in all copies.
// This software is provided "as is" without express or implied
// warranty, and with no claim as to its suitability for any purpose.
// ---
// Maps coordinates along a single source path. Hooks into path sources and span interpolators that need path-based
// coordinate transformation. In the vector renderer it supports effects that align sampling or geometry to an existing
// path.

#pragma once

#include "agg_basics.h"
#include "agg_trans_affine.h"
#include "agg_vertex_sequence.h"

namespace agg
{
    // See also: agg_trans_single_path.cpp

    class trans_single_path {
        enum status_e { initial, making_path, ready };

    public:
        typedef vertex_sequence<vertex_dist, 6> vertex_storage;

        trans_single_path();

        void   base_length(double v)  { m_base_length = v; }
        double base_length() const { return m_base_length; }

        void preserve_x_scale(bool f) { m_preserve_x_scale = f;    }
        bool preserve_x_scale() const { return m_preserve_x_scale; }

        void reset();
        void move_to(double x, double y);
        void line_to(double x, double y);
        void finalize_path();

        template<class VertexSource>
        void add_path(VertexSource& vs, unsigned path_id=0)
        {
            double x, y;
            unsigned cmd;
            vs.rewind(path_id);
            while (!is_stop(cmd = vs.vertex(&x, &y))) {
                if (is_move_to(cmd)) move_to(x, y);
                else if (is_vertex(cmd)) line_to(x, y);
            }
            finalize_path();
        }

        //--------------------------------------------------------------------
        double total_length() const;
        void transform(double *x, double *y) const;

        // In preserve_x_scale mode each segment is affine over [start, end) in input coordinates.
        struct segment {
            double start;
            double end;
            trans_affine affine;
        };

        unsigned segment_count() const { return m_status IS ready ? m_src_vertices.size() - 1 : 0; }
        unsigned preserved_segment_index(double X) const;
        segment preserved_segment(unsigned Index) const;

      private:
        // Scales input distances, which are relative to base_length() if defined, to real distances on the path.
        double distance_scale() const {
            return (m_base_length > 1e-10) ? m_src_vertices[m_src_vertices.size() - 1].dist / m_base_length : 1.0;
        }

        vertex_storage m_src_vertices;
        double         m_base_length;
        double         m_kindex;
        status_e       m_status;
        bool           m_preserve_x_scale;
   };
}
