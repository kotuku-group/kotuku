// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Header-only scalar contour extraction.  Samples lie at pixel centres; topology uses integer lattice edges.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#ifndef IS
#define IS ==
#endif

namespace marching_squares {

enum class boundary_policy : uint8_t { OPEN, CLOSE_BELOW, CLOSE_ABOVE };
enum class status : uint8_t { OKAY, INVALID_ARGUMENT, BUFFER_OVERFLOW, NO_SUPPORT };

struct point { double X, Y; };

struct polyline {
   std::vector<point> Points;
   bool Closed = false;
};

enum class segment_type : uint8_t { MOVE, LINE, CUBIC, CLOSE };

struct curve_segment {
   segment_type Type;
   double X = 0, Y = 0;       // Endpoint, except for CLOSE.
   double X2 = 0, Y2 = 0;     // First control point of a CUBIC.
   double X3 = 0, Y3 = 0;     // Second control point of a CUBIC.
};

struct extract_options {
   double OriginX = 0.0;      // Output position = Origin + (grid coordinate + 0.5) * Scale.
   double OriginY = 0.0;
   double ScaleX = 1.0;
   double ScaleY = 1.0;
   double Tolerance = 0.0;    // RDP tolerance in output units; zero only removes collinear points.
   double Smoothness = 0.0;   // Cubic fitting factor in [0,1]; zero emits simplified polylines.
   boundary_policy Boundary = boundary_policy::OPEN;
   size_t MaxVertices = 1'000'000; // Bounds collected segments and chained vertices before simplification.
};

namespace detail {

inline bool coincident(point A, point B)
{
   return std::hypot(A.X - B.X, A.Y - B.Y) < 1e-9;
}

inline double segment_distance(point P, point A, point B)
{
   const double dx = B.X - A.X, dy = B.Y - A.Y;
   const double length = std::hypot(dx, dy);
   if (length IS 0) return std::hypot(P.X - A.X, P.Y - A.Y);
   const double nx = dx / length, ny = dy / length;
   const double along = std::clamp((P.X - A.X) * nx + (P.Y - A.Y) * ny, 0.0, length);
   return std::hypot((P.X - A.X) - along * nx, (P.Y - A.Y) - along * ny);
}

inline bool collinear(point A, point B, point C)
{
   const double ax = B.X - A.X, ay = B.Y - A.Y, bx = C.X - B.X, by = C.Y - B.Y;
   return std::abs(ax * by - ay * bx) < 1e-12 and ax * bx + ay * by >= 0;
}

//********************************************************************************************************************
// Stack-based RDP on one arc.  Closed arcs use index N for the repeated first point, without storing it twice.

inline void simplify_arc(const std::vector<point> &Points, size_t First, size_t Last, double Tolerance,
   std::vector<uint8_t> &Keep)
{
   std::vector<std::pair<size_t, size_t>> stack { { First, Last } };
   Keep[First % Points.size()] = Keep[Last % Points.size()] = 1;
   while (not stack.empty()) {
      const auto [first, last] = stack.back();
      stack.pop_back();
      double greatest = Tolerance;
      size_t split = first;
      const point a = Points[first % Points.size()], b = Points[last % Points.size()];
      const double tie_error = 32 * std::numeric_limits<double>::epsilon() * std::hypot(b.X - a.X, b.Y - a.Y);
      for (size_t i = first + 1; i < last; ++i) {
         const double distance = segment_distance(Points[i % Points.size()], a, b);
         // Keep the first near-equal maximum so round-off cannot break symmetry between antipodal arcs.
         // The initial comparison remains strict against Tolerance, preserving the geometric error bound.
         if (distance > greatest and (split IS first or distance - greatest > tie_error)) {
            greatest = distance;
            split = i;
         }
      }
      if (split IS first) continue;
      Keep[split % Points.size()] = 1;
      stack.emplace_back(first, split);
      stack.emplace_back(split, last);
   }
}

// Canonical edges are ordered left-to-right or top-to-bottom, including the virtual outer lattice.

inline uint64_t edge_key(int X, int Y, bool Vertical)
{
   return (((uint64_t(Y + 1) << 32) | uint64_t(X + 1)) << 1) | uint64_t(Vertical);
}

struct crossing {
   uint64_t Key;
   point Position;
};

struct edge_segment {
   crossing Start, End;
   bool Visited = false;
};

constexpr size_t NO_SEGMENT = std::numeric_limits<size_t>::max();

struct edge_link {
   size_t Outgoing = NO_SEGMENT;
   bool Incoming = false;
};

// Edges: top, right, bottom, left.  Each pair is directed with the high side on the visual left in Y-down space.
// Cases 5 and 10 are replaced by the asymptotic decider below.

constexpr std::array<std::array<int, 2>, 16> CASE_EDGES {{
   { -1, -1 }, { 2, 3 }, { 1, 2 }, { 1, 3 },
   { 0, 1 }, { -1, -1 }, { 0, 2 }, { 0, 3 },
   { 3, 0 }, { 2, 0 }, { -1, -1 }, { 1, 0 },
   { 3, 1 }, { 2, 1 }, { 3, 2 }, { -1, -1 }
}};

} // namespace detail

//********************************************************************************************************************
// Simplifies a finite, deduplicated polyline.  Closed loops use two farthest-point anchors to avoid a seam kink.
// Loops reduced below three vertices are discarded.  Invalid tolerances leave the polyline untouched.

inline bool simplify_polyline(polyline &Line, double Tolerance)
{
   if (not std::isfinite(Tolerance) or Tolerance < 0) return false;
   auto &points = Line.Points;
   if (points.size() < 3) return true;
   if (Tolerance IS 0) {
      size_t count = 0;
      for (size_t i = 0; i < points.size(); ++i) {
         const point next = points[i];
         while (count >= 2 and detail::collinear(points[count - 2], points[count - 1], next)) --count;
         points[count++] = next;
      }
      points.resize(count);
      size_t first = 0;
      while (Line.Closed and points.size() - first >= 3) {
         if (detail::collinear(points.back(), points[first], points[first + 1])) ++first;
         else if (detail::collinear(points[points.size() - 2], points.back(), points[first])) points.pop_back();
         else break;
      }
      points.erase(points.begin(), points.begin() + first);
   }
   else {
      std::vector<uint8_t> keep(points.size(), 0);
      if (Line.Closed) {
         auto farthest = [&](size_t Anchor) {
            size_t index = Anchor;
            double greatest = 0;
            for (size_t i = 0; i < points.size(); ++i) {
               const double distance = std::hypot(points[i].X - points[Anchor].X, points[i].Y - points[Anchor].Y);
               if (distance > greatest) { greatest = distance; index = i; }
            }
            return index;
         };
         const size_t a = farthest(0), b = farthest(a);
         std::rotate(points.begin(), points.begin() + a, points.end());
         const size_t split = (b + points.size() - a) % points.size();
         detail::simplify_arc(points, 0, split, Tolerance, keep);
         detail::simplify_arc(points, split, points.size(), Tolerance, keep);
      }
      else detail::simplify_arc(points, 0, points.size() - 1, Tolerance, keep);
      size_t count = 0;
      for (size_t i = 0; i < points.size(); ++i) if (keep[i]) points[count++] = points[i];
      points.resize(count);
   }
   if (Line.Closed and points.size() < 3) points.clear();
   return true;
}

//********************************************************************************************************************
// Extracts one level from a row-major float view.  RowStride is measured in floats, including any row padding.
// The view must contain at least (Height - 1) * RowStride + Width floats; dimensions match the 65535 bitmap limit.
// OPEN skips cells touching non-finite samples.  Closure policies substitute a signed virtual sample for missing
// values and clamp outer crossings to the pixel-centre rim.  Edge identities, never rounded positions, join cells.
// Output is replaced only on success.  Limits apply before simplification, including points in degenerate chains.
// Callers map status to their own error system.  This helper has no object or framework allocation dependencies.

inline status extract_contours(std::span<const float> Samples, int Width, int Height, size_t RowStride, double Level,
   const extract_options &Options, std::vector<polyline> &Output)
{
   if (Width < 1 or Height < 1 or Width > 65535 or Height > 65535 or RowStride < size_t(Width) or
       not std::isfinite(Level) or not std::isfinite(Options.Tolerance) or Options.Tolerance < 0 or
       not std::isfinite(Options.Smoothness) or Options.Smoothness < 0 or Options.Smoothness > 1 or
       not std::isfinite(Options.OriginX) or not std::isfinite(Options.OriginY) or
       not std::isfinite(Options.ScaleX) or not std::isfinite(Options.ScaleY) or
       Options.ScaleX IS 0 or Options.ScaleY IS 0 or
       not std::isfinite(Options.OriginX + 0.5 * Options.ScaleX) or
       not std::isfinite(Options.OriginY + 0.5 * Options.ScaleY) or
       not std::isfinite(Options.OriginX + (Width - 0.5) * Options.ScaleX) or
       not std::isfinite(Options.OriginY + (Height - 0.5) * Options.ScaleY)) return status::INVALID_ARGUMENT;
   if (Options.Boundary != boundary_policy::OPEN and Options.Boundary != boundary_policy::CLOSE_BELOW and
       Options.Boundary != boundary_policy::CLOSE_ABOVE) return status::INVALID_ARGUMENT;
   if (Samples.size() < size_t(Width) or
       size_t(Height - 1) > (Samples.size() - size_t(Width)) / RowStride) return status::INVALID_ARGUMENT;

   const bool close = Options.Boundary != boundary_policy::OPEN;
   const double padding = Options.Boundary IS boundary_policy::CLOSE_ABOVE ? 1.0 : -1.0;
   std::vector<detail::edge_segment> segments;
   std::unordered_map<uint64_t, detail::edge_link> links;
   auto sample = [&](int X, int Y) {
      if (X < 0 or X >= Width or Y < 0 or Y >= Height) return padding;
      const double value = Samples[size_t(Y) * RowStride + X];
      return std::isfinite(value) ? value - Level : (close ? padding : value);
   };

   const int first = close ? -1 : 0;
   for (int y = first; y < Height - (close ? 0 : 1); ++y) {
      for (int x = first; x < Width - (close ? 0 : 1); ++x) {
         const std::array<double, 4> values { sample(x, y), sample(x + 1, y),
            sample(x + 1, y + 1), sample(x, y + 1) };
         int code = 0;
         bool valid = true;
         for (int i = 0; i < 4; ++i) {
            if (not std::isfinite(values[i])) { valid = false; break; }
            if (values[i] >= 0) code |= 8 >> i;
         }
         if (not valid or code IS 0 or code IS 15) continue;

         auto crossing = [&](int Edge) -> detail::crossing {
            constexpr std::array<int, 4> a { 0, 1, 3, 0 }, b { 1, 2, 2, 3 };
            const bool vertical = Edge IS 1 or Edge IS 3;
            const int gx = x + (Edge IS 1), gy = y + (Edge IS 2);
            const double v0 = values[a[Edge]], v1 = values[b[Edge]];
            const double t = std::clamp(v0 / (v0 - v1), 0.0, 1.0);
            const double px = std::clamp(gx + (vertical ? 0.0 : t), 0.0, double(Width - 1));
            const double py = std::clamp(gy + (vertical ? t : 0.0), 0.0, double(Height - 1));
            return { detail::edge_key(gx, gy, vertical),
               { Options.OriginX + (px + 0.5) * Options.ScaleX,
                 Options.OriginY + (py + 0.5) * Options.ScaleY } };
         };
         auto emit = [&](int Start, int End) {
            if (segments.size() >= Options.MaxVertices) return false;
            const auto start = crossing(Start), end = crossing(End);
            links[start.Key].Outgoing = segments.size();
            links[end.Key].Incoming = true;
            segments.push_back({ start, end });
            return true;
         };

         if (code IS 5 or code IS 10) {
            const double ac = values[0] * values[2], bd = values[1] * values[3];
            // Equality connects the high corners in either case, deterministically resolving a saddle on the level.
            const bool connected = code IS 10 ? ac >= bd : ac <= bd;
            if (code IS 5) {
               if (not emit(0, connected ? 3 : 1) or not emit(2, connected ? 1 : 3)) {
                  return status::BUFFER_OVERFLOW;
               }
            }
            else if (not emit(3, connected ? 2 : 0) or not emit(1, connected ? 0 : 2)) {
               return status::BUFFER_OVERFLOW;
            }
         }
         else if (not emit(detail::CASE_EDGES[code][0], detail::CASE_EDGES[code][1])) {
            return status::BUFFER_OVERFLOW;
         }
      }
   }

   std::vector<polyline> contours;
   size_t vertices = 0;
   auto trace = [&](size_t Index) {
      polyline line;
      const uint64_t start_key = segments[Index].Start.Key;
      auto append = [&](point P) {
         if (not line.Points.empty() and detail::coincident(line.Points.back(), P)) return true;
         if (vertices >= Options.MaxVertices) return false;
         ++vertices;
         line.Points.push_back(P);
         return true;
      };
      if (not append(segments[Index].Start.Position)) return false;
      while (Index != detail::NO_SEGMENT and not segments[Index].Visited) {
         auto &segment = segments[Index];
         segment.Visited = true;
         if (segment.End.Key IS start_key) { line.Closed = true; break; }
         if (not append(segment.End.Position)) return false;
         Index = links.find(segment.End.Key)->second.Outgoing;
      }
      if (line.Closed and line.Points.size() > 1 and detail::coincident(line.Points.front(), line.Points.back())) {
         line.Points.pop_back();
      }
      if (line.Points.size() >= (line.Closed ? 3u : 2u)) {
         if (Options.Smoothness IS 0) simplify_polyline(line, Options.Tolerance);
         if (not line.Points.empty()) {
            if ((Options.ScaleX < 0) != (Options.ScaleY < 0)) std::reverse(line.Points.begin(), line.Points.end());
            contours.push_back(std::move(line));
         }
      }
      return true;
   };

   // Open chains must be traced before loops, even when their first segment was collected late in the scan.
   for (size_t i = 0; i < segments.size(); ++i) {
      if (not segments[i].Visited and not links.find(segments[i].Start.Key)->second.Incoming) {
         if (not trace(i)) return status::BUFFER_OVERFLOW;
      }
   }
   for (size_t i = 0; i < segments.size(); ++i) {
      if (not segments[i].Visited and not trace(i)) return status::BUFFER_OVERFLOW;
   }
   Output = std::move(contours);
   return status::OKAY;
}

//********************************************************************************************************************
// Schneider's least-squares cubic fitter.  Tasks hold spans, never copies of their points; splitting uses an explicit
// stack.  Right tangents point backwards, into a span, as in Graphics Gems (1990).

namespace detail {

inline point subtract(point A, point B) { return { A.X - B.X, A.Y - B.Y }; }
inline point multiply(point A, double Scale) { return { A.X * Scale, A.Y * Scale }; }
inline double dot(point A, point B) { return A.X * B.X + A.Y * B.Y; }
inline double magnitude(point A) { return std::hypot(A.X, A.Y); }

inline point normalise(point A)
{
   const double length = magnitude(A);
   return length > 0 ? multiply(A, 1 / length) : point { 0, 0 };
}

inline point interpolate(point A, point B, double U)
{
   return { (1 - U) * A.X + U * B.X, (1 - U) * A.Y + U * B.Y };
}

using cubic = std::array<point, 4>;

inline point evaluate(const cubic &Curve, double U)
{
   const auto a = interpolate(Curve[0], Curve[1], U), b = interpolate(Curve[1], Curve[2], U);
   const auto c = interpolate(Curve[2], Curve[3], U);
   return interpolate(interpolate(a, b, U), interpolate(b, c, U), U);
}

struct fit_task {
   size_t First, Last;
   point Left, Right;
   double StartHandle = -1, EndHandle = -1;
};

inline cubic generate_cubic(std::span<const point> Points, std::span<const double> U, const fit_task &Task)
{
   const auto first = Points.front(), last = Points.back();
   double c00 = 0, c01 = 0, c11 = 0, x0 = 0, x1 = 0;
   for (size_t i = 0; i < Points.size(); ++i) {
      const double u = U[i], v = 1 - u, b1 = 3 * u * v * v, b2 = 3 * u * u * v;
      const auto a = multiply(Task.Left, b1), b = multiply(Task.Right, b2);
      const point residual { Points[i].X - first.X * (v * v * v + b1) - last.X * (u * u * u + b2),
         Points[i].Y - first.Y * (v * v * v + b1) - last.Y * (u * u * u + b2) };
      c00 += dot(a, a);
      c01 += dot(a, b);
      c11 += dot(b, b);
      x0 += dot(a, residual);
      x1 += dot(b, residual);
   }
   const double determinant = c00 * c11 - c01 * c01;
   double left = 0, right = 0;
   if (determinant > 1e-12 * c00 * c11) {
      left = (x0 * c11 - x1 * c01) / determinant;
      right = (x1 * c00 - x0 * c01) / determinant;
   }
   const double fallback = magnitude(subtract(last, first)) / 3;
   if (not std::isfinite(left) or not std::isfinite(right) or left <= 1e-6 or right <= 1e-6) {
      left = right = fallback; // Wu–Barsky chord-third handles for singular or backwards fits.
   }
   // Fix equal seam handles on a smooth closed loop.  Solve the remaining one-dimensional system when possible.
   if (Task.StartHandle >= 0) {
      left = Task.StartHandle;
      if (c11 > 0) right = (x1 - c01 * left) / c11;
   }
   if (Task.EndHandle >= 0) {
      right = Task.EndHandle;
      if (Task.StartHandle < 0 and c00 > 0) left = (x0 - c01 * right) / c00;
   }
   if (not std::isfinite(left) or left <= 1e-6) left = Task.StartHandle >= 0 ? Task.StartHandle : fallback;
   if (not std::isfinite(right) or right <= 1e-6) right = Task.EndHandle >= 0 ? Task.EndHandle : fallback;
   return { first, point { first.X + left * Task.Left.X, first.Y + left * Task.Left.Y },
      point { last.X + right * Task.Right.X, last.Y + right * Task.Right.Y }, last };
}

inline double fit_error(std::span<const point> Points, const cubic &Curve, std::span<const double> U, size_t &Split)
{
   double greatest = 0;
   Split = Points.size() / 2;
   for (auto p : Curve) {
      if (not std::isfinite(p.X) or not std::isfinite(p.Y)) return std::numeric_limits<double>::infinity();
   }
   for (size_t i = 1; i + 1 < Points.size(); ++i) {
      const auto delta = subtract(evaluate(Curve, U[i]), Points[i]);
      const double error = dot(delta, delta);
      if (not std::isfinite(error)) return std::numeric_limits<double>::infinity();
      if (error > greatest) { greatest = error; Split = i; }
   }
   return greatest;
}

inline bool reparameterise(std::span<const point> Points, const cubic &Curve, std::vector<double> &U)
{
   auto next = U;
   for (size_t i = 1; i + 1 < Points.size(); ++i) {
      const double u = U[i];
      const auto a = multiply(subtract(Curve[1], Curve[0]), 3);
      const auto b = multiply(subtract(Curve[2], Curve[1]), 3);
      const auto c = multiply(subtract(Curve[3], Curve[2]), 3);
      const auto first = interpolate(interpolate(a, b, u), interpolate(b, c, u), u);
      const auto second = multiply(interpolate(subtract(b, a), subtract(c, b), u), 2);
      const auto delta = subtract(evaluate(Curve, u), Points[i]);
      const double denominator = dot(first, first) + dot(delta, second);
      if (std::isfinite(denominator) and std::abs(denominator) > 1e-15) {
         next[i] = std::clamp(u - dot(delta, first) / denominator, 0.0, 1.0);
      }
      if (not std::isfinite(next[i]) or next[i] <= next[i - 1] or next[i] >= 1) return false;
   }
   U = std::move(next);
   return true;
}

inline status fit_span(std::span<const point> Points, fit_task Initial, double ErrorSquared, size_t Limit,
   std::vector<curve_segment> &Output)
{
   std::vector<fit_task> stack { Initial };
   while (not stack.empty()) {
      const auto task = stack.back();
      stack.pop_back();
      const auto points = Points.subspan(task.First, task.Last - task.First + 1);
      const auto chord = normalise(subtract(points.back(), points.front()));
      if (task.StartHandle < 0 and task.EndHandle < 0 and dot(chord, task.Left) > 1 - 1e-12 and
          dot(chord, task.Right) < -1 + 1e-12) {
         bool straight = true;
         for (auto p : points) {
            if (segment_distance(p, points.front(), points.back()) > 1e-12) { straight = false; break; }
         }
         if (straight) {
            if (Output.size() >= Limit) return status::BUFFER_OVERFLOW;
            Output.push_back({ segment_type::LINE, points.back().X, points.back().Y });
            continue;
         }
      }
      std::vector<double> u(points.size(), 0);
      for (size_t i = 1; i < points.size(); ++i) u[i] = u[i - 1] + magnitude(subtract(points[i], points[i - 1]));
      if (u.back() <= 0 or not std::isfinite(u.back())) return status::INVALID_ARGUMENT;
      const double length = u.back();
      for (auto &value : u) value /= length;
      auto curve = generate_cubic(points, u, task);
      size_t split;
      double error = fit_error(points, curve, u, split);
      if (error > ErrorSquared and error < 4 * ErrorSquared) {
         for (int iteration = 0; iteration < 4; ++iteration) {
            if (not reparameterise(points, curve, u)) break;
            curve = generate_cubic(points, u, task);
            error = fit_error(points, curve, u, split);
            if (error <= ErrorSquared) break;
         }
      }
      if (std::isfinite(error) and error <= ErrorSquared) {
         if (Output.size() >= Limit) return status::BUFFER_OVERFLOW;
         Output.push_back({ segment_type::CUBIC, curve[3].X, curve[3].Y,
            curve[1].X, curve[1].Y, curve[2].X, curve[2].Y });
         continue;
      }
      // A numerically unrepresentable two-point fit cannot be split any further.
      if (points.size() <= 2) return status::INVALID_ARGUMENT;
      const size_t middle = task.First + split;
      auto tangent = normalise(subtract(Points[middle - 1], Points[middle + 1]));
      if (magnitude(tangent) IS 0) tangent = normalise(subtract(Points[middle - 1], Points[middle]));
      stack.push_back({ middle, task.Last, multiply(tangent, -1), task.Right, -1, task.EndHandle });
      stack.push_back({ task.First, middle, task.Left, tangent, task.StartHandle, -1 });
   }
   return status::OKAY;
}

} // namespace detail

//********************************************************************************************************************
// Converts finite contour chains to MOVE/LINE/CUBIC/CLOSE commands.  Smooth fitting uses unsimplified samples so that
// its error budget is measured against the original contour, rather than a previously simplified approximation.
// Turns over 60 degrees split spans, preserving crisp corners for every positive Smoothness.  Smooth closed loops
// share cyclic tangents and equal seam handles, giving matching first derivatives on both sides of the wrap vertex.
// Output and command limits are transactional, just as for extract_contours().

inline status fit_contours(std::span<const polyline> Contours, const extract_options &Options,
   std::vector<curve_segment> &Output)
{
   if (not std::isfinite(Options.Tolerance) or Options.Tolerance < 0 or
       not std::isfinite(Options.Smoothness) or Options.Smoothness < 0 or Options.Smoothness > 1) {
      return status::INVALID_ARGUMENT;
   }
   std::vector<curve_segment> commands;
   const double error = std::max(Options.Tolerance, 0.05) * (1 + 3 * Options.Smoothness);
   auto append = [&](curve_segment Command) {
      if (commands.size() >= Options.MaxVertices) return false;
      commands.push_back(Command);
      return true;
   };
   for (const auto &line : Contours) {
      std::vector<point> points;
      if (line.Points.size() > Options.MaxVertices) return status::BUFFER_OVERFLOW;
      for (auto p : line.Points) {
         if (not std::isfinite(p.X) or not std::isfinite(p.Y)) return status::INVALID_ARGUMENT;
         if (points.empty() or not detail::coincident(points.back(), p)) points.push_back(p);
      }
      if (line.Closed and points.size() > 1 and detail::coincident(points.front(), points.back())) points.pop_back();
      if (points.size() < (line.Closed ? 3u : 2u)) continue;
      if (Options.Smoothness IS 0) {
         if (not append({ segment_type::MOVE, points[0].X, points[0].Y })) return status::BUFFER_OVERFLOW;
         for (size_t i = 1; i < points.size(); ++i) {
            if (not append({ segment_type::LINE, points[i].X, points[i].Y })) return status::BUFFER_OVERFLOW;
         }
      }
      else {
         std::vector<size_t> corners;
         for (size_t i = line.Closed ? 0 : 1; i < points.size() - (line.Closed ? 0 : 1); ++i) {
            const auto incoming = detail::normalise(detail::subtract(points[i],
               points[(i + points.size() - 1) % points.size()]));
            const auto outgoing = detail::normalise(detail::subtract(points[(i + 1) % points.size()], points[i]));
            if (detail::dot(incoming, outgoing) < 0.5) corners.push_back(i);
         }
         const bool smooth_loop = line.Closed and corners.empty();
         if (line.Closed) {
            const size_t seam = corners.empty() ? 0 : corners.front();
            std::rotate(points.begin(), points.begin() + seam, points.end());
            for (auto &corner : corners) corner -= seam;
            points.push_back(points.front());
         }
         const size_t last = points.size() - 1;
         if (corners.empty() or corners.front() != 0) corners.insert(corners.begin(), 0);
         if (corners.back() != last) corners.push_back(last);
         if (not append({ segment_type::MOVE, points[0].X, points[0].Y })) return status::BUFFER_OVERFLOW;
         auto seam_tangent = detail::normalise(detail::subtract(points[1], points[last - 1]));
         if (detail::magnitude(seam_tangent) IS 0) {
            seam_tangent = detail::normalise(detail::subtract(points[1], points[0]));
         }
         const double seam_handle = std::min(detail::magnitude(detail::subtract(points[1], points[0])),
            detail::magnitude(detail::subtract(points[last - 1], points[0]))) / 3;
         for (size_t i = 1; i < corners.size(); ++i) {
            const size_t first = corners[i - 1], end = corners[i];
            const auto left = smooth_loop ? seam_tangent :
               detail::normalise(detail::subtract(points[first + 1], points[first]));
            const auto right = smooth_loop ? detail::multiply(seam_tangent, -1) :
               detail::normalise(detail::subtract(points[end - 1], points[end]));
            const detail::fit_task task { first, end, left, right,
               smooth_loop ? seam_handle : -1, smooth_loop ? seam_handle : -1 };
            if (auto result = detail::fit_span(points, task, error * error, Options.MaxVertices, commands);
                result != status::OKAY) return result;
         }
      }
      if (line.Closed and not append({ segment_type::CLOSE })) return status::BUFFER_OVERFLOW;
   }
   Output = std::move(commands);
   return status::OKAY;
}

// Extract and convert in one call, sharing the same fitting and command limit for both public consumers.

inline status extract_curves(std::span<const float> Samples, int Width, int Height, size_t RowStride, double Level,
   const extract_options &Options, std::vector<curve_segment> &Output)
{
   std::vector<polyline> contours;
   const auto result = extract_contours(Samples, Width, Height, RowStride, Level, Options, contours);
   if (result != status::OKAY) return result;
   return fit_contours(contours, Options, Output);
}

} // namespace marching_squares
