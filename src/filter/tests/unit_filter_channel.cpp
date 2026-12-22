/*********************************************************************************************************************

Unit tests for ChannelFX colour conversions and the filter planner contracts used by ChannelFX.
Included by classes/filter_channel.cpp and run through MODTest() with the option "filter:channel".

*********************************************************************************************************************/

#include "channel_colour.h"

#include "unit_filter_check.h"

namespace channel_tests {

using namespace channel_colour;

using forward = triplet (*)(uint8_t, uint8_t, uint8_t);
using inverse = bool (*)(triplet, CGM, triplet &);

static constexpr std::pair<forward, inverse> glTransforms[] = {
   { from_hsl, to_hsl }, { from_hsv, to_hsv }, { from_lab, to_lab }, { from_hsy, to_hsy }
};

bool near(const triplet &Actual, const triplet &Expected, double Tolerance = 1e-12)
{
   for (size_t i = 0; i < Actual.size(); i++) {
      if (not (std::abs(Actual[i] - Expected[i]) <= Tolerance)) return false;
   }
   return true;
}

bool same_bytes(const triplet &RGB, int R, int G, int B)
{
   return (std::lround(RGB[0] * 255.0) IS R) and (std::lround(RGB[1] * 255.0) IS G) and
      (std::lround(RGB[2] * 255.0) IS B);
}

//********************************************************************************************************************

bool test_transfer(kt::Log &Log)
{
   CHECK(srgb_to_linear(0.04045) IS (0.04045 / 12.92), "sRGB decode must use the linear branch at the threshold");
   CHECK(linear_to_srgb(0.0031308) IS (0.0031308 * 12.92), "sRGB encode must use the linear branch at the threshold");
   CHECK(std::abs(srgb_to_linear(0.5) - 0.214041140482233) < 1e-15, "sRGB decode at 0.5");
   CHECK(std::abs(linear_to_srgb(0.5) - 0.735356983052449) < 1e-15, "sRGB encode at 0.5");

   for (int i = 0; i < 256; i++) {
      CHECK(glSRGBDecode[i] IS srgb_to_linear(i / 255.0), "Decode LUT entry %d", i);
      CHECK(std::lround(255.0 * linear_to_srgb(glSRGBDecode[i])) IS i, "Transfer round trip for byte %d", i);
   }
   return true;
}

bool test_reference_colours(kt::Log &Log)
{
   const struct {
      uint8_t R, G, B;
      double Hue;
      triplet Lab;
   } cases[] = {
      { 255, 0, 0, 0.0, { 53.237115595, 80.090113523, 67.203263512 } },
      { 0, 255, 0, 120.0, { 87.735519110, -86.181596890, 83.186620274 } },
      { 0, 0, 255, 240.0, { 32.300872904, 79.195270307, -107.855465540 } },
      { 0, 255, 255, 180.0, { 91.114752317, -48.078888387, -14.128985262 } },
      { 255, 0, 255, 300.0, { 60.322731355, 98.237443813, -60.828910231 } },
      { 255, 255, 0, 60.0, { 97.138559342, -21.559970815, 94.483840016 } },
      { 0, 0, 0, 0.0, { 0.0, 0.0, 0.0 } },
      { 255, 255, 255, 0.0, { 100.0, 0.0, 0.0 } },
      { 128, 128, 128, 0.0, { 53.585013452, 0.0, 0.0 } }
   };

   for (const auto &[r, g, b, hue, lab] : cases) {
      const bool grey = (r IS g) and (g IS b);
      const double saturation = grey ? 0.0 : 1.0;
      const triplet encoded = { r / 255.0, g / 255.0, b / 255.0 };
      constexpr double MID_GREY_LINEAR = 0.215860500113899;
      const triplet linear = (r IS 128) ? triplet{ MID_GREY_LINEAR, MID_GREY_LINEAR, MID_GREY_LINEAR } : encoded;
      const triplet hsl = { hue, saturation, grey ? encoded[0] : 0.5 };
      const triplet hsv = { hue, saturation, grey ? encoded[0] : 1.0 };
      CHECK(from_rgb(r, g, b, false) IS encoded, "Encoded RGB reference for %d,%d,%d", r, g, b);
      CHECK(near(from_rgb(r, g, b, true), linear), "Linear RGB reference for %d,%d,%d", r, g, b);
      const double y = (0.299 * r + 0.587 * g + 0.114 * b) / 255.0;
      CHECK(near(from_hsy(r, g, b), { hue, saturation, y }), "HSY reference for %d,%d,%d", r, g, b);
      CHECK(from_hsl(r, g, b) IS hsl, "HSL reference for %d,%d,%d", r, g, b);
      CHECK(from_hsv(r, g, b) IS hsv, "HSV reference for %d,%d,%d", r, g, b);
      CHECK(near(from_lab(r, g, b), lab, 1e-8), "Lab reference for %d,%d,%d", r, g, b);

      triplet rgb;
      CHECK(to_rgb(encoded, false, CGM::ERROR, rgb) and (rgb IS encoded), "Inverse encoded RGB");
      CHECK(to_rgb(linear, true, CGM::ERROR, rgb) and near(rgb, encoded), "Inverse linear RGB");
      CHECK(to_hsl(hsl, CGM::ERROR, rgb) and (rgb IS encoded), "Inverse HSL reference");
      CHECK(to_hsv(hsv, CGM::ERROR, rgb) and (rgb IS encoded), "Inverse HSV reference");
      CHECK(to_lab(lab, CGM::ERROR, rgb) and near(rgb, encoded, 1e-8), "Inverse Lab reference");
   }

   CHECK(from_lab(0, 0, 0) IS cases[6].Lab, "Lab black must be exact");
   CHECK(from_lab(255, 255, 255) IS cases[7].Lab, "Lab white must be exact");
   for (int i = 0; i < 256; i++) {
      const triplet neutral = { 0.0, 0.0, i / 255.0 };
      CHECK(from_hsy(i, i, i) IS neutral, "HSY grey %d must be achromatic", i);
      const double y = i / 255.0;
      CHECK(near(hsy_set_luma(0.4, 0.4, 0.4, y), { y, y, y }), "Neutral luma shift");
      const auto [r, g, b] = hsy_set_luma(1, 0, 0, y);
      CHECK((r >= g) and (g IS b) and (r <= 1.0) and (g >= 0.0), "Red hue and gamut at %g", y);
      CHECK(std::abs(hsy_luma(r, g, b) - y) < 1e-12, "Target red luma %g", y);
      const auto shifted = hsy_set_luma(0.6, 0.4, 0.3, y);
      const auto hsy = encoded_hsy(shifted);
      if ((i > 0) and (i < 255)) CHECK(std::abs(hsy[0] - 20.0) < 1e-10, "Preserve hue under clipping");
      CHECK(from_hsl(i, i, i) IS neutral, "HSL grey %d must be achromatic", i);
      CHECK(from_hsv(i, i, i) IS neutral, "HSV grey %d must be achromatic", i);
      const auto lab = from_lab(i, i, i);
      CHECK((lab[1] IS 0.0) and (lab[2] IS 0.0), "Lab grey %d must be exactly neutral", i);
   }
   return true;
}

//********************************************************************************************************************
// Cover the whole RGB cube, including every sample on its faces and edges.  Narrow each component to float
// and widen it again, as the scalar filter surfaces do.  ERROR and CLIP share the conversion for valid inputs.
// Use the stricter mode here and exercise their different handling of invalid components in test_gamut().

bool test_round_trip(kt::Log &Log)
{
   constexpr CSTRING MODEL_NAMES[] = { "HSL", "HSV", "Lab", "HSY" };
   for (size_t model = 0; model < std::size(glTransforms); model++) {
      const auto [convert, invert] = glTransforms[model];
      for (int r = 0; r < 256; r++) {
         for (int g = 0; g < 256; g++) {
            for (int b = 0; b < 256; b++) {
               auto components = convert(r, g, b);
               for (auto &value : components) value = float(value);
               triplet rgb;
               CHECK(invert(components, CGM::ERROR, rgb) and same_bytes(rgb, r, g, b),
                  "%s float round trip failed at RGB %d,%d,%d", MODEL_NAMES[model], r, g, b);
            }
         }
      }
   }
   return true;
}

bool test_hue_wrap(kt::Log &Log)
{
   constexpr std::pair<double, double> cases[] = {
      { -30.0, 330.0 }, { 360.0, 0.0 }, { 750.0, 30.0 }, { -720.0, 0.0 }, { -0.0, 0.0 },
      { 360.0 * 0x1p40 + 30.0, 30.0 }, { -360.0 * 0x1p40, 0.0 },
      { 360.0 * 0x1p900, 0.0 }, { -0x1p-100, 0.0 }
   };
   for (auto [angle, expected] : cases) {
      const auto hue = wrap_hue(angle);
      CHECK((hue IS expected) and (not std::signbit(hue)), "Hue wrap for %g should yield %g", angle, expected);
      for (auto convert : { to_hsl, to_hsv, to_hsy }) {
         triplet wrapped, reference;
         CHECK(convert({ angle, 1.0, 0.5 }, CGM::ERROR, wrapped) and
            convert({ expected, 1.0, 0.5 }, CGM::ERROR, reference) and (wrapped IS reference),
            "Wrapped hue %g should render like %g", angle, expected);
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_gamut(kt::Log &Log)
{
   const inverse rgb = +[](triplet Components, CGM Mode, triplet &RGB) {
      return to_rgb(Components, false, Mode, RGB);
   };
   const inverse linear_rgb = +[](triplet Components, CGM Mode, triplet &RGB) {
      return to_rgb(Components, true, Mode, RGB);
   };
   const struct {
      inverse Convert;
      triplet Components, Expected;
   } cases[] = {
      { rgb, { -0.01, 1.01, 0.5 }, { 0.0, 1.0, 0.5 } },
      { linear_rgb, { -0.01, 1.01, 0.5 }, { 0.0, 1.0, 0.735356983052449 } },
      { to_hsl, { 30.0, -0.01, 0.5 }, { 0.5, 0.5, 0.5 } },
      { to_hsl, { 30.0, 1.01, 0.5 }, { 1.0, 0.5, 0.0 } },
      { to_hsl, { 30.0, 0.5, 1.01 }, { 1.0, 1.0, 1.0 } },
      { to_hsv, { 30.0, -0.01, 0.5 }, { 0.5, 0.5, 0.5 } },
      { to_hsv, { 30.0, 1.01, 1.0 }, { 1.0, 0.5, 0.0 } },
      { to_hsv, { 30.0, 0.5, -0.01 }, { 0.0, 0.0, 0.0 } },
      { to_hsy, { 0.0, 1.01, 0.299 }, { 1.0, 0.0, 0.0 } },
      { to_hsy, { 30.0, -0.01, 0.5 }, { 0.5, 0.5, 0.5 } },
      { to_hsy, { 30.0, 0.5, 1.01 }, { 1.0, 1.0, 1.0 } },
      { to_hsy, { 30.0, 0.5, -0.01 }, { 0.0, 0.0, 0.0 } },
      { to_lab, { 50.0, 120.0, 120.0 }, { 1.0, 0.0, 0.0 } },
      { to_lab, { 0.0, 20.0, 0.0 }, { 0.132481578012050, 0.0, 0.003509069178677 } },
      { to_lab, { -1.0, 0.0, 0.0 }, { 0.0, 0.0, 0.0 } },
      { to_lab, { 101.0, 0.0, 0.0 }, { 1.0, 1.0, 1.0 } }
   };
   for (const auto &[convert, components, expected] : cases) {
      triplet output = { -1.0, -1.0, -1.0 };
      CHECK(not convert(components, CGM::ERROR, output), "ERROR mode should reject out-of-gamut components");
      CHECK(output[0] IS -1.0, "A failed conversion should leave output untouched");
      CHECK(convert(components, CGM::CLIP, output) and near(output, expected),
         "CLIP for %g,%g,%g gave %.15g,%.15g,%.15g", components[0], components[1], components[2],
         output[0], output[1], output[2]);
   }

   triplet output;
   CHECK(rgb({ -GAMUT_EPSILON, 1.0 + GAMUT_EPSILON, 0.5 }, CGM::ERROR, output) and
      near(output, { 0.0, 1.0, 0.5 }), "ERROR mode should accept and clamp both tolerance boundaries");
   CHECK(not rgb({ -2.0 * GAMUT_EPSILON, 0.0, 0.0 }, CGM::ERROR, output), "Reject below the tolerance");
   CHECK(not rgb({ 0.0, 1.0 + 2.0 * GAMUT_EPSILON, 0.0 }, CGM::ERROR, output), "Reject above the tolerance");

   constexpr double INF = std::numeric_limits<double>::infinity();
   constexpr double NAN_VALUE = std::numeric_limits<double>::quiet_NaN();
   const std::pair<inverse, triplet> nonfinite_cases[] = {
      { rgb, { 0.25, 0.5, 0.75 } }, { linear_rgb, { 0.25, 0.5, 0.75 } },
      { to_hsy, { 120.0, 0.75, 0.5 } },
      { to_hsl, { 120.0, 0.75, 0.5 } }, { to_hsv, { 120.0, 0.75, 0.5 } }, { to_lab, { 50.0, 20.0, -30.0 } }
   };
   for (const auto &[convert, components] : nonfinite_cases) {
      for (size_t i = 0; i < components.size(); i++) {
         auto substituted = components;
         substituted[i] = 0.0;
         triplet expected;
         CHECK(convert(substituted, CGM::CLIP, expected), "Convert with zero as the reference");
         for (auto nonfinite : { NAN_VALUE, INF, -INF }) {
            auto invalid = components;
            invalid[i] = nonfinite;
            CHECK(not convert(invalid, CGM::ERROR, output), "Reject non-finite component %zu", i);
            CHECK(convert(invalid, CGM::CLIP, output) and (output IS expected),
               "Substitute zero for non-finite component %zu", i);
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Exercise the input and output contracts through the registered effect classes.

bool test_normal_channels(kt::Log &Log)
{
   using namespace lookup_tests;
   lookup_scene scene;
   CHECK(scene.ready(), "Create normal map fixture");
   scene.Scene->setCompliance(VSC::NONE);
   auto filter = scene.Filter;
   CHECK(filter->setColourSpace(VCS::LINEAR_RGB) IS ERR::Okay, "Use linear RGB");
   auto pack = objChannelFX::create::local(scene.owner());
   CHECK(pack and (pack->setOperation(CHO::ASSEMBLE) IS ERR::Okay) and
      (pack->setColourModel(CHM::NORMAL) IS ERR::Okay) and (pack->setFirstValue(-1) IS ERR::Okay) and
      (pack->setThirdValue(1) IS ERR::Okay) and (pack->setAlphaValue(0.5) IS ERR::Okay), "Pack signed XYZ");

   auto replace = objChannelFX::create::local(scene.owner());
   CHECK(replace and (replace->setOperation(CHO::REPLACE) IS ERR::Okay) and
      (replace->setColourModel(CHM::NORMAL) IS ERR::Okay) and (replace->setChannel(CHC::SECOND) IS ERR::Okay) and
      (replace->setFirstValue(-0.5) IS ERR::Okay), "Replace Y");
   for (auto precision : { VFP::SDR, VFP::HDR }) {
      CHECK(filter->setPrecision(precision) IS ERR::Okay, "Set precision");
      filter_plan plan;
      CHECK(prepare_filter_plan(filter, plan) IS ERR::Okay, "Plan normal map");
      for (const auto &step : plan.Steps) {
         CHECK((step.Format IS filter_surface_format::RGBA8) and step.Operation.NormalMap,
            "Both normal operations must produce byte data");
      }
      CHECK(filter->renderTo(scene.Bitmap.get(), nullptr) IS ERR::Okay, "Draw signed bytes");
      const auto p = scene.Bitmap->Data;
      const auto f = scene.Bitmap->ColourFormat;
      CHECK((p[f->RedPos >> 3] IS 1) and (p[f->GreenPos >> 3] IS 65) and
         (p[f->BluePos >> 3] IS 255) and (p[f->AlphaPos >> 3] IS 128), "Replace only Y and retain coverage");
   }

   auto extract = objChannelFX::create::local(scene.owner());
   CHECK(extract and (extract->setChannel(CHC::SECOND) IS ERR::Okay), "Select the green channel");
   std::array<float, SIZE * SIZE> samples;
   auto evaluate = [&] { return filter->evaluate(SIZE, SIZE, nullptr, samples); };
   CHECK((evaluate() IS ERR::Okay) and (samples[0] IS 65 / 255.0f), "RGB reads the stored normal byte");
   CHECK((extract->setColourModel(CHM::NORMAL) IS ERR::Okay) and (evaluate() IS ERR::Okay) and
      (samples[0] IS -63 / 127.0f), "NORMAL decodes signed Y");
   CHECK((replace->setFirstValue(-2) IS ERR::Okay) and (evaluate() IS ERR::Okay) and (samples[0] IS -1),
      "Clip out-of-range signed samples");
   CHECK((replace->setGamutMode(CGM::ERROR) IS ERR::Okay) and (evaluate() IS ERR::OutOfRange),
      "Reject out-of-range signed samples in strict mode");
   const auto revision = filter->GraphRevision.load();
   CHECK((pack->setColourModel(CHM::RGB) IS ERR::Okay) and (filter->GraphRevision != revision),
      "Changing a normal output to colour must invalidate the plan");
   return true;
}

//********************************************************************************************************************
// Opposing X normals cancel at half resolution.  The same bitmap also supplies an ordinary colour channel.

bool test_normal_resampling(kt::Log &Log)
{
   using namespace lookup_tests;
   lookup_scene scene;
   CHECK(scene.ready(), "Create normal resampling fixture");
   scene.Scene->setCompliance(VSC::NONE);
   const auto bitmap = scene.Bitmap.get();
   const auto offsets = channel_offsets(*bitmap);
   for (int y = 0; y < SIZE; ++y) {
      auto pixel = bitmap->Data + y * bitmap->LineWidth;
      for (int x = 0; x < SIZE; ++x, pixel += 4) {
         pixel[offsets[0]] = (x & 1) ? 255 : 1;
         pixel[offsets[1]] = pixel[offsets[2]] = 128;
         pixel[offsets[3]] = 255;
      }
   }

   auto source = objImageFX::create::local(scene.owner());
   auto channel = objChannelFX::create::local(scene.owner());
   CHECK(source and channel and (source->setBitmap(bitmap) IS ERR::Okay) and
      (channel->setColourModel(CHM::NORMAL) IS ERR::Okay) and (channel->setResolutionScale(0.5) IS ERR::Okay),
      "Read untagged normal bytes at half resolution");

   std::array<float, SIZE * SIZE> field;
   for (auto precision : { VFP::SDR, VFP::HDR }) {
      CHECK(scene.Filter->setPrecision(precision) IS ERR::Okay, "Set precision");
      for (auto space : { VCS::SRGB, VCS::LINEAR_RGB }) {
         CHECK((channel->setColourSpace(space) IS ERR::Okay) and
            (scene.Filter->evaluate(SIZE, SIZE, nullptr, field) IS ERR::Okay) and (field[0] IS 0),
            "Signed X must cancel in colour space %d at precision %d", int(space), int(precision));
      }
   }

   CHECK((channel->setOperation(CHO::REPLACE) IS ERR::Okay) and (channel->setChannel(CHC::ALPHA) IS ERR::Okay) and
      (channel->setFirst(source) IS ERR::Okay) and (channel->setFirstChannel(MCH::BLUE) IS ERR::Okay),
      "Replace alpha with the original blue channel");
   std::array<float, SIZE * SIZE * 4> pixels;
   CHECK((scene.Filter->evaluate(SIZE, SIZE, nullptr, pixels) IS ERR::Okay) and
      (std::lround(pixels[0] * 255) IS 128) and (pixels[2] IS 1) and (std::lround(pixels[3] * 255) IS 128),
      "Resample the base as normals and the alpha source as colour");
   return true;
}

//********************************************************************************************************************

bool test_planner(kt::Log &Log)
{
   lookup_tests::lookup_scene scene;
   CHECK(scene.ready(), "Create a filter fixture");
   const auto channel = extChannelFX::create::local(scene.owner(), kt::FieldValue("SourceType", int(VSF::GRAPHIC)));
   CHECK(channel, "Create ChannelFX");

   filter_plan scalar_final;
   CHECK((prepare_filter_plan(scene.Filter, scalar_final) IS ERR::NoSupport) and scalar_final.Final and
      (scalar_final.Final->Format IS filter_surface_format::SCALAR_F32),
      "Scene composition must reject a final ChannelFX extraction");

   const auto edge = objEdgeFX::create::local(scene.owner(), kt::FieldValue("SourceType", int(VSF::GRAPHIC)));
   CHECK(edge, "Create an independent scalar producer");
   const auto assemble = extChannelFX::create::local(scene.owner(), kt::FieldValue("Operation", int(CHO::ASSEMBLE)));
   CHECK(assemble, "Create a ChannelFX assembler");
   CHECK(FILTEREFFECT_SET_Input(assemble, (extFilterEffect *)edge) IS ERR::Okay, "Assign the preceding effect to the inherited Input");

   filter_plan generator;
   CHECK((prepare_filter_plan(scene.Filter, generator) IS ERR::Okay) and (generator.Steps[1].Consumers IS 0) and
      (generator.Final->Inputs.size() IS CHANNEL_SLOT_COUNT) and
      (generator.Final->Inputs.front().Role IS filter_input_role::NAMED),
      "ASSEMBLE must ignore its inherited Input even when it references the previous effect");

   CHECK(CHANNELFX_SET_Reference<CHANNEL_SECOND>(assemble, edge) IS ERR::Okay,
      "The named slot must accept a scalar producer");
   CHECK(edge->setOutputMode(EOM::GRADIENT) IS ERR::Okay, "Change the bound producer to VECTOR_F32");
   CHECK(CHANNELFX_SET_Reference<CHANNEL_SECOND>(assemble, edge) IS ERR::NoSupport,
      "A named scalar slot must reject VECTOR_F32 assignments");

   filter_plan active;
   CHECK(prepare_filter_plan(scene.Filter, active) IS ERR::NoSupport,
      "Planning must reject a bound producer that became VECTOR_F32");
   CHECK(FILTEREFFECT_SET_SourceType(assemble, VSF::GRAPHIC) IS ERR::Okay, "Supply an image for REPLACE");
   CHECK(CHANNELFX_SET_Operation(assemble, CHO::REPLACE) IS ERR::Okay, "Deactivate the second slot");

   filter_plan inactive;
   CHECK((prepare_filter_plan(scene.Filter, inactive) IS ERR::Okay) and (inactive.Steps[1].Consumers IS 0) and
      (inactive.Final->Inputs[1 + CHANNEL_SECOND].Source IS VSF::NONE),
      "REPLACE must skip the inactive slot's incompatible binding");
   return true;
}

#undef CHECK

} // namespace channel_tests

//********************************************************************************************************************

void filter_channel_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterChannelTests");
   log.branch("Running filter channel unit tests...");

   using namespace channel_tests;
   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "transfer", test_transfer },
      { "reference_colours", test_reference_colours },
      { "round_trip", test_round_trip },
      { "hue_wrap", test_hue_wrap },
      { "gamut", test_gamut },
      { "normal_channels", test_normal_channels },
      { "normal_resampling", test_normal_resampling },
      { "planner", test_planner }
   };

   int passed = 0;
   for (const auto &[name, test] : tests) {
      if (test(log)) passed++;
      else log.error("Test '%s' failed.", name);
   }

   Passed += passed;
   Total += std::size(tests);
   log.msg("Passed %d of %zu filter channel tests.", passed, std::size(tests));
}
