
#include "../link/linear_rgb.h"
#include <cctype>

//********************************************************************************************************************

double anim_base::interval_seek(double Position, double Start, double End) noexcept
{
   const double delta = End - Start;
   if (std::abs(delta) <= DBL_EPSILON) return (Position >= End) ? 1.0 : 0.0;

   const double result = (Position - Start) / delta;
   if (!std::isfinite(result)) return 0.0;
   return std::clamp(result, 0.0, 1.0);
}

//********************************************************************************************************************

double anim_base::mod_seek(double Seek, int Size) noexcept
{
   if (Size < 2) return 0.0;

   const double mod = 1.0 / double(Size - 1);
   if (Seek >= 1.0) return 1.0;

   const double result = fmod(Seek, mod) / mod;
   if (!std::isfinite(result)) return 0.0;
   return std::clamp(result, 0.0, 1.0);
}

//********************************************************************************************************************

double anim_base::spline_seek(const spline_path &Path, double X) noexcept
{
   if (X <= 0.0) return 0.0;
   if (X >= 1.0) return 1.0;
   if (Path.points.empty()) return 0.0;

   int si;
   for (si=0; (si < std::ssize(Path.points)-1) and (Path.points[si+1].point.x < X); si++);
   if (si IS std::ssize(Path.points)-1) return Path.points.back().point.y;

   const double mod_x = X - Path.points[si].point.x;
   const double cos_angle = Path.points[si].cos_angle;
   if (std::abs(cos_angle) <= DBL_EPSILON) return std::clamp<double>(Path.points[si].point.y, 0.0, 1.0);

   const double c = mod_x / cos_angle;
   const double radicand = (c * c) - (mod_x * mod_x);
   if (!std::isfinite(radicand)) return std::clamp<double>(Path.points[si].point.y, 0.0, 1.0);

   const double result = Path.points[si].point.y + std::sqrt(std::max(0.0, radicand));
   if (!std::isfinite(result)) return std::clamp<double>(Path.points[si].point.y, 0.0, 1.0);
   return std::clamp(result, 0.0, 1.0);
}

//********************************************************************************************************************

static std::string animation_number(double Value)
{
   char buffer[64];
   const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), Value);
   return (error IS std::errc()) ? std::string(buffer, end) : std::string();
}

//********************************************************************************************************************
// Preserve authored commands when sampling path animation layers.  The Sequence getter returns rendered geometry,
// which converts arcs to cubic curves and can change the topology needed for interpolation and addition.

static std::string animation_path(objVectorPath &Path)
{
   std::span<PathCommand> commands;
   if (Path.getCommands(commands) != ERR::Okay) return {};

   std::string result;
   for (const auto &cmd : commands) {
      char type;
      switch (cmd.Type) {
         case PE::Move:          type = 'M'; break;
         case PE::MoveRel:       type = 'm'; break;
         case PE::Line:          type = 'L'; break;
         case PE::LineRel:       type = 'l'; break;
         case PE::HLine:         type = 'H'; break;
         case PE::HLineRel:      type = 'h'; break;
         case PE::VLine:         type = 'V'; break;
         case PE::VLineRel:      type = 'v'; break;
         case PE::Curve:         type = 'C'; break;
         case PE::CurveRel:      type = 'c'; break;
         case PE::Smooth:        type = 'S'; break;
         case PE::SmoothRel:     type = 's'; break;
         case PE::QuadCurve:     type = 'Q'; break;
         case PE::QuadCurveRel:  type = 'q'; break;
         case PE::QuadSmooth:    type = 'T'; break;
         case PE::QuadSmoothRel: type = 't'; break;
         case PE::Arc:          type = 'A'; break;
         case PE::ArcRel:       type = 'a'; break;
         case PE::ClosePath: result += 'Z'; continue;
         default: return {};
      }
      result += type;
      auto number = [&result](double Value) { result += animation_number(Value) + ' '; };
      if ((type IS 'C') or (type IS 'c') or (type IS 'S') or (type IS 's') or
          (type IS 'Q') or (type IS 'q') or (type IS 'A') or (type IS 'a')) {
         number(cmd.X2);
         number(cmd.Y2);
      }
      if ((type IS 'C') or (type IS 'c')) {
         number(cmd.X3);
         number(cmd.Y3);
      }
      else if ((type IS 'A') or (type IS 'a')) {
         number(cmd.Angle);
         number((cmd.Options & PCO::LARGE_ARC) != PCO::NIL ? 1 : 0);
         number((cmd.Options & PCO::SWEEP) != PCO::NIL ? 1 : 0);
      }
      if ((type != 'V') and (type != 'v')) number(cmd.X);
      if ((type != 'H') and (type != 'h')) number(cmd.Y);
   }
   return result;
}

//********************************************************************************************************************

double anim_motion::get_total_dist()
{
   if ((total_dist != 0) or (not distances.empty())) return total_dist;

   if (not points.empty()) {
      auto next_subpath = subpath_starts.begin();
      distances.push_back(0);
      for (size_t i = 1; i < points.size(); ++i) {
         if ((next_subpath != subpath_starts.end()) and (i IS *next_subpath)) ++next_subpath;
         else {
            const auto &from = points[i - 1];
            const auto &to = points[i];
            total_dist += std::hypot(double(to.x) - from.x, double(to.y) - from.y);
         }
         distances.push_back(total_dist);
      }
   }
   else if (not values.empty()) {
      POINT<double> prev, pt;
      read_numseq(values[0], { &prev.x, &prev.y });
      distances.push_back(0);
      for (int i=1; i < std::ssize(values); i++) {
         read_numseq(values[i], { &pt.x, &pt.y });
         total_dist += prev - pt;
         distances.push_back(total_dist);
         prev = pt;
      }
   }
   else if (not from.empty()) {
      if (not to.empty()) {
         POINT<double> a, b;
         read_numseq(from, { &a.x, &a.y });
         read_numseq(to, { &b.x, &b.y } );
         total_dist = a - b;
      }
      else if (not by.empty()) {
         POINT<double> a = { 0, 0 }, b;
         read_numseq(by, { &b.x, &b.y } );
         total_dist = a - b;
      }
   }
   else return 0;

   return total_dist;
}

//********************************************************************************************************************
// The default for get_total_dist() is to use the first value in any series and not to include pairings.

double anim_base::get_total_dist()
{
   if (total_dist != 0) return total_dist;

   distances.clear();
   total_dist = 0;
   if (not values.empty()) {
      double prev, val;
      read_numseq(values[0], { &prev });
      distances.push_back(0);
      for (int i=1; i < std::ssize(values); i++) {
         read_numseq(values[i], { &val });
         total_dist += std::abs(val - prev);
         distances.push_back(total_dist);
         prev = val;
      }
   }
   else if (not from.empty()) {
      if (not to.empty()) {
         double a, b;
         read_numseq(from, { &a });
         read_numseq(to, { &b } );
         total_dist = std::abs(a - b);
      }
      else if (not by.empty()) {
         read_numseq(by, { &total_dist } );
         total_dist = std::abs(total_dist);
      }
   }
   else return 0;

   return total_dist;
}

//********************************************************************************************************************

double anim_base::get_paired_dist()
{
   if (total_dist != 0) return total_dist;

   distances.clear();
   if (not values.empty()) {
      POINT<double> a, b;
      read_numseq(values[0], { &b.x, &b.y });
      distances.push_back(0);
      for (int i=1; i < std::ssize(values); i++) {
         read_numseq(values[i], { &a.x, &a.y });
         total_dist += a - b;
         distances.push_back(total_dist);
         b = a;
      }
   }
   else if (not from.empty()) {
      POINT<double> a, b;
      if (not to.empty()) {
         read_numseq(from, { &a.x, &a.y });
         read_numseq(to, { &b.x, &b.y } );
         total_dist = a - b;
      }
      else if (not by.empty()) {
         read_numseq(by, { &a.x, &a.y } );
         b = { 0, 0 };
         total_dist = a - b;
      }
   }

   return total_dist;
}

//********************************************************************************************************************
// Return a value based on the values or from/to/by settings; interpolates if necessary.

double anim_base::get_numeric_value(objVector &, FIELD)
{
   double from_val = std::numeric_limits<double>::quiet_NaN();
   double to_val = from_val;
   double seek_to = seek;

   if (non_interpolating) {
      auto value = get_string();
      return svtonum<double>(value);
   }

   if (values.size() IS 1) {
      read_numseq(values.front(), { &from_val });
      to_val = from_val;
   }
   else if (not values.empty()) {
      int i;
      if (timing.size() IS values.size()) {
         seek_to = seek * timing.back(); // In discrete mode the last time doesn't have to be 1.0
         for (i=0; (i < std::ssize(timing)-1) and (timing[i+1] < seek_to); i++);
         i = std::min(i, int(timing.size()) - 2);
         seek_to = interval_seek(seek_to, timing[i], timing[i+1]);
      }
      else {
         i = std::clamp<int>(int((values.size()-1) * seek), 0, values.size() - 2);
         seek_to = mod_seek(seek, values.size());
      }

      read_numseq(values[i], { &from_val });
      read_numseq(values[i+1], { &to_val } );
   }
   else if (not from.empty()) {
      if (not to.empty()) {
         read_numseq(from, { &from_val });
         read_numseq(to, { &to_val } );
      }
      else if (not by.empty()) {
         read_numseq(from, { &from_val });
         read_numseq(by, { &to_val } );
         to_val += from_val;
      }
      else return 0;
   }
   else if (not to.empty()) {
      const Unit original(target_attrib_orig);
      from_val = original.defined() ? original.Value : 0;
      read_numseq(to, { &to_val } );
   }
   else if (not by.empty()) {
      const Unit original(target_attrib_orig);
      from_val = original.defined() ? original.Value : 0;
      read_numseq(by, { &to_val } );
      to_val += from_val;
   }
   else return 0;

   if (std::isfinite(from_val) and std::isfinite(to_val)) return interpolate_numeric(from_val, to_val, seek_to);

   const Unit original(target_attrib_orig);
   return std::isfinite(original.Value) ? original.Value : 0.0;
}

//********************************************************************************************************************

double anim_base::interpolate_numeric(double From, double To, double Progress) const
{
   double repeat_offset = To;
   if (not values.empty()) read_numseq(values.back(), { &repeat_offset });
   return interpolate_numeric(From, To, Progress, repeat_offset);
}

// RepeatOffset is the value contributed by each completed iteration when accumulating.

double anim_base::interpolate_numeric(double From, double To, double Progress, double RepeatOffset,
   bool ApplyAdditive) const
{
   const auto offset = To;

   if (accumulate and (repeat_index > 0) and !(values.empty() and from.empty() and !to.empty())) {
      // Each completed iteration contributes its final value, regardless of the current keyframe.
      From += RepeatOffset * repeat_index;
      To += RepeatOffset * repeat_index;
   }

   if (ApplyAdditive and (additive IS ADD::SUM)) {
      From += offset;
      To   += offset;
   }

   if (calc_mode IS CMODE::DISCRETE) {
      if (Progress < 0.5) return From;
      else return To;
   }
   else { // CMODE::LINEAR
      return std::lerp(From, To, Progress);
   }
}

//********************************************************************************************************************
// Normalising a decimal boundary (e.g. 3.3s / 10s) can round just below its key time.

static double key_time_progress(double Seek) noexcept
{
   return std::clamp(Seek + 8 * DBL_EPSILON * Seek, 0.0, 1.0);
}

//********************************************************************************************************************
// Select the interval between two consecutive values and its local progress (Count >= 2).

size_t anim_base::value_interval(size_t Count, double &Progress) const noexcept
{
   if ((timing.size() IS Count) and (calc_mode != CMODE::PACED)) {
      const double boundary = key_time_progress(seek);
      size_t index = 0;
      while ((index + 2 < Count) and (boundary >= timing[index+1])) index++;
      Progress = interval_seek(std::max(seek, timing[index]), timing[index], timing[index+1]);
      return index;
   }

   const double position = std::clamp(seek, 0.0, 1.0) * (Count - 1);
   const size_t index = std::min(size_t(position), Count - 2);
   Progress = position - index;
   return index;
}

//********************************************************************************************************************
// Each discrete frame holds until the next key time, including the final frame through the active end.

size_t anim_base::discrete_index(size_t Count) const noexcept
{
   const double progress = key_time_progress(seek);
   if (timing.size() IS Count) {
      return std::upper_bound(timing.begin() + 1, timing.end(), progress) - timing.begin() - 1;
   }
   return std::min(size_t(progress * Count), Count - 1);
}

//********************************************************************************************************************

std::string anim_base::get_string()
{
   if (non_interpolating) return to;
   if (not values.empty()) return values[discrete_index(values.size())];
   if (discrete_index(2) IS 0) return from.empty() ? target_attrib_orig : from;
   return to.empty() ? target_attrib_orig : to;
}

//********************************************************************************************************************
// Return an interpolated scalar from the values or from/to/by settings.  Parse converts each keyframe, and the
// underlying value for to-only and by-only animations, to the number space that is interpolated.  It returns nullopt
// for an unreadable value, which counts as zero.

template <class PARSE> double anim_base::sample_scalar(PARSE &&Parse, bool ApplyAdditive)
{
   auto read = [&](std::string_view Value) -> double {
      const std::optional<double> result = Parse(Value);
      return result ? *result : 0.0;
   };

   if (non_interpolating) return read(to);

   double from_val = 0, to_val = 0;
   double seek_to = seek;

   if (not values.empty()) {
      const auto count = values.size();
      if ((calc_mode IS CMODE::DISCRETE) or (count IS 1)) {
         from_val = to_val = read(values[discrete_index(count)]);
      }
      else {
         size_t i = 0;
         if (calc_mode IS CMODE::PACED) {
            std::vector<double> paced(1, 0.0);
            for (size_t v=1; v < count; v++) {
               paced.push_back(paced.back() + std::abs(read(values[v]) - read(values[v-1])));
            }
            const auto position = seek * paced.back();
            while ((i + 2 < count) and (paced[i+1] < position)) i++;
            seek_to = interval_seek(position, paced[i], paced[i+1]);
         }
         else {
            i = value_interval(count, seek_to);

            if (calc_mode IS CMODE::SPLINE) {
               if (spline_paths.size() != count - 1) return 0;
               seek_to = spline_seek(spline_paths[i], seek_to);
            }
         }
         from_val = read(values[i]);
         to_val = read(values[i+1]);
      }
   }
   else if (not from.empty()) {
      if (not to.empty()) {
         from_val = read(from);
         to_val = read(to);
      }
      else if (not by.empty()) {
         from_val = read(from);
         to_val = from_val + read(by);
      }
      else return 0;
   }
   else if (not to.empty()) {
      from_val = target_attrib_orig.empty() ? 0 : read(target_attrib_orig);
      to_val = read(to);
   }
   else if (not by.empty()) {
      from_val = target_attrib_orig.empty() ? 0 : read(target_attrib_orig);
      to_val = from_val + read(by);
   }
   else return 0;

   if (values.empty() and (calc_mode IS CMODE::DISCRETE)) seek_to = discrete_index(2);
   const double repeat_offset = values.empty() ? to_val : read(values.back());
   return interpolate_numeric(from_val, to_val, seek_to, repeat_offset, ApplyAdditive);
}

//********************************************************************************************************************
// Read the leading number of a keyframe, ignoring any unit.

static std::optional<double> anim_leading_number(std::string_view Value) noexcept
{
   double result = std::numeric_limits<double>::quiet_NaN();
   read_numseq(Value, { &result });
   if (std::isnan(result)) return std::nullopt;
   return result;
}

double anim_base::get_dimension(objVector &, FIELD)
{
   return sample_scalar(anim_leading_number);
}

//********************************************************************************************************************

FRGB anim_base::get_colour_value(Object &Target)
{
   const auto property = paint_property(strhash(target_attrib));
   auto read = [&](const std::string &Value, VectorPainter &Painter) {
      std::string value = Value;
      if ((value IS "inherit") or ((property IS SVF_color) and is_current_colour(value))) {
         auto it = svg->LiveStyles.find(Target.UID);
         if (it != svg->LiveStyles.end()) value = resolved_paint(svg, it->second.parent, property);
      }
      else if (is_current_colour(value)) {
         value = style_value(svg, Target.UID, SVF_color);
      }
      vec::ReadPainter(nullptr, value, &Painter, nullptr);
   };
   VectorPainter from_col {}, to_col {};

   double seek_to = seek;

   if (not values.empty()) {
      if (values.size() >= 2) {
         int vi = int((values.size()-1) * seek);
         if (vi >= int(values.size())-1) vi = values.size() - 2;
         read(values[vi], from_col);
         read(values[vi+1], to_col);

         seek_to = mod_seek(seek, values.size());
      }
      else if (values.size() IS 1) { // Equivalent to a single 'to'
         read(target_attrib_orig, from_col);
         read(values[0], to_col);
      }
      else return { 0, 0, 0, 0 };
   }
   else if (not from.empty()) {
      if (not to.empty()) {
         read(from, from_col);
         read(to, to_col);
      }
      else if (not by.empty()) {
         return { 0, 0, 0, 0 };
      }
   }
   else if (not to.empty()) {
      // The original value will be the 'from' in this situation
      read(target_attrib_orig, from_col);
      read(to, to_col);
   }
   else if (not by.empty()) {
      read(target_attrib_orig, from_col);
      read(by, to_col);
      to_col.Colour.Red   = std::clamp<float>(to_col.Colour.Red   + from_col.Colour.Red, 0.0, 1.0);
      to_col.Colour.Green = std::clamp<float>(to_col.Colour.Green + from_col.Colour.Green, 0.0, 1.0);
      to_col.Colour.Blue  = std::clamp<float>(to_col.Colour.Blue  + from_col.Colour.Blue, 0.0, 1.0);
      to_col.Colour.Alpha = std::clamp<float>(to_col.Colour.Alpha + from_col.Colour.Alpha, 0.0, 1.0);
   }
   else return { 0, 0, 0, 0 };

   glLinearRGB.convert(from_col.Colour);
   glLinearRGB.convert(to_col.Colour);

   auto result = FRGB {
      float(from_col.Colour.Red   + ((to_col.Colour.Red   - from_col.Colour.Red) * seek_to)),
      float(from_col.Colour.Green + ((to_col.Colour.Green - from_col.Colour.Green) * seek_to)),
      float(from_col.Colour.Blue  + ((to_col.Colour.Blue  - from_col.Colour.Blue) * seek_to)),
      float(from_col.Colour.Alpha + ((to_col.Colour.Alpha - from_col.Colour.Alpha) * seek_to))
   };

   glLinearRGB.invert(result);
   return result;
}

//********************************************************************************************************************
// Adds the coordinates of Offset, multiplied by Scale, to a canonical path of the same topology.  Arc flags are
// retained from Target.  Returns false and leaves Target unchanged if the paths are incompatible.

static bool add_path(kt::vector<PathCommand> &Target, std::span<const PathCommand> Offset, double Scale)
{
   if (Target.size() != Offset.size()) return false;
   for (size_t i=0; i < Target.size(); i++) {
      if (Target[i].Type != Offset[i].Type) return false;
   }

   for (size_t i=0; i < Target.size(); i++) {
      auto &a = Target[i];
      const auto &b = Offset[i];
      if (a.Type IS PE::ClosePath) continue;

      a.X += b.X * Scale;
      a.Y += b.Y * Scale;

      if ((a.Type IS PE::Curve) or (a.Type IS PE::QuadCurve) or (a.Type IS PE::Arc)) {
         a.X2 += b.X2 * Scale;
         a.Y2 += b.Y2 * Scale;
      }

      if (a.Type IS PE::Curve) {
         a.X3 += b.X3 * Scale;
         a.Y3 += b.Y3 * Scale;
      }
      else if (a.Type IS PE::Arc) a.Angle += b.Angle * Scale;
   }
   return true;
}

//********************************************************************************************************************
// Parses the path keyframes on first use.  For a from/by animation the endpoint is stored as 'from' + 'by'.

bool anim_value::prepare_path()
{
   path_prepared = true;
   path_valid = false;

   auto parse = [this](const std::string &Text) {
      return vec::ParsePath(Text, &path_values.emplace_back()) IS ERR::Okay;
   };

   if (not values.empty()) {
      for (const auto &value : values) {
         if (not parse(value)) return false;
      }
   }
   else {
      if ((not from.empty()) and (not parse(from))) return false;

      if (not to.empty()) {
         if (not parse(to)) return false;
      }
      else if (not by.empty()) {
         if (not parse(by)) return false;
         if ((not from.empty()) and (not add_path(path_values.back(), path_values.front(), 1))) return false;
      }
   }

   path_valid = not path_values.empty();
   return path_valid;
}

//********************************************************************************************************************
// Selects the keyframes either side of the current seek position and the progress between them, with keyTimes and
// keySplines applied.  From and To are the same keyframe when no interpolation is required.

bool anim_value::select_path_frames(const PATH *&From, const PATH *&To, double &Progress)
{
   Progress = std::clamp(seek, 0.0, 1.0);
   size_t index = 0;

   if (not values.empty()) {
      const size_t count = path_values.size();
      if (count IS 1) {
         From = To = &path_values[0];
         return true;
      }

      if (calc_mode IS CMODE::DISCRETE) {
         index = discrete_index(count);
         From = To = &path_values[index];
         return true;
      }

      index = value_interval(count, Progress);
      From = &path_values[index];
      To   = &path_values[index+1];
   }
   else if (from.empty()) { // to-only and by-only animations start from the underlying path
      From = &path_original;
      To   = &path_values.front();
      if (to.empty()) {
         path_endpoint = path_original;
         if (not add_path(path_endpoint, *To, 1)) return false;
         To = &path_endpoint;
      }
   }
   else if (path_values.size() >= 2) {
      From = &path_values.front();
      To   = &path_values.back();
   }
   else return false;

   if ((calc_mode IS CMODE::SPLINE) and (index < spline_paths.size())) {
      Progress = spline_seek(spline_paths[index], Progress);
   }
   return true;
}

//********************************************************************************************************************
// Animates the 'd' attribute by writing canonical commands directly to the path.  Paths of differing topology cannot
// be interpolated and switch at the halfway point of their interval instead.

void anim_value::apply_path(objVectorPath &Path)
{
   if (not path_prepared) prepare_path();
   if (not path_valid) return;

   if (non_interpolating) { // <set>
      Path.setCommands(path_values.back());
      return;
   }

   const bool to_animation = values.empty() and from.empty(); // to-only or by-only
   if (to_animation or (additive IS ADD::SUM)) {
      path_original.clear();
      if ((not target_attrib_orig.empty()) and (vec::ParsePath(target_attrib_orig, &path_original) != ERR::Okay)) {
         return;
      }
   }

   const PATH *from_path, *to_path;
   double progress;
   if (not select_path_frames(from_path, to_path, progress)) return;

   if (from_path IS to_path) path_scratch = *from_path;
   else if (calc_mode IS CMODE::DISCRETE) path_scratch = (progress < 0.5) ? *from_path : *to_path;
   else {
      path_scratch.resize(from_path->size());
      if (vec::InterpolatePath(*from_path, *to_path, progress, path_scratch) != ERR::Okay) {
         path_scratch = (progress < 0.5) ? *from_path : *to_path;
      }
   }

   // Repeat accumulation does not apply to to-only animations; additive sums are implicit for by-only animations.

   if (accumulate and (repeat_index > 0) and not (to_animation and (not to.empty()))) {
      add_path(path_scratch, path_values.back(), repeat_index);
   }

   if ((additive IS ADD::SUM) and (not to_animation)) add_path(path_scratch, path_original, 1);

   if (path_scratch.empty()) Path.setSequence("");
   else Path.setCommands(path_scratch);
}
