#include "gradient_diffusion_subdivision.h"
#include "gradient_diffusion_colour.h"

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
      std::sort(Stops.begin(), Stops.end(), [](const Stop &A, const Stop &B) {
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
         else prepare_rgb(stops[index - 1].colour, space, start_premul);

         prepare_rgb(stops[index].colour, space, end_premul);
         cached_interval = index;
      }

      const double prev_offset = stops[index - 1].offset;
      const double t = (Offset - prev_offset) / (stops[index].offset - prev_offset);
      float colour[4];
      interpolate(start_premul, end_premul, t, colour);

      const float alpha = colour[3];
      if (alpha IS 0.0f) return FRGB(0, 0, 0, 0);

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

} // namespace

//********************************************************************************************************************

ERR expand_cubic(const MeshControl &Curve, std::span<const ColourStop> Left, std::span<const ColourStop> Right,
   std::span<const BlurStop> Blur, VCS Space, std::vector<DiffusionCurveRecord> &Records)
{
   if (Left.empty() or Right.empty()) return ERR::InvalidValue;

   auto is_endpoint = [](double Offset) { return (Offset IS 0.0) or (Offset IS 1.0); };
   if ((Left.size() IS 1) and (Right.size() IS 1) and (Blur.size() <= 1) and
       is_endpoint(Left[0].offset) and is_endpoint(Right[0].offset) and
       (Blur.empty() or is_endpoint(Blur[0].offset))) {
      if ((not valid_colour(Left[0].colour)) or (not valid_colour(Right[0].colour)) or
          ((not Blur.empty()) and (not valid_blur(Blur[0].value)))) return ERR::InvalidValue;

      const FRGB left_col = clamp_colour(Left[0].colour);
      const FRGB right_col = clamp_colour(Right[0].colour);
      const double blur_val = Blur.empty() ? 0.0 : Blur[0].value;
      Records.clear();
      Records.push_back(DiffusionCurveRecord { Curve, left_col, left_col, right_col, right_col, blur_val, blur_val });
      return ERR::Okay;
   }

   std::vector<ColourStop> left(Left.begin(), Left.end()), right(Right.begin(), Right.end());
   std::vector<BlurStop> blur(Blur.begin(), Blur.end());
   std::vector<double> offsets;
   offsets.reserve(2 + Left.size() + Right.size() + Blur.size());
   offsets.push_back(0.0);
   offsets.push_back(1.0);
   if ((not normalise(left, offsets)) or (not normalise(right, offsets)) or (not normalise(blur, offsets))) {
      return ERR::InvalidValue;
   }

   if (offsets.size() > 2) {
      std::sort(offsets.begin(), offsets.end());
      offsets.erase(std::unique(offsets.begin(), offsets.end()), offsets.end());
   }

   ColourCursor left_cursor { left, Space };
   ColourCursor right_cursor { right, Space };
   BlurCursor blur_cursor { blur };

   Records.clear();
   Records.reserve(offsets.size() - 1);
   MeshControl remainder = Curve;
   DiffusionCurveRecord segment = {};
   segment.LeftStart  = left.front().colour;
   segment.RightStart = right.front().colour;
   segment.BlurStart  = blur.empty() ? 0.0 : blur.front().value;

   for (size_t i = 1; i < offsets.size(); i++) {
      const double prev = offsets[i - 1];
      const double u = offsets[i];
      segment.Curve    = (u IS 1.0) ? remainder : split(remainder, (u - prev) / (1.0 - prev));
      segment.LeftEnd  = left_cursor.evaluate(u);
      segment.RightEnd = right_cursor.evaluate(u);
      segment.BlurEnd  = blur_cursor.evaluate(u);
      Records.push_back(segment);

      segment.LeftStart  = segment.LeftEnd;
      segment.RightStart = segment.RightEnd;
      segment.BlurStart  = segment.BlurEnd;
   }

   return ERR::Okay;
}

} // namespace diffusion
