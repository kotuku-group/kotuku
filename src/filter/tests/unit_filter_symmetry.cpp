/*********************************************************************************************************************

Pure geometry tests for the four reflection lattices.  Included by classes/filter_symmetry.cpp and run through
MODTest() with the option "filter:symmetry".  Chamber vertices and mirror normals are defined independently of the
folding algorithms.

*********************************************************************************************************************/

#include "../symmetry_fold.h"

namespace symmetry_tests {

#define CHECK(Condition, Format, ...) \
   if (not (Condition)) { Log.error("Line %d: " Format, __LINE__ __VA_OPT__(,) __VA_ARGS__); return false; }

constexpr SYM glShapes[] = { SYM::TRIANGLE, SYM::SQUARE, SYM::RHOMBUS, SYM::HEXAGON };

struct chamber {
   std::array<symmetry_point, 4> Vertices;
   std::array<int, 4> Orders;
   symmetry_point Centroid;
   int Count;
};

chamber domain(SYM Shape, double W)
{
   const double h = std::sqrt(3.0) * W / 2;
   switch (Shape) {
      case SYM::TRIANGLE:
         return { {{{ 0, 0 }, { W, 0 }, { W / 2, h }, {}}}, { 6, 6, 6, 0 }, { W / 2, h / 3 }, 3 };
      case SYM::SQUARE:
         return { {{{ 0, 0 }, { W / 2, 0 }, { W / 2, W / 2 }, {}}}, { 8, 4, 8, 0 }, { W / 3, W / 6 }, 3 };
      case SYM::RHOMBUS:
         return { {{{ 0, 0 }, { W / 2, -W / 2 }, { W, 0 }, { W / 2, W / 2 }}},
            { 4, 4, 4, 4 }, { W / 2, 0 }, 4 };
      case SYM::HEXAGON:
         return { {{{ 0, 0 }, { W / 2, 0 }, { W / 2, W / (2 * std::sqrt(3.0)) }, {}}},
            { 12, 4, 6, 0 }, { W / 3, W / (6 * std::sqrt(3.0)) }, 3 };
      default: return {};
   }
}

double distance(symmetry_point A, symmetry_point B)
{
   return std::hypot(A.X - B.X, A.Y - B.Y);
}

// The plan's descending A2 gap order exchanges the two non-origin triangle vertices.  Its restriction to the
// canonical triangle is the reflection across 30 degrees, followed by the centroid translation.

symmetry_point reference_point(SYM Shape, const chamber &Domain, symmetry_point Point)
{
   const double x = Point.X - Domain.Centroid.X, y = Point.Y - Domain.Centroid.Y;
   if (Shape IS SYM::TRIANGLE) return { 0.5 * x + std::sqrt(3.0) * 0.5 * y,
      std::sqrt(3.0) * 0.5 * x - 0.5 * y };
   return { x, y };
}

// Signed distance to the nearest chamber edge, positive inside.  Reverses only the centroid translation.

double margin(const chamber &Domain, symmetry_point Folded)
{
   const double x = Folded.X + Domain.Centroid.X, y = Folded.Y + Domain.Centroid.Y;
   double result = std::numeric_limits<double>::infinity();
   for (int i = 0; i < Domain.Count; i++) {
      const auto a = Domain.Vertices[i], b = Domain.Vertices[(i + 1) % Domain.Count];
      const double dx = b.X - a.X, dy = b.Y - a.Y;
      result = std::min(result, (dx * (y - a.Y) - dy * (x - a.X)) / std::hypot(dx, dy));
   }
   return result;
}

//********************************************************************************************************************

bool test_geometry(kt::Log &Log)
{
   constexpr double w = 100;
   const double h = std::sqrt(3.0) * w / 2;
   const symmetry_repeats expected[] = {
      { 150, h, 0, 2 * h, 300, 2 * h }, { 100, 0, 0, 100, 100, 100 },
      { 100, 100, 100, -100, 200, 200 }, { 100, 0, 50, h, 100, 2 * h }
   };
   for (int i = 0; i < 4; i++) {
      const auto shape = glShapes[i];
      const auto repeat = symmetry_repeat_vectors(shape, w), ref = expected[i];
      CHECK((repeat.T1x IS ref.T1x) and (repeat.T1y IS ref.T1y) and (repeat.T2x IS ref.T2x) and
         (repeat.T2y IS ref.T2y) and (repeat.TileWidth IS ref.TileWidth) and
         (repeat.TileHeight IS ref.TileHeight), "Repeat vectors mismatch for shape %d", int(shape));
      const double ratio = ((shape IS SYM::TRIANGLE) or (shape IS SYM::HEXAGON)) ? std::sqrt(3.0) / 2 : 1;
      CHECK(symmetry_height_ratio(shape) IS ratio, "Height ratio mismatch for shape %d", int(shape));
      const auto d = domain(shape, w);
      CHECK(distance(symmetry_fold(shape, d.Centroid.X, d.Centroid.Y, w), {}) < 1e-12,
         "Shape %d must be anchored at its centroid", int(shape));
      for (int j = 0; j < d.Count; j++) {
         const auto v = d.Vertices[j];
         CHECK(distance(symmetry_fold(shape, v.X, v.Y, w), reference_point(shape, d, v)) < 1e-12,
            "Shape %d vertex %d has the wrong canonical orientation", int(shape), j);
      }
      // Verify the specified canonical orientation at points strictly inside the reference chamber.
      for (int j = 0; j < d.Count; j++) {
         const auto v = d.Vertices[j];
         const double x = 0.73 * v.X + 0.27 * d.Centroid.X;
         const double y = 0.73 * v.Y + 0.27 * d.Centroid.Y;
         CHECK(distance(symmetry_fold(shape, x, y, w), reference_point(shape, d, { x, y })) < 1e-12,
            "Shape %d has the wrong orientation inside its reference chamber", int(shape));
      }
   }
   return true;
}

//********************************************************************************************************************
// Reflected points at equal distances from every mirror, including its endpoints, must have identical limits.
// Translations exercise both sides of the origin and modulo boundaries; rotations cover every mirror orientation.

bool test_mirror_continuity(kt::Log &Log)
{
   constexpr double w = 100, epsilon = 1e-7;
   for (auto shape : glShapes) {
      const auto d = domain(shape, w);
      const auto repeat = symmetry_repeat_vectors(shape, w);
      double worst = 0;
      for (int tx = -2; tx <= 2; tx++) {
         for (int ty = -2; ty <= 2; ty++) {
            for (int rotation = 0; rotation < d.Orders[0] / 2; rotation++) {
               const double phase = rotation * 4 * std::numbers::pi / d.Orders[0];
               const double cosine = std::cos(phase), sine = std::sin(phase);
               for (int edge = 0; edge < d.Count; edge++) {
                  const auto va = d.Vertices[edge], vb = d.Vertices[(edge + 1) % d.Count];
                  const symmetry_point a { cosine * va.X - sine * va.Y, sine * va.X + cosine * va.Y };
                  const symmetry_point b { cosine * vb.X - sine * vb.Y, sine * vb.X + cosine * vb.Y };
                  const double length = distance(a, b);
                  const double nx = (a.Y - b.Y) / length, ny = (b.X - a.X) / length;
                  for (int step = 0; step <= 20; step++) {
                     const double t = step / 20.0;
                     const double x = a.X + t * (b.X - a.X) + tx * repeat.T1x + ty * repeat.T2x;
                     const double y = a.Y + t * (b.Y - a.Y) + tx * repeat.T1y + ty * repeat.T2y;
                     const auto left = symmetry_fold(shape, x + epsilon * nx, y + epsilon * ny, w);
                     const auto right = symmetry_fold(shape, x - epsilon * nx, y - epsilon * ny, w);
                     worst = std::max(worst, distance(left, right));
                     const auto on_edge = symmetry_fold(shape, x, y, w);
                     CHECK((distance(left, on_edge) <= epsilon + 1e-11) and
                        (distance(right, on_edge) <= epsilon + 1e-11),
                        "Shape %d edge %d has a discontinuous boundary value", int(shape), edge);
                  }
               }
            }
         }
      }
      CHECK(worst <= 1e-11, "Shape %d mirror crossing jump is %.17g", int(shape), worst);
   }
   return true;
}

//********************************************************************************************************************
// Check the full Jacobian (orthogonal columns and determinant +/-1), not just one directional derivative.

bool test_isometry_and_containment(kt::Log &Log)
{
   constexpr double w = 100, delta = 1e-4;
   for (auto shape : glShapes) {
      const auto d = domain(shape, w);
      uint32_t seed = 731;
      int checked = 0;
      for (int i = 0; i < 4000; i++) {
         seed = seed * 1664525u + 1013904223u;
         const double x = (double(seed) / 4294967296.0 - 0.5) * 20 * w;
         seed = seed * 1664525u + 1013904223u;
         const double y = (double(seed) / 4294967296.0 - 0.5) * 20 * w;
         const auto f = symmetry_fold(shape, x, y, w);
         const double inside = margin(d, f);
         CHECK(std::isfinite(f.X) and std::isfinite(f.Y) and (inside >= -1e-11),
            "Shape %d escaped its chamber at (%g,%g), margin %.17g", int(shape), x, y, inside);
         if (inside < 0.01) continue; // Exclude mirror creases from the numerical derivative.
         CHECK(inside > 0, "Generic points must be strictly inside their chamber");
         const auto xp = symmetry_fold(shape, x + delta, y, w), xm = symmetry_fold(shape, x - delta, y, w);
         const auto yp = symmetry_fold(shape, x, y + delta, w), ym = symmetry_fold(shape, x, y - delta, w);
         const double ax = (xp.X - xm.X) / (2 * delta), ay = (xp.Y - xm.Y) / (2 * delta);
         const double bx = (yp.X - ym.X) / (2 * delta), by = (yp.Y - ym.Y) / (2 * delta);
         CHECK((std::abs(std::hypot(ax, ay) - 1) < 1e-8) and (std::abs(std::hypot(bx, by) - 1) < 1e-8) and
            (std::abs(ax * bx + ay * by) < 1e-8) and (std::abs(std::abs(ax * by - ay * bx) - 1) < 1e-8),
            "Shape %d is not an isometry at (%g,%g)", int(shape), x, y);
         checked++;
      }
      CHECK(checked > 3900, "Too few interior samples for shape %d: %d", int(shape), checked);
   }
   return true;
}

//********************************************************************************************************************

bool test_periodicity(kt::Log &Log)
{
   for (double w : { 0.125, 1.0, 100.0, 153.75 }) {
      for (auto shape : glShapes) {
         const auto r = symmetry_repeat_vectors(shape, w);
         const symmetry_point periods[] = { { r.T1x, r.T1y }, { r.T2x, r.T2y },
            { r.TileWidth, 0 }, { 0, r.TileHeight } };
         for (int ix = -12; ix <= 12; ix++) {
            for (int iy = -12; iy <= 12; iy++) {
               const double x = (ix * 0.371 + 0.125) * w, y = (iy * 0.293 - 0.375) * w;
               const auto f = symmetry_fold(shape, x, y, w);
               for (const auto period : periods) {
                  for (int copies : { -7, -1, 1, 7 }) {
                     const auto shifted = symmetry_fold(shape, x + copies * period.X, y + copies * period.Y, w);
                     CHECK(distance(f, shifted) <= 2e-12 * w,
                        "Shape %d period (%g,%g) failed at (%g,%g): %.17g", int(shape), period.X, period.Y,
                        x, y, distance(f, shifted));
                  }
               }
            }
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Each vertex has m reflected sectors and m/2 rotations.  A half-sector rotation must remain distinguishable.

bool test_vertex_orders(kt::Log &Log)
{
   constexpr double w = 100, radius = 3.7, angle = 0.173;
   for (auto shape : glShapes) {
      const auto d = domain(shape, w);
      for (int vertex = 0; vertex < d.Count; vertex++) {
         const auto v = d.Vertices[vertex], edge = d.Vertices[(vertex + 1) % d.Count];
         const double axis = std::atan2(edge.Y - v.Y, edge.X - v.X);
         const int order = d.Orders[vertex];
         const auto centre = symmetry_fold(shape, v.X, v.Y, w);
         for (int approach = 0; approach < 48; approach++) {
            const double phase = approach * 2 * std::numbers::pi / 48;
            const auto near = symmetry_fold(shape, v.X + 1e-7 * std::cos(phase), v.Y + 1e-7 * std::sin(phase), w);
            CHECK(distance(centre, near) <= 1e-7 + 1e-11,
               "Shape %d vertex %d has a discontinuous approach", int(shape), vertex);
         }
         const auto reference = symmetry_fold(shape, v.X + radius * std::cos(angle),
            v.Y + radius * std::sin(angle), w);
         for (int sector = 0; sector < order / 2; sector++) {
            for (double phase : { angle, 2 * axis - angle }) {
               const double rotated = phase + sector * 4 * std::numbers::pi / order;
               const auto f = symmetry_fold(shape, v.X + radius * std::cos(rotated),
                  v.Y + radius * std::sin(rotated), w);
               CHECK(distance(reference, f) < 1e-11, "Shape %d vertex %d must have %d sectors",
                  int(shape), vertex, order);
            }
         }
         const double half = angle + 2 * std::numbers::pi / order;
         CHECK(distance(reference, symmetry_fold(shape, v.X + radius * std::cos(half),
            v.Y + radius * std::sin(half), w)) > 0.1, "Shape %d vertex %d has excessive symmetry", int(shape), vertex);
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_triangle_reduction(kt::Log &Log)
{
   constexpr double w = 100;
   const auto origin = symmetry_fold(SYM::TRIANGLE, 0, 0, w);
   const auto d = domain(SYM::TRIANGLE, w);
   for (double x : { -1e-17, 0.0, 1e-17 }) {
      for (double y : { -1e-17, 0.0, 1e-17 }) {
         const auto f = symmetry_fold(SYM::TRIANGLE, x, y, w);
         CHECK(distance(f, origin) < 1e-12, "Tiny negative A2 coordinates must reduce to the origin, got (%g,%g)",
            f.X, f.Y);
         CHECK(margin(d, f) >= -1e-12, "Tiny negative A2 coordinates escaped the triangle");
      }
   }
   const auto r = symmetry_repeat_vectors(SYM::TRIANGLE, w);
   for (double copies : { -1e6, 1e6 }) {
      for (symmetry_point p : { symmetry_point { 0, 0 }, { 17.25, -31.5 }, { 50, 0 }, { 50, 23.5 } }) {
         const auto f = symmetry_fold(SYM::TRIANGLE, p.X, p.Y, w);
         const symmetry_point offsets[] = { { copies * w, 0 }, { 0, copies * w },
            { copies * r.T1x, copies * r.T1y }, { copies * r.T2x, copies * r.T2y } };
         for (int i = 0; i < 4; i++) {
            const auto offset = offsets[i];
            const auto large = symmetry_fold(SYM::TRIANGLE, p.X + offset.X, p.Y + offset.Y, w);
            CHECK(std::isfinite(large.X) and std::isfinite(large.Y) and (margin(d, large) >= -1e-7),
               "Large A2 coordinates escaped the triangle");
            // Axis offsets of a million widths are not whole periods.  Reduce them independently to a small tile.
            const auto expected = (i >= 2) ? f : symmetry_fold(SYM::TRIANGLE,
               std::remainder(p.X + offset.X, r.TileWidth), std::remainder(p.Y + offset.Y, r.TileHeight), w);
            CHECK(distance(expected, large) < 1e-6, "Large A2 reduction lost precision: %.17g",
               distance(expected, large));
         }
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_rotation(kt::Log &Log)
{
   const symmetry_rotation_values expected[] = { { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 } };
   for (int turns = -16; turns <= 16; turns++) {
      const auto r = symmetry_rotation(turns * 90.0), e = expected[(turns % 4 + 4) % 4];
      CHECK((r.Cos IS e.Cos) and (r.Sin IS e.Sin), "Quarter turn %d must be exact", turns);
   }
   for (double angle : { -765.5, -45.0, 0.001, 30.0, 45.0, 89.999999, 360.001, 1e15 }) {
      const auto r = symmetry_rotation(angle);
      const auto inverse = symmetry_rotation(-angle);
      CHECK(std::abs(r.Cos * r.Cos + r.Sin * r.Sin - 1) < 1e-15, "Rotation must preserve length");
      CHECK((r.Cos IS inverse.Cos) and (r.Sin IS -inverse.Sin), "Inverse rotation mismatch");
   }
   const auto r = symmetry_rotation(30);
   CHECK((std::abs(r.Cos - std::sqrt(3.0) / 2) < 1e-15) and (std::abs(r.Sin - 0.5) < 1e-15),
      "A 30 degree source rotation must have the expected orientation");
   CHECK(symmetry_rotation(90.00000001).Cos != 0, "Only exact quarter turns should snap");
   return true;
}

//********************************************************************************************************************

bool test_condition_number(kt::Log &Log)
{
   for (double scale : { 1e-200, 0.125, 1.0, 3.0, 1e200 }) {
      for (double angle : { 0.0, 30.0, 90.0, 217.0 }) {
         const auto r = symmetry_rotation(angle);
         for (double reflection : { -1.0, 1.0 }) {
            const double k = symmetry_condition_number(scale * r.Cos, -scale * r.Sin,
               reflection * scale * r.Sin, reflection * scale * r.Cos);
            CHECK(std::abs(k - 1) < 1e-14, "A similarity must have condition number 1, got %.17g", k);
         }
      }
      CHECK(std::abs(symmetry_condition_number(scale, 0, 0, scale / 4) - 4) < 1e-13,
         "Anisotropic scale must have condition number 4");
   }
   const double shear = (3 + std::sqrt(5.0)) / 2;
   CHECK(std::abs(symmetry_condition_number(1, 1, 0, 1) - shear) < 1e-14, "Shear condition number mismatch");
   CHECK(std::abs(symmetry_condition_number(1, 0, 0, 1e-12) / 1e12 - 1) < 1e-14,
      "Strong anisotropy must avoid cancellation");
   const double infinity = std::numeric_limits<double>::infinity();
   const double nan = std::numeric_limits<double>::quiet_NaN();
   CHECK(std::isinf(symmetry_condition_number(0, 0, 0, 0)) and
      std::isinf(symmetry_condition_number(1, 2, 2, 4)) and std::isinf(symmetry_condition_number(1, 0, 0, 0)),
      "Singular transforms must have infinite condition number");
   for (double invalid : { infinity, -infinity, nan }) {
      CHECK(std::isinf(symmetry_condition_number(invalid, 0, 0, 1)) and
         std::isinf(symmetry_condition_number(1, invalid, 0, 1)) and
         std::isinf(symmetry_condition_number(1, 0, invalid, 1)) and
         std::isinf(symmetry_condition_number(1, 0, 0, invalid)), "Non-finite transforms must return infinity");
   }
   return true;
}

#undef CHECK

} // namespace symmetry_tests

//********************************************************************************************************************

void filter_symmetry_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterSymmetryTests");
   log.branch("Running reflection folding unit tests...");

   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "geometry", symmetry_tests::test_geometry },
      { "mirror_continuity", symmetry_tests::test_mirror_continuity },
      { "isometry_and_containment", symmetry_tests::test_isometry_and_containment },
      { "periodicity", symmetry_tests::test_periodicity },
      { "vertex_orders", symmetry_tests::test_vertex_orders },
      { "triangle_reduction", symmetry_tests::test_triangle_reduction },
      { "rotation", symmetry_tests::test_rotation },
      { "condition_number", symmetry_tests::test_condition_number }
   };
   for (const auto &[name, test] : tests) {
      Total++;
      if (test(log)) Passed++;
      else log.error("Test '%s' failed.", name);
   }
   log.msg("Passed %d of %d reflection folding tests.", Passed, Total);
}
