#include "../halftone_screen.h"
#include "unit_filter_check.h"

namespace {

using namespace halftone_screen;

bool test_lattice(kt::Log &Log)
{
   constexpr double pitch = 9.0;
   for (const auto lattice : { HTL::SQUARE, HTL::HEXAGONAL }) {
      const auto basis = lattice_basis(lattice, pitch);
      CHECK(std::abs(std::hypot(basis.sx, basis.shy) - pitch) < 1e-12, "Horizontal pitch");
      CHECK(std::abs(std::hypot(basis.shx, basis.sy) - pitch) < 1e-12, "Adjacent row pitch");
      CHECK(basis.shx IS ((lattice IS HTL::HEXAGONAL) ? pitch * 0.5 : 0.0), "Adjacent row stagger");

      for (const double angle : { 0.0, 15.0, 45.0 }) {
         auto to_scene = basis;
         to_scene *= rotation(angle);
         to_scene *= agg::trans_affine(1.4, 0.2, -0.45, 1.1, -8.0, 4.0);
         auto inverse = to_scene;
         CHECK(invert_filter_transform(inverse), "The lattice transform is invertible");
         const TClipRectangle<double> clip = { -16, -10, 20, 24 };
         TClipRectangle<int64_t> indices;
         CHECK(lattice_bounds(inverse, clip, indices), "Enumerate the clip");

         using cell = std::pair<int64_t, int64_t>;
         std::vector<cell> enumerated, reference;
         auto centre_in_clip = [&](int64_t Column, int64_t Row) {
            double x = double(Column), y = double(Row);
            to_scene.transform(&x, &y);
            return clip.hit_test(x, y);
         };
         for (auto row = indices.top; row < indices.bottom; ++row) {
            for (auto col = indices.left; col < indices.right; ++col) {
               if (centre_in_clip(col, row)) enumerated.emplace_back(row, col);
            }
         }
         for (int64_t row = -12; row <= 12; ++row) {
            for (int64_t col = -12; col <= 12; ++col) {
               if (centre_in_clip(col, row)) reference.emplace_back(row, col);
            }
         }
         CHECK(not reference.empty(), "The reference clip contains lattice centres");
         CHECK(std::ranges::equal(enumerated, reference), "Clip enumeration has no gaps or duplicates");
      }
   }
   return true;
}

bool test_tone(kt::Log &Log)
{
   CHECK(tone(0, 1, 0, 1, HTP::DARK, 1) IS 1.0, "Black yields full dark ink");
   CHECK(tone(1, 1, 0, 1, HTP::DARK, 1) IS 0.0, "White yields no dark ink");
   CHECK(tone(1, 1, 0, 1, HTP::LIGHT, 1) IS 1.0, "White yields full light ink");
   CHECK(tone(0, 0, 0, 1, HTP::DARK, 1) IS 0.0, "Transparent input has zero tone");
   CHECK(tone(0.5, 0.5, 0.25, 0.75, HTP::LIGHT, 2) IS 0.125, "Gamma precedes alpha");
   CHECK(tone(0.25, 1, 0.75, 0.25, HTP::LIGHT, 1) IS 1.0, "Reverse the input domain");
   constexpr auto limit = std::numeric_limits<double>::max();
   CHECK(tone(0.5, 1, -limit, limit, HTP::LIGHT, 1) IS 0.5, "Normalise across a finite extreme domain");
   CHECK(size(0.25, HTR::AREA, 2.0, 1.0) IS 1.0, "Area response");
   CHECK(size(0.25, HTR::RADIUS, 2.0, 1.0) IS 0.5, "Radius response");
   CHECK(size(0.0, HTR::RADIUS, 2.0, 0.0) IS 2.0, "Uniform dots");
   CHECK(size(0.0, HTR::AREA, 2.0, 0.25) IS 1.5, "Partial modulation leaves a minimum size");
   return true;
}

bool test_coverage(kt::Log &Log)
{
   constexpr double radius = 16.0;
   CHECK(coverage(HTD::CIRCLE, 0, 0, radius, 1) IS 1.0, "Disc centre is fully covered");
   CHECK(coverage(HTD::CIRCLE, radius, 0, radius, 1) IS 0.5, "Disc boundary is half covered");
   CHECK(coverage(HTD::CIRCLE, radius + 0.5, 0, radius, 1) IS 0.0, "Disc support ends half a pixel out");
   CHECK(coverage(HTD::SQUARE, radius, radius, radius, 1) IS 0.5, "Square corner");
   CHECK(coverage(HTD::DIAMOND, radius * 0.5, radius * 0.5, radius, 1) IS 0.5, "Diamond edge");

   double sum = 0;
   for (int y = -17; y < 17; ++y) {
      for (int x = -17; x < 17; ++x) {
         sum += coverage(HTD::CIRCLE, filter_pixel_centre(x), filter_pixel_centre(y), radius, 1);
      }
   }
   CHECK(std::abs(sum - std::numbers::pi * radius * radius) < 1.0, "Integrated disc coverage, got %.3f", sum);
   return true;
}

bool test_cell_lookup(kt::Log &Log)
{
   constexpr double pitch = 8.0;
   for (const auto lattice : { HTL::SQUARE, HTL::HEXAGONAL, HTL::TRIANGULAR }) {
      const auto forward = lattice_basis(lattice, pitch);
      for (int y = -42; y <= 42; ++y) {
         for (int x = -42; x <= 42; ++x) {
            const double u = x / 23.0, v = y / 23.0;
            const auto id = containing_cell(lattice, u, v);
            auto centre = cell_centre(id);
            centre.X = u - centre.X;
            centre.Y = v - centre.Y;
            forward.transform_2x2(&centre.X, &centre.Y);
            const auto shape = cell_shape(lattice);
            const auto radius = nominal_radius(lattice, HTD::CELL, pitch);
            const auto inside = coverage(shape, centre.X, id.Second ? -centre.Y : centre.Y, radius, 1e-6);
            CHECK(inside >= 0.5 - 1e-8, "Containing polygon at %.3f, %.3f for lattice %d", u, v, int(lattice));
         }
      }
   }
   const auto second = cell_centre({ 0, 0, true });
   const auto triangular = lattice_basis(HTL::TRIANGULAR, pitch);
   auto neighbour = second;
   triangular.transform_2x2(&neighbour.X, &neighbour.Y);
   CHECK(std::abs(std::hypot(neighbour.X, neighbour.Y) - pitch) < 1e-12, "Triangular centroid pitch");
   return true;
}

bool test_radial(kt::Log &Log)
{
   const auto odd = radial_centre(1, 0), even = radial_centre(2, 0);
   CHECK(std::abs(odd.X - HEX_ROW_PITCH) < 1e-12 and std::abs(odd.Y - 0.5) < 1e-12, "Odd ring stagger");
   CHECK(even.X IS 2.0 and even.Y IS 0.0, "Even ring starts on the X axis");

   auto forward = rotation(32);
   forward *= agg::trans_affine(1.1, -0.12, -0.3, 0.79, 5, -10);
   auto inverse = forward;
   CHECK(invert_filter_transform(inverse), "Invert the radial transform");
   for (const TClipRectangle<double> clip : { TClipRectangle<double>{ -15, -25, 20, 5 },
         TClipRectangle<double>{ 62, 12, 71, 30 }, TClipRectangle<double>{ -45, 42, -33, 51 } }) {
      radial_domain domain;
      CHECK(domain.init(inverse, clip, forward.tx, forward.ty), "Radial domain is finite");
      auto inside = [&](int64_t Ring, int64_t Index) {
         auto p = radial_centre(Ring, Index);
         forward.transform(&p.X, &p.Y);
         return clip.hit_test(p.X, p.Y);
      };
      std::vector<std::pair<int64_t, int64_t>> enumerated, reference;
      for (int64_t ring = domain.First; ring <= domain.Last; ++ring) {
         for (const auto &[first, last] : domain.indices(ring)) {
            for (auto i = first; i < last; ++i) if (inside(ring, i)) enumerated.emplace_back(ring, i);
         }
      }
      for (int64_t ring = 0; ring < 160; ++ring) {
         for (int64_t i = 0; i < std::max(int64_t(1), 6 * ring); ++i) {
            if (inside(ring, i)) reference.emplace_back(ring, i);
         }
      }
      CHECK(not reference.empty() and std::ranges::equal(enumerated, reference),
         "Ring enumeration matches the full search, in order");
   }
   radial_domain remote;
   CHECK(remote.init({}, { 999998, -1, 1000002, 2 }, 0, 0), "A remote clip has a radial domain");
   const auto sectors = remote.indices(1000000);
   CHECK((sectors[0].second - sectors[0].first + sectors[1].second - sectors[1].first) < 16,
      "A small remote clip visits short arcs rather than full rings");
   return true;
}

bool test_swirl_bounds(kt::Log &Log)
{
   auto forward = rotation(25);
   forward *= agg::trans_affine(1.6, -0.25, -0.6, 0.9, 3, -7);
   auto inverse = forward;
   CHECK(invert_filter_transform(inverse), "Invert the screen transform");

   for (const auto amount : { 0.25, -2.6, 1200.0 }) {
      const swirl twist { amount, 21.0 };
      CHECK(twist.angle(21.0) IS 0.0, "No twist at the radius");
      CHECK(twist.angle(24.0) IS 0.0, "No twist beyond the radius");
      for (const auto lattice : { HTL::SQUARE, HTL::HEXAGONAL, HTL::TRIANGULAR, HTL::RADIAL }) {
         auto basis = lattice_basis(lattice, 1.0);
         auto to_lattice = basis;
         CHECK(invert_filter_transform(to_lattice), "Invert the lattice basis");
         for (const TClipRectangle<double> clip : { TClipRectangle<double>{ -9, -5, 8, 4 },
               TClipRectangle<double>{ 18, -13, 24, -4 }, TClipRectangle<double>{ -40, 3, -33, 9 } }) {
            if (lattice IS HTL::RADIAL) {
               radial_domain rings;
               CHECK(rings.init(inverse, clip, forward.tx, forward.ty), "Radial clip bounds");
               for (int64_t k = 0; k < 60; ++k) {
                  const double angle = twist.angle(double(k));
                  const auto sectors = rings.indices(k, angle);
                  for (int64_t i = 0; i < std::max(int64_t(1), 6 * k); ++i) {
                     auto p = radial_centre(k, i);
                     rotation(angle).transform_2x2(&p.X, &p.Y);
                     forward.transform(&p.X, &p.Y);
                     if (not clip.hit_test(p.X, p.Y)) continue;
                     CHECK(k >= rings.First and k <= rings.Last, "A visible ring is enumerated");
                     CHECK((i >= sectors[0].first and i < sectors[0].second) or
                        (i >= sectors[1].first and i < sectors[1].second), "A visible radial sample is enumerated");
                  }
               }
               continue;
            }

            TClipRectangle<int64_t> grid;
            CHECK(swirled_lattice_bounds(inverse, to_lattice, twist, clip, grid), "Swirled lattice bounds");
            for (int64_t row = -60; row <= 60; ++row) {
               for (int64_t col = -60; col <= 60; ++col) {
                  const int count = (lattice IS HTL::TRIANGULAR) ? 2 : 1;
                  for (int i = 0; i < count; ++i) {
                     auto p = cell_centre({ col, row, bool(i) });
                     basis.transform_2x2(&p.X, &p.Y);
                     rotation(twist.angle(std::hypot(p.X, p.Y))).transform_2x2(&p.X, &p.Y);
                     forward.transform(&p.X, &p.Y);
                     CHECK((not clip.hit_test(p.X, p.Y)) or grid.hit_test(col, row),
                        "A visible lattice cell is enumerated");
                  }
               }
            }
         }
      }
   }
   return true;
}

bool test_shapes(kt::Log &Log)
{
   CHECK(coverage(HTD::TRIANGLE, 0, 0, 8, 1) IS 1.0, "Triangle centre");
   CHECK(coverage(HTD::TRIANGLE, 0, -6, 8, 1) IS 0.0, "Triangle flat side");
   CHECK(coverage(HTD::HEXAGON, 6, 0, 8, 1) IS 1.0, "Hexagon side");
   CHECK(coverage(HTD::HEXAGRAM, 6, 0, 8, 1) IS 0.0, "Hexagram notch");
   CHECK(coverage(HTD::HEXAGRAM, 0, -8, 8, 1) IS 0.5, "Hexagram tip");
   CHECK(coverage(HTD::LINE, 7, 0, 2, 1, 0, 8) IS 1.0, "Fixed line length");
   CHECK(coverage(HTD::LINE, 0, 3, 2, 1, 0, 8) IS 0.0, "Modulated line width");
   CHECK(coverage(HTD::HEXAGON, 0, 0, 8, 1, 1) IS 0.0, "Stroke leaves the centre empty");
   CHECK(coverage(HTD::HEXAGON, 0, 8, 8, 1, 1) IS 1.0, "Stroke covers the polygon edge");
   CHECK(std::isfinite(coverage(HTD::HEXAGON, 0, 0.1, 1e-260, 1, 1)), "Tiny outlined polygon has finite coverage");
   return true;
}

bool test_order(kt::Log &Log)
{
   dot dots[] = { { 0, 0, 1, {}, 1 }, { 0, 0, 3, {}, 0 }, { 0, 0, 3, {}, 2 }, { 0, 0, 2, {}, 3 } };
   const std::array<size_t, 4> expected[] = { { 0, 1, 2, 3 }, { 0, 2, 3, 1 }, { 1, 3, 0, 2 } };
   for (auto order : { HTO::LATTICE, HTO::LARGEST_FIRST, HTO::SMALLEST_FIRST }) {
      std::ranges::sort(dots, [order](const dot &A, const dot &B) { return draws_before(A, B, order); });
      for (size_t i = 0; i < std::size(dots); ++i) {
         CHECK(dots[i].Key IS expected[int(order)][i], "Order %d at index %zu", int(order), i);
      }
   }
   return true;
}

} // namespace

void filter_halftone_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterHalftoneTests");
   const auto tests = {
      test_lattice, test_tone, test_coverage, test_cell_lookup, test_radial, test_swirl_bounds, test_shapes, test_order
   };
   for (auto test : tests) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
