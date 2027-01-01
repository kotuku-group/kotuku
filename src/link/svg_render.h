// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <kotuku/modules/svg.h>

template<int Components> struct float_target;
using hdr_target = float_target<4>;

// Private entry point shared by the SVG and Filter modules.  The caller owns the straight linear RGBA target.

class svg_render_source : public objSVG {
   public:
   using objSVG::objSVG;
   ERR (*RenderHDR)(objSVG *, hdr_target &, int, int);
};
