#include "../vector/agg/include/agg_basics.h"
#include "../vector/trace_options.h"

//********************************************************************************************************************
// Smooth rotation angles within each subpath while keeping tangents on either side of a move independent.

void anim_motion::precalc_angles(bool SeparateSubpaths)
{
   angles.assign(points.size(), 0.0f);
   std::vector<double> tangents(points.size());
   auto smooth = [&](size_t Start, size_t End) {
      if (End - Start < 2) return;
      tangents[Start] = get_angle(points[Start], points[Start + 1]);
      // Unwrap each turn before smoothing so that both averaging and interpolation take the short way across ±180°.
      for (size_t i = Start + 1; i + 1 < End; ++i) {
         const double angle = get_angle(points[i - 1], points[i]);
         const double previous = tangents[i - 1];
         tangents[i] = previous + std::remainder(angle - previous, 360.0);
      }
      tangents[End - 1] = tangents[End - 2];

      angles[Start] = float(tangents[Start]);
      for (size_t i = Start + 1; i + 1 < End; ++i) {
         angles[i] = float((tangents[i] + tangents[i - 1] + tangents[i + 1]) / 3.0);
      }
      angles[End - 1] = float(tangents[End - 1]);
   };

   size_t start = 0;
   if (SeparateSubpaths) {
      for (const auto next : subpath_starts) {
         smooth(start, next);
         start = next;
      }
   }
   smooth(start, points.size());
}

//********************************************************************************************************************

static ERR motion_callback(objVector *Vector, int Index, int Cmd, double X, double Y, anim_motion &Motion)
{
   if (agg::is_move_to(Cmd) and (not Motion.points.empty())) Motion.subpath_starts.push_back(Motion.points.size());
   Motion.points.push_back(kt::POINT<float> { float(X), float(Y) });
   return ERR::Okay;
}

//********************************************************************************************************************

size_t anim_motion::distance_interval(double Fraction, double &Progress)
{
   const double length = get_total_dist();
   if (length IS 0.0) {
      Progress = 0.0;
      return 0;
   }

   // A leading move can share distance zero with the start of the first drawable segment.
   const double position = length * Fraction;
   const auto end = position IS 0.0 ? std::upper_bound(distances.begin() + 1, distances.end(), position) :
      std::lower_bound(distances.begin() + 1, distances.end(), position);
   const size_t index = std::min(size_t(end - distances.begin() - 1), distances.size() - 2);
   Progress = interval_seek(position, distances[index], distances[index + 1]);
   return index;
}

//********************************************************************************************************************
// Matrix contains the lower priority motions in their order of application.

void anim_motion::perform(objVector &Vector, VectorMatrix &Matrix)
{
   POINT<float> a, b;
   std::optional<double> angle;
   double seek_to = seek;

   const bool keyed = (not key_points.empty()) and (calc_mode != CMODE::PACED);
   const bool on_path = mpath or (not path.empty());
   // Paths are followed at a rate set by the distance travelled, not by the spacing of their traced points.  Only
   // discrete animations step between the points.
   const bool by_distance = keyed or (calc_mode IS CMODE::PACED) or (on_path and (calc_mode != CMODE::DISCRETE));
   const bool to_animation = to_only();
   const bool by_only = (not on_path) and (values.size() < 2) and from.empty() and to.empty() and (not by.empty());
   // By-only animations are additive by definition, and to-only animations take over from the underlying position.
   const bool replaces = to_animation or ((additive IS ADD::REPLACE) and (not by_only));
   // Each completed iteration contributes its final position.  To-only animations do not accumulate.
   const bool accumulating = accumulate and (repeat_index > 0) and (not to_animation);
   kt::POINT<double> end_point; // Position at the end of the simple duration, required for accumulation
   if (keyed) {
      if (calc_mode IS CMODE::DISCRETE) seek_to = key_points[discrete_index(key_points.size())];
      else {
         const auto index = value_interval(key_points.size(), seek_to);
         if (calc_mode IS CMODE::SPLINE) seek_to = spline_seek(spline_paths[index], seek_to);
         seek_to = std::lerp(key_points[index], key_points[index + 1], seek_to);
      }
   }
   else if (on_path and by_distance) seek_to = range_progress();
   const double distance_fraction = seek_to;

   auto value_point = [this](size_t Index) {
      kt::POINT<float> point;
      read_numseq(values[Index], { &point.x, &point.y });
      return point;
   };

   // The position at a fraction of the total distance along the path or 'values' list.

   auto point_at = [&](double Fraction) {
      double progress;
      const auto index = distance_interval(Fraction, progress);
      const auto start = on_path ? points[index] : value_point(index);
      const auto finish = on_path ? points[index + 1] : value_point(index + 1);
      return kt::POINT<double> { std::lerp(double(start.x), double(finish.x), progress),
         std::lerp(double(start.y), double(finish.y), progress) };
   };

   // Note that the order of processing here is important, and matches the priorities documented for SVG's
   // animateMotion property.

   if (on_path) {
      int new_timestamp;
      Vector.getPathTimestamp(new_timestamp);

      if ((points.size() < 2) or (path_timestamp != new_timestamp)) {
         // Trace the path and store its points.  Transforms are completely ignored when pulling the path from
         // an external source.

         auto call = C_FUNCTION(motion_callback, this);

         points.clear();
         subpath_starts.clear();
         const int trace_options = by_distance ? vector_trace::UNTRANSFORMED_WITH_CLOSE : 0;
         if (mpath) {
            double display_scale;
            Vector.getDisplayScale(display_scale);
            if (mpath->trace(call, display_scale, trace_options) != ERR::Okay) return;
         }
         else if (path->trace(call, 1.0, trace_options) != ERR::Okay) return;
         if (points.size() < 2) return;

         Vector.getPathTimestamp(path_timestamp);
         total_dist = 0;
         distances.clear();

         if ((auto_rotate IS ART::AUTO) or (auto_rotate IS ART::AUTO_REVERSE)) {
            precalc_angles(by_distance);
         }
      }

      size_t index;
      if (by_distance) {
         index = distance_interval(distance_fraction, seek_to);
      }
      else { // CMODE::DISCRETE: Step between the traced points
         index = std::min(size_t((points.size() - 1) * seek), points.size() - 2);
         seek_to = mod_seek(seek, points.size());
      }

      a = points[index];
      b = points[index + 1];
      if ((auto_rotate IS ART::AUTO) or (auto_rotate IS ART::AUTO_REVERSE)) {
         angle = (angles[index] * (1.0 - seek_to)) + (angles[index + 1] * seek_to);
         if (auto_rotate IS ART::AUTO_REVERSE) *angle += 180.0;
      }

      if (accumulating) {
         if (keyed) end_point = point_at(key_points.back());
         else end_point = { points.back().x, points.back().y };
      }
   }
   else if (values.size() >= 2) {
      // Values are x,y coordinate pairs.

      size_t first, second;
      if (by_distance) {
         first  = distance_interval(distance_fraction, seek_to);
         second = first + 1;
      }
      else { // Paced animations are handled by distance, so no measure is required here
         select_values([](size_t, size_t) { return 0.0; }, first, second, seek_to);
      }

      a = value_point(first);
      b = value_point(second);

      if (accumulating) {
         if (keyed) end_point = point_at(key_points.back());
         else {
            const auto last = value_point(values.size() - 1);
            end_point = { last.x, last.y };
         }
      }
   }
   else {
      // A to-only animation moves from the underlying position.  Otherwise a missing 'from' is the origin.

      if (not from.empty()) read_numseq(from, { &a.x, &a.y });
      else if (to_animation) a = { float(Matrix.TranslateX), float(Matrix.TranslateY) };
      else a = { 0, 0 };

      if (not to.empty()) read_numseq(to, { &b.x, &b.y });
      else if (not by.empty()) {
         read_numseq(by, { &b.x, &b.y });
         b.x += a.x;
         b.y += a.y;
      }
      else return;

      if (not keyed) seek_to = range_progress();

      if (accumulating) {
         const double fraction = keyed ? key_points.back() : 1.0;
         end_point = { std::lerp(double(a.x), double(b.x), fraction), std::lerp(double(a.y), double(b.y), fraction) };
      }
   }

   // For keyed discrete motion the distance fraction has already been selected.  Sample that position on the path.
   kt::POINT<double> offset;
   if ((calc_mode IS CMODE::DISCRETE) and (not keyed)) {
      if (seek_to < 0.5) offset = { a.x, a.y };
      else offset = { b.x, b.y };
   }
   else offset = { a.x + ((b.x - a.x) * seek_to), a.y + ((b.y - a.y) * seek_to) };

   if (accumulating) {
      offset.x += end_point.x * repeat_index;
      offset.y += end_point.y * repeat_index;
   }

   if (replaces) vec::ResetMatrix(&Matrix);
   if (angle) vec::Rotate(&Matrix, *angle, 0, 0);
   else if (auto_rotate IS ART::FIXED) vec::Rotate(&Matrix, rotate, 0, 0);
   vec::Translate(&Matrix, offset.x, offset.y);
}
