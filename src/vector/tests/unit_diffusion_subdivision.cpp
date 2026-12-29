#include "../painters/gradient_diffusion_subdivision.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <source_location>

namespace {

using namespace diffusion;

constexpr MeshControl glArch = { 0, 0, 4, 0, 0, 4, 4, 4 };
constexpr FRGB glBlack(0, 0, 0), glRed(1, 0, 0), glBlue(0, 0, 1);
constexpr ColourStop glSolid[] = { { 0, glBlue, 0 } };

void check(bool Condition, std::source_location Location = std::source_location::current())
{
   if (Condition) return;
   std::fprintf(stderr, "Subdivision check failed at %s:%u\n", Location.file_name(), Location.line());
   std::exit(EXIT_FAILURE);
}

bool same_curve(const MeshControl &A, const MeshControl &B)
{
   return (A.StartX IS B.StartX) and (A.StartY IS B.StartY) and (A.EndX IS B.EndX) and (A.EndY IS B.EndY) and
      (A.X1 IS B.X1) and (A.Y1 IS B.Y1) and (A.X2 IS B.X2) and (A.Y2 IS B.Y2);
}

bool same_colour(const FRGB &A, const FRGB &B)
{
   return (A.Red IS B.Red) and (A.Green IS B.Green) and (A.Blue IS B.Blue) and (A.Alpha IS B.Alpha);
}

void test_geometry()
{
   DiffusionCurveRecord defaults;
   check((defaults.BlurStart IS 0.0) and (defaults.BlurEnd IS 0.0));

   const DiffusionCurveRecord original { glArch, glRed, glRed, glBlue, glBlue };
   check((original.BlurStart IS 0.0) and (original.BlurEnd IS 0.0));

   std::vector<DiffusionCurveRecord> records;
   check(expand_cubic(glArch, glSolid, glSolid, {}, VCS::SRGB, records) IS ERR::Okay);
   check((records.size() IS 1) and same_curve(records[0].Curve, glArch));

   const ColourStop middle[] = { { 0.5, glRed, 0 } };
   check(expand_cubic(glArch, middle, glSolid, {}, VCS::SRGB, records) IS ERR::Okay);
   check(records.size() IS 2);
   check(same_curve(records[0].Curve, { 0, 0, 2, 3, 0, 2, 1, 3 }));
   check(same_curve(records[1].Curve, { 2, 3, 4, 0, 3, 3, 4, 2 }));
   for (const auto &record : records) {
      check((record.BlurStart IS 0.0) and (record.BlurEnd IS 0.0));
      check(same_colour(record.LeftStart, glRed) and same_colour(record.LeftEnd, glRed));
   }

   const MeshControl line = { 1, 2, 7, 14, 3, 6, 5, 10 };
   check(expand_cubic(line, middle, glSolid, {}, VCS::SRGB, records) IS ERR::Okay);
   check(same_curve(records[0].Curve, { 1, 2, 4, 8, 2, 4, 3, 6 }));
   check(same_curve(records[1].Curve, { 4, 8, 7, 14, 5, 10, 6, 12 }));
}

//********************************************************************************************************************

void test_stop_union()
{
   const ColourStop left[] = { { 1, glBlack, 3 }, { 0.2, glRed, 2 }, { 0, glBlack, 0 }, { 0.2, glBlue, 1 } };
   const ColourStop right[] = { { 0, glBlack, 0 }, { 0.5, glBlue, 1 } };
   const BlurStop blur[] = { { 0.85, 16, 2 }, { 0.2, 3, 1 }, { 0.2, 4, 0 } };
   std::vector<DiffusionCurveRecord> records;
   check(expand_cubic(glArch, left, right, blur, VCS::SRGB, records) IS ERR::Okay);
   check(records.size() IS 4);
   check((records.front().Curve.StartX IS glArch.StartX) and (records.front().Curve.StartY IS glArch.StartY));
   check((records.back().Curve.EndX IS glArch.EndX) and (records.back().Curve.EndY IS glArch.EndY));
   check(same_colour(records.front().LeftStart, glBlack) and same_colour(records.front().RightStart, glBlack));
   check(records.front().BlurStart IS 3.0);

   constexpr double offsets[] = { 0.2, 0.5, 0.85, 1.0 };
   constexpr float red[] = { 1, 0.625f, 0.1875f, 0 };
   constexpr float blue[] = { 0.4f, 1, 1, 1 };
   constexpr double sigma[] = { 3, 9, 16, 16 };
   for (size_t i = 0; i < records.size(); i++) {
      const auto &record = records[i];
      const double t = offsets[i];
      check(std::abs(record.Curve.EndX - 4 * t * t * (3 - 2 * t)) < 1e-12);
      check(std::abs(record.Curve.EndY - 12 * t * (1 - t)) < 1e-12);
      check(same_colour(record.LeftEnd, FRGB(red[i], 0, 0)));
      check(same_colour(record.RightEnd, FRGB(0, 0, blue[i])));
      check(std::abs(record.BlurEnd - sigma[i]) < 1e-12);

      if (i IS 0) continue;
      const auto &prev = records[i - 1];
      check((record.Curve.StartX IS prev.Curve.EndX) and (record.Curve.StartY IS prev.Curve.EndY));
      check(same_colour(record.LeftStart, prev.LeftEnd) and same_colour(record.RightStart, prev.RightEnd));
      check(record.BlurStart IS prev.BlurEnd);
   }

   // Adjacent representable offsets must survive even on a zero-length cubic.
   const BlurStop close[] = { { 0.5, 1, 0 }, { std::nextafter(0.5, 1.0), 2, 1 } };
   check(expand_cubic({}, glSolid, glSolid, close, VCS::SRGB, records) IS ERR::Okay);
   check(records.size() IS 3);
   check((records[1].BlurStart IS 1.0) and (records[1].BlurEnd IS 2.0));
   for (const auto &record : records) check(same_curve(record.Curve, {}));
}

//********************************************************************************************************************

void test_colour_spaces()
{
   const ColourStop ramp[] = { { 0, FRGB(0, 0.25f, 0), 0 }, { 1, FRGB(1, 0.75f, 0), 1 } };
   const ColourStop fade[] = { { 0, FRGB(1, 0, 0, 0), 0 }, { 1, FRGB(0, 0, 1, 0.5f), 1 } };
   const BlurStop middle[] = { { 0.5, 1, 0 } };
   std::vector<DiffusionCurveRecord> records;
   for (auto space : { VCS::SRGB, VCS::LINEAR_RGB }) {
      check(expand_cubic(glArch, ramp, fade, middle, space, records) IS ERR::Okay);
      check(records.size() IS 2);
      // Allow float rounding in the inverse transfer from 50% linear intensity to straight sRGB.
      const double expected = (space IS VCS::SRGB) ? 0.5 : 0.735356983;
      check(std::abs(records[0].LeftEnd.Red - expected) < 1e-6);
      // Non-extreme endpoints exercise the forward transfer as well.
      const double green = (space IS VCS::SRGB) ? 0.5 : 0.571873514;
      check(std::abs(records[0].LeftEnd.Green - green) < 1e-6);
      check(same_colour(records[0].RightEnd, FRGB(0, 0, 1, 0.25f)));
      check(same_colour(records[0].RightStart, fade[0].colour));
      check(same_colour(records[1].RightEnd, fade[1].colour));
   }

   const ColourStop clear[] = { { 0, FRGB(1, 0, 0, 0), 0 }, { 1, FRGB(0, 1, 0, 0), 1 } };
   const ColourStop mixed[] = { { 0, FRGB(1, 0, 0, 0.25f), 0 }, { 1, FRGB(0, 0, 1, 0.75f), 1 } };
   check(expand_cubic(glArch, clear, mixed, middle, VCS::SRGB, records) IS ERR::Okay);
   check(same_colour(records[0].LeftEnd, FRGB(0, 0, 0, 0)));
   check(same_colour(records[0].RightEnd, FRGB(0.25f, 0, 0.75f, 0.5f)));
}

//********************************************************************************************************************

void test_invalid_stops()
{
   std::vector<DiffusionCurveRecord> records(1);
   records[0].Curve = glArch;
   records[0].BlurEnd = 47;
   auto reject = [&records](std::span<const ColourStop> Left, std::span<const ColourStop> Right,
      std::span<const BlurStop> Blur)
   {
      check(expand_cubic({}, Left, Right, Blur, VCS::SRGB, records) IS ERR::InvalidValue);
      check((records.size() IS 1) and same_curve(records.front().Curve, glArch) and (records.front().BlurEnd IS 47));
   };

   reject({}, glSolid, {});
   reject(glSolid, {}, {});
   const double nan = std::numeric_limits<double>::quiet_NaN();
   const double inf = std::numeric_limits<double>::infinity();
   for (double value : { -0.1, 1.1, nan, inf }) {
      const ColourStop bad_offset[] = { { value, glRed, 0 } };
      const BlurStop bad_blur_offset[] = { { value, 1, 0 } };
      reject(bad_offset, glSolid, {});
      reject(glSolid, glSolid, bad_blur_offset);
   }
   for (double value : { -0.1, nan, inf, -inf }) {
      const BlurStop bad_blur[] = { { 0, value, 0 }, { 0, 1, 1 } };
      reject(glSolid, glSolid, bad_blur);
   }
   const ColourStop bad_colour[] = { { 0, FRGB(0, float(nan), 0), 0 } };
   const ColourStop bad_alpha[] = { { 1, FRGB(0, 1, 0, float(inf)), 0 } };
   reject(glSolid, bad_colour, {});
   reject(bad_alpha, glSolid, {});
}

} // namespace

int main()
{
   test_geometry();
   test_stop_union();
   test_colour_spaces();
   test_invalid_stops();
}
