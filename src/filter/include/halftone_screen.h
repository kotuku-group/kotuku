// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

namespace halftone_screen {

constexpr double HEX_ROW_PITCH = 0.86602540378443864676; // sqrt(3) / 2
constexpr double FULL_TURN = 2.0 * std::numbers::pi;

struct point {
   double X, Y;
};

inline agg::trans_affine rotation(double Angle)
{
   const auto [cosine, sine] = filter_direction(Angle);
   return { cosine, sine, -sine, cosine, 0, 0 };
}

inline agg::trans_affine lattice_basis(HTL Lattice, double Spacing)
{
   if (Lattice IS HTL::HEXAGONAL) return { Spacing, 0, Spacing * 0.5, Spacing * HEX_ROW_PITCH, 0, 0 };
   if (Lattice IS HTL::TRIANGULAR) {
      // Adjacent centroids are one pitch apart. The two triangles in each parallelogram share an edge.
      const double half_side = Spacing * HEX_ROW_PITCH;
      return { 2.0 * half_side, 0, half_side, 1.5 * Spacing, 0, 0 };
   }
   return agg::trans_affine_scaling(Spacing);
}

// The inverse lattice transform maps the expanded device rectangle to a parallelogram.  Its bounding box
// includes every possible contributing centre, including dots centred outside the output clip.

inline bool lattice_indices(const TClipRectangle<double> &Clip, TClipRectangle<int64_t> &Indices)
{
   if (not finite_region(Clip)) return false;
   if ((Clip.left <= -0x1p52) or (Clip.top <= -0x1p52) or (Clip.right >= 0x1p52) or (Clip.bottom >= 0x1p52)) {
      return false;
   }
   // Round outward to include centres on an edge even after inverse transform roundoff.
   Indices = { int64_t(std::floor(Clip.left)), int64_t(std::floor(Clip.top)),
      int64_t(std::ceil(Clip.right)) + 1, int64_t(std::ceil(Clip.bottom)) + 1 };
   return true;
}

inline bool lattice_bounds(const agg::trans_affine &ToLattice, TClipRectangle<double> Clip,
   TClipRectangle<int64_t> &Indices)
{
   return transform_filter_region(Clip, ToLattice) and lattice_indices(Clip, Indices);
}

struct swirl {
   double Turns = 0.0;
   double Radius = 0.0; // In units of lattice pitch

   bool active() const { return (Turns != 0.0) and (Radius > 0.0); }

   double angle(double Distance) const {
      if ((not active()) or (Distance >= Radius)) return 0.0;
      // Reduce the angle after applying falloff. Even a whole number of turns twists the intermediate radii.
      return std::remainder(Turns * (1.0 - Distance / Radius), 1.0) * 360.0;
   }
};

// Radius is invariant under swirl, so applying the opposite rotation at the same radius is the exact inverse.
// Bound its image of each clip edge by sampling with a conservative gap allowance. The inverse is continuous
// and one-to-one, so its coordinate extrema on the clip occur on the boundary.

inline bool swirled_lattice_bounds(const agg::trans_affine &ToScreen, const agg::trans_affine &ScreenToLattice,
   const swirl &Swirl, const TClipRectangle<double> &Clip, TClipRectangle<int64_t> &Indices)
{
   std::array<point, 4> corners = {{
      { Clip.left, Clip.top }, { Clip.right, Clip.top }, { Clip.right, Clip.bottom }, { Clip.left, Clip.bottom }
   }};
   double outer = 0.0;
   for (auto &p : corners) {
      ToScreen.transform(&p.X, &p.Y);
      outer = std::max(outer, std::hypot(p.X, p.Y));
      if (not ((std::abs(p.X) < 0x1p52) and (std::abs(p.Y) < 0x1p52))) return false;
   }

   const double sx = std::hypot(ScreenToLattice.sx, ScreenToLattice.shx);
   const double sy = std::hypot(ScreenToLattice.shy, ScreenToLattice.sy);
   // Outside the swirl radius the clip is unchanged. Inside it, the inverse lies in the affected disk.
   const double radius = std::min(outer, Swirl.Radius);
   TClipRectangle<double> bound = { -radius * sx, -radius * sy, radius * sx, radius * sy };
   for (auto p : corners) {
      ScreenToLattice.transform_2x2(&p.X, &p.Y);
      bound.expanding({ p.X, p.Y, p.X, p.Y });
   }

   auto sampled = TCR_EXPANDING;
   double max_gap = 0.0;
   auto a = corners.back();
   for (const auto &b : corners) {
      const double length = std::hypot(b.X - a.X, b.Y - a.Y);
      // Within the disk the inverse can turn by at most 2π |Turns| per Radius travelled. On an edge that
      // misses the disk it is affine, so the endpoints suffice. The disk boundary itself is continuous.
      const double unit_x = length > 0.0 ? (b.X - a.X) / length : 0.0;
      const double unit_y = length > 0.0 ? (b.Y - a.Y) / length : 0.0;
      const double along = std::clamp(-(a.X * unit_x + a.Y * unit_y), 0.0, length);
      const double nearest = std::hypot(a.X + unit_x * along, a.Y + unit_y * along);
      const bool twists = nearest < Swirl.Radius;
      const double reach = length * (1.0 + FULL_TURN * (twists ? std::abs(Swirl.Turns) : 0.0));
      if (not std::isfinite(reach)) return lattice_indices(bound, Indices);
      const int steps = twists ? int(std::clamp(std::ceil(reach), 1.0, 256.0)) : 1;
      if (twists) max_gap = std::max(max_gap, (reach / steps) * 0.5);
      for (int i = 0; i <= steps; ++i) {
         const double fraction = double(i) / steps;
         double x = std::lerp(a.X, b.X, fraction), y = std::lerp(a.Y, b.Y, fraction);
         auto undo = rotation(-Swirl.angle(std::hypot(x, y)));
         undo.transform_2x2(&x, &y);
         ScreenToLattice.transform_2x2(&x, &y);
         sampled.expanding({ x, y, x, y });
      }
      a = b;
   }
   const double ex = max_gap * sx, ey = max_gap * sy;
   sampled = { sampled.left - ex, sampled.top - ey, sampled.right + ex, sampled.bottom + ey };
   bound.shrinking(sampled);
   return lattice_indices(bound, Indices);
}

struct cell {
   int64_t Column, Row;
   bool Second = false;
};

inline point cell_centre(cell Cell)
{
   const double offset = Cell.Second ? 1.0 / 3.0 : 0.0;
   return { double(Cell.Column) + offset, double(Cell.Row) + offset };
}

// Coordinates are in lattice units with an integral centre at the origin. Each sample belongs to one cell even
// when it lands on a shared edge. The same convention is used for the clipped and full draws.

inline cell containing_cell(HTL Lattice, double X, double Y)
{
   if (Lattice IS HTL::TRIANGULAR) {
      X += 1.0 / 3.0;
      Y += 1.0 / 3.0;
      const auto col = int64_t(std::floor(X)), row = int64_t(std::floor(Y));
      return { col, row, ((X - double(col)) + (Y - double(row))) > 1.0 };
   }
   auto col = int64_t(std::floor(X + 0.5)), row = int64_t(std::floor(Y + 0.5));
   if (Lattice IS HTL::HEXAGONAL) {
      const double z = -X - Y;
      const auto normal = int64_t(std::floor(z + 0.5));
      const double dx = std::abs(double(col) - X), dy = std::abs(double(row) - Y), dz = std::abs(double(normal) - z);
      if ((dx > dy) and (dx > dz)) col = -row - normal;
      else if (dy > dz) row = -col - normal;
   }
   return { col, row };
}

inline point radial_centre(int64_t Ring, int64_t Index)
{
   if (Ring IS 0) return { 0, 0 };
   const double angle = FULL_TURN * ((double(Index) + ((Ring & 1) ? 0.5 : 0.0)) / (6.0 * double(Ring)));
   return { double(Ring) * std::cos(angle), double(Ring) * std::sin(angle) };
}

// The inverse clip is a parallelogram. Only its radii and the angular span seen from the origin can contain
// centres. Bounding both avoids walking full rings when a clipped redraw is far from the origin.

struct radial_domain {
   int64_t First, Last; // Inclusive rings
   double Start = 0, Span = FULL_TURN;

   bool init(const agg::trans_affine &ToLattice, const TClipRectangle<double> &Clip, double OriginX, double OriginY) {
      const bool inside = (OriginX >= Clip.left) and (OriginX <= Clip.right) and
         (OriginY >= Clip.top) and (OriginY <= Clip.bottom);
      std::array<point, 4> corners = {{
         { Clip.left, Clip.top }, { Clip.right, Clip.top }, { Clip.right, Clip.bottom }, { Clip.left, Clip.bottom }
      }};
      double outer = 0.0;
      for (auto &corner : corners) {
         ToLattice.transform(&corner.X, &corner.Y);
         const double radius = std::hypot(corner.X, corner.Y);
         if (not (radius < 0x1p49)) return false;
         outer = std::max(outer, radius);
      }

      double inner = 0.0;
      if (not inside) {
         inner = outer;
         std::array<double, 4> angles;
         for (size_t i = 0; i < corners.size(); ++i) {
            const auto a = corners[i], b = corners[(i + 1) % corners.size()];
            const double dx = b.X - a.X, dy = b.Y - a.Y;
            const double length2 = dx * dx + dy * dy;
            const double u = (length2 > 0.0) ? std::clamp(-(a.X * dx + a.Y * dy) / length2, 0.0, 1.0) : 0.0;
            inner = std::min(inner, std::hypot(a.X + u * dx, a.Y + u * dy));
            const double angle = std::atan2(a.Y, a.X);
            angles[i] = (angle < 0.0) ? angle + FULL_TURN : angle;
         }
         std::ranges::sort(angles);
         double gap = angles.front() + FULL_TURN - angles.back();
         Start = angles.front();
         for (size_t i = 1; i < angles.size(); ++i) {
            if (const double candidate = angles[i] - angles[i - 1]; candidate > gap) {
               gap = candidate;
               Start = angles[i];
            }
         }
         Span = FULL_TURN - gap;
      }
      // Pad the interval to include rings touching an edge despite inverse transform roundoff.
      First = int64_t(std::floor(inner));
      Last = int64_t(std::ceil(outer));
      return true;
   }

   // At most two half-open intervals, in ring index order even if the angular span crosses the positive X axis.
   std::array<std::pair<int64_t, int64_t>, 2> indices(int64_t Ring, double Shift = 0.0) const {
      if (Ring IS 0) return {{ { 0, 1 }, { 0, 0 } }};
      const int64_t count = 6 * Ring;
      if (Span >= FULL_TURN) return {{ { 0, count }, { 0, 0 } }};
      const double step = FULL_TURN / double(count);
      const double offset = (Ring & 1) ? 0.5 : 0.0;
      double start = std::fmod(Start - Shift * (FULL_TURN / 360.0), FULL_TURN);
      if (start < 0.0) start += FULL_TURN;
      auto first = int64_t(std::floor(start / step - offset)) - 1;
      auto last = int64_t(std::ceil((start + Span) / step - offset)) + 2;
      if (last - first >= count) return {{ { 0, count }, { 0, 0 } }};
      if (first < 0) { first += count; last += count; }
      if (first >= count) { first -= count; last -= count; }
      if (last > count) return {{ { 0, last - count }, { first, count } }};
      return {{ { first, last }, { 0, 0 } }};
   }
};

inline double tone(double Value, double Alpha, double Min, double Max, HTP Polarity, double Gamma)
{
   const double span = Max - Min;
   const double v = std::isfinite(span) ? (Value - Min) / span :
      (Value * 0.5 - Min * 0.5) / (Max * 0.5 - Min * 0.5);
   const double brightness = std::clamp(v, 0.0, 1.0);
   const double t = (Polarity IS HTP::DARK) ? 1.0 - brightness : brightness;
   return ((Gamma IS 1.0) ? t : std::pow(t, Gamma)) * Alpha;
}

inline double size(double Tone, HTR Response, double Scale, double Modulation)
{
   const double f = (Response IS HTR::AREA) ? std::sqrt(Tone) : Tone;
   return Scale * std::lerp(1.0, f, Modulation);
}

inline double nominal_radius(HTL Lattice, HTD Shape, double Spacing)
{
   const double half = Spacing * 0.5;
   if (Lattice IS HTL::HEXAGONAL) {
      if (Shape IS HTD::SQUARE) return half / (HEX_ROW_PITCH + 0.5);
      if ((Shape IS HTD::CELL) or (Shape IS HTD::HEXAGON) or (Shape IS HTD::HEXAGRAM)) return half / HEX_ROW_PITCH;
   }
   if ((Lattice IS HTL::TRIANGULAR) and (Shape IS HTD::CELL)) return Spacing;
   return half;
}

constexpr std::array<point, 3> TRIANGLE = {{ { -HEX_ROW_PITCH, -0.5 }, { HEX_ROW_PITCH, -0.5 }, { 0, 1 } }};
constexpr std::array<point, 6> HEXAGON = {{
   { 0, -1 }, { HEX_ROW_PITCH, -0.5 }, { HEX_ROW_PITCH, 0.5 },
   { 0, 1 }, { -HEX_ROW_PITCH, 0.5 }, { -HEX_ROW_PITCH, -0.5 }
}};
constexpr double STAR_INNER = 0.5 / HEX_ROW_PITCH;
constexpr std::array<point, 12> HEXAGRAM = {{
   { 0, -1 }, { 0.5 * STAR_INNER, -0.5 }, { HEX_ROW_PITCH, -0.5 }, { STAR_INNER, 0 },
   { HEX_ROW_PITCH, 0.5 }, { 0.5 * STAR_INNER, 0.5 }, { 0, 1 }, { -0.5 * STAR_INNER, 0.5 },
   { -HEX_ROW_PITCH, 0.5 }, { -STAR_INNER, 0 }, { -HEX_ROW_PITCH, -0.5 }, { -0.5 * STAR_INNER, -0.5 }
}};

inline double box_distance(double X, double Y, double HalfWidth, double HalfHeight)
{
   const double u = std::abs(X) - HalfWidth, v = std::abs(Y) - HalfHeight;
   return std::hypot(std::max(u, 0.0), std::max(v, 0.0)) + std::min(std::max(u, v), 0.0);
}

inline double polygon_distance(double X, double Y, double Radius, std::span<const point> Vertices)
{
   // Project along unit-sized edges to avoid dividing by a very small dot radius.
   double nearest = std::numeric_limits<double>::infinity();
   bool inside = false;
   auto a = Vertices.back();
   for (auto b : Vertices) {
      const double dx = b.X - a.X, dy = b.Y - a.Y;
      const double rx = X - a.X * Radius, ry = Y - a.Y * Radius;
      const double u = std::clamp((rx * dx + ry * dy) / (dx * dx + dy * dy), 0.0, Radius);
      nearest = std::min(nearest, std::hypot(rx - u * dx, ry - u * dy));
      if (((a.Y * Radius > Y) != (b.Y * Radius > Y)) and (rx < ry * dx / dy)) inside = not inside;
      a = b;
   }
   return inside ? -nearest : nearest;
}

inline HTD cell_shape(HTL Lattice)
{
   switch (Lattice) {
      case HTL::SQUARE: return HTD::SQUARE;
      case HTL::HEXAGONAL: return HTD::HEXAGON;
      case HTL::TRIANGULAR: return HTD::TRIANGLE;
      default: return HTD::CIRCLE;
   }
}

inline double circumradius(HTD Shape, double Radius, double HalfLength)
{
   if (Shape IS HTD::SQUARE) return Radius / INV_SQRT2;
   if (Shape IS HTD::LINE) return std::hypot(HalfLength, Radius);
   return Radius;
}

inline double coverage(HTD Shape, double X, double Y, double Radius, double Footprint,
   double HalfStroke = 0.0, double HalfLength = 0.0)
{
   if ((not std::isfinite(X)) or (not std::isfinite(Y))) return 0.0;
   double distance;
   switch (Shape) {
      case HTD::SQUARE: distance = box_distance(X, Y, Radius, Radius); break;
      case HTD::DIAMOND:
         distance = box_distance((X + Y) * INV_SQRT2, (X - Y) * INV_SQRT2,
            Radius * INV_SQRT2, Radius * INV_SQRT2);
         break;
      case HTD::TRIANGLE: distance = polygon_distance(X, Y, Radius, TRIANGLE); break;
      case HTD::HEXAGON: distance = polygon_distance(X, Y, Radius, HEXAGON); break;
      case HTD::HEXAGRAM: distance = polygon_distance(X, Y, Radius, HEXAGRAM); break;
      case HTD::LINE: distance = box_distance(X, Y, HalfLength, Radius); break;
      default: distance = std::hypot(X, Y) - Radius; break;
   }
   if (HalfStroke > 0.0) distance = std::abs(distance) - HalfStroke;
   return std::clamp(0.5 - distance / Footprint, 0.0, 1.0);
}

struct rgba {
   float Red = 0, Green = 0, Blue = 0, Alpha = 0;
};

struct dot {
   double X, Y; // Centre in scene pixels, independent of the processing clip
   double Radius;
   TClipRectangle<int> Pixels;
   size_t Key; // Lattice order within the enumeration
   rgba Colour = {}; // Premultiplied working colour, including opacity
   bool Flipped = false;
   double HalfLength = 0.0;
   double Cos = 1.0, Sin = 0.0; // Additional rotation relative to the constant dot angle
};

inline bool draws_before(const dot &A, const dot &B, HTO Order)
{
   if ((Order != HTO::LATTICE) and (A.Radius != B.Radius)) {
      return (Order IS HTO::LARGEST_FIRST) ? A.Radius > B.Radius : A.Radius < B.Radius;
   }
   return A.Key < B.Key;
}

} // namespace halftone_screen
