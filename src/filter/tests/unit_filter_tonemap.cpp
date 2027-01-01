// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#include "filter_tonemap.h"
#include "unit_filter_check.h"
#include "unit_filter_effect.h"
#include "unit_filter_scene.h"

namespace {

using namespace tone_map;

constexpr std::array operators { TMO::CLAMP, TMO::REINHARD, TMO::ACES, TMO::AGX, TMO::PBR_NEUTRAL };

bool test_ramps(kt::Log &Log)
{
   for (auto op : operators) {
      const transform map(op, 0, 4);
      float previous = 0;
      for (int i = -4096; i <= 4096; ++i) {
         const float v = std::exp2(i / 256.0f);
         const auto p = map(v, v, v, 0.375f);
         CHECK((previous <= p[0]) and (p[0] <= 1), "Operator %d is not monotonic at %g", int(op), v);
         CHECK((p[0] IS p[1]) and (p[0] IS p[2]) and (p[3] IS 0.375f), "Grey or alpha changed for %d", int(op));
         previous = p[0];
      }
      CHECK(previous > 0.99f, "Bright grey should approach white");
      CHECK((map(-1, INVALID_FILTER_SAMPLE, INFINITY, 1) IS rgba{ 0, 0, 0, 1 }), "Invalid inputs become black");
      CHECK((map(1, 2, 3, 0) IS rgba{}) and (map(1, 2, 3, INVALID_FILTER_SAMPLE) IS rgba{}), "No hidden RGB");
      CHECK(map(1, 2, 3, 2)[3] IS 1, "Clamp alpha above unity");
      CHECK(transform(op, 2, 4)(0.125f, 0.25f, 1, 0.5f) IS map(0.5f, 1, 4, 0.5f), "Exposure precedes mapping");
      CHECK(transform(op, -1, 4)(1, 2, 8, 0.5f) IS map(0.5f, 1, 4, 0.5f), "Negative EV halves the input");
   }
   return true;
}

bool test_reference_values(kt::Log &Log)
{
   const transform neutral(TMO::PBR_NEUTRAL, 0, 4);
   for (int i = 0; i <= 800; ++i) {
      const float level = i / 1000.0f;
      const rgba expected = { level, level * 0.25f, level * 0.5f, 1 };
      CHECK(neutral(expected[0], expected[1], expected[2], 1) IS expected, "Neutral midtones at %g", level);
   }
   const auto bright = neutral(2, 1, 0, 1);
   CHECK((std::abs(bright[0] - (1 - 0.04 / 1.4)) < 1e-6) and (bright[0] > bright[1]) and
      (bright[1] > bright[2]) and (bright[2] > 0), "Neutral shoulder and highlight desaturation");
   const transform reinhard(TMO::REINHARD, 0, 4);
   CHECK(reinhard(4, 4, 4, 1)[0] IS 1, "Extended Reinhard white point");
   CHECK(reinhard(1, 1, 1, 1)[0] IS 0.53125f, "Extended Reinhard unit grey");
   CHECK(transform(TMO::REINHARD, 0, 0)(1, 1, 1, 1)[0] IS 0.5f, "Classic Reinhard");
   auto colour = reinhard(0.5f, 0.25f, 0.125f, 1);
   CHECK((colour[0] IS 2 * colour[1]) and (colour[0] IS 4 * colour[2]), "Reinhard preserves colour ratios");
   CHECK(std::abs(transform(TMO::ACES, 0, 4)(1, 0, 0, 1)[0] - 0.803797) < 1e-6, "ACES at unit red");
   const auto red = transform(TMO::AGX, 0, 4)(4, 0, 0, 1);
   CHECK((red[0] > red[1]) and (red[1] > 0) and (red[2] > 0), "AgX inset and outset on bright red");
   for (int i = 0; i < 256; ++i) CHECK(encode(filter_linear_lut()[i]) IS i, "sRGB code %d", i);
   return true;
}

// Feed radiance greater than one through the real planner.  A byte conversion before exposure would
// turn 3.0 into 1.0 and change the red sample from 0.75 to 0.25.

bool test_hdr_input(kt::Log &Log)
{
   using namespace lookup_tests;
   auto test_class = register_test_class();
   CHECK(test_class.ok(), "Register a radiance source");
   lookup_scene scene;
   CHECK(scene.ready(), "Create tone map scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto filter = scene.Filter;
   CHECK(filter->setPrecision(VFP::HDR) IS ERR::Okay, "Request HDR");
   auto source = extLookupTestFX::create::local(scene.owner());
   CHECK(source, "Create HDR producer");
   source->DrawRoutine = [](extLookupTestFX *Self) {
      filter_surface_view view;
      float *data;
      if (auto error = get_hdr_target(Self, view, data); error != ERR::Okay) return error;
      for (int i = 0; i < view.Width * view.Height; ++i) write_hdr_pixel(data + i * 4, 3, 0.5f, -1, 0.375f);
      return ERR::Okay;
   };
   auto fx = objToneMapFX::create::local(scene.owner());
   CHECK(fx and (fx->setOperator(TMO::CLAMP) IS ERR::Okay) and (fx->setExposure(-2) IS ERR::Okay), "Set fields");
   std::array<float, SIZE * SIZE * 4> samples;
   for (double scale : { 1.0, 2.0 }) {
      CHECK(source->setResolutionScale(scale) IS ERR::Okay, "Scale source");
      CHECK(fx->setOutputMode(FOM::HDR) IS ERR::Okay, "Request linear output");
      CHECK(filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay, "Evaluate linear tone map");
      CHECK((samples[0] IS 0.75f) and (samples[1] IS 0.125f) and (samples[2] IS 0) and (samples[3] IS 0.375f),
         "Tone mapping must read unclipped radiance and preserve coverage");
      CHECK(fx->setOutputMode(FOM::IMAGE) IS ERR::Okay, "Request sRGB output");
      CHECK(filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay, "Evaluate image tone map");
      CHECK((std::abs(samples[0] * 255 - 225) < 1e-4) and (std::abs(samples[1] * 255 - 99) < 1e-4) and
         (samples[2] IS 0) and (std::abs(samples[3] * 255 - 96) < 1e-4), "Image mode writes straight sRGB");
   }
   return true;
}

} // namespace

#undef CHECK

void filter_tonemap_unit_tests(int &Passed, int &Total)
{
   kt::Log log("ToneMapTests");
   for (auto test : { test_ramps, test_reference_values, test_hdr_input }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}
