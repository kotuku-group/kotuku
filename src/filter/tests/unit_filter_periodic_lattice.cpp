#include "periodic_lattice.h"
#include "unit_filter_check.h"

#include <array>

namespace {

bool test_hermite_reduction(kt::Log &Log)
{
   for (const double sy : { 1.0, 4.0, 10.0, 2.0 / 3.0 }) {
      for (int px = 1; px <= 32; ++px) {
         for (int py = 1; py <= 32; ++py) {
            for (int angle = 0; angle < 360; angle += 5) {
               periodic_lattice lattice;
               periodic_domain_matrix matrix;
               CHECK(build_periodic_lattice(px, py, 1.0, sy, angle, 1 << 20, lattice, matrix) IS ERR::Okay,
                  "A positive determinant basis must exist among the surrounding corners");
               const int64_t ax = std::llround(matrix.M00 * px), ay = std::llround(matrix.M10 * px);
               const int64_t bx = std::llround(matrix.M01 * py / sy), by = std::llround(matrix.M11 * py / sy);
               const auto det = ax * by - ay * bx;
               CHECK((det > 0) and (lattice.H11 > 0) and (lattice.H22 > 0) and
                  (lattice.H11 * lattice.H22 IS det), "The HNF must preserve the lattice determinant");
               CHECK((lattice.H12 >= 0) and (lattice.H12 < lattice.H11), "HNF shear must be canonical");

               for (const auto &[i, j] : { std::pair(-13LL, 20LL), std::pair(1000000001LL, -1000000017LL) }) {
                  const auto wrapped = lattice.wrap(i, j);
                  CHECK(lattice.wrap(i + 3 * ax - 7 * bx, j + 3 * ay - 7 * by) IS wrapped,
                     "Translations by the snapped basis must preserve the wrapped cell");
                  CHECK(lattice.wrap(wrapped.first, wrapped.second) IS wrapped, "Wrapping must be idempotent");
               }

               const auto scaled = lattice.scaled(3);
               CHECK(scaled.wrap(-13 + 3 * ax, 20 + 3 * ay) IS scaled.wrap(-13 - 3 * bx, 20 - 3 * by),
                  "Integer lacunarity must scale both repeat directions");

               // The sweep also checks every representative of a small, genuinely tilted fundamental tile.
               if ((px <= 3) and (py <= 3)) {
                  for (int64_t j = 0; j < lattice.H22; ++j) {
                     for (int64_t i = 0; i < lattice.H11; ++i) {
                        CHECK((lattice.wrap(i, j) IS std::pair(i, j)), "Each fundamental cell must be unchanged");
                     }
                  }
               }
            }
         }
      }
   }
   return true;
}

bool test_relative_distortion(kt::Log &Log)
{
   periodic_lattice lattice;
   periodic_domain_matrix matrix;
   CHECK(build_periodic_lattice(1, 1, 1, 2, 45, 100, lattice, matrix) IS ERR::Okay,
      "A one-cell tile must snap at 45 degrees");
   CHECK((matrix.M00 IS 1) and (matrix.M10 IS -2) and (matrix.M01 IS 0) and (matrix.M11 IS 2),
      "Minimise relative distortion of the transform across both basis vectors");
   periodic_domain_matrix negative;
   CHECK(build_periodic_lattice(1, 1, 1, 2, -315, 100, lattice, negative) IS ERR::Okay,
      "Angles must normalise to a single turn");
   CHECK((negative.M00 IS matrix.M00) and (negative.M10 IS matrix.M10) and (negative.M01 IS matrix.M01) and
      (negative.M11 IS matrix.M11), "Equivalent angles must select the same basis");
   return true;
}

bool test_cardinal_and_strips(kt::Log &Log)
{
   constexpr std::array<periodic_domain_matrix, 4> expected {{
      { 1, 0, 0, 2 }, { 0, -2, 1, 0 }, { -1, 0, 0, -2 }, { 0, 2, -1, 0 }
   }};
   for (int turn = 0; turn < 4; ++turn) {
      periodic_lattice lattice;
      periodic_domain_matrix matrix;
      CHECK(build_periodic_lattice(4, 8, 1, 2, turn * 90 - 360, 100, lattice, matrix) IS ERR::Okay,
         "Compatible quarter turns must snap");
      const auto &want = expected[turn];
      CHECK((lattice.Kind IS periodic_lattice::kind::AXIS) and (matrix.M00 IS want.M00) and
         (matrix.M10 IS want.M10) and (matrix.M01 IS want.M01) and (matrix.M11 IS want.M11),
         "Cardinal angles must preserve the exact transform");
   }

   for (bool horizontal : { false, true }) {
      for (int angle : { 20, 45, 75, 132, 155, 215, 275 }) {
         periodic_lattice lattice;
         periodic_domain_matrix matrix;
         CHECK(build_periodic_lattice(horizontal ? 8 : 0, horizontal ? 0 : 6, 1, 2, angle, 100, lattice, matrix)
            IS ERR::Okay, "A rank-one lattice must snap");
         const double tile = horizontal ? 8 : 3;
         const auto x = std::llround(tile * (horizontal ? matrix.M00 : matrix.M01));
         const auto y = std::llround(tile * (horizontal ? matrix.M10 : matrix.M11));
         CHECK((x or y) and (lattice.wrap(-13 + 9 * x, 20 + 9 * y) IS lattice.wrap(-13, 20)),
            "The snapped vector must generate the rank-one lattice");
         CHECK(std::abs(matrix.M00 * matrix.M01 + 0.25 * matrix.M10 * matrix.M11) < 1e-12,
            "The open direction must stay perpendicular in stretch-normalised coordinates");
      }
   }
   return true;
}

bool test_limits_and_stripes(kt::Log &Log)
{
   periodic_lattice lattice;
   periodic_domain_matrix matrix;
   CHECK(build_periodic_lattice(4, 0, 0, 1, 30, 100, lattice, matrix) IS ERR::InvalidValue,
      "Zero scale on the periodic axis must fail");
   CHECK(build_periodic_lattice(0, 4, 0, 1, 90, 100, lattice, matrix) IS ERR::Okay,
      "A tile parallel to the stripes needs no wrapping");
   CHECK((lattice.Kind IS periodic_lattice::kind::NONE) and (matrix.M11 IS 0) and (matrix.M10 IS -1),
      "A cardinal stripe must be constant along the periodic direction");
   CHECK(build_periodic_lattice(4, 0, 1, 0, 120, 100, lattice, matrix) IS ERR::Okay,
      "A stripe with nonzero projection must remain periodic");
   CHECK((lattice.Kind IS periodic_lattice::kind::AXIS) and (lattice.H11 IS 2) and (matrix.M00 IS -0.5),
      "Stripe snapping must preserve the open-axis projection");

   CHECK(build_periodic_lattice(1 << 20, 1 << 20, 1, 1e20, 45, 1LL << 52, lattice, matrix) IS ERR::OutOfRange,
      "An unrepresentable basis must fail");
   CHECK(build_periodic_lattice(1000000, 1000000, 1, 1, 45, 1000, lattice, matrix) IS ERR::OutOfRange,
      "An excessive HNF modulus must fail");
   CHECK(build_periodic_lattice(1000003, 1000009, 1, 1, 30, 1LL << 52, lattice, matrix) IS ERR::Okay,
      "A large valid HNF must build");
   CHECK((lattice.Kind IS periodic_lattice::kind::TILTED) and (lattice.H11 > (1LL << 30)),
      "This basis must exercise the large-modulus path");
   const auto ax = std::llround(matrix.M00 * 1000003), ay = std::llround(matrix.M10 * 1000003);
   CHECK(lattice.wrap(-(1LL << 55), 1LL << 56) IS lattice.wrap(-(1LL << 55) + ax, (1LL << 56) + ay),
      "The large-modulus path must preserve translated cells without integer overflow");

   constexpr auto max = std::numeric_limits<int64_t>::max();
   const periodic_lattice large { periodic_lattice::kind::TILTED, max, max - 1, 2 };
   CHECK((large.wrap(max - 1, -max - 1) IS std::pair(max / 2 - 1, int64_t(0))),
      "Reduction must handle minimum signed coordinates and a large shear");
   return true;
}

} // namespace

bool test_turbulence_noise(kt::Log &Log);
bool test_turbulence_noise_domain(kt::Log &Log);

void filter_periodic_lattice_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterPeriodicLatticeTests");
   for (auto test : { test_hermite_reduction, test_relative_distortion, test_cardinal_and_strips,
         test_limits_and_stripes, test_turbulence_noise, test_turbulence_noise_domain }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
