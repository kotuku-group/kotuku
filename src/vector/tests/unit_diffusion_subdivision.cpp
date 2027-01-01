#include "../painters/gradient_diffusion_subdivision.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <source_location>

namespace {

using namespace diffusion;

constexpr MeshControl glArch = { 0, 0, 4, 0, 0, 4, 4, 4 };
constexpr MeshControl glPath[] = { glArch };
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
   check(expand_path(glPath, glSolid, glSolid, {}, VCS::SRGB, GCI::DEFAULT, records) IS ERR::Okay);
   check((records.size() IS 1) and same_curve(records[0].Curve, glArch));

   const ColourStop middle[] = { { 0.5, glRed, 0 } };
   const std::span original_path(&records.front().Curve, 1);
   check(expand_path(original_path, middle, glSolid, {}, VCS::SRGB, GCI::DEFAULT, records) IS ERR::Okay);
   check(records.size() IS 2);
   check(same_curve(records[0].Curve, { 0, 0, 2, 3, 0, 2, 1, 3 }));
   check(same_curve(records[1].Curve, { 2, 3, 4, 0, 3, 3, 4, 2 }));
   for (const auto &record : records) {
      check((record.BlurStart IS 0.0) and (record.BlurEnd IS 0.0));
      check(same_colour(record.LeftStart, glRed) and same_colour(record.LeftEnd, glRed));
   }

   const MeshControl line[] = { { 1, 2, 7, 14, 3, 6, 5, 10 } };
   check(expand_path(line, middle, glSolid, {}, VCS::SRGB, GCI::DEFAULT, records) IS ERR::Okay);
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
   check(expand_path(glPath, left, right, blur, VCS::SRGB, GCI::DEFAULT, records) IS ERR::Okay);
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
      // The arch has length 8 and its arc length up to t is 12t - x(t).
      const double t = (8 * offsets[i] + record.Curve.EndX) / 12;
      check(std::abs(record.Curve.EndX - 4 * t * t * (3 - 2 * t)) < 1e-10);
      check(std::abs(record.Curve.EndY - 12 * t * (1 - t)) < 1e-10);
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
   const MeshControl point[] = { {} };
   check(expand_path(point, glSolid, glSolid, close, VCS::SRGB, GCI::DEFAULT, records) IS ERR::Okay);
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
      check(expand_path(glPath, ramp, fade, middle, space, GCI::DEFAULT, records) IS ERR::Okay);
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
   check(expand_path(glPath, clear, mixed, middle, VCS::SRGB, GCI::DEFAULT, records) IS ERR::Okay);
   check(same_colour(records[0].LeftEnd, FRGB(0, 0, 0, 0)));
   check(same_colour(records[0].RightEnd, FRGB(0.25f, 0, 0.75f, 0.5f)));
}

//********************************************************************************************************************

void check_joins(std::span<const DiffusionCurveRecord> Records)
{
   for (size_t i = 1; i < Records.size(); i++) {
      const auto &prev = Records[i - 1];
      const auto &next = Records[i];
      check((prev.Curve.EndX IS next.Curve.StartX) and (prev.Curve.EndY IS next.Curve.StartY));
      check(same_colour(prev.LeftEnd, next.LeftStart) and same_colour(prev.RightEnd, next.RightStart));
      check(prev.BlurEnd IS next.BlurStart);
   }
}

//********************************************************************************************************************

void test_oklab()
{
   const ColourStop ramp[] = { { 0, glRed, 0 }, { 1, FRGB(0, 1, 1), 1 } };
   const ColourStop fade[] = { { 0, FRGB(1, 0, 0, 0), 0 }, { 1, FRGB(0, 0, 1, 0.5f), 1 } };
   const ColourStop clear[] = { { 0, FRGB(1, 0, 0, 0), 0 }, { 1, FRGB(0, 1, 0, 0), 1 } };
   const BlurStop middle[] = { { 0.5, 1, 0 } };
   std::vector<DiffusionCurveRecord> records;
   check(expand_path(glPath, ramp, fade, middle, VCS::SRGB, GCI::OKLAB, records) IS ERR::Okay);
   check(records.size() IS 2);
   check_joins(records);

   // The red/cyan midpoint matches the renderer's OKLab reference.
   const auto mid = records[0].LeftEnd;
   check(std::abs(mid.Red - 0.825190) < 1e-6);
   check(std::abs(mid.Green - 0.662792) < 1e-6);
   check(std::abs(mid.Blue - 0.578392) < 1e-6);
   const auto blue = records[0].RightEnd;
   check((blue.Alpha IS 0.25f) and (blue.Red < 1e-5f) and (blue.Green < 1e-5f) and (blue.Blue > 0.99999f));

   const MeshControl halves[] = { { 0, 0, 3, 0, 1, 0, 2, 0 }, { 3, 0, 6, 0, 4, 0, 5, 0 } };
   check(expand_path(halves, ramp, clear, {}, VCS::LINEAR_RGB, GCI::OKLAB, records) IS ERR::Okay);
   check(records.size() IS 2);
   check_joins(records);
   check(same_colour(records[0].LeftEnd, mid));
   check(same_colour(records[0].RightEnd, FRGB(0, 0, 0, 0)));
}

//********************************************************************************************************************

void test_path_stops()
{
   const MeshControl path[] = {
      { 0, 0, 30, 0, 10, 0, 20, 0 },
      { 30, 0, 30, 0, 30, 0, 30, 0 },
      { 30, 0, 100, 0, 30 + 70.0 / 3, 0, 30 + 140.0 / 3, 0 }
   };
   const ColourStop left[] = { { 1, glRed, 1 }, { 0, glBlack, 0 } };
   const ColourStop right[] = { { 0.5, glBlack, 2 }, { 0.3, glRed, 0 }, { 0.5, glBlue, 2 }, { 0.5, glRed, 1 } };
   const BlurStop blur[] = { { 0.75, 15, 1 }, { 0.5, 10, 0 }, { 0, 0, 0 } };
   std::vector<DiffusionCurveRecord> records;
   check(expand_path(path, left, right, blur, VCS::SRGB, GCI::DEFAULT, records) IS ERR::Okay);
   check(records.size() IS 4);
   check_joins(records);
   check(same_curve(records[0].Curve, path[0]));
   check(same_colour(records[0].RightStart, glRed) and same_colour(records[0].RightEnd, glRed));
   check(same_colour(records[1].RightEnd, glBlue) and same_colour(records.back().RightEnd, glBlue));

   constexpr double ends[] = { 30, 50, 75, 100 };
   for (size_t i = 0; i < records.size(); i++) {
      check(std::abs(records[i].Curve.EndX - ends[i]) < 1e-10);
      check(records[i].LeftEnd.Red IS float(ends[i] / 100.0));
      check(std::abs(records[i].BlurEnd - std::min(ends[i] / 5.0, 15.0)) < 1e-10);
   }

   const MeshControl points[] = { {}, {} };
   check(expand_path(points, left, glSolid, blur, VCS::SRGB, GCI::DEFAULT, records) IS ERR::Okay);
   check(records.size() IS 3);
   check_joins(records);
   for (const auto &record : records) check(same_curve(record.Curve, {}));
   check(same_colour(records.front().LeftStart, glBlack) and same_colour(records.back().LeftEnd, glRed));
   check((records[0].BlurEnd IS 10) and (records.back().BlurEnd IS 15));
}

//********************************************************************************************************************

void test_arc_length()
{
   const ColourStop ramp[] = { { 0, glBlack, 0 }, { 1, glRed, 1 } };
   const BlurStop middle[] = { { 0.5, 1, 0 } };
   std::vector<DiffusionCurveRecord> records;
   const MeshControl clustered[] = { { 0, 0, 100, 0, 0, 0, 0, 0 } };
   check(expand_path(clustered, ramp, glSolid, middle, VCS::SRGB, GCI::DEFAULT, records) IS ERR::Okay);
   check(records.size() IS 2);
   check_joins(records);
   check(std::abs(records[0].Curve.EndX - 50.0) < 1e-9);
   check(records[0].LeftEnd.Red IS 0.5f);

   // The arch has length eight despite its four-unit chord.  A four-unit line completes the path.
   const MeshControl chain[] = { glArch, { 4, 0, 8, 0, 4 + 4.0 / 3, 0, 4 + 8.0 / 3, 0 } };
   const BlurStop blur[] = { { 0, 0, 0 }, { 1, 12, 1 } };
   check(expand_path(chain, ramp, glSolid, blur, VCS::SRGB, GCI::DEFAULT, records) IS ERR::Okay);
   check(records.size() IS 2);
   check_joins(records);
   check(records[0].LeftEnd.Red IS float(2.0 / 3.0));
   check(std::abs(records[0].BlurEnd - 8.0) < 1e-10);

   // B(t) = (3t, 3t^2) has a closed-form arc length.  Place the cut at t = 1/2.
   const MeshControl parabola[] = { { 0, 0, 3, 3, 1, 0, 2, 1 } };
   const double offset = (std::sqrt(2.0) + std::asinh(1.0)) / (2 * std::sqrt(5.0) + std::asinh(2.0));
   const BlurStop cut[] = { { offset, 1, 0 } };
   check(expand_path(parabola, ramp, glSolid, cut, VCS::LINEAR_RGB, GCI::DEFAULT, records) IS ERR::Okay);
   check(records.size() IS 2);
   check(std::abs(records[0].Curve.EndX - 1.5) < 1e-10);
   check(std::abs(records[0].Curve.EndY - 0.75) < 1e-10);

   // x = 300(t - 0.01)^2 reverses before the first interior quadrature node.
   const MeshControl cusp[] = { { 0.03, 0, 294.03, 0, -1.97, 0, 96.03, 0 } };
   check(expand_path(cusp, ramp, glSolid, middle, VCS::SRGB, GCI::DEFAULT, records) IS ERR::Okay);
   check(records.size() IS 2);
   check(std::abs(records[0].Curve.EndX - 147.0) < 3e-9);
}

//********************************************************************************************************************

void test_sparse_path_stops()
{
   // Cut the first arch twice, skip the second and then split a cubic twice as long as the arch.
   // The last cut lies beyond the old sample table.  The stop at the join must not create a sliver.
   const MeshControl path[] = {
      glArch,
      { 4, 0, 8, 0, 4, 4, 8, 4 },
      { 8, 0, 24, 0, 8, 0, 8, 0 },
      { 24, 0, 28, 0, 24, 4, 28, 4 },
      { 28, 0, 32, 0, 28, 4, 32, 4 }
   };
   const BlurStop stops[] = { { 2.375 / 48, 1, 0 }, { 5.625 / 48, 2, 1 }, { 16.0 / 48, 3, 2 }, { 28.0 / 48, 4, 3 } };
   std::vector<DiffusionCurveRecord> records;
   check(expand_path(path, glSolid, glSolid, stops, VCS::SRGB, GCI::DEFAULT, records) IS ERR::Okay);
   check(records.size() IS 8);
   check_joins(records);
   check(std::abs(records[0].Curve.EndX - 0.625) < 1e-10);
   check(std::abs(records[1].Curve.EndX - 3.375) < 1e-10);
   check(same_curve(records[3].Curve, path[1]) and (records[3].BlurEnd IS 3));
   check(std::abs(records[4].Curve.EndX - 20.0) < 1e-10);
   check(same_curve(records[6].Curve, path[3]) and same_curve(records[7].Curve, path[4]));
}

//********************************************************************************************************************

void test_invalid_stops()
{
   std::vector<DiffusionCurveRecord> records(1);
   records[0].Curve = glArch;
   records[0].BlurEnd = 47;
   auto unchanged = [&records]() {
      check((records.size() IS 1) and same_curve(records.front().Curve, glArch) and (records.front().BlurEnd IS 47));
   };
   auto reject = [&](std::span<const ColourStop> Left, std::span<const ColourStop> Right,
      std::span<const BlurStop> Blur)
   {
      check(expand_path(glPath, Left, Right, Blur, VCS::SRGB, GCI::DEFAULT, records) IS ERR::InvalidValue);
      unchanged();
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

   for (auto mode : { GCI::OKLCH, GCI::PIGMENT }) {
      check(expand_path(glPath, glSolid, glSolid, {}, VCS::SRGB, mode, records) IS ERR::InvalidValue);
      unchanged();
   }

   auto reject_path = [&](std::span<const MeshControl> Segments, std::span<const ColourStop> Right) {
      check(expand_path(Segments, glSolid, Right, {}, VCS::SRGB, GCI::DEFAULT, records) IS ERR::InvalidValue);
      unchanged();
   };
   reject_path({}, glSolid);
   for (double value : { nan, inf, -inf }) {
      MeshControl bad_path[] = { glArch, glArch };
      bad_path[1].X2 = value;
      reject_path(bad_path, glSolid);
   }
   for (float value : { -0.1f, 1.1f }) {
      const ColourStop channel[] = { { 0, FRGB(value, 0, 0), 0 } };
      const ColourStop alpha[] = { { 0, FRGB(1, 0, 0, value), 0 } };
      reject_path(glPath, channel);
      reject_path(glPath, alpha);
   }
}

} // namespace

int main()
{
   test_geometry();
   test_stop_union();
   test_colour_spaces();
   test_oklab();
   test_path_stops();
   test_arc_length();
   test_sparse_path_stops();
   test_invalid_stops();
}
