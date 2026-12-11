/*********************************************************************************************************************

Unit tests for Marching Squares topology, pixel-centre coordinates, boundary closure and iterative simplification.
Run through MODTest() with the option "filter:marching_squares".

*********************************************************************************************************************/

#include "../marching_squares.h"
#include "unit_filter_check.h"

#include <numbers>

namespace {

namespace ms = marching_squares;

//********************************************************************************************************************

double signed_area(const ms::polyline &Line)
{
   double area = 0;
   for (size_t i = 0; i < Line.Points.size(); ++i) {
      const auto a = Line.Points[i], b = Line.Points[(i + 1) % Line.Points.size()];
      area += a.X * b.Y - a.Y * b.X;
   }
   return area * 0.5;
}

bool clean(const std::vector<ms::polyline> &Lines)
{
   for (const auto &line : Lines) {
      if (line.Points.size() < (line.Closed ? 3u : 2u)) return false;
      for (size_t i = 0; i < line.Points.size(); ++i) {
         const auto p = line.Points[i];
         if (not std::isfinite(p.X) or not std::isfinite(p.Y)) return false;
         if (i or line.Closed) {
            const auto q = line.Points[(i + line.Points.size() - 1) % line.Points.size()];
            if (std::hypot(p.X - q.X, p.Y - q.Y) < 1e-9) return false;
         }
      }
   }
   return true;
}

int cell_edge(ms::point P)
{
   if (P.Y IS 0.5) return 0;
   if (P.X IS 1.5) return 1;
   if (P.Y IS 1.5) return 2;
   if (P.X IS 0.5) return 3;
   return -1;
}

//********************************************************************************************************************

bool test_case_table(kt::Log &Log)
{
   // Independent expected edge pairs for unit-valued corners.  Equality connects the two high saddle corners.
   constexpr std::array<std::array<int, 4>, 16> expected {{
      { -1, -1, -1, -1 }, { 2, 3, -1, -1 }, { 1, 2, -1, -1 }, { 1, 3, -1, -1 },
      { 0, 1, -1, -1 }, { 0, 3, 2, 1 }, { 0, 2, -1, -1 }, { 0, 3, -1, -1 },
      { 3, 0, -1, -1 }, { 2, 0, -1, -1 }, { 3, 2, 1, 0 }, { 1, 0, -1, -1 },
      { 3, 1, -1, -1 }, { 2, 1, -1, -1 }, { 3, 2, -1, -1 }, { -1, -1, -1, -1 }
   }};
   for (int code = 0; code < 16; ++code) {
      const std::array<float, 4> samples { code & 8 ? 1.0f : -1.0f, code & 4 ? 1.0f : -1.0f,
         code & 1 ? 1.0f : -1.0f, code & 2 ? 1.0f : -1.0f };
      std::vector<ms::polyline> lines;
      CHECK(ms::extract_contours(samples, 2, 2, 2, 0, {}, lines) IS ms::status::OKAY, "Case %d", code);
      const size_t count = code IS 0 or code IS 15 ? 0 : (code IS 5 or code IS 10 ? 2 : 1);
      CHECK(lines.size() IS count and clean(lines), "Case %d segment count", code);
      for (size_t i = 0; i < count; ++i) {
         CHECK(not lines[i].Closed and lines[i].Points.size() IS 2, "Single-cell open segment");
         CHECK(cell_edge(lines[i].Points[0]) IS expected[code][2 * i] and
            cell_edge(lines[i].Points[1]) IS expected[code][2 * i + 1], "Case %d directed edges", code);
         const auto a = lines[i].Points[0], b = lines[i].Points[1];
         const double x = (a.X + b.X) * 0.5 - 0.5, y = (a.Y + b.Y) * 0.5 - 0.5;
         const double gx = (samples[1] - samples[0]) * (1 - y) + (samples[3] - samples[2]) * y;
         const double gy = (samples[2] - samples[0]) * (1 - x) + (samples[3] - samples[1]) * x;
         CHECK(gx * (b.Y - a.Y) - gy * (b.X - a.X) > 0, "High side lies on the visual left");
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_saddles(kt::Log &Log)
{
   struct saddle_case { float A, B, C, D; bool Connected; };
   constexpr std::array<saddle_case, 8> cases {{
      { 4, -1, 4, -1, true }, { 1, -4, 1, -4, false }, { 1, -1, 1, -1, true },
      { 10, -6, 1, -2, false }, // The arithmetic centre suggests the opposite topology.
      { -1, 4, -1, 4, true }, { -4, 1, -4, 1, false }, { -1, 1, -1, 1, true },
      { -10, 6, -1, 2, true }
   }};
   for (const auto &test : cases) {
      for (float magnitude : { 1e-30f, 1.0f, 1e30f }) {
         const std::array<float, 4> samples {
            test.A * magnitude, test.B * magnitude, test.D * magnitude, test.C * magnitude };
         std::vector<ms::polyline> lines;
         CHECK(ms::extract_contours(samples, 2, 2, 2, 0, {}, lines) IS ms::status::OKAY, "Saddle extraction");
         CHECK(lines.size() IS 2 and clean(lines), "Two non-degenerate saddle branches");
         for (const auto &line : lines) {
            const int start = cell_edge(line.Points.front()), end = cell_edge(line.Points.back());
            if (test.A > 0) {
               CHECK((start IS 3 and end IS (test.Connected ? 2 : 0)) or
                  (start IS 1 and end IS (test.Connected ? 0 : 2)), "Case 10 decider");
            }
            else {
               CHECK((start IS 0 and end IS (test.Connected ? 3 : 1)) or
                  (start IS 2 and end IS (test.Connected ? 1 : 3)), "Case 5 decider");
            }
         }
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_analytic_loops(kt::Log &Log)
{
   constexpr int size = 65;
   constexpr double centre = 32.5, radius = 20;
   std::vector<float> samples(size * size);
   std::vector<ms::polyline> lines;
   for (int sign : { 1, -1 }) {
      for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
         samples[y * size + x] = sign * (radius - std::hypot(x + 0.5 - centre, y + 0.5 - centre));
      }
      CHECK(ms::extract_contours(samples, size, size, size, 0, {}, lines) IS ms::status::OKAY, "Circle SDF");
      CHECK(lines.size() IS 1 and lines[0].Closed and clean(lines), "Single manifold circle");
      for (auto p : lines[0].Points) {
         CHECK(std::abs(std::hypot(p.X - centre, p.Y - centre) - radius) < 0.01, "Bilinear radial error");
      }
      const double area = signed_area(lines[0]);
      CHECK(sign * area < 0, "Positive islands are CCW in Y-down coordinates; holes have opposite winding");
      CHECK(std::abs(std::abs(area) - std::numbers::pi * radius * radius) < 1.5, "Circle enclosed area");
   }
   for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
      const double r = std::hypot(x - 32, y - 32);
      samples[y * size + x] = std::min(r - 8, 20 - r);
   }
   CHECK(ms::extract_contours(samples, size, size, size, 0, {}, lines) IS ms::status::OKAY, "Annulus");
   CHECK(lines.size() IS 2 and lines[0].Closed and lines[1].Closed and clean(lines), "Island and hole");
   CHECK(signed_area(lines[0]) * signed_area(lines[1]) < 0, "Opposite winding supports non-zero fills");
   return true;
}

//********************************************************************************************************************

bool test_coordinates(kt::Log &Log)
{
   constexpr int width = 9, height = 7, stride = 13;
   std::vector<float> samples(height * stride, std::numeric_limits<float>::quiet_NaN());
   ms::extract_options options { .OriginX = 12, .OriginY = -7, .ScaleX = 2, .ScaleY = 3 };
   std::vector<ms::polyline> lines;
   for (int shape = 0; shape < 4; ++shape) {
      for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
         samples[y * stride + x] = shape IS 0 ? x - 2.25f :
            (shape IS 1 ? y - 3.0f : (shape IS 2 ? x + y - 6.0f : 2.25f - x));
      }
      CHECK(ms::extract_contours(samples, width, height, stride, 0, options, lines) IS ms::status::OKAY,
         "Strided affine ramp");
      CHECK(lines.size() IS 1 and not lines[0].Closed and lines[0].Points.size() IS 2 and clean(lines),
         "Collinear steps collapse to exact endpoints, including a chain starting late in the scan");
      for (auto p : lines[0].Points) {
         const double x = (p.X - options.OriginX) / options.ScaleX;
         const double y = (p.Y - options.OriginY) / options.ScaleY;
         CHECK(std::abs(shape IS 1 ? y - 3.5 : (shape IS 2 ? x + y - 7 : x - 2.75)) < 1e-12,
            "Half-pixel anchoring on axis-aligned and 45-degree edges");
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_level_hits(kt::Log &Log)
{
   constexpr int size = 15;
   std::vector<float> samples(size * size);
   for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
      samples[y * size + x] = float(5 - std::abs(x - 7) - std::abs(y - 7));
   }
   std::vector<ms::polyline> lines;
   CHECK(ms::extract_contours(samples, size, size, size, 0, {}, lines) IS ms::status::OKAY, "Exact diamond");
   CHECK(lines.size() IS 1 and lines[0].Closed and lines[0].Points.size() IS 4 and clean(lines),
      "Exact level hits deduplicate without breaking edge-key topology");
   CHECK(std::abs(signed_area(lines[0]) + 50) < 1e-12, "Exact diamond area and winding");
   CHECK(ms::extract_contours(samples, size, size, size, 5, {}, lines) IS ms::status::OKAY and lines.empty(),
      "A single level-valued maximum has no polygonal area");
   CHECK(ms::extract_contours(samples, size, size, size, -100, {}, lines) IS ms::status::OKAY and lines.empty(),
      "A plateau without crossings is empty under OPEN");
   return true;
}

//********************************************************************************************************************

bool test_boundaries(kt::Log &Log)
{
   constexpr int width = 8, height = 6;
   std::vector<float> samples(width * height, 1);
   std::vector<ms::polyline> lines;
   ms::extract_options options;
   for (auto policy : { ms::boundary_policy::OPEN, ms::boundary_policy::CLOSE_BELOW,
         ms::boundary_policy::CLOSE_ABOVE }) {
      options.Boundary = policy;
      for (int sign : { 1, -1 }) {
         std::fill(samples.begin(), samples.end(), float(sign));
         CHECK(ms::extract_contours(samples, width, height, width, 0, options, lines) IS ms::status::OKAY,
            "Constant field closure");
         const bool closes = (policy IS ms::boundary_policy::CLOSE_BELOW and sign > 0) or
            (policy IS ms::boundary_policy::CLOSE_ABOVE and sign < 0);
         CHECK(lines.size() IS size_t(closes), "Only the side opposite the padding closes");
         if (closes) {
            CHECK(lines[0].Closed and lines[0].Points.size() IS 4 and clean(lines), "Exact rectangular frame");
            CHECK(std::abs(signed_area(lines[0]) + sign * (width - 1) * (height - 1)) < 1e-12,
               "Closure follows the pixel-centre perimeter with the required winding");
            for (auto p : lines[0].Points) {
               CHECK((p.X IS 0.5 or p.X IS width - 0.5) and (p.Y IS 0.5 or p.Y IS height - 0.5),
                  "Frame corners lie exactly on the domain rim");
            }
         }
      }
      for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) samples[y * width + x] = x - 3.25f;
      CHECK(ms::extract_contours(samples, width, height, width, 0, options, lines) IS ms::status::OKAY,
         "Edge-touching ramp");
      CHECK(lines.size() IS 1 and lines[0].Closed IS (policy != ms::boundary_policy::OPEN) and clean(lines),
         "OPEN leaves the crossing open; either closure policy makes a polygon");
      if (lines[0].Closed) {
         const double expected = policy IS ms::boundary_policy::CLOSE_BELOW ? -3.75 * 5 : 3.25 * 5;
         CHECK(std::abs(signed_area(lines[0]) - expected) < 1e-12, "Close the correct half of the domain");
      }
   }
   // Reflecting one output axis must retain the high-on-left convention.
   options.Boundary = ms::boundary_policy::CLOSE_BELOW;
   options.ScaleX = -2;
   CHECK(ms::extract_contours(samples, width, height, width, 0, options, lines) IS ms::status::OKAY and
      signed_area(lines[0]) < 0, "Reflected coordinates retain winding");
   for (int w : { 1, 2 }) for (int h : { 1, 2 }) {
      const std::array<float, 4> tiny { 1, 1, 1, 1 };
      CHECK(ms::extract_contours(tiny, w, h, w, 0, options, lines) IS ms::status::OKAY and clean(lines),
         "Degenerate small domains");
      CHECK((w IS 1 or h IS 1) ? lines.empty() : lines.size() IS 1, "Zero-area rims are discarded");
   }
   return true;
}

//********************************************************************************************************************

bool test_non_finite(kt::Log &Log)
{
   constexpr int size = 9;
   for (float invalid : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
         -std::numeric_limits<float>::infinity() }) {
      std::vector<float> samples(size * size);
      for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) samples[y * size + x] = x - 4.25f;
      samples[4 * size + 4] = invalid;
      std::vector<ms::polyline> lines;
      CHECK(ms::extract_contours(samples, size, size, size, 0, {}, lines) IS ms::status::OKAY, "Invalid sample");
      CHECK(lines.size() IS 2 and not lines[0].Closed and not lines[1].Closed and clean(lines),
         "OPEN skips all cells touching NaN or either infinity");
      for (auto policy : { ms::boundary_policy::CLOSE_BELOW, ms::boundary_policy::CLOSE_ABOVE }) {
         for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) samples[y * size + x] = x - 4.25f;
         samples[4 * size + 4] = invalid;
         ms::extract_options options { .Boundary = policy };
         CHECK(ms::extract_contours(samples, size, size, size, 0, options, lines) IS ms::status::OKAY and
            clean(lines), "Non-finite samples are replaced for closure");
         for (const auto &line : lines) CHECK(line.Closed, "No perimeter leaks beside invalid samples");
         std::fill(samples.begin(), samples.end(), invalid);
         CHECK(ms::extract_contours(samples, size, size, size, 0, options, lines) IS ms::status::OKAY and
            lines.empty(), "All-invalid field has no crossings");
         std::fill(samples.begin(), samples.end(), policy IS ms::boundary_policy::CLOSE_BELOW ? 1 : -1);
         samples[4 * size + 4] = invalid;
         CHECK(ms::extract_contours(samples, size, size, size, 0, options, lines) IS ms::status::OKAY and
            lines.size() IS 2 and clean(lines), "Invalid interior closes as a hole");
         CHECK(lines[0].Closed and lines[1].Closed and signed_area(lines[0]) * signed_area(lines[1]) < 0,
            "Invalid hole and outside frame have opposite winding");
      }
   }
   return true;
}

//********************************************************************************************************************
// Exhaust all 3^9 ternary fields: exact level hits, saddles, plateaus and kissing regions in neighbouring cells.

bool test_small_grid_topology(kt::Log &Log)
{
   std::array<float, 9> samples;
   std::vector<ms::polyline> lines;
   for (int code = 0; code < 19683; ++code) {
      int digits = code;
      for (auto &sample : samples) { sample = float(digits % 3 - 1); digits /= 3; }
      for (auto policy : { ms::boundary_policy::OPEN, ms::boundary_policy::CLOSE_BELOW,
            ms::boundary_policy::CLOSE_ABOVE }) {
         ms::extract_options options { .Boundary = policy };
         CHECK(ms::extract_contours(samples, 3, 3, 3, 0, options, lines) IS ms::status::OKAY and clean(lines),
            "Ternary grid %d has finite, deduplicated contours", code);
         double area = 0;
         for (const auto &line : lines) {
            if (policy != ms::boundary_policy::OPEN) CHECK(line.Closed, "Ternary grid %d closes", code);
            area += signed_area(line);
         }
         if (policy IS ms::boundary_policy::CLOSE_BELOW) {
            CHECK(area <= 1e-12 and area >= -4.000000001, "High regions cover at most the domain");
         }
         else if (policy IS ms::boundary_policy::CLOSE_ABOVE) {
            CHECK(area >= -1e-12 and area <= 4.000000001, "Low regions cover at most the domain");
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Independent point-to-polyline distance oracle for checking RDP's geometric error bound.

double distance_to_line(ms::point P, const ms::polyline &Line)
{
   double best = std::numeric_limits<double>::infinity();
   const size_t count = Line.Points.size() - (Line.Closed ? 0 : 1);
   for (size_t i = 0; i < count; ++i) {
      const auto a = Line.Points[i], b = Line.Points[(i + 1) % Line.Points.size()];
      const double dx = b.X - a.X, dy = b.Y - a.Y;
      const double t = std::clamp(((P.X - a.X) * dx + (P.Y - a.Y) * dy) / (dx * dx + dy * dy), 0.0, 1.0);
      best = std::min(best, std::hypot(P.X - a.X - t * dx, P.Y - a.Y - t * dy));
   }
   return best;
}

bool test_rdp(kt::Log &Log)
{
   ms::polyline wave;
   for (int i = 0; i < 12000; ++i) wave.Points.push_back({ i * 0.01, std::sin(i * 0.01) });
   const auto original = wave.Points;
   CHECK(ms::simplify_polyline(wave, 0.02) and wave.Points.size() < 600, "Long open RDP without recursion");
   CHECK(wave.Points.front().X IS original.front().X and wave.Points.back().X IS original.back().X,
      "Open endpoints are preserved");
   for (auto p : original) CHECK(distance_to_line(p, wave) <= 0.020000001, "Open RDP error bound");
   ms::polyline circle { .Points = {}, .Closed = true };
   for (int i = 0; i < 720; ++i) {
      const double angle = i * std::numbers::pi / 360;
      circle.Points.push_back({ 10 * std::cos(angle), 10 * std::sin(angle) });
   }
   const auto round = circle.Points;
   CHECK(ms::simplify_polyline(circle, 0.1) and circle.Closed and circle.Points.size() < 80,
      "Closed antipodal-split RDP");
   for (auto p : round) CHECK(distance_to_line(p, circle) <= 0.100000001, "Closed RDP error bound");
   for (auto p : circle.Points) {
      bool opposite = false;
      for (auto q : circle.Points) if (std::hypot(p.X + q.X, p.Y + q.Y) < 1e-8) opposite = true;
      CHECK(opposite, "Antipodal splitting retains circle symmetry");
   }
   CHECK(ms::simplify_polyline(circle, 100) and circle.Points.empty(), "Discard loops collapsed below three points");

   ms::polyline frame { .Points = { { 1, 0 }, { 2, 0 }, { 2, 1 }, { 2, 2 }, { 1, 2 }, { 0, 2 },
      { 0, 1 }, { 0, 0 } }, .Closed = true };
   CHECK(ms::simplify_polyline(frame, 0) and frame.Points.size() IS 4 and signed_area(frame) IS 4,
      "Zero tolerance collapses collinear triples across the loop seam");
   ms::polyline reversal { .Points = { { 0, 0 }, { 2, 0 }, { 1, 0 }, { 1, 1 } } };
   CHECK(ms::simplify_polyline(reversal, 0) and reversal.Points.size() IS 4, "Collinear reversals are retained");
   return true;
}

//********************************************************************************************************************
// Independent cubic sampling oracle: flatten finely, then measure point-to-segment distances without fitter helpers.

ms::point sample_cubic(ms::point Start, const ms::curve_segment &Curve, double T)
{
   const double v = 1 - T;
   return { v * v * v * Start.X + 3 * v * v * T * Curve.X2 + 3 * v * T * T * Curve.X3 + T * T * T * Curve.X,
      v * v * v * Start.Y + 3 * v * v * T * Curve.Y2 + 3 * v * T * T * Curve.Y3 + T * T * T * Curve.Y };
}

ms::polyline flatten_curves(const std::vector<ms::curve_segment> &Curves)
{
   ms::polyline line;
   ms::point previous { 0, 0 };
   for (const auto &curve : Curves) {
      if (curve.Type IS ms::segment_type::CLOSE) { line.Closed = true; continue; }
      if (curve.Type IS ms::segment_type::CUBIC) {
         for (int i = 1; i <= 512; ++i) line.Points.push_back(sample_cubic(previous, curve, i / 512.0));
      }
      else line.Points.push_back({ curve.X, curve.Y });
      previous = { curve.X, curve.Y };
   }
   return line;
}

bool test_cubic_fitting(kt::Log &Log)
{
   for (bool closed : { false, true }) {
      ms::polyline line { .Points = {}, .Closed = closed };
      for (int i = 0; i < 480; ++i) {
         const double t = i / 479.0;
         if (closed) {
            const double angle = i * 2 * std::numbers::pi / 480;
            line.Points.push_back({ 20 * std::cos(angle), 20 * std::sin(angle) });
         }
         else line.Points.push_back({ t * 40, 5 * std::sin(t * 12) });
      }
      for (double smoothness : { 0.01, 0.5, 1.0 }) for (double tolerance : { 0.0, 0.1 }) {
         ms::extract_options options { .Tolerance = tolerance, .Smoothness = smoothness };
         std::vector<ms::curve_segment> curves;
         CHECK(ms::fit_contours(std::span(&line, 1), options, curves) IS ms::status::OKAY, "Fit smooth curve");
         CHECK(curves.size() < line.Points.size() / 4, "Fitting produces compact cubic chains");
         size_t cubics = 0;
         for (const auto &curve : curves) if (curve.Type IS ms::segment_type::CUBIC) ++cubics;
         CHECK(cubics > 0, "Smoothness emits cubics");
         CHECK(curves.front().Type IS ms::segment_type::MOVE, "Curve starts with MOVE");
         const auto flattened = flatten_curves(curves);
         const double budget = std::max(tolerance, 0.05) * (1 + 3 * smoothness);
         for (auto p : line.Points) {
            CHECK(distance_to_line(p, flattened) <= budget + 1e-4, "Independent cubic error bound");
         }
         if (closed) {
            CHECK(curves.back().Type IS ms::segment_type::CLOSE, "Smooth loop closes");
            const auto first = curves[1], last = curves[curves.size() - 2];
            const auto seam = curves.front();
            CHECK(first.Type IS ms::segment_type::CUBIC and last.Type IS ms::segment_type::CUBIC,
               "Both sides of a smooth seam are cubics");
            CHECK(std::hypot(last.X - seam.X, last.Y - seam.Y) < 1e-12, "Closed cubic endpoint is exact");
            CHECK(std::hypot((first.X2 - seam.X) - (last.X - last.X3),
               (first.Y2 - seam.Y) - (last.Y - last.Y3)) < 1e-12, "Equal first derivatives across loop seam");
         }
         else {
            CHECK(curves.front().X IS line.Points.front().X and curves.back().X IS line.Points.back().X and
               curves.back().Y IS line.Points.back().Y, "Open endpoints are exact");
         }
      }
   }
   return true;
}

bool test_cubic_corners_and_limits(kt::Log &Log)
{
   const ms::polyline square { .Points = { { 0, 0 }, { 5, 0 }, { 5, 5 }, { 0, 5 } }, .Closed = true };
   for (double smoothness : { 0.01, 0.5, 1.0 }) {
      ms::extract_options options { .Smoothness = smoothness };
      std::vector<ms::curve_segment> curves;
      CHECK(ms::fit_contours(std::span(&square, 1), options, curves) IS ms::status::OKAY, "Fit a square");
      CHECK(curves.size() IS 6 and curves.front().Type IS ms::segment_type::MOVE and
         curves.back().Type IS ms::segment_type::CLOSE, "Square keeps four exact straight sides");
      for (size_t i = 1; i < 5; ++i) {
         CHECK(curves[i].Type IS ms::segment_type::LINE, "Right-angle corners never acquire handles");
         const auto p = square.Points[i % 4];
         CHECK(curves[i].X IS p.X and curves[i].Y IS p.Y, "Corner positions are exact");
      }
      options.MaxVertices = 5;
      const auto before = curves;
      CHECK(ms::fit_contours(std::span(&square, 1), options, curves) IS ms::status::BUFFER_OVERFLOW,
         "Cubic command budget includes MOVE and CLOSE");
      CHECK(curves.size() IS before.size() and curves[1].X IS before[1].X, "Overflow is transactional");
   }
   ms::polyline long_line;
   for (int i = 0; i < 20000; ++i) long_line.Points.push_back({ i * 0.01, std::sin(i * 0.01) });
   ms::extract_options options { .Smoothness = 0.5 };
   std::vector<ms::curve_segment> curves;
   CHECK(ms::fit_contours(std::span(&long_line, 1), options, curves) IS ms::status::OKAY and curves.size() < 1000,
      "Long open curve fits without recursive stack growth");
   const ms::polyline duplicates { .Points = { { 0, 0 }, { 0, 0 }, { 1, 0 }, { 1, 0 } } };
   CHECK(ms::fit_contours(std::span(&duplicates, 1), options, curves) IS ms::status::OKAY and curves.size() IS 2,
      "Duplicate samples are removed before chord parameterisation");
   ms::polyline invalid { .Points = { { 0, 0 }, { std::numeric_limits<double>::infinity(), 1 } } };
   CHECK(ms::fit_contours(std::span(&invalid, 1), options, curves) IS ms::status::INVALID_ARGUMENT,
      "Fitting rejects non-finite coordinates");
   const ms::polyline enormous { .Points = { { -1e308, 0 }, { 1e308, 0 } } };
   CHECK(ms::fit_contours(std::span(&enormous, 1), options, curves) IS ms::status::INVALID_ARGUMENT,
      "Unrepresentable chord arithmetic fails without emitting non-finite controls");
   for (double bad : { -1.0, 1.1, std::numeric_limits<double>::quiet_NaN() }) {
      options.Smoothness = bad;
      CHECK(ms::fit_contours(std::span(&square, 1), options, curves) IS ms::status::INVALID_ARGUMENT,
         "Fitting validates Smoothness independently");
   }
   return true;
}

bool test_fitted_scalar_contours(kt::Log &Log)
{
   constexpr int size = 65;
   std::vector<float> samples(size * size);
   for (int shape : { 0, 1 }) {
      for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
         const double dx = x - 32, dy = y - 32;
         samples[y * size + x] = float(shape IS 0 ? 20 - std::hypot(dx, dy) :
            20 - std::max(std::abs(dx), std::abs(dy)));
      }
      ms::extract_options options { .Tolerance = 0.1, .Smoothness = 0.5 };
      std::vector<ms::curve_segment> curves;
      CHECK(ms::extract_curves(samples, size, size, size, 0, options, curves) IS ms::status::OKAY,
         "Field extraction uses shared curve fitter");
      const auto flattened = flatten_curves(curves);
      std::vector<ms::polyline> original;
      CHECK(ms::extract_contours(samples, size, size, size, 0, options, original) IS ms::status::OKAY and
         original.size() IS 1, "Reference contour before simplification");
      for (auto p : original[0].Points) {
         CHECK(distance_to_line(p, flattened) <= 0.2501, "Fitted field respects original sample error budget");
      }
      CHECK(signed_area(flattened) * signed_area(original[0]) > 0, "Fitting preserves contour winding");
      if (shape IS 1) CHECK(curves.size() IS 6, "Square SDF preserves its four corners");
   }
   return true;
}

//********************************************************************************************************************

bool test_limits_and_validation(kt::Log &Log)
{
   constexpr int size = 24;
   std::vector<float> samples(size * size);
   for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) samples[y * size + x] = (x + y) % 2 ? -1 : 1;
   std::vector<ms::polyline> lines { { .Points = { { 123, 456 } } } };
   ms::extract_options options { .Tolerance = 100, .MaxVertices = 20 };
   CHECK(ms::extract_contours(samples, size, size, size, 0, options, lines) IS ms::status::BUFFER_OVERFLOW,
      "Checkerboard overflow is checked before simplification");
   CHECK(lines.size() IS 1 and lines[0].Points[0].X IS 123, "Overflow leaves the destination untouched");
   const std::array<float, 4> ramp { -1, 1, -1, 1 };
   options.Tolerance = 0;
   options.MaxVertices = 1;
   CHECK(ms::extract_contours(ramp, 2, 2, 2, 0, options, lines) IS ms::status::BUFFER_OVERFLOW,
      "Chaining also enforces the ceiling");
   options.MaxVertices = 2;
   CHECK(ms::extract_contours(ramp, 2, 2, 2, 0, options, lines) IS ms::status::OKAY and lines.size() IS 1,
      "An exact vertex budget succeeds");
   options.MaxVertices = 0;
   CHECK(ms::extract_contours(ramp, 2, 2, 2, 0, options, lines) IS ms::status::BUFFER_OVERFLOW,
      "Zero budget rejects crossings");
   CHECK(ms::extract_contours(ramp, 2, 2, 2, 10, options, lines) IS ms::status::OKAY and lines.empty(),
      "Zero budget permits empty output");
   CHECK(ms::extract_contours(ramp, 0, 2, 2, 0, {}, lines) IS ms::status::INVALID_ARGUMENT, "Empty dimension");
   CHECK(ms::extract_contours(ramp, 65536, 2, 65536, 0, {}, lines) IS ms::status::INVALID_ARGUMENT,
      "Dimension ceiling");
   CHECK(ms::extract_contours(ramp, 2, 2, 1, 0, {}, lines) IS ms::status::INVALID_ARGUMENT, "Short stride");
   CHECK(ms::extract_contours(ramp, 2, 2, std::numeric_limits<size_t>::max(), 0, {}, lines) IS
      ms::status::INVALID_ARGUMENT, "Stride arithmetic cannot wrap");
   CHECK(ms::extract_contours(std::span(ramp).first(3), 2, 2, 2, 0, {}, lines) IS ms::status::INVALID_ARGUMENT,
      "Short view");
   const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
   for (double invalid : { nan, inf, -inf }) {
      CHECK(ms::extract_contours(ramp, 2, 2, 2, invalid, {}, lines) IS ms::status::INVALID_ARGUMENT,
         "Non-finite level");
      options = {};
      options.Tolerance = invalid;
      CHECK(ms::extract_contours(ramp, 2, 2, 2, 0, options, lines) IS ms::status::INVALID_ARGUMENT,
         "Non-finite tolerance");
   }
   options = {};
   options.Tolerance = -1;
   CHECK(ms::extract_contours(ramp, 2, 2, 2, 0, options, lines) IS ms::status::INVALID_ARGUMENT,
      "Negative tolerance");
   options = {};
   options.ScaleX = 0;
   CHECK(ms::extract_contours(ramp, 2, 2, 2, 0, options, lines) IS ms::status::INVALID_ARGUMENT, "Zero scale");
   options = {};
   options.Smoothness = 0.5;
   CHECK(ms::extract_contours(ramp, 2, 2, 2, 0, options, lines) IS ms::status::OKAY,
      "Positive Smoothness accepts scalar extraction for cubic conversion");
   return true;
}

} // namespace

void filter_marching_squares_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterMarchingSquaresTests");
   for (auto test : { test_case_table, test_saddles, test_analytic_loops, test_coordinates, test_level_hits,
         test_boundaries, test_non_finite, test_small_grid_topology, test_rdp, test_cubic_fitting,
         test_cubic_corners_and_limits, test_fitted_scalar_contours, test_limits_and_validation }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
