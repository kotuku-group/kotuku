/*********************************************************************************************************************

Unit tests for WeaveFX math core (weave_pattern.h), included by classes/filter_weave.cpp and run through MODTest()
with the option "filter:weave".

*********************************************************************************************************************/

#include "unit_filter_check.h"

namespace weave_tests {

//********************************************************************************************************************

bool test_lift_patterns(kt::Log &Log)
{
   struct draft {
      WVP Pattern;
      int Width, Height;
      std::string_view Cells;
   };
   constexpr draft patterns[] = {
      { WVP::PLAIN, 2, 2, "10" "01" },
      { WVP::TWILL, 4, 4, "1100" "0110" "0011" "1001" },
      { WVP::HERRINGBONE, 8, 4, "11001100" "01101001" "00110011" "10010110" },
      { WVP::SATIN, 5, 5, "01111" "11011" "11110" "10111" "11101" },
      { WVP::BASKET, 4, 4, "1100" "1100" "0011" "0011" }
   };

   for (const auto &draft : patterns) {
      weave_pattern pattern;
      CHECK(resolve_weave_pattern(draft.Pattern, 0, 0, 0, 4, pattern) IS ERR::Okay,
         "Default pattern %d is invalid", int(draft.Pattern));
      CHECK((pattern.RepeatX IS draft.Width) and (pattern.RepeatY IS draft.Height),
         "Unexpected natural repeat for pattern %d", int(draft.Pattern));
      for (int j = 0; j < draft.Height; j++) {
         for (int i = 0; i < draft.Width; i++) {
            const bool over = draft.Cells[j * draft.Width + i] IS '1';
            CHECK(pattern.warp_over(i, j) IS over,
               "Unexpected lift for pattern %d at (%d, %d)", int(draft.Pattern), i, j);
            CHECK(pattern.warp_over(i - draft.Width, j - draft.Height) IS over,
               "Negative lift does not wrap for pattern %d at (%d, %d)", int(draft.Pattern), i, j);
         }
      }
   }

   weave_pattern pattern;
   CHECK(resolve_weave_pattern(WVP::TWILL, 3, 1, -2, 4, pattern) IS ERR::Okay, "3/1 twill failed");
   CHECK((pattern.RepeatX IS 4) and (pattern.RepeatY IS 2), "Twill repeat must account for the step");
   CHECK(not pattern.warp_over(1, 1), "Negative twill step was ignored");
   return true;
}

//********************************************************************************************************************

bool test_satin_harnesses(kt::Log &Log)
{
   weave_pattern pattern;
   CHECK(resolve_weave_pattern(WVP::SATIN, 3, 0, 0, 4, pattern) IS ERR::Okay, "Broken satin failed");
   constexpr int tie_down[] = { 3, 1, 0, 2 };
   for (int j = 0; j < 4; j++) {
      for (int i = 0; i < 4; i++) {
         CHECK(pattern.warp_over(i, j) IS (i != tie_down[j]), "Wrong broken satin lift at (%d, %d)", i, j);
      }
   }

   CHECK(resolve_weave_pattern(WVP::SATIN, 6, 0, 0, 4, pattern) IS ERR::Okay, "Seven-harness satin failed");
   CHECK((pattern.Step IS 2) and (pattern.RepeatX IS 7), "Expected the first valid satin move");
   CHECK(resolve_weave_pattern(WVP::SATIN, 4, 0, -2, 4, pattern) IS ERR::Okay, "Negative satin move failed");
   CHECK(not pattern.warp_over(3, 1), "Negative satin move was ignored");
   CHECK(resolve_weave_pattern(WVP::SATIN, 2, 0, 0, 4, pattern) IS ERR::InvalidValue, "Short satin");
   CHECK(resolve_weave_pattern(WVP::SATIN, 5, 0, 0, 4, pattern) IS ERR::InvalidValue, "Six-harness satin");
   CHECK(resolve_weave_pattern(WVP::SATIN, 7, 0, 2, 4, pattern) IS ERR::InvalidValue, "Non-coprime move");
   CHECK(resolve_weave_pattern(WVP::SATIN, 4, 0, 1, 4, pattern) IS ERR::InvalidValue, "Adjacent move");
   return true;
}

//********************************************************************************************************************

bool test_crimp(kt::Log &Log)
{
   const weave_pattern plain;
   weave_pattern basket;
   CHECK(resolve_weave_pattern(WVP::BASKET, 0, 0, 0, 4, basket) IS ERR::Okay, "Basket failed");
   CHECK(weave_crimp(plain, 0, 0.5, true) IS 1.0, "Warp must crest at an over crossing");
   CHECK(weave_crimp(plain, 0, 0.5, false) IS 0.0, "Weft must dip at a warp-over crossing");
   CHECK(std::abs(weave_crimp(plain, 0, 1.0, true) - 0.5) < 1e-14, "Wrong midpoint elevation");
   CHECK(weave_crimp(basket, 0, 1.0, true) IS 1.0, "A multi-thread float must stay flat");

   constexpr double h = 1e-7;
   for (const auto &pattern : { plain, basket }) {
      for (bool warp : { true, false }) {
         for (double c : { -1.5, -0.5, 0.5, 1.5, 2.5 }) {
            const double centre = weave_crimp(pattern, 0, c, warp);
            const double left = (centre - weave_crimp(pattern, 0, c - h, warp)) / h;
            const double right = (weave_crimp(pattern, 0, c + h, warp) - centre) / h;
            CHECK((std::abs(left) < 1e-6) and (std::abs(right) < 1e-6), "Crimp crease at %g", c);
         }
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_yarn_compositing(kt::Log &Log)
{
   const weave_pattern pattern;
   const weave_geometry geometry { 0.5, 0.5, 0.125, 0.125, FLP::FLAT, 0.5 };
   auto sample = sample_weave(pattern, geometry, 0.0, 0.0);
   CHECK((sample.Warp.Coverage IS 0.0) and (sample.Weft.Coverage IS 0.0), "Open pore must have no yarns");
   CHECK(weave_height(sample, 1.0, -0.25, 0.0, 0) IS -0.25, "Open pore must produce GapHeight");

   sample = sample_weave(pattern, geometry, 0.25, 0.5);
   CHECK((sample.Warp.Coverage IS 0.5) and (sample.Weft.Coverage IS 1.0), "Expected a half-covered warp edge");
   CHECK(std::abs(weave_height(sample, 1.0, 0.0, 0.0, 0) - 0.7866116523516816) < 1e-14,
      "Wrong crossing height blend");

   const weave_base_colour warp({ 1.0f, 0.0f, 0.0f, 0.5f }), weft({ 0.0f, 0.0f, 1.0f, 1.0f });
   const weave_colour_params colour_params {};
   const auto pixel = weave_colour(sample, warp, weft, {}, colour_params);
   CHECK((pixel.R IS 0.25) and (pixel.G IS 0.0) and (pixel.B IS 0.75) and (pixel.A IS 1.0),
      "Yarn colour must composite with coverage and alpha");

   const weave_geometry full { 1.0, 1.0, 0.125, 0.125, FLP::FLAT, 0.0 };
   sample = sample_weave(pattern, full, 0.0, 0.0);
   CHECK((sample.Warp.Coverage IS 1.0) and (sample.Weft.Coverage IS 1.0), "Full widths must have no seams");
   CHECK(weave_height(sample, 1.0, 0.0, 0.0, 0) IS 1.0, "Flat coplanar yarns must reach PeakHeight");
   return true;
}

//********************************************************************************************************************

bool test_yarn_variation(kt::Log &Log)
{
   const weave_pattern pattern;
   const weave_geometry geometry { 1.0, 0.0, 0.125, 0.125, FLP::FLAT, 0.0 };
   const weave_base_colour warp({ 0.9f, 0.3f, 0.1f, 1.0f }), weft({ 0.1f, 0.3f, 0.9f, 1.0f });
   weave_colour_params params { 0.0, 90.0, 0.4, 0.3, 12, true };
   const auto a = sample_weave(pattern, geometry, -1.5, 0.5);
   const auto b = sample_weave(pattern, geometry, -1.5, 2.5);
   const auto ca = weave_colour(a, warp, weft, {}, params);
   const auto cb = weave_colour(b, warp, weft, {}, params);
   CHECK((ca.R IS cb.R) and (ca.G IS cb.G) and (ca.B IS cb.B), "Colour variation must follow yarn identity");
   CHECK(filter_oklch::in_gamut({ ca.R, ca.G, ca.B }), "Yarn jitter must stay within the gamut");
   params.Seed++;
   const auto other = weave_colour(a, warp, weft, {}, params);
   CHECK((ca.R != other.R) or (ca.G != other.G) or (ca.B != other.B), "Colour jitter must respond to Seed");
   CHECK(weave_height(a, 1.0, 0.0, 0.5, 12) IS weave_height(b, 1.0, 0.0, 0.5, 12),
      "Height jitter must follow the yarn");
   CHECK(weave_yarn_key(12, -2, true) != weave_yarn_key(12, -2, false), "Family keys must differ");
   return true;
}

//********************************************************************************************************************

bool test_custom_draft(kt::Log &Log)
{
   weave_draft draft;
   CHECK(parse_weave_draft("  100 / 010\n 001  ", draft) IS ERR::Okay, "Mixed draft separators failed");
   weave_pattern pattern;
   CHECK(resolve_weave_pattern(WVP::CUSTOM, 0, 0, 0, 4, pattern, &draft) IS ERR::Okay, "Custom lift failed");
   CHECK((pattern.RepeatX IS 3) and (pattern.RepeatY IS 3), "Wrong draft dimensions");
   CHECK(pattern.warp_over(-1, -1) and (not pattern.warp_over(-1, 0)), "Negative draft coordinates failed");
   CHECK(pattern.warp_over_fraction() IS 1.0 / 3.0, "Wrong custom warp-over fraction");
   CHECK(valid_weave_period(pattern, 6, 9, -360.0), "Whole repeats must be valid");
   CHECK(not valid_weave_period(pattern, 4, 0, 0.0), "A partial repeat must be rejected");
   CHECK(not valid_weave_period(pattern, 0, 3, 15.0), "A rotated periodic weave must be rejected");

   for (std::string_view invalid : { "", "1//0", "10/1", "2", "/1", "1/", "1,0", "1 / / 0" }) {
      CHECK(parse_weave_draft(invalid, draft) IS ERR::InvalidValue, "Invalid draft accepted: %.*s",
         int(invalid.size()), invalid.data());
      CHECK((draft.Width IS 3) and (draft.Height IS 3), "A failed parse must preserve the previous draft");
   }
   std::string wide(64, '0');
   wide.front() = wide.back() = '1';
   CHECK(parse_weave_draft(wide, draft) IS ERR::Okay, "64-column draft rejected");
   CHECK(draft.Rows[0] IS ((uint64_t(1) << 63) | 1), "Outer draft columns were lost");
   CHECK(parse_weave_draft(wide + '0', draft) IS ERR::InvalidValue, "65-column draft accepted");

   std::string tall = "1";
   for (int j = 1; j < 64; j++) tall += "/0";
   CHECK(parse_weave_draft(tall, draft) IS ERR::Okay, "64-row draft rejected");
   CHECK(parse_weave_draft(tall + "/0", draft) IS ERR::InvalidValue, "65-row draft accepted");
   return true;
}

//********************************************************************************************************************

bool test_periodic_yarn_detail(kt::Log &Log)
{
   const weave_pattern pattern;
   const weave_geometry geometry {
      .WarpWidth = 0.7, .WeftWidth = 0.8, .PixelX = 0.002, .PixelY = 0.003, .Profile = FLP::COSINE,
      .Crimp = 0.5, .PeriodX = 6, .PeriodY = 4, .Seed = 19,
      .Slub = 0.6, .TwistDepth = 0.5, .FibreDepth = 0.5, .FibreScale = 3.7, .TwistPlies = 3
   };
   const auto warp = weave_detail(geometry, 1.31, 2.7, geometry.PeriodY);
   const auto weft = weave_detail(geometry, 1.31, 1.0 / 2.7, geometry.PeriodX);
   const weave_wobble wobble(0.4, 0.38, 0.78, geometry.PeriodX, geometry.PeriodY, geometry.Seed);
   auto evaluate = [&](double X, double Y) {
      const auto point = wobble.displace(X, Y);
      return sample_weave(pattern, geometry, point.X, point.Y, warp, weft);
   };
   int covered = 0;
   for (int i = 0; i < 12; i++) {
      const double x = -2.41 + i * 0.373, y = -1.86 + i * 0.277;
      const auto a = evaluate(x, y);
      const auto b = evaluate(x + geometry.PeriodX, y - geometry.PeriodY);
      CHECK((a.Warp.Index IS b.Warp.Index) and (a.Weft.Index IS b.Weft.Index) and
         (a.WarpOnTop IS b.WarpOnTop), "Periodic yarn identity changed");
      CHECK(std::abs(weave_mask(a) - weave_mask(b)) < 1e-12, "Periodic coverage changed");
      CHECK(weave_id(a, geometry.Seed) IS weave_id(b, geometry.Seed), "Periodic ID changed");
      const auto height = [&](const weave_sample &Sample) {
         return weave_height(Sample, 1.3, -0.2, 0.23, geometry.Seed);
      };
      CHECK(std::abs(height(a) - height(b)) < 1e-11, "Periodic relief changed at (%g,%g)", x, y);
      covered += (weave_mask(a) > 0.0);
   }
   CHECK(covered > 6, "Periodic test must cover yarn interiors");
   return true;
}

//********************************************************************************************************************

bool test_detail_band_limit(kt::Log &Log)
{
   const weave_pattern pattern;
   weave_geometry geometry {
      .WarpWidth = 1.0, .WeftWidth = 0.0, .PixelX = 0.001, .PixelY = 0.001, .Profile = FLP::FLAT,
      .Crimp = 0.0, .Seed = 42, .TwistDepth = 0.8, .FibreDepth = 0.7
   };
   const auto positive = weave_detail(geometry, 3.0, 1.0, 0);
   const auto negative = weave_detail(geometry, -3.0, 1.0, 0);
   const auto a = sample_weave(pattern, geometry, 0.56, 0.532, positive);
   const auto b = sample_weave(pattern, geometry, 0.56, 0.532, negative);
   CHECK((a.Warp.Height < 1.0) and (std::abs(a.Warp.Height - b.Warp.Height) > 1e-3),
      "Resolved pitch must reveal helical relief and handedness");

   geometry.PixelX = geometry.PixelY = 0.25;
   const auto coarse = sample_weave(pattern, geometry, 0.56, 0.532, positive);
   CHECK(coarse.Warp.Height IS 1.0, "Sub-pixel plies and fibres must fade out");

   geometry.TwistDepth = 0.0;
   geometry.FibreDepth = 0.0;
   geometry.Slub = 0.6;
   const auto slub = weave_detail(geometry, 0, 1.0, 0);
   const auto bump = sample_weave(pattern, geometry, 0.5, 0.5, slub);
   CHECK(bump.Warp.HeightScale != 1.0, "Slub must modulate yarn relief");
   return true;
}

//********************************************************************************************************************

bool test_mask_id_and_tangent(kt::Log &Log)
{
   weave_sample sample { { 7, 0.5, 1.0 }, { -2, 0.5, 1.0 }, true };
   CHECK(weave_mask(sample) IS 0.75, "Wrong two-yarn coverage");
   const double id = weave_id(sample, 909);
   CHECK((id > 0.0) and (id < 1.0), "Visible yarn IDs must be strictly between zero and one");
   sample.WarpOnTop = false;
   CHECK(weave_id(sample, 909) != id, "Visible fill order must pick the top yarn");
   sample.WarpOnTop = true;
   const auto tangent = weave_direction(sample, 0.0, 1.0);
   CHECK(std::abs(tangent.X + 2.0 / std::sqrt(5.0)) < 1e-14 and
      std::abs(tangent.Y - 1.0 / std::sqrt(5.0)) < 1e-14, "Incorrect rotated tangent");
   sample.Warp.Coverage = sample.Weft.Coverage = 0.0;
   const auto gap = weave_direction(sample, 1.0, 0.0);
   CHECK((weave_id(sample, 909) IS 0.0) and (gap.X IS 0.0) and (gap.Y IS 0.0), "Pores must produce zero");
   return true;
}

#undef CHECK

} // namespace weave_tests

//********************************************************************************************************************

void filter_weave_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterWeaveTests");
   log.branch("Running WeaveFX unit tests...");

   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "lift_patterns", weave_tests::test_lift_patterns },
      { "satin_harnesses", weave_tests::test_satin_harnesses },
      { "crimp", weave_tests::test_crimp },
      { "yarn_compositing", weave_tests::test_yarn_compositing },
      { "yarn_variation", weave_tests::test_yarn_variation },
      { "custom_draft", weave_tests::test_custom_draft },
      { "periodic_yarn_detail", weave_tests::test_periodic_yarn_detail },
      { "detail_band_limit", weave_tests::test_detail_band_limit },
      { "mask_id_and_tangent", weave_tests::test_mask_id_and_tangent }
   };

   for (const auto &[name, test] : tests) {
      Total++;
      if (test(log)) Passed++;
      else log.error("Test '%s' failed.", name);
   }

   log.msg("Passed %d of %d WeaveFX tests.", Passed, Total);
}
