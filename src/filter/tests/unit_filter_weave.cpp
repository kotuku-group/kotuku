/*********************************************************************************************************************

Unit tests for WeaveFX math core (weave_pattern.h), included by classes/filter_weave.cpp and run through MODTest()
with the option "filter:weave".

*********************************************************************************************************************/

namespace weave_tests {

#define WEAVE_CHECK(Condition, Format, ...) \
   if (not (Condition)) { Log.error("Line %d: " Format, __LINE__ __VA_OPT__(,) __VA_ARGS__); return false; }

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
      WEAVE_CHECK(resolve_weave_pattern(draft.Pattern, 0, 0, 0, 4, pattern) IS ERR::Okay,
         "Default pattern %d is invalid", int(draft.Pattern));
      WEAVE_CHECK((pattern.RepeatX IS draft.Width) and (pattern.RepeatY IS draft.Height),
         "Unexpected natural repeat for pattern %d", int(draft.Pattern));
      for (int j = 0; j < draft.Height; j++) {
         for (int i = 0; i < draft.Width; i++) {
            const bool over = draft.Cells[j * draft.Width + i] IS '1';
            WEAVE_CHECK(pattern.warp_over(i, j) IS over,
               "Unexpected lift for pattern %d at (%d, %d)", int(draft.Pattern), i, j);
            WEAVE_CHECK(pattern.warp_over(i - draft.Width, j - draft.Height) IS over,
               "Negative lift does not wrap for pattern %d at (%d, %d)", int(draft.Pattern), i, j);
         }
      }
   }

   weave_pattern pattern;
   WEAVE_CHECK(resolve_weave_pattern(WVP::TWILL, 3, 1, -2, 4, pattern) IS ERR::Okay, "3/1 twill failed");
   WEAVE_CHECK((pattern.RepeatX IS 4) and (pattern.RepeatY IS 2), "Twill repeat must account for the step");
   WEAVE_CHECK(not pattern.warp_over(1, 1), "Negative twill step was ignored");
   return true;
}

//********************************************************************************************************************

bool test_satin_harnesses(kt::Log &Log)
{
   weave_pattern pattern;
   WEAVE_CHECK(resolve_weave_pattern(WVP::SATIN, 3, 0, 0, 4, pattern) IS ERR::Okay, "Broken satin failed");
   constexpr int tie_down[] = { 3, 1, 0, 2 };
   for (int j = 0; j < 4; j++) {
      for (int i = 0; i < 4; i++) {
         WEAVE_CHECK(pattern.warp_over(i, j) IS (i != tie_down[j]), "Wrong broken satin lift at (%d, %d)", i, j);
      }
   }

   WEAVE_CHECK(resolve_weave_pattern(WVP::SATIN, 6, 0, 0, 4, pattern) IS ERR::Okay, "Seven-harness satin failed");
   WEAVE_CHECK((pattern.Step IS 2) and (pattern.RepeatX IS 7), "Expected the first valid satin move");
   WEAVE_CHECK(resolve_weave_pattern(WVP::SATIN, 4, 0, -2, 4, pattern) IS ERR::Okay, "Negative satin move failed");
   WEAVE_CHECK(not pattern.warp_over(3, 1), "Negative satin move was ignored");
   WEAVE_CHECK(resolve_weave_pattern(WVP::SATIN, 2, 0, 0, 4, pattern) IS ERR::InvalidValue, "Short satin");
   WEAVE_CHECK(resolve_weave_pattern(WVP::SATIN, 5, 0, 0, 4, pattern) IS ERR::InvalidValue, "Six-harness satin");
   WEAVE_CHECK(resolve_weave_pattern(WVP::SATIN, 7, 0, 2, 4, pattern) IS ERR::InvalidValue, "Non-coprime move");
   WEAVE_CHECK(resolve_weave_pattern(WVP::SATIN, 4, 0, 1, 4, pattern) IS ERR::InvalidValue, "Adjacent move");
   return true;
}

//********************************************************************************************************************

bool test_crimp(kt::Log &Log)
{
   const weave_pattern plain;
   weave_pattern basket;
   WEAVE_CHECK(resolve_weave_pattern(WVP::BASKET, 0, 0, 0, 4, basket) IS ERR::Okay, "Basket failed");
   WEAVE_CHECK(weave_crimp(plain, 0, 0.5, true) IS 1.0, "Warp must crest at an over crossing");
   WEAVE_CHECK(weave_crimp(plain, 0, 0.5, false) IS 0.0, "Weft must dip at a warp-over crossing");
   WEAVE_CHECK(std::abs(weave_crimp(plain, 0, 1.0, true) - 0.5) < 1e-14, "Wrong midpoint elevation");
   WEAVE_CHECK(weave_crimp(basket, 0, 1.0, true) IS 1.0, "A multi-thread float must stay flat");

   constexpr double h = 1e-7;
   for (const auto &pattern : { plain, basket }) {
      for (bool warp : { true, false }) {
         for (double c : { -1.5, -0.5, 0.5, 1.5, 2.5 }) {
            const double centre = weave_crimp(pattern, 0, c, warp);
            const double left = (centre - weave_crimp(pattern, 0, c - h, warp)) / h;
            const double right = (weave_crimp(pattern, 0, c + h, warp) - centre) / h;
            WEAVE_CHECK((std::abs(left) < 1e-6) and (std::abs(right) < 1e-6), "Crimp crease at %g", c);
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
   WEAVE_CHECK((sample.Warp.Coverage IS 0.0) and (sample.Weft.Coverage IS 0.0), "Open pore must have no yarns");
   WEAVE_CHECK(weave_height(sample, 1.0, -0.25, 0.0, 0) IS -0.25, "Open pore must produce GapHeight");

   sample = sample_weave(pattern, geometry, 0.25, 0.5);
   WEAVE_CHECK((sample.Warp.Coverage IS 0.5) and (sample.Weft.Coverage IS 1.0), "Expected a half-covered warp edge");
   WEAVE_CHECK(std::abs(weave_height(sample, 1.0, 0.0, 0.0, 0) - 0.7866116523516816) < 1e-14,
      "Wrong crossing height blend");

   const weave_base_colour warp({ 1.0f, 0.0f, 0.0f, 0.5f }), weft({ 0.0f, 0.0f, 1.0f, 1.0f });
   const weave_colour_params colour_params {};
   const auto pixel = weave_colour(sample, warp, weft, {}, colour_params);
   WEAVE_CHECK((pixel.R IS 0.25) and (pixel.G IS 0.0) and (pixel.B IS 0.75) and (pixel.A IS 1.0),
      "Yarn colour must composite with coverage and alpha");

   const weave_geometry full { 1.0, 1.0, 0.125, 0.125, FLP::FLAT, 0.0 };
   sample = sample_weave(pattern, full, 0.0, 0.0);
   WEAVE_CHECK((sample.Warp.Coverage IS 1.0) and (sample.Weft.Coverage IS 1.0), "Full widths must have no seams");
   WEAVE_CHECK(weave_height(sample, 1.0, 0.0, 0.0, 0) IS 1.0, "Flat coplanar yarns must reach PeakHeight");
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
   WEAVE_CHECK((ca.R IS cb.R) and (ca.G IS cb.G) and (ca.B IS cb.B), "Colour variation must follow yarn identity");
   WEAVE_CHECK(filter_oklch::in_gamut({ ca.R, ca.G, ca.B }), "Yarn jitter must stay within the gamut");
   params.Seed++;
   const auto other = weave_colour(a, warp, weft, {}, params);
   WEAVE_CHECK((ca.R != other.R) or (ca.G != other.G) or (ca.B != other.B), "Colour jitter must respond to Seed");
   WEAVE_CHECK(weave_height(a, 1.0, 0.0, 0.5, 12) IS weave_height(b, 1.0, 0.0, 0.5, 12),
      "Height jitter must follow the yarn");
   WEAVE_CHECK(weave_yarn_key(12, -2, true) != weave_yarn_key(12, -2, false), "Family keys must differ");
   return true;
}

//********************************************************************************************************************

bool test_custom_draft(kt::Log &Log)
{
   weave_draft draft;
   WEAVE_CHECK(parse_weave_draft("  100 / 010\n 001  ", draft) IS ERR::Okay, "Mixed draft separators failed");
   weave_pattern pattern;
   WEAVE_CHECK(resolve_weave_pattern(WVP::CUSTOM, 0, 0, 0, 4, pattern, &draft) IS ERR::Okay, "Custom lift failed");
   WEAVE_CHECK((pattern.RepeatX IS 3) and (pattern.RepeatY IS 3), "Wrong draft dimensions");
   WEAVE_CHECK(pattern.warp_over(-1, -1) and (not pattern.warp_over(-1, 0)), "Negative draft coordinates failed");
   WEAVE_CHECK(pattern.warp_over_fraction() IS 1.0 / 3.0, "Wrong custom warp-over fraction");
   WEAVE_CHECK(valid_weave_period(pattern, 6, 9, -360.0), "Whole repeats must be valid");
   WEAVE_CHECK(not valid_weave_period(pattern, 4, 0, 0.0), "A partial repeat must be rejected");
   WEAVE_CHECK(not valid_weave_period(pattern, 0, 3, 15.0), "A rotated periodic weave must be rejected");

   for (std::string_view invalid : { "", "1//0", "10/1", "2", "/1", "1/", "1,0", "1 / / 0" }) {
      WEAVE_CHECK(parse_weave_draft(invalid, draft) IS ERR::InvalidValue, "Invalid draft accepted: %.*s",
         int(invalid.size()), invalid.data());
      WEAVE_CHECK((draft.Width IS 3) and (draft.Height IS 3), "A failed parse must preserve the previous draft");
   }
   std::string wide(64, '0');
   wide.front() = wide.back() = '1';
   WEAVE_CHECK(parse_weave_draft(wide, draft) IS ERR::Okay, "64-column draft rejected");
   WEAVE_CHECK(draft.Rows[0] IS ((uint64_t(1) << 63) | 1), "Outer draft columns were lost");
   WEAVE_CHECK(parse_weave_draft(wide + '0', draft) IS ERR::InvalidValue, "65-column draft accepted");

   std::string tall = "1";
   for (int j = 1; j < 64; j++) tall += "/0";
   WEAVE_CHECK(parse_weave_draft(tall, draft) IS ERR::Okay, "64-row draft rejected");
   WEAVE_CHECK(parse_weave_draft(tall + "/0", draft) IS ERR::InvalidValue, "65-row draft accepted");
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
      WEAVE_CHECK((a.Warp.Index IS b.Warp.Index) and (a.Weft.Index IS b.Weft.Index) and
         (a.WarpOnTop IS b.WarpOnTop), "Periodic yarn identity changed");
      WEAVE_CHECK(std::abs(weave_mask(a) - weave_mask(b)) < 1e-12, "Periodic coverage changed");
      WEAVE_CHECK(weave_id(a, geometry.Seed) IS weave_id(b, geometry.Seed), "Periodic ID changed");
      const auto height = [&](const weave_sample &Sample) {
         return weave_height(Sample, 1.3, -0.2, 0.23, geometry.Seed);
      };
      WEAVE_CHECK(std::abs(height(a) - height(b)) < 1e-11, "Periodic relief changed at (%g,%g)", x, y);
      covered += (weave_mask(a) > 0.0);
   }
   WEAVE_CHECK(covered > 6, "Periodic test must cover yarn interiors");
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
   WEAVE_CHECK((a.Warp.Height < 1.0) and (std::abs(a.Warp.Height - b.Warp.Height) > 1e-3),
      "Resolved pitch must reveal helical relief and handedness");

   geometry.PixelX = geometry.PixelY = 0.25;
   const auto coarse = sample_weave(pattern, geometry, 0.56, 0.532, positive);
   WEAVE_CHECK(coarse.Warp.Height IS 1.0, "Sub-pixel plies and fibres must fade out");

   geometry.TwistDepth = 0.0;
   geometry.FibreDepth = 0.0;
   geometry.Slub = 0.6;
   const auto slub = weave_detail(geometry, 0, 1.0, 0);
   const auto bump = sample_weave(pattern, geometry, 0.5, 0.5, slub);
   WEAVE_CHECK(bump.Warp.HeightScale != 1.0, "Slub must modulate yarn relief");
   return true;
}

//********************************************************************************************************************

bool test_mask_id_and_tangent(kt::Log &Log)
{
   weave_sample sample { { 7, 0.5, 1.0 }, { -2, 0.5, 1.0 }, true };
   WEAVE_CHECK(weave_mask(sample) IS 0.75, "Wrong two-yarn coverage");
   const double id = weave_id(sample, 909);
   WEAVE_CHECK((id > 0.0) and (id < 1.0), "Visible yarn IDs must be strictly between zero and one");
   sample.WarpOnTop = false;
   WEAVE_CHECK(weave_id(sample, 909) != id, "Visible fill order must pick the top yarn");
   sample.WarpOnTop = true;
   const auto tangent = weave_direction(sample, 0.0, 1.0);
   WEAVE_CHECK(std::abs(tangent.X + 2.0 / std::sqrt(5.0)) < 1e-14 and
      std::abs(tangent.Y - 1.0 / std::sqrt(5.0)) < 1e-14, "Incorrect rotated tangent");
   sample.Warp.Coverage = sample.Weft.Coverage = 0.0;
   const auto gap = weave_direction(sample, 1.0, 0.0);
   WEAVE_CHECK((weave_id(sample, 909) IS 0.0) and (gap.X IS 0.0) and (gap.Y IS 0.0), "Pores must produce zero");
   return true;
}

#undef WEAVE_CHECK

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
