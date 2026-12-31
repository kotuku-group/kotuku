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
// A linear cubic needs only its chord length.  For other cubics, measure the total length without allocating sample
// storage, and lazily populate cumulative interval samples only for segments that actually require inversion.

struct ArcLength {
   struct Sample { double t, length; };
   const MeshControl &curve;
   double ax, bx, cx, ay, by, cy;
   double length = 1.0;
   bool linear = true;
   mutable std::vector<Sample> samples;

   explicit ArcLength(const MeshControl &Curve)
      : curve(Curve),
        ax(Curve.X1 - Curve.StartX), bx(Curve.X2 - Curve.X1), cx(Curve.EndX - Curve.X2),
        ay(Curve.Y1 - Curve.StartY), by(Curve.Y2 - Curve.Y1), cy(Curve.EndY - Curve.Y2) { }

   double speed(double T) const {
      const double u = 1.0 - T;
      const double uu = u * u, ut = 2.0 * u * T, tt = T * T;
      const double dx = uu * ax + ut * bx + tt * cx;
      const double dy = uu * ay + ut * by + tt * cy;
      const double sq = dx * dx + dy * dy;
      if ((sq > 1e-290) and (sq < 1e290)) return 3.0 * std::sqrt(sq);
      if ((dx IS 0.0) and (dy IS 0.0)) return 0.0;
      return 3.0 * std::hypot(dx, dy);
   }

   // Five-point Gauss-Legendre quadrature of the speed over [A, B], optionally returning speed(mid) for reuse.

   double integrate(double A, double B, double &MidSpeed) const {
      const double mid = std::midpoint(A, B);
      const double half = (B - A) * 0.5;
      const double inner = half * 0.5384693101056831;
      const double outer = half * 0.9061798459386640;
      MidSpeed = speed(mid);
      return half * (0.5688888888888889 * MidSpeed +
         0.4786286704993665 * (speed(mid - inner) + speed(mid + inner)) +
         0.2369268850561891 * (speed(mid - outer) + speed(mid + outer)));
   }

   double integrate(double A, double B) const {
      double mid_speed;
      return integrate(A, B, mid_speed);
   }

   void subdivide(double A, double B, double SpeedA, double SpeedMid, double SpeedB, double Whole,
      double Tolerance, int Depth, double &Accum, std::vector<Sample> *Out) const
   {
      // A reversal near an endpoint can escape all five interior nodes.  Compare with a Gauss-Lobatto
      // estimate which includes both endpoints, retaining the Gauss-Legendre length for inversion.
      const double mid = std::midpoint(A, B);
      const double half = (B - A) * 0.5;
      const double delta = half * 0.6546536707079771;
      const double estimate = half * (0.1 * (SpeedA + SpeedB) + (32.0 / 45.0) * SpeedMid +
         (49.0 / 90.0) * (speed(mid - delta) + speed(mid + delta)));
      if ((Depth < 24) and (std::abs(estimate - Whole) > Tolerance)) {
         double left_mid, right_mid;
         const double left_whole = integrate(A, mid, left_mid);
         const double right_whole = integrate(mid, B, right_mid);
         subdivide(A, mid, SpeedA, left_mid, SpeedMid, left_whole, Tolerance, Depth + 1, Accum, Out);
         subdivide(mid, B, SpeedMid, right_mid, SpeedB, right_whole, Tolerance, Depth + 1, Accum, Out);
      }
      else {
         Accum += Whole;
         if (Out) Out->push_back({ B, Accum });
      }
   }

   void measure() {
      const double dx = curve.EndX - curve.StartX;
      const double dy = curve.EndY - curve.StartY;
      if ((curve.X1 IS curve.StartX + dx / 3.0) and (curve.Y1 IS curve.StartY + dy / 3.0) and
          (curve.X2 IS curve.StartX + dx * 2.0 / 3.0) and (curve.Y2 IS curve.StartY + dy * 2.0 / 3.0)) {
         linear = true;
         length = std::hypot(dx, dy);
         return;
      }

      linear = false;
      double mid_speed;
      const double whole = integrate(0.0, 1.0, mid_speed);
      length = 0.0;
      subdivide(0.0, 1.0, speed(0.0), mid_speed, speed(1.0), whole, 1e-12 * whole, 0, length, nullptr);
   }

   void ensure_samples() const {
      if (linear or (not samples.empty())) return;
      double mid_speed;
      const double whole = integrate(0.0, 1.0, mid_speed);
      double accum = 0.0;
      samples.reserve(16);
      samples.push_back({ 0.0, 0.0 });
      subdivide(0.0, 1.0, speed(0.0), mid_speed, speed(1.0), whole, 1e-12 * whole, 0, accum, &samples);
   }

   double parameter(double Fraction) const {
      if (linear) return Fraction;
      ensure_samples();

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

bool is_zero_curve(const MeshControl &Curve)
{
   return (Curve.StartX IS Curve.X1) and (Curve.StartY IS Curve.Y1) and
      (Curve.StartX IS Curve.X2) and (Curve.StartY IS Curve.Y2) and
      (Curve.StartX IS Curve.EndX) and (Curve.StartY IS Curve.EndY);
}

bool same_colour(const FRGB &A, const FRGB &B)
{
   return (A.Red IS B.Red) and (A.Green IS B.Green) and (A.Blue IS B.Blue) and (A.Alpha IS B.Alpha);
}

bool is_constant_colours(std::span<const ColourStop> Stops)
{
   const auto &first = Stops.front().colour;
   for (size_t i = 1; i < Stops.size(); i++) {
      if (not same_colour(Stops[i].colour, first)) return false;
   }
   return true;
}

bool is_constant_blur(std::span<const BlurStop> Stops)
{
   if (Stops.size() <= 1) return true;
   const double first = Stops.front().value;
   for (size_t i = 1; i < Stops.size(); i++) {
      if (Stops[i].value != first) return false;
   }
   return true;
}

//********************************************************************************************************************
// Evaluate all ramps at the union of authored offsets and cubic boundaries.  Only the geometry needs local t.
// Carrying the previous end into the next start preserves exact joins even between different cubics.

ERR expand_normalised(std::span<const ArcLength> Segments, double Total, const std::vector<ColourStop> &Left,
   const std::vector<ColourStop> &Right, const std::vector<BlurStop> &Blur, const std::vector<double> &Offsets,
   VCS Space, GCI Interpolation, std::vector<DiffusionCurveRecord> &Records)
{
   ColourCursor left_cursor { Left, Space, Interpolation };
   ColourCursor right_cursor { Right, Space, Interpolation };
   BlurCursor blur_cursor { Blur };

   // A caller may be splitting a curve from Records itself.
   std::vector<DiffusionCurveRecord> result;
   result.reserve(Offsets.size() + Segments.size());
   DiffusionCurveRecord segment = {};
   segment.LeftStart  = Left.front().colour;
   segment.RightStart = Right.front().colour;
   segment.BlurStart  = Blur.empty() ? 0.0 : Blur.front().value;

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
      while (index < Offsets.size()) {
         const double offset = Offsets[index];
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

bool normalise_ramps(std::span<const ColourStop> Left, std::span<const ColourStop> Right,
   std::span<const BlurStop> Blur, std::vector<ColourStop> &OutLeft, std::vector<ColourStop> &OutRight,
   std::vector<BlurStop> &OutBlur, std::vector<double> &Offsets)
{
   OutLeft.assign(Left.begin(), Left.end());
   OutRight.assign(Right.begin(), Right.end());
   OutBlur.assign(Blur.begin(), Blur.end());
   Offsets.reserve(Left.size() + Right.size() + Blur.size());
   if ((not normalise(OutLeft, Offsets)) or (not normalise(OutRight, Offsets)) or (not normalise(OutBlur, Offsets))) {
      return false;
   }
   if (Offsets.size() > 1) {
      std::sort(Offsets.begin(), Offsets.end());
      Offsets.erase(std::unique(Offsets.begin(), Offsets.end()), Offsets.end());
   }
   return true;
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

   std::vector<ColourStop> left, right;
   std::vector<BlurStop> blur;
   std::vector<double> offsets;
   if (not normalise_ramps(Left, Right, Blur, left, right, blur, offsets)) return ERR::InvalidValue;

   const ArcLength local(Curve);
   return expand_normalised({ &local, 1 }, 1.0, left, right, blur, offsets, Space, Interpolation, Records);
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

   for (const auto &curve : Segments) {
      if (not valid_curve(curve)) return ERR::InvalidValue;
   }

   std::vector<ColourStop> left, right;
   std::vector<BlurStop> blur;
   std::vector<double> offsets;
   if (not normalise_ramps(Left, Right, Blur, left, right, blur, offsets)) return ERR::InvalidValue;

   // When there are no interior splits and all ramps are constant (or there is a single segment), arc-length
   // quadrature is unnecessary.  Skip zero-length segments unless the entire path collapses to a point.
   if (offsets.empty() and ((Segments.size() IS 1) or
       (is_constant_colours(left) and is_constant_colours(right) and is_constant_blur(blur)))) {
      const FRGB l0 = left.front().colour, l1 = left.back().colour;
      const FRGB r0 = right.front().colour, r1 = right.back().colour;
      const double b0 = blur.empty() ? 0.0 : blur.front().value;
      const double b1 = blur.empty() ? 0.0 : blur.back().value;

      std::vector<DiffusionCurveRecord> result;
      result.reserve(Segments.size());
      for (const auto &curve : Segments) {
         if (not is_zero_curve(curve)) {
            result.push_back(DiffusionCurveRecord { curve, l0, l1, r0, r1, b0, b1 });
         }
      }
      if (result.empty()) result.push_back(DiffusionCurveRecord { Segments.front(), l0, l1, r0, r1, b0, b1 });
      Records.swap(result);
      return ERR::Okay;
   }

   std::vector<ArcLength> arcs;
   arcs.reserve(Segments.size());
   double total = 0.0;
   for (const auto &curve : Segments) {
      auto &arc = arcs.emplace_back(curve);
      arc.measure();
      total += arc.length;
      if (not std::isfinite(total)) return ERR::InvalidValue;
   }

   // With no distance to parameterise, retain the single-cubic convention for degenerate cuts.
   if (total IS 0.0) {
      const ArcLength local(Segments.front());
      return expand_normalised({ &local, 1 }, 1.0, left, right, blur, offsets, Space, Interpolation, Records);
   }
   return expand_normalised(arcs, total, left, right, blur, offsets, Space, Interpolation, Records);
}

} // namespace diffusion
