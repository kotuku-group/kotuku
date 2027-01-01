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

bool test_gradientmap_adjustment(kt::Log &Log)
{
   colour_adjustment::Settings settings;
   colour_adjustment::Transform transform;
   const std::array brightness { 64.0 };
   CHECK(settings.assign(CM::BRIGHTNESS, brightness, true) IS ERR::Okay, "Set brightness");
   CHECK(settings.compile(transform) IS ERR::Okay, "Compile brightness");

   gradientmap_ramp ramp;
   ramp.Transform = &transform;
   ramp.Kind = gradientmap_ramp::source_kind::STOPS;
   ramp.Stops = {
      { 0, { 0, 0, 0, 1 }, 2 },
      { 0.5, { 0, 0, 0, 1 } },
      { 0.5, { 1, 1, 1, 1 }, 2 },
      { 1, { 1, 1, 1, 1 } }
   };
   for (double t : { 0.4999, 0.5, 0.5001 }) {
      const auto fast = ramp.adjust(ramp.linear_stops(t));
      const auto general = ramp.sample(t);
      const auto expected = t < 0.5 ? 64 : 255;
      CHECK((fast.r IS general.r) and (gradientmap_round(general.r * 255) IS unsigned(expected)),
         "Continuous adjusted hard stop at %g", t);
   }
   ramp.prepare_bands(0, false);
   CHECK(gradientmap_round(ramp.sample(0.25).r * 255) IS 186, "Adjust before RMS, exactly once");
   CHECK(ramp.sample(GRADIENTMAP_CLIPPED).a IS 0, "Clipped band stays transparent");

   ramp.Bands.clear();
   ramp.Kind = gradientmap_ramp::source_kind::DEFAULT;
   ramp.LinearOutput = true;
   CHECK(gradientmap_round(ramp.sample(0.25).g * 255) IS 201, "Encode linear grey before brightness");
   ramp.LinearOutput = false;
   const std::array fractional { 0.6 };
   CHECK(settings.assign(CM::BRIGHTNESS, fractional, true) IS ERR::Okay, "Set fractional offset");
   CHECK(settings.compile(transform) IS ERR::Okay, "Compile fractional offset");
   CHECK(gradientmap_round(ramp.sample(10.6 / 255).b * 255) IS 11, "Round only the final adjusted colour");
   return true;
}

} // namespace

void filter_gradientmap_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterGradientMapTests");
   for (auto test : { test_gradientmap_rounding, test_gradientmap_stops, test_gradientmap_adjustment }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
