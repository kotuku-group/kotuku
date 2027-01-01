// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <cmath>

// Horizontal half-width of an ellipse at a row offset within its vertical radius.

inline int filter_ellipse_span(int RadiusX, int RadiusY, int Offset)
{
   if (RadiusY <= 0) return RadiusX;
   const double fraction = double(Offset) / RadiusY;
   return int(std::floor(RadiusX * std::sqrt(1.0 - fraction * fraction) + 1e-9));
}
