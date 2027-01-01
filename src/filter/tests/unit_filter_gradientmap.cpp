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

   // Verify the sqrt-domain sRGB table matches exact transfer across the full range and boundaries.
   for (int i = 0; i <= 16384; i++) {
      const double v = double(i) / 16384.0;
      const double err = std::abs(glGradientMapEncodeSRGB(v) - filter_linear_to_srgb(v));
      CHECK(err < 1e-6, "sRGB table error %.9g at %.6g", err, v);
   }
   CHECK(glGradientMapEncodeSRGB(std::nextafter(1.0, 0.0)) <= 1.0, "Near-one boundary");
   CHECK(glGradientMapEncodeSRGB(std::numeric_limits<double>::quiet_NaN()) IS 0.0, "NaN boundary");

   // Verify convex sRGB pre-baking matches live adjustment and refuses out-of-gamut stops.
   const std::array sat_half { 0.5 };
   CHECK(settings.assign(CM::SATURATE, sat_half, true) IS ERR::Okay, "Set saturate");
   CHECK(settings.compile(transform) IS ERR::Okay, "Compile saturate");
   gradientmap_ramp live, baked;
   live.Kind = baked.Kind = gradientmap_ramp::source_kind::STOPS;
   live.Stops = baked.Stops = {
      { 0.0, { 0.8, 0.2, 0.3, 1.0 }, 2.0 },
      { 0.5, { 0.2, 0.7, 0.4, 0.5 }, 2.0 },
      { 1.0, { 0.3, 0.4, 0.9, 1.0 } }
   };
   live.Transform = baked.Transform = &transform;
   CHECK(baked.try_bake_transform(false) and (baked.Transform IS nullptr), "Bake in-gamut sRGB stops");
   for (int i = 0; i <= 128; i++) {
      const double t = double(i) / 128.0;
      const auto a = live.sample(t), b = baked.sample(t);
      CHECK((std::abs(a.r - b.r) < 1e-12) and (std::abs(a.g - b.g) < 1e-12) and
         (std::abs(a.b - b.b) < 1e-12) and (a.a IS b.a), "Baked stop mismatch at %g", t);
   }
   const std::array bright_clip { 64.0 };
   CHECK(settings.assign(CM::BRIGHTNESS, bright_clip, true) IS ERR::Okay, "Set clipping brightness");
   CHECK(settings.compile(transform) IS ERR::Okay, "Compile clipping brightness");
   baked.Stops = live.Stops;
   baked.Transform = &transform;
   CHECK(not baked.try_bake_transform(false) and (baked.Transform IS &transform), "Keep live transform when clipping");
   return true;
}

bool test_gradientmap_channel_lut(kt::Log &Log)
{
   extGradientMapFX effect(nullptr, 1);
   effect.ColourMap = "cmap:viridis";
   effect.Channel = MCH::RED;
   const std::array saturation { 0.5 };
   CHECK(effect.Adjustment.assign(CM::SATURATE, saturation, true) IS ERR::Okay, "Set palette saturation");
   CHECK(effect.Adjustment.compile(effect.Transform) IS ERR::Okay, "Compile palette adjustment");

   filter_curve_sampler curve;
   gradientmap_ramp channel, scalar, luminance;
   CHECK(channel.prepare(&effect, false, filter_surface_format::RGBA8, curve) IS ERR::Okay, "Prepare channel ramp");
   CHECK(channel.ChannelLUT and (channel.Transform IS &effect.Transform), "Adjust only while building the channel LUT");
   CHECK(scalar.prepare(&effect, false, filter_surface_format::SCALAR_F32, curve) IS ERR::Okay, "Prepare scalar ramp");
   CHECK((not scalar.ChannelLUT) and (not scalar.Transform), "Bake the palette for scalar inputs");
   effect.Channel = MCH::LUMINANCE;
   CHECK(luminance.prepare(&effect, false, filter_surface_format::RGBA8, curve) IS ERR::Okay, "Prepare luminance ramp");
   CHECK((not luminance.ChannelLUT) and (not luminance.Transform), "Bake the palette for luminance inputs");
   for (int i = 0; i < 256; i++) {
      const double t = double(i) / 255.0;
      const auto a = channel.sample(t), b = scalar.sample(t);
      CHECK(gradientmap_encode_pixel(a, a.a, false, 0, 1, 2, 3) IS gradientmap_encode_pixel(b, b.a, false, 0, 1, 2, 3),
         "Channel and baked palette differ at entry %d", i);
   }
   return true;
}

} // namespace

void filter_gradientmap_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterGradientMapTests");
   for (auto test : { test_gradientmap_rounding, test_gradientmap_stops, test_gradientmap_adjustment,
         test_gradientmap_channel_lut }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
