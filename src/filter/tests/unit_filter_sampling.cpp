/*********************************************************************************************************************

Unit tests for filter_float_sampler: nearest and bilinear sampling of SCALAR_F32 and VECTOR_F32 rows, FEM edge
addressing, the exclusion and renormalisation of invalid taps, and nearest-tie rounding.  Also tests
filter_tap_resolver, which applies edge modes to rotated source regions.  Compiled as its own source file when
UNIT_TESTS is enabled and run through MODTest() with the option "filter:sampling".

*********************************************************************************************************************/

#include <bit>
#include <utility>
#include <vector>

#include "unit_filter_check.h"

namespace {

constexpr float NaN = std::numeric_limits<float>::quiet_NaN();
constexpr float POS_INF = std::numeric_limits<float>::infinity();

// A small surface of floats.  The valid region can be set to a subset of the allocated pixels so that padding with
// sentinel values can detect reads outside of the region.

struct float_grid {
   int Width, Height, Components;
   std::vector<float> Data;

   float_grid(int pWidth, int pHeight, int pComponents, float Fill = 0.0f) :
      Width(pWidth), Height(pHeight), Components(pComponents),
      Data(size_t(pWidth) * size_t(pHeight) * size_t(pComponents), Fill) { }

   float * at(int X, int Y) { return Data.data() + (std::ptrdiff_t(Y) * Width + X) * Components; }

   filter_float_sampler sampler() const {
      return { (const uint8_t *)Data.data(), int(Width * Components * sizeof(float)), Components,
         0, 0, Width, Height };
   }

   filter_float_sampler sampler(int Left, int Top, int Right, int Bottom) const {
      return { (const uint8_t *)Data.data(), int(Width * Components * sizeof(float)), Components,
         Left, Top, Right, Bottom };
   }
};

// A 4x1 scalar row of 10, 20, 30, 40.

float_grid scalar_row()
{
   float_grid grid(4, 1, 1);
   for (int x = 0; x < 4; x++) *grid.at(x, 0) = float(10 * (x + 1));
   return grid;
}

bool same_bits(float A, float B)
{
   return std::bit_cast<uint32_t>(A) IS std::bit_cast<uint32_t>(B);
}

bool near_value(float A, float B, float Tolerance = 1e-6f)
{
   return std::abs(A - B) <= Tolerance;
}

//********************************************************************************************************************

using enum filter_interpolation;

template<FEM Edge, int Channels>
bool check_bilinear(kt::Log &Log)
{
   float_grid grid(6, 5, Channels);
   for (size_t i = 0; i < grid.Data.size(); i++) grid.Data[i] = float(i) / 23.0f;
   auto sampler = grid.sampler(1, 1, 5, 4);
   for (int bad = -1; bad < 4; bad++) {
      if (bad >= 0) grid.at(2 + (bad & 1), 1 + (bad >> 1))[Channels - 1] = NaN;
      for (double y : { -1.75, 0.75, 1.0, 1.25, 3.125, 5.5 }) {
         for (double x : { -9.5, 0.5, 1.0, 2.375, 3.5, 4.25, 12.75 }) {
            float expected[Channels], actual[Channels];
            const bool ok = sampler.sample<BILINEAR>(expected, x, y, Edge);
            const bool sampled = sampler.bilinear<Edge, Channels>(actual, x, y);
            CHECK(sampled IS ok, "Validity mismatch at %g,%g", x, y);
            for (int c = 0; c < Channels; c++) {
               CHECK(same_bits(actual[c], expected[c]), "Bilinear mismatch at %g,%g channel %d", x, y, c);
            }
         }
      }
      if (bad >= 0) grid.at(2 + (bad & 1), 1 + (bad >> 1))[Channels - 1] = 1.0f;
   }
   return true;
}

bool test_nearest_exact(kt::Log &Log)
{
   const auto grid = scalar_row();
   const auto s = grid.sampler();
   float out;
   for (int x = 0; x < 4; x++) {
      CHECK(s.sample<NEAREST>(&out, x, 0) and (out IS float(10 * (x + 1))), "Nearest at a pixel centre");
      CHECK(s.sample<NEAREST>(&out, x + 0.49, 0.3) and (out IS float(10 * (x + 1))), "Nearest within a pixel");
   }
   return true;
}

// Ties round to even, as std::nearbyint does in the default rounding mode and as filter_rgba_sampler does.

bool test_nearest_ties(kt::Log &Log)
{
   const auto grid = scalar_row();
   const auto s = grid.sampler();
   float out;
   CHECK(s.sample<NEAREST>(&out, 0.5, 0) and (out IS 10.0f), "0.5 rounds to index 0");
   CHECK(s.sample<NEAREST>(&out, 1.5, 0) and (out IS 30.0f), "1.5 rounds to index 2");
   CHECK(s.sample<NEAREST>(&out, 2.5, 0) and (out IS 30.0f), "2.5 rounds to index 2");
   CHECK(s.sample<NEAREST>(&out, -0.5, 0) and (out IS 10.0f), "-0.5 rounds to index 0");
   CHECK(not s.sample<NEAREST>(&out, -0.51, 0) and std::isnan(out), "-0.51 rounds to index -1, outside");
   CHECK(not s.sample<NEAREST>(&out, 3.5, 0) and std::isnan(out), "3.5 rounds to index 4, outside");
   return true;
}

bool test_nearest_edge_modes(kt::Log &Log)
{
   const auto grid = scalar_row();
   const auto s = grid.sampler();
   float out;

   CHECK(not s.sample<NEAREST>(&out, -1, 0, FEM::TRANSPARENT) and std::isnan(out), "TRANSPARENT left");
   CHECK(not s.sample<NEAREST>(&out, 1, 1, FEM::TRANSPARENT) and std::isnan(out), "TRANSPARENT below");

   CHECK(s.sample<NEAREST>(&out, -3, 0, FEM::CLAMP) and (out IS 10.0f), "CLAMP left");
   CHECK(s.sample<NEAREST>(&out, 9, 5, FEM::CLAMP) and (out IS 40.0f), "CLAMP right and below");

   const float repeat[] = { 30, 40, 10, 20, 30, 40, 10 }; // Indices -2 to 4
   for (int i = 0; i < 7; i++) {
      CHECK(s.sample<NEAREST>(&out, i - 2, -4, FEM::REPEAT) and (out IS repeat[i]), "REPEAT");
   }

   const float mirror[] = { 20, 10, 10, 20, 30, 40, 40, 30 }; // Indices -2 to 5
   for (int i = 0; i < 8; i++) {
      CHECK(s.sample<NEAREST>(&out, i - 2, 0, FEM::MIRROR) and (out IS mirror[i]), "MIRROR");
   }
   return true;
}

// Edge addressing applies to the valid region, not to the allocated surface.

bool test_valid_subregion(kt::Log &Log)
{
   float_grid grid(5, 3, 1, -999.0f);
   *grid.at(2, 1) = 5.0f;
   *grid.at(3, 1) = 7.0f;
   const auto s = grid.sampler(2, 1, 4, 2);
   float out;
   CHECK(not s.sample<NEAREST>(&out, 1, 1) and std::isnan(out), "Pixel left of the region is invalid");
   CHECK(s.sample<NEAREST>(&out, 0, 0, FEM::CLAMP) and (out IS 5.0f), "CLAMP to the region corner");
   CHECK(s.sample<NEAREST>(&out, 4, 1, FEM::REPEAT) and (out IS 5.0f), "REPEAT over the region width");
   CHECK(s.sample<BILINEAR>(&out, 1.5, 1) and (out IS 5.0f), "Bilinear excludes taps left of the region");
   CHECK(s.sample<BILINEAR>(&out, 2.5, 1) and (out IS 6.0f), "Bilinear within the region");
   return true;
}

// Taps with zero weight are not read, so pixel centres are exact even beside invalid neighbours.

bool test_bilinear_exact(kt::Log &Log)
{
   float_grid grid(3, 3, 1, NaN);
   *grid.at(1, 1) = 0.1f;
   const auto s = grid.sampler();
   float out;
   CHECK(s.sample<BILINEAR>(&out, 1, 1) and same_bits(out, 0.1f), "Pixel centre between NaN neighbours");

   float_grid edge(2, 2, 1);
   *edge.at(1, 1) = 1e30f;
   const auto e = edge.sampler();
   CHECK(e.sample<BILINEAR>(&out, 1, 1, FEM::TRANSPARENT) and same_bits(out, 1e30f), "Last pixel at the edge");
   return true;
}

bool test_bilinear_interpolation(kt::Log &Log)
{
   const auto grid = scalar_row();
   const auto s = grid.sampler();
   float out;
   CHECK(s.sample<BILINEAR>(&out, 0.5, 0) and (out IS 15.0f), "Midpoint");
   CHECK(s.sample<BILINEAR>(&out, 1.25, 0) and (out IS 22.5f), "Quarter point");

   float_grid square(2, 2, 1);
   *square.at(0, 0) = 0;
   *square.at(1, 0) = 4;
   *square.at(0, 1) = 8;
   *square.at(1, 1) = 12;
   const auto q = square.sampler();
   CHECK(q.sample<BILINEAR>(&out, 0.5, 0.5) and (out IS 6.0f), "Centre of four taps");
   CHECK(q.sample<BILINEAR>(&out, 0.25, 0.75) and (out IS 7.0f), "Weighted four taps");
   return true;
}

// Taps outside of the region under TRANSPARENT, and non-finite taps, are excluded and the remaining weights
// renormalised rather than read as zero.

bool test_bilinear_renormalisation(kt::Log &Log)
{
   const auto grid = scalar_row();
   const auto s = grid.sampler();
   float out;
   CHECK(s.sample<BILINEAR>(&out, -0.5, 0) and (out IS 10.0f), "Left edge does not fade to zero");
   CHECK(s.sample<BILINEAR>(&out, 3.25, 0.5) and (out IS 40.0f), "Bottom-right corner");
   CHECK(not s.sample<BILINEAR>(&out, -1.0, 0) and std::isnan(out), "Whole tap outside");
   CHECK(not s.sample<BILINEAR>(&out, 1, -1.5) and std::isnan(out), "Above the region");

   float_grid holes(2, 2, 1);
   *holes.at(0, 0) = 2;
   *holes.at(1, 0) = NaN;
   *holes.at(0, 1) = 6;
   *holes.at(1, 1) = POS_INF;
   const auto h = holes.sampler();
   CHECK(h.sample<BILINEAR>(&out, 0.5, 0.5) and (out IS 4.0f), "NaN and infinite taps are excluded");
   CHECK(h.sample<BILINEAR>(&out, 0.75, 0.25) and near_value(out, 3.0f), "Uneven weights are renormalised");
   CHECK(not h.sample<BILINEAR>(&out, 1, 0.5) and std::isnan(out), "Only invalid taps");
   return true;
}

bool test_bilinear_edge_modes(kt::Log &Log)
{
   const auto grid = scalar_row();
   const auto s = grid.sampler();
   float out;
   CHECK(s.sample<BILINEAR>(&out, 3.5, 0, FEM::REPEAT) and (out IS 25.0f), "REPEAT interpolates across the seam");
   CHECK(s.sample<BILINEAR>(&out, -0.5, 0, FEM::REPEAT) and (out IS 25.0f), "REPEAT at the left seam");
   CHECK(s.sample<BILINEAR>(&out, 3.5, 0, FEM::MIRROR) and (out IS 40.0f), "MIRROR repeats the edge sample");
   CHECK(s.sample<BILINEAR>(&out, 4.5, 0, FEM::MIRROR) and (out IS 35.0f), "MIRROR reflects");
   CHECK(s.sample<BILINEAR>(&out, -2.75, 0, FEM::CLAMP) and (out IS 10.0f), "CLAMP left");
   CHECK(s.sample<BILINEAR>(&out, 2.5, 0.5, FEM::CLAMP) and (out IS 35.0f), "CLAMP below");
   return true;
}

// A vector tap is excluded if either of its components is not finite.

bool test_vector_components(kt::Log &Log)
{
   float_grid grid(2, 1, 2);
   grid.at(0, 0)[0] = 1;
   grid.at(0, 0)[1] = -2;
   grid.at(1, 0)[0] = 3;
   grid.at(1, 0)[1] = -6;
   const auto s = grid.sampler();
   float out[2];
   CHECK(s.sample<NEAREST>(out, 1, 0) and (out[0] IS 3.0f) and (out[1] IS -6.0f), "Nearest vector");
   CHECK(s.sample<BILINEAR>(out, 0.5, 0) and (out[0] IS 2.0f) and (out[1] IS -4.0f), "Bilinear vector");

   grid.at(1, 0)[1] = NaN;
   CHECK(s.sample<BILINEAR>(out, 0.5, 0) and (out[0] IS 1.0f) and (out[1] IS -2.0f), "Partly invalid tap excluded");
   CHECK(not s.sample<NEAREST>(out, 1, 0) and std::isnan(out[0]) and std::isnan(out[1]), "Partly invalid pixel");
   return true;
}

// Sample positions that are not finite, or too large to address, read as invalid.  Negative zero reads as zero.

bool test_positions_and_signed_zero(kt::Log &Log)
{
   const auto grid = scalar_row();
   const auto s = grid.sampler();
   const double bad[] = { std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
      -std::numeric_limits<double>::infinity(), 0x1p52, -0x1p53 };
   float out;
   for (auto position : bad) {
      CHECK(not s.sample<NEAREST>(&out, position, 0, FEM::REPEAT) and std::isnan(out), "Nearest bad X");
      CHECK(not s.sample<BILINEAR>(&out, 0, position, FEM::CLAMP) and std::isnan(out), "Bilinear bad Y");
   }

   float_grid zero(2, 1, 1, -0.0f);
   const auto z = zero.sampler();
   CHECK(z.sample<NEAREST>(&out, 0, 0) and same_bits(out, 0.0f), "Nearest -0.0");
   CHECK(z.sample<BILINEAR>(&out, 0, 0) and same_bits(out, 0.0f), "Bilinear exact -0.0");
   CHECK(z.sample<BILINEAR>(&out, 0.5, 0) and same_bits(out, 0.0f), "Bilinear interpolated -0.0");
   return true;
}

// filter_tap_resolver on an axis-aligned 4x4 region, where every result can be stated exactly.  Pixel centres 0-3
// map to normalised coordinates (i + 0.5) / 4.

bool test_resolver_exact(kt::Log &Log)
{
   auto resolve = [](FEM Edge, int64_t X, int64_t Y) {
      const filter_tap_resolver r(4, 0, -0.5, 0, 4, -0.5, Edge);
      r.resolve(X, Y, 0, 0, 4, 4);
      return std::pair { X, Y };
   };
   using tap = std::pair<int64_t, int64_t>;

   const filter_tap_resolver r(4, 0, -0.5, 0, 4, -0.5, FEM::REPEAT);
   CHECK(r.inside(0, 0) and r.inside(3, 3), "Corner pixels are inside");
   CHECK((not r.inside(-1, 0)) and (not r.inside(4, 0)) and (not r.inside(0, 4)), "Neighbours are outside");

   const filter_tap_resolver transparent(4, 0, -0.5, 0, 4, -0.5, FEM::TRANSPARENT);
   int64_t x = 4, y = 1;
   CHECK(not transparent.resolve(x, y, 0, 0, 4, 4), "TRANSPARENT rejects an outside tap");
   x = 3;
   CHECK(transparent.resolve(x, y, 0, 0, 4, 4) and (x IS 3) and (y IS 1), "TRANSPARENT preserves an inside tap");
   CHECK(resolve(FEM::REPEAT, 2, 1) IS tap(2, 1), "An inside tap is unchanged");
   CHECK(resolve(FEM::REPEAT, 4, 1) IS tap(0, 1), "REPEAT right");
   CHECK(resolve(FEM::REPEAT, -1, 2) IS tap(3, 2), "REPEAT left");
   CHECK(resolve(FEM::REPEAT, 9, -3) IS tap(1, 1), "REPEAT over several periods");
   CHECK(resolve(FEM::MIRROR, 4, 1) IS tap(3, 1), "MIRROR right");
   CHECK(resolve(FEM::MIRROR, -1, 0) IS tap(0, 0), "MIRROR left");
   CHECK(resolve(FEM::MIRROR, 8, 0) IS tap(0, 0), "MIRROR over a full period");
   CHECK(resolve(FEM::CLAMP, -5, 7) IS tap(0, 3), "CLAMP");
   return true;
}

// filter_tap_resolver on a region rotated by 30 degrees, 12 pixels wide.  Every resolved tap must lie inside the
// region, near the position that the edge mode selects in normalised coordinates.  A clamped outside tap on this
// fully captured region must fit its whole pixel footprint inside the region.

bool test_resolver_rotated(kt::Log &Log)
{
   const double c = 12.0 * std::cos(std::numbers::pi / 6.0), s = 12.0 * std::sin(std::numbers::pi / 6.0);
   for (auto edge : { FEM::CLAMP, FEM::REPEAT, FEM::MIRROR }) {
      const filter_tap_resolver r(c, -s, 10.3, s, c, 2.7, edge, true);
      for (int64_t y = -30; y < 50; y++) {
         for (int64_t x = -30; x < 50; x++) {
            double nx, ny;
            r.to_normalised(double(x), double(y), nx, ny);
            if (edge IS FEM::CLAMP) {
               nx = std::clamp(nx, 0.0, 1.0);
               ny = std::clamp(ny, 0.0, 1.0);
            }
            else {
               nx = filter_wrap_normalised(nx, edge);
               ny = filter_wrap_normalised(ny, edge);
            }
            const double ex = (r.XX * nx) + (r.XY * ny) + r.X0, ey = (r.YX * nx) + (r.YY * ny) + r.Y0;

            int64_t px = x, py = y;
            CHECK(r.resolve(px, py, 0, 0, 32, 32), "The rotated region has an available tap");
            CHECK(r.inside(px, py), "A resolved tap must be inside the region");
            const double distance = std::hypot(double(px) - ex, double(py) - ey);
            if (r.inside(x, y)) {
               CHECK((px IS x) and (py IS y), "An inside tap is unchanged");
            }
            else if (edge IS FEM::CLAMP) {
               for (double dy : {-0.5, 0.5}) {
                  for (double dx : {-0.5, 0.5}) {
                     double tx, ty;
                     r.to_normalised(double(px) + dx, double(py) + dy, tx, ty);
                     CHECK((tx >= 0) and (tx <= 1) and (ty >= 0) and (ty <= 1), "Clamp keeps the footprint inside");
                  }
               }
            }
            if (distance > ((edge IS FEM::CLAMP) ? 2.5 : 1.5)) {
               Log.error("Edge %d: tap %d,%d resolved to %d,%d, %.3f px from %.3f,%.3f", int(edge), int(x), int(y),
                  int(px), int(py), distance, ex, ey);
               return false;
            }
         }
      }
   }
   return true;
}

bool test_resolver_thin(kt::Log &Log)
{
   // The near end of the slanted strip has no pixel centres until (4, 1).
   filter_tap_resolver strip(16, 0, 0, 3.2, 0.02, 0.19, FEM::CLAMP, true);
   int64_t x = 1, y = -1;
   CHECK(strip.resolve(x, y, 0, 0, 16, 4) and (x IS 4) and (y IS 1), "Find the nearest tap by rows");

   filter_tap_scan_budget no_lines{ 0 };
   strip.ScanBudget = &no_lines;
   x = 1;
   y = -1;
   CHECK(not strip.resolve(x, y, 0, 0, 16, 4) and no_lines.exhausted(), "Stop when the scan budget runs out");

   filter_tap_scan_budget four_lines{ 4 };
   strip.ScanBudget = &four_lines;
   x = 1;
   y = -1;
   CHECK(strip.resolve(x, y, 0, 0, 16, 4) and (x IS 4) and (y IS 1) and (not four_lines.exhausted()),
      "A budget that covers the search preserves the nearest tap");

   const filter_tap_resolver transposed(3.2, 0.02, 0.19, 16, 0, 0, FEM::CLAMP, true);
   x = -1;
   y = 1;
   CHECK(transposed.resolve(x, y, 0, 0, 4, 16) and (x IS 1) and (y IS 4), "Find the nearest tap by columns");

   const filter_tap_resolver empty(16, 0, 0, 0, 0.02, 0.19, FEM::CLAMP, true);
   x = 1;
   y = -1;
   CHECK(not empty.resolve(x, y, 0, 0, 16, 4), "A region with no pixel centres has no available tap");
   return true;
}

#undef CHECK

} // namespace

//********************************************************************************************************************

void filter_sampling_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterSamplingTests");
   log.branch("Running filter sampling unit tests...");

   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "bilinear_clamp_1", check_bilinear<FEM::CLAMP, 1> },
      { "bilinear_clamp_2", check_bilinear<FEM::CLAMP, 2> },
      { "bilinear_repeat_1", check_bilinear<FEM::REPEAT, 1> },
      { "bilinear_repeat_2", check_bilinear<FEM::REPEAT, 2> },
      { "bilinear_mirror_1", check_bilinear<FEM::MIRROR, 1> },
      { "bilinear_mirror_2", check_bilinear<FEM::MIRROR, 2> },
      { "bilinear_transparent_1", check_bilinear<FEM::TRANSPARENT, 1> },
      { "bilinear_transparent_2", check_bilinear<FEM::TRANSPARENT, 2> },
      { "nearest_exact", test_nearest_exact },
      { "nearest_ties", test_nearest_ties },
      { "nearest_edge_modes", test_nearest_edge_modes },
      { "valid_subregion", test_valid_subregion },
      { "bilinear_exact", test_bilinear_exact },
      { "bilinear_interpolation", test_bilinear_interpolation },
      { "bilinear_renormalisation", test_bilinear_renormalisation },
      { "bilinear_edge_modes", test_bilinear_edge_modes },
      { "vector_components", test_vector_components },
      { "positions_and_signed_zero", test_positions_and_signed_zero },
      { "resolver_exact", test_resolver_exact },
      { "resolver_rotated", test_resolver_rotated },
      { "resolver_thin", test_resolver_thin }
   };

   for (const auto &[name, test] : tests) {
      Total++;
      if (test(log)) Passed++;
      else log.error("Test '%s' failed.", name);
   }

   log.msg("Passed %d of %d filter sampling tests.", Passed, Total);
}
