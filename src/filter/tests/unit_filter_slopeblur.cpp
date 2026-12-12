#include "slope_blur.h"
#include "unit_filter_check.h"

namespace {

using namespace slope_blur;

template<class Channel, size_t N>
auto evaluate(const filter_blur::source<Channel, N> &Source, const vector_field &Field,
   int X, int Y, const path &Path, const ranking &Rank = {})
{
   return select_kernel<false>(Source, Path, Rank)(Source, Field, X, Y, Path, Rank);
}

bool test_projection(kt::Log &Log)
{
   CHECK(project_normal(1, 1, 0) IS slope_blur::vector{}, "Zero height");
   CHECK(project_normal(0, 0, 1) IS slope_blur::vector{}, "Plateau");
   CHECK(std::abs(project_normal(1e-6, 0, 1)[0] - 1e-6) < 1e-16, "Gentle slope");
   for (double peak : { 1e30, double(std::numeric_limits<float>::max()), 1e308 }) {
      const auto v = project_normal(peak, -peak, peak);
      CHECK((v[0] > 0.7) and (v[1] IS -v[0]) and (std::hypot(v[0], v[1]) < 1), "Steep slope");
   }
   return true;
}

bool test_path(kt::Log &Log)
{
   const float ramp[] = { -4, -2, 0, 2, 4 };
   const filter_blur::source<float, 1> input { ramp, 5, 0, 0, { 0, 0, 5, 1 }, FEM::CLAMP };
   float flow[] = { 1, 0, 1, 0, 1, 0, 1, 0, 1, 0 };
   vector_field field { flow, 10, 0, 0, input.Region, FEM::CLAMP };
   auto run = [&](double Step, SBM Mode) { return evaluate(input, field, 2, 0, { Step, 4, Mode, false })[0]; };
   CHECK((run(0.5, SBM::BLUR) IS 2) and (run(-0.5, SBM::BLUR) IS -2), "Signed ramp mean");
   CHECK((run(0.5, SBM::MAX) IS 4) and (run(-0.5, SBM::MIN) IS -4), "Signed ramp extrema");
   flow[6] = 0;
   CHECK(run(1, SBM::BLUR) IS 1.6f, "Plateau weight");
   CHECK((run(1, SBM::MAX) IS 2) and (run(1, SBM::MIN) IS 0), "Plateau extrema");
   field.Edge = FEM::REPEAT;
   CHECK(direction<false>(field, { -2, 0 })[0] IS 0, "Repeated slope");
   field.Edge = FEM::MIRROR;
   CHECK(direction<false>(field, { -2, 0 })[0] IS 1, "Mirrored slope");
   field.Edge = FEM::TRANSPARENT;
   CHECK(direction<false>(field, { -0.5, 0 })[0] IS 0.5, "Transparent slope");
   return true;
}

// The gradient of a quadratic dome points at its centre.  Rotating it clockwise produces a curved orbit.

bool test_dome(kt::Log &Log)
{
   float slopes[9 * 9 * 2], ramp[9 * 9];
   for (int y = 0; y < 9; ++y) {
      for (int x = 0; x < 9; ++x) {
         const int i = y * 9 + x;
         slopes[2 * i] = float(4 - x);
         slopes[2 * i + 1] = float(4 - y);
         ramp[i] = float(x);
      }
   }

   const vector_field field { slopes, 18, 0, 0, { 0, 0, 9, 9 }, FEM::CLAMP };
   const filter_blur::source<float, 1> input { ramp, 9, 0, 0, field.Region, FEM::CLAMP };
   const projection uphill { 1, 1, 0, 0, 1, true };
   const projection orbit { 1, 0, -1, 1, 0, true };
   const auto radial = evaluate(input, field, 7, 4, { 0.5, 4, SBM::MIN, false, &uphill });
   const auto curved = evaluate(input, field, 7, 4, { 0.5, 4, SBM::MIN, false, &orbit });
   CHECK((radial[0] > 5) and (radial[0] < 5.5), "Climb the dome");
   CHECK((curved[0] > 6) and (curved[0] < 6.8), "Follow changing tangents around the dome");
   return true;
}

bool test_interior(kt::Log &Log)
{
   const float flow[] = { 1, 1, 0, 0, 0, 0, 0, 0 };
   const vector_field field { flow, 4, 7, 3, { 7, 3, 9, 5 }, FEM::CLAMP };
   const float values[] = { NAN, 3, 2, 4, 8, 16, 1, INFINITY };
   const vector_field pairs { values, 4, 7, 3, field.Region, FEM::CLAMP };
   const path step { 0.5, 1, SBM::BLUR, false };
   const auto mean = select_kernel<true>(pairs, step, {})(pairs, field, 7, 3, step, {});
   CHECK((mean[0] IS 5) and (mean[1] IS 10), "Renormalise both channels after excluding invalid corners");

   const uint8_t pixels[] = { 10, 0, 0, 20, 20, 0, 0, 20, 30, 0, 0, 60, 60, 0, 0, 60 };
   const filter_blur::source<uint8_t, 4> input { pixels, 8, 7, 3, field.Region, FEM::CLAMP };
   const auto blur = select_kernel<true>(input, step, {})(input, field, 7, 3, step, {});
   CHECK((blur[0] IS 20) and (blur[3] IS 30), "Interpolate premultiplied colour at a nonzero origin");
   const path grow { 0.5, 1, SBM::MAX, true };
   const auto nearest = select_kernel<true>(input, grow, {})(input, field, 7, 3, grow, {});
   CHECK((nearest[0] IS 60) and (nearest[3] IS 60), "Round half steps up on both axes");
   return true;
}

bool test_ranking(kt::Log &Log)
{
   const float flow[] = { 1, 0 };
   const vector_field field { flow, 2, 0, 0, { 0, 0, 1, 1 }, FEM::CLAMP };
   const uint8_t pixels[] = { 255, 0, 0, 255, 0, 200, 200, 200, 0, 0, 0, 0 };
   const filter_blur::source<uint8_t, 4> input { pixels, 12, 0, 0, { 0, 0, 3, 1 }, FEM::CLAMP };
   const path grow { 1, 2, SBM::MAX, true };
   const auto cyan = evaluate(input, field, 0, 0, grow, { PRM::LUMINANCE });
   CHECK((cyan[0] IS 0) and (cyan[1] IS 200) and (cyan[3] IS 200), "Keep winning colour");
   CHECK(evaluate(input, field, 0, 0, grow, { PRM::ALPHA })[1] IS 0, "Alpha winner");
   const ranking srgb { PRM::LUMINANCE, { 0, 1, 2, 3 }, false };
   const uint8_t swatches[] = { 255, 0, 0, 255, 0, 100, 0, 255, 0, 0, 0, 0 };
   const filter_blur::source<uint8_t, 4> colours { swatches, 12, 0, 0, input.Region, FEM::CLAMP };
   CHECK(evaluate(colours, field, 0, 0, grow, srgb)[0] IS 255, "Linearise sRGB before ranking");
   CHECK(evaluate(colours, field, 0, 0, grow, { PRM::ALPHA })[0] IS 255, "Keep first equal alpha");
   // These colours reverse order under the interpolated sRGB lookup.
   const uint8_t close[] = { 46, 34, 190, 255, 137, 4, 16, 255 };
   const filter_blur::source<uint8_t, 4> pair { close, 8, 0, 0, { 0, 0, 2, 1 }, FEM::CLAMP };
   CHECK(evaluate(pair, field, 0, 0, grow, srgb)[0] IS 137, "Resolve close sRGB maxima exactly");
   const path shrink { -1, 1, SBM::MIN, false };
   CHECK(evaluate(pair, field, 1, 0, shrink, srgb)[0] IS 46, "Resolve close sRGB minima exactly");

   for (int i = 0; i <= 4096; ++i) {
      const double unit = double(i) / 4096;
      const double error = std::abs(ranking::linearise(unit) - filter_srgb_to_linear_unclamped(unit));
      CHECK(error < 4e-7, "sRGB lookup error at %g", unit);
   }
   const auto mixed = evaluate(input, field, 0, 0, grow);
   CHECK((mixed[0] IS 255) and (mixed[1] IS 200) and (mixed[3] IS 255), "Component maximum");
   const auto clear = evaluate(input, field, 0, 0, { 1, 2, SBM::MIN, false });
   CHECK((clear[0] IS 0) and (clear[3] IS 0), "Transparent minimum");

   const float values[] = { NAN, 1, -6, 4, 2, INFINITY };
   const vector_field pairs { values, 6, 0, 0, input.Region, FEM::CLAMP };
   const auto valid = evaluate(pairs, field, 0, 0, { 1, 2, SBM::BLUR, false });
   CHECK((valid[0] IS -6) and (valid[1] IS 4), "Reject entire invalid pairs");
   CHECK(std::isnan(evaluate(pairs, field, 2, 0, grow)[0]), "No valid samples");
   return true;
}

} // namespace

void filter_slopeblur_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterSlopeBlurTests");
   for (auto test : { test_projection, test_path, test_dome, test_interior, test_ranking }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
