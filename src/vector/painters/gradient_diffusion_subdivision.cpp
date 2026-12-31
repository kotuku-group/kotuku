#include "gradient_diffusion_subdivision.h"
#include "gradient_diffusion_colour.h"
#include <numeric>

namespace diffusion {
namespace {

bool validate(ColourStop &Stop)
{
   if (not valid_colour(Stop.colour)) return false;
   Stop.colour = clamp_colour(Stop.colour);
   return true;
}

bool validate(BlurStop &Stop)
{
   return valid_blur(Stop.value);
}

template<class Stop>
bool normalise(std::vector<Stop> &Stops, std::vector<double> &Offsets)
{
   for (auto &stop : Stops) {
      if ((not std::isfinite(stop.offset)) or (stop.offset < 0.0) or (stop.offset > 1.0) or
          (not validate(stop))) return false;
   }

   if (Stops.size() > 1) {
      std::stable_sort(Stops.begin(), Stops.end(), [](const Stop &A, const Stop &B) {
         if (A.offset IS B.offset) return A.order < B.order;
         return A.offset < B.offset;
      });
   }

   size_t count = 0;
   for (const auto &stop : Stops) {
      if ((count IS 0) or (Stops[count - 1].offset != stop.offset)) {
         if ((stop.offset > 0.0) and (stop.offset < 1.0)) Offsets.push_back(stop.offset);
         count++;
      }
      Stops[count - 1] = stop;
   }
   Stops.resize(count);
   return true;
}

// Monotonic cursors return the authored value exactly at a stop and extend the nearest value beyond the outermost
// stops.  ColourCursor caches premultiplied interval endpoints so linear-RGB power conversions are not repeated
// across multiple cuts in the same interval.

struct ColourCursor {
   const std::vector<ColourStop> &stops;
   VCS space;
   GCI interpolation;
   size_t index = 0;
   size_t cached_interval = 0;
   float start_premul[4] = {};
   float end_premul[4] = {};

   FRGB evaluate(double Offset) {
      while ((index < stops.size()) and (stops[index].offset < Offset)) index++;
      if (index >= stops.size()) return stops.back().colour;
      if ((index IS 0) or (stops[index].offset IS Offset)) return stops[index].colour;

      if (cached_interval != index) {
         if ((cached_interval > 0) and (cached_interval + 1 IS index)) {
            for (int c = 0; c < 4; c++) start_premul[c] = end_premul[c];
         }
         else prepare_colour(stops[index - 1].colour, space, interpolation, start_premul);

         prepare_colour(stops[index].colour, space, interpolation, end_premul);
         cached_interval = index;
      }

      const double prev_offset = stops[index - 1].offset;
      const double t = (Offset - prev_offset) / (stops[index].offset - prev_offset);
      float colour[4];
      interpolate(start_premul, end_premul, t, colour);

      const float alpha = colour[3];
      if (alpha IS 0.0f) return FRGB(0, 0, 0, 0);

      if (interpolation IS GCI::OKLAB) {
         struct LinearRGBA { double r, g, b, a; };
         const double scale = 1.0 / alpha;
         const auto rgb = map_oklab_to_linear_rgb<LinearRGBA>(
            { colour[0] * scale, colour[1] * scale, colour[2] * scale }, alpha);
         return clamp_colour(FRGB(float(extended_linear_to_srgb(rgb.r)), float(extended_linear_to_srgb(rgb.g)),
            float(extended_linear_to_srgb(rgb.b)), alpha));
      }

      FRGB result(colour[0] / alpha, colour[1] / alpha, colour[2] / alpha, alpha);
      if (space IS VCS::LINEAR_RGB) rgb_to_linear::invert(result);
      return clamp_colour(result);
   }
};

struct BlurCursor {
   const std::vector<BlurStop> &stops;
   size_t index = 0;

   double evaluate(double Offset) {
      if (stops.empty()) return 0.0;
      while ((index < stops.size()) and (stops[index].offset < Offset)) index++;
      if (index >= stops.size()) return stops.back().value;
      if ((index IS 0) or (stops[index].offset IS Offset)) return stops[index].value;

      const auto &prev = stops[index - 1];
      const double t = (Offset - prev.offset) / (stops[index].offset - prev.offset);
      return std::lerp(prev.value, stops[index].value, t);
   }
};

// De Casteljau subdivision.  Retain the right cubic for the next cut.

MeshControl split(MeshControl &Remainder, double T)
{
   struct Point { double x, y; };
   auto lerp = [T](Point A, Point B) {
      return Point { std::lerp(A.x, B.x, T), std::lerp(A.y, B.y, T) };
   };

   const Point p0 { Remainder.StartX, Remainder.StartY };
   const Point p1 { Remainder.X1, Remainder.Y1 };
   const Point p2 { Remainder.X2, Remainder.Y2 };
   const Point p3 { Remainder.EndX, Remainder.EndY };

   const auto a = lerp(p0, p1);
   const auto b = lerp(p1, p2);
   const auto c = lerp(p2, p3);
   const auto d = lerp(a, b);
   const auto e = lerp(b, c);
   const auto joint = lerp(d, e);

   Remainder = { joint.x, joint.y, p3.x, p3.y, e.x, e.y, c.x, c.y };
   return { p0.x, p0.y, joint.x, joint.y, a.x, a.y, d.x, d.y };
}

//********************************************************************************************************************
// A linear cubic needs only its chord length.  For other cubics, keep cumulative lengths at the ends of
// adaptive quadrature intervals so that each inversion only reintegrates part of one interval.

struct ArcLength {
   struct Sample { double t, length; };
   const MeshControl &curve;
   double length = 1.0;
   std::vector<Sample> samples;

   explicit ArcLength(const MeshControl &Curve) : curve(Curve) { }

   double speed(double T) const {
      const double u = 1.0 - T;
      auto derivative = [u, T](double P0, double P1, double P2, double P3) {
         return u * u * (P1 - P0) + 2.0 * u * T * (P2 - P1) + T * T * (P3 - P2);
      };
      return 3.0 * std::hypot(derivative(curve.StartX, curve.X1, curve.X2, curve.EndX),
         derivative(curve.StartY, curve.Y1, curve.Y2, curve.EndY));
   }

   // Five-point Gauss-Legendre quadrature of the speed over [A, B].

   double integrate(double A, double B) const {
      const double mid = std::midpoint(A, B);
      const double half = (B - A) * 0.5;
      const double inner = half * 0.5384693101056831;
      const double outer = half * 0.9061798459386640;
      return half * (0.5688888888888889 * speed(mid) +
         0.4786286704993665 * (speed(mid - inner) + speed(mid + inner)) +
         0.2369268850561891 * (speed(mid - outer) + speed(mid + outer)));
   }

   void subdivide(double A, double B, double Whole, double Tolerance, int Depth) {
      // A reversal near an endpoint can escape all five interior nodes.  Compare with a Gauss-Lobatto
      // estimate which includes both endpoints, retaining the Gauss-Legendre length for inversion.
      const double mid = std::midpoint(A, B);
      const double half = (B - A) * 0.5;
      const double delta = half * 0.6546536707079771;
      const double estimate = half * (0.1 * (speed(A) + speed(B)) + (32.0 / 45.0) * speed(mid) +
         (49.0 / 90.0) * (speed(mid - delta) + speed(mid + delta)));
      if ((Depth < 24) and (std::abs(estimate - Whole) > Tolerance)) {
         subdivide(A, mid, integrate(A, mid), Tolerance, Depth + 1);
         subdivide(mid, B, integrate(mid, B), Tolerance, Depth + 1);
      }
      else {
         length += Whole;
         samples.push_back({ B, length });
      }
   }

   void measure() {
      const double dx = curve.EndX - curve.StartX;
      const double dy = curve.EndY - curve.StartY;
      if ((curve.X1 IS curve.StartX + dx / 3.0) and (curve.Y1 IS curve.StartY + dy / 3.0) and
          (curve.X2 IS curve.StartX + dx * 2.0 / 3.0) and (curve.Y2 IS curve.StartY + dy * 2.0 / 3.0)) {
         length = std::hypot(dx, dy);
         return;
      }

      const double whole = integrate(0.0, 1.0);
      length = 0.0;
      samples.push_back({ 0.0, 0.0 });
      subdivide(0.0, 1.0, whole, 1e-13 * whole, 0);
   }

   double parameter(double Fraction) const {
      if (samples.empty()) return Fraction;

      const double target = Fraction * length;
      const auto upper = std::lower_bound(samples.begin() + 1, samples.end(), target,
         [](const Sample &Point, double Target) { return Point.length < Target; });
      const auto &base = *(upper - 1);
      if (target IS upper->length) return upper->t;

      double lo = base.t, hi = upper->t;
      double t = std::lerp(lo, hi, (target - base.length) / (upper->length - base.length));
      for (int i = 0; i < 48; i++) {
         const double error = base.length + integrate(base.t, t) - target;
         if ((std::abs(error) <= 1e-11 * length) or (hi - lo <= 1e-12)) break;
         if (error < 0.0) lo = t;
         else hi = t;

         const double rate = speed(t);
         const double next = (rate > 0.0) ? t - error / rate : lo;
         t = ((next > lo) and (next < hi)) ? next : std::midpoint(lo, hi);
      }
      return t;
   }
};

//********************************************************************************************************************
// Evaluate all ramps at the union of authored offsets and cubic boundaries.  Only the geometry needs local t.
// Carrying the previous end into the next start preserves exact joins even between different cubics.

ERR expand_cubics(std::span<const ArcLength> Segments, double Total, std::span<const ColourStop> Left,
   std::span<const ColourStop> Right, std::span<const BlurStop> Blur, VCS Space, GCI Interpolation,
   std::vector<DiffusionCurveRecord> &Records)
{
   std::vector<ColourStop> left(Left.begin(), Left.end()), right(Right.begin(), Right.end());
   std::vector<BlurStop> blur(Blur.begin(), Blur.end());
   std::vector<double> offsets;
   offsets.reserve(Left.size() + Right.size() + Blur.size());
   if ((not normalise(left, offsets)) or (not normalise(right, offsets)) or (not normalise(blur, offsets))) {
      return ERR::InvalidValue;
   }

   std::sort(offsets.begin(), offsets.end());
   offsets.erase(std::unique(offsets.begin(), offsets.end()), offsets.end());

   ColourCursor left_cursor { left, Space, Interpolation };
   ColourCursor right_cursor { right, Space, Interpolation };
   BlurCursor blur_cursor { blur };

   // A caller may be splitting a curve from Records itself.
   std::vector<DiffusionCurveRecord> result;
   result.reserve(offsets.size() + Segments.size());
   DiffusionCurveRecord segment = {};
   segment.LeftStart  = left.front().colour;
   segment.RightStart = right.front().colour;
   segment.BlurStart  = blur.empty() ? 0.0 : blur.front().value;

   auto append = [&](const MeshControl &Curve, double Offset) {
      segment.Curve    = Curve;
      segment.LeftEnd  = left_cursor.evaluate(Offset);
      segment.RightEnd = right_cursor.evaluate(Offset);
      segment.BlurEnd  = blur_cursor.evaluate(Offset);
      result.push_back(segment);

      segment.LeftStart  = segment.LeftEnd;
      segment.RightStart = segment.RightEnd;
      segment.BlurStart  = segment.BlurEnd;
   };

   size_t index = 0;
   double cumulative = 0.0;
   for (const auto &arc : Segments) {
      if (arc.length IS 0.0) continue;
      const double start = cumulative / Total;
      cumulative += arc.length;
      const double end = cumulative / Total;
      MeshControl remainder = arc.curve;
      double prev = 0.0;

      // An interpolated stop and an independently measured join can round to adjacent doubles.
      // Keep the original geometry and sample the exact stop value at that join.
      double join = end;
      while (index < offsets.size()) {
         const double offset = offsets[index];
         if ((end < 1.0) and (std::nextafter(offset, end) IS end)) {
            join = offset;
            index++;
            break;
         }
         if (offset > end) break;
         index++;
         const double fraction = (offset - start) / (end - start);
         const double t = std::clamp(arc.parameter(fraction), prev, std::nextafter(1.0, 0.0));
         append(split(remainder, (t - prev) / (1.0 - prev)), offset);
         prev = t;
      }
      append(remainder, join);
   }

   Records.swap(result);
   return ERR::Okay;
}

bool valid_mode(VCS Space, GCI Interpolation)
{
   return ((Space IS VCS::INHERIT) or (Space IS VCS::SRGB) or (Space IS VCS::LINEAR_RGB)) and
      ((Interpolation IS GCI::DEFAULT) or (Interpolation IS GCI::OKLAB));
}

bool valid_curve(const MeshControl &Curve)
{
   return std::isfinite(Curve.StartX) and std::isfinite(Curve.StartY) and
      std::isfinite(Curve.X1) and std::isfinite(Curve.Y1) and
      std::isfinite(Curve.X2) and std::isfinite(Curve.Y2) and
      std::isfinite(Curve.EndX) and std::isfinite(Curve.EndY);
}

} // namespace

//********************************************************************************************************************

ERR expand_cubic(const MeshControl &Curve, std::span<const ColourStop> Left, std::span<const ColourStop> Right,
   std::span<const BlurStop> Blur, VCS Space, std::vector<DiffusionCurveRecord> &Records,
   GCI Interpolation)
{
   if (Left.empty() or Right.empty() or (not valid_curve(Curve)) or (not valid_mode(Space, Interpolation))) {
      return ERR::InvalidValue;
   }

   auto is_endpoint = [](double Offset) { return (Offset IS 0.0) or (Offset IS 1.0); };
   if ((Left.size() IS 1) and (Right.size() IS 1) and (Blur.size() <= 1) and
       is_endpoint(Left[0].offset) and is_endpoint(Right[0].offset) and
       (Blur.empty() or is_endpoint(Blur[0].offset))) {
      if ((not valid_colour(Left[0].colour)) or (not valid_colour(Right[0].colour)) or
          ((not Blur.empty()) and (not valid_blur(Blur[0].value)))) return ERR::InvalidValue;

      const FRGB left_col = clamp_colour(Left[0].colour);
      const FRGB right_col = clamp_colour(Right[0].colour);
      const double blur_val = Blur.empty() ? 0.0 : Blur[0].value;
      Records.assign(1, DiffusionCurveRecord { Curve, left_col, left_col, right_col, right_col, blur_val, blur_val });
      return ERR::Okay;
   }

   const ArcLength local(Curve);
   return expand_cubics({ &local, 1 }, 1.0, Left, Right, Blur, Space, Interpolation, Records);
}

//********************************************************************************************************************

ERR expand_path(std::span<const MeshControl> Segments, std::span<const ColourStop> Left,
   std::span<const ColourStop> Right, std::span<const BlurStop> Blur, VCS Space, GCI Interpolation,
   std::vector<DiffusionCurveRecord> &Records)
{
   if (Segments.empty() or Left.empty() or Right.empty() or (not valid_mode(Space, Interpolation))) {
      return ERR::InvalidValue;
   }

   // The original cubic API clamps finite out-of-range channels.  Path stops must already be straight sRGB.
   for (auto ramp : { Left, Right }) {
      for (const auto &stop : ramp) {
         const auto &c = stop.colour;
         if ((c.Red < 0) or (c.Red > 1) or (c.Green < 0) or (c.Green > 1) or
             (c.Blue < 0) or (c.Blue > 1) or (c.Alpha < 0) or (c.Alpha > 1)) return ERR::InvalidValue;
      }
   }

   std::vector<ArcLength> arcs;
   arcs.reserve(Segments.size());
   double total = 0.0;
   for (const auto &curve : Segments) {
      if (not valid_curve(curve)) return ERR::InvalidValue;
      auto &arc = arcs.emplace_back(curve);
      arc.measure();
      total += arc.length;
      if (not std::isfinite(total)) return ERR::InvalidValue;
   }

   // With no distance to parameterise, retain the single-cubic convention for degenerate cuts.
   if (total IS 0.0) return expand_cubic(Segments.front(), Left, Right, Blur, Space, Records, Interpolation);
   return expand_cubics(arcs, total, Left, Right, Blur, Space, Interpolation, Records);
}

} // namespace diffusion
