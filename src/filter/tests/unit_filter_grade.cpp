// Unit tests for the pointwise GradeFX kernels.

#include "colour_grade.h"
#include "unit_filter_check.h"

namespace grade_tests {

using namespace colour_grade;

static bool test_tonal(kt::Log &Log)
{
   params p;
   p.BlackPoint = -1.0;
   p.WhitePoint = 1.0;
   p.Gamma = 2.0;
   p.OutputBlack = 1.0;
   p.OutputWhite = 0.0;
   CHECK(grade_scalar(-0.5f, p) IS 0.5f, "Normalise, apply gamma, then invert");
   CHECK(grade_scalar(-2.0f, p) IS 1.0f, "Clamp before gamma");
   p.WhitePoint = -2.0;
   CHECK(grade_scalar(-1.0f, p) IS 1.0f and grade_scalar(0.0f, p) IS 0.0f, "Crossed endpoints");
   p = {};
   p.Contrast = 1.0;
   p.Brightness = 0.25;
   CHECK(grade_scalar(-1.0f, p) IS -2.25f, "Unbounded scalar contrast and brightness");
   CHECK(std::isnan(grade_scalar(INVALID_FILTER_SAMPLE, p)), "Preserve invalid samples");
   p.Contrast = -1.0;
   CHECK(eval_tonal(0.1, p, true) IS 0.75, "Apply brightness after contrast");
   return true;
}

static bool test_colour(kt::Log &Log)
{
   params p;
   p.Hue = 120.0;
   p.Lightness = 0.5;
   CHECK((grade_rgb(1, 0, 0, p, true) IS triplet{ 0.5, 1.0, 0.5 }), "Rotate red then lighten");
   p.Lightness = 0.0;
   p.ColourModel = GCM::HSY;
   auto rgb = grade_rgb(1, 0, 0, p, false);
   CHECK(std::abs(rgb[1] * 0.587 - 0.299) < 1e-12, "Rotate at constant luma");
   p.Saturation = -1.0;
   CHECK((grade_rgb(1, 0, 0, p, false) IS triplet{ 0.299, 0.299, 0.299 }), "HSY desaturation");
   p.Saturation = 3.0;
   for (auto model : { GCM::HSL, GCM::HSY }) {
      p.ColourModel = model;
      CHECK((grade_rgb(0.4, 0.4, 0.4, p, true) IS triplet{ 0.4, 0.4, 0.4 }), "Neutral saturation boost");
   }
   p = {};
   p.Brightness = 0.25;
   CHECK(grade_rgb(1, 0, 0, p, false)[1] IS 0.25, "Per-channel sRGB");
   CHECK(grade_rgb(1, 0, 0, p, true)[1] > 0.5, "Per-channel linear RGB");
   p.PreserveColour = PCM::LUMINANCE;
   CHECK((grade_rgb(1, 0, 0, p, false) IS triplet{ 1, 0, 0 }), "Ratio gain caps at peak red");
   p.PreserveColour = PCM::HSY;
   rgb = grade_rgb(1, 0, 0, p, true);
   CHECK(std::abs(channel_colour::hsy_luma(rgb[0], rgb[1], rgb[2]) - 0.549) < 1e-12, "Lift saturated red");
   return true;
}

static bool test_lut(kt::Log &Log)
{
   const params p { .Brightness = -0.05, .Contrast = 0.4, .Gamma = 1.3, .BlackPoint = 0.1, .WhitePoint = 0.95 };
   for (bool linear : { false, true }) {
      std::array<uint8_t, 256> lut;
      build_tonal_lut(p, linear, lut);
      for (int i = 0; i < 256; i++) {
         const auto rgb = grade_rgb(i / 255.0, 0, 0, p, linear);
         CHECK(lut[i] IS quantise(rgb[0]), "LUT mismatch at %d", i);
      }
   }
   return true;
}

#undef CHECK

} // namespace grade_tests

//********************************************************************************************************************

void filter_grade_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterGradeTests");
   using namespace grade_tests;
   for (auto test : { test_tonal, test_colour, test_lut }) {
      Total++;
      if (test(log)) Passed++;
   }
}
