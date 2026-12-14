// Included by filter_gradientmap.cpp.  Exercise byte and linear-table rounding around every half step.

#include "unit_filter_check.h"

namespace {

bool test_gradientmap_rounding(kt::Log &Log)
{
   for (int i = 0; i < 65535; i++) {
      const double half = i + 0.5;
      for (double v : { std::nextafter(half, 0.0), half, std::nextafter(half, 65535.0) }) {
         CHECK(gradientmap_round(v) IS unsigned(std::lround(v)), "Gradient midpoint %.17g", v);
      }
   }
   return true;
}

bool test_gradientmap_stops(kt::Log &Log)
{
   gradientmap_ramp ramp;
   ramp.Kind = gradientmap_ramp::source_kind::STOPS;
   ramp.Stops = {
      { 0.1, { 1, 0, 0, 1 }, 1 / (0.5 - 0.1) },
      { 0.5, { 0, 1, 0, 1 } },
      { 0.5, { 0, 0, 1, 0 }, 1 / (0.83 - 0.5) },
      { 0.83, { 1, 1, 1, 1 } }
   };
   for (int i = 0; i <= 4096; i++) {
      const double t = i / 4096.0;
      const auto a = ramp.linear_stops(t), b = ramp.evaluate(t);
      for (bool linear : { false, true }) {
         const auto expected = gradientmap_encode_pixel(b, b.a, linear, 0, 1, 2, 3);
         CHECK(gradientmap_encode_pixel(a, a.a, linear, 0, 1, 2, 3) IS expected, "Gradient mismatch at %g", t);
      }
   }
   return true;
}

} // namespace

void filter_gradientmap_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterGradientMapTests");
   for (auto test : { test_gradientmap_rounding, test_gradientmap_stops }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
