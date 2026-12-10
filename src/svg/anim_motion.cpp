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
      for (size_t i = Start + 1; i + 1 < End; ++i) tangents[i] = get_angle(points[i - 1], points[i]);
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

void anim_motion::perform()
{
   POINT<float> a, b;
   double angle = -1;
   double seek_to = seek;

   kt::ScopedObjectLock<objVector> vector(target_vector, 1000);
   if (!vector.granted()) return;

   const bool keyed = (not key_points.empty()) and (calc_mode != CMODE::PACED);
   const bool by_distance = keyed or (calc_mode IS CMODE::PACED);
   if (keyed) {
      if (calc_mode IS CMODE::DISCRETE) seek_to = key_points[discrete_index(key_points.size())];
      else {
         const auto index = value_interval(key_points.size(), seek_to);
         if (calc_mode IS CMODE::SPLINE) seek_to = spline_seek(spline_paths[index], seek_to);
         seek_to = std::lerp(key_points[index], key_points[index + 1], seek_to);
      }
   }
   const double distance_fraction = seek_to;

   // Note that the order of processing here is important, and matches the priorities documented for SVG's
   // animateMotion property.

   if ((mpath) or (not path.empty())) {
      int new_timestamp;
      vector->getPathTimestamp(new_timestamp);

      if ((points.size() < 2) or (path_timestamp != new_timestamp)) {
         // Trace the path and store its points.  Transforms are completely ignored when pulling the path from
         // an external source.

         auto call = C_FUNCTION(motion_callback, this);

         points.clear();
         subpath_starts.clear();
         const int trace_options = by_distance ? vector_trace::UNTRANSFORMED_WITH_CLOSE : 0;
         if (mpath) {
            double display_scale;
            vector->getDisplayScale(display_scale);
            if (mpath->trace(call, display_scale, trace_options) != ERR::Okay) return;
         }
         else if (path->trace(call, 1.0, trace_options) != ERR::Okay) return;
         if (points.size() < 2) return;

         vector->getPathTimestamp(path_timestamp);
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
      else { // CMODE::LINEAR: Interpolate between the two values
         index = std::min(size_t((points.size() - 1) * seek), points.size() - 2);
         seek_to = mod_seek(seek, points.size());
      }

      a = points[index];
      b = points[index + 1];
      if ((auto_rotate IS ART::AUTO) or (auto_rotate IS ART::AUTO_REVERSE)) {
         angle = (angles[index] * (1.0 - seek_to)) + (angles[index + 1] * seek_to);
         if (auto_rotate IS ART::AUTO_REVERSE) angle += 180.0;
      }
   }
   else if (values.size() >= 2) {
      // Values are x,y coordinate pairs.

      int i;
      if (by_distance) {
         i = int(distance_interval(distance_fraction, seek_to));
      }
      else if (calc_mode IS CMODE::SPLINE) {
         if (spline_paths.empty()) return;

         i = 0;
         if (timing.size() IS spline_paths.size()) {
            for (i=0; (i < std::ssize(timing)-1) and (timing[i+1] < seek); i++);
            i = std::clamp<int>(i, 0, timing.size() - 1);
         }
         else {
            // When no timing is specified, the 'values' are distributed evenly.  This determines
            // what spline-path we are going to use.

            i = std::clamp<int>(int(seek * std::ssize(spline_paths)), 0, std::ssize(spline_paths) - 1);
         }

         auto &sp = spline_paths[i]; // sp = The spline we're going to use

         // Rather than use distance, we're going to use the 'x' position as a lookup on the horizontal axis.
         // The paired y value then gives us the 'real' seek_to value.
         // The spline points are already sorted by the x value to make this easier.

         const double x = (seek >= 1.0) ? 1.0 : fmod(seek, 1.0 / double(std::ssize(spline_paths))) * std::ssize(spline_paths);

         seek_to = spline_seek(sp, x);
      }
      else { // CMODE::LINEAR: Interpolate between the two values
         i = int((std::ssize(values)-1) * seek);
         if (i >= std::ssize(values)-1) i = values.size() - 2;
         seek_to = mod_seek(seek, values.size());
      }

      read_numseq(values[i], { &a.x, &a.y });
      read_numseq(values[i+1], { &b.x, &b.y });
   }
   else if (not from.empty()) {
      if (not to.empty()) {
         read_numseq(from, { &a.x, &a.y });
         read_numseq(to, { &b.x, &b.y } );
      }
      else if (not by.empty()) {
         read_numseq(from, { &a.x, &a.y });
         read_numseq(by, { &b.x, &b.y } );
         b.x += a.x;
         b.y += a.y;
      }
      else return;
   }
   else return;

   // Note how the matrix is assigned to the end of the transform list so that it is executed last.  This is a
   // requirement of the SVG standard.  It is important that the matrix is managed independently and not
   // intermixed with other transforms.

   if (not matrix) {
      if (vector->newMatrix(&matrix, true) != ERR::Okay) return;
      matrix->Tag = MTAG_ANIMATE_MOTION;
   }
   vec::ResetMatrix(matrix);

   if (angle != -1) vec::Rotate(matrix, angle, 0, 0);
   else if (auto_rotate IS ART::FIXED) vec::Rotate(matrix, rotate, 0, 0);

   // For keyed discrete motion the distance fraction has already been selected.  Sample that position on the path.
   if ((calc_mode IS CMODE::DISCRETE) and (not keyed)) {
      if (seek_to < 0.5) vec::Translate(matrix, a.x, a.y);
      else vec::Translate(matrix, b.x, b.y);
   }
   else { // CMODE::LINEAR
      kt::POINT<double> final { a.x + ((b.x - a.x) * seek_to), a.y + ((b.y - a.y) * seek_to) };
      vec::Translate(matrix, final.x, final.y);
   }
}
