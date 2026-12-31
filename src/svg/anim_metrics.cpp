
#include "../link/linear_rgb.h"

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

   return total_dist;
}

//********************************************************************************************************************
// RepeatOffset is the value contributed by each completed iteration when accumulating.  Underlying is the value that
// an additive animation is composed with, or zero.

double anim_base::interpolate_numeric(double From, double To, double Progress, double RepeatOffset,
   double Underlying) const
{
   if (accumulate and (repeat_index > 0) and !(values.empty() and from.empty() and !to.empty())) {
      // Each completed iteration contributes its final value, regardless of the current keyframe.
      From += RepeatOffset * repeat_index;
      To += RepeatOffset * repeat_index;
   }

   From += Underlying;
   To   += Underlying;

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
// Select a continuous interval.  Only samplers with a distance metric supply cumulative paced distances.

size_t anim_base::select_interval(size_t Count, double &Progress, std::span<const double> Distances,
   bool SkipTies) const noexcept
{
   size_t index = 0;
   if ((Count > 1) and (calc_mode IS CMODE::PACED) and not Distances.empty()) {
      const double position = seek * Distances.back();
      const auto boundaries = Distances.subspan(1, Count - 2);
      const auto end = SkipTies ? std::ranges::upper_bound(boundaries, position) :
         std::ranges::lower_bound(boundaries, position);
      index = size_t(end - boundaries.begin());
      Progress = interval_seek(position, Distances[index], Distances[index+1]);
   }
   else if (Count > 1) index = value_interval(Count, Progress);

   if ((calc_mode IS CMODE::SPLINE) and (index < spline_paths.size())) {
      Progress = spline_seek(spline_paths[index], Progress);
   }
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
// A from/to/by animation is a single interval between two implied keyframes, so it follows the same timing rules as a
// list of two values.

double anim_base::range_progress() const noexcept
{
   if (calc_mode IS CMODE::DISCRETE) return discrete_index(2);

   double progress;
   value_interval(2, progress);
   if ((calc_mode IS CMODE::SPLINE) and (spline_paths.size() IS 1)) {
      progress = spline_seek(spline_paths.front(), progress);
   }
   return progress;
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
// Select the keyframes of a 'values' list that apply at the current seek position and the progress between them,
// according to calcMode, keyTimes and keySplines.  Distance(A, B) measures the gap between two keyframes for paced
// animations.  From and To are the same keyframe when no interpolation is required.

template <class DISTANCE> void anim_base::select_values(DISTANCE &&Distance, size_t &From, size_t &To,
   double &Progress, bool CacheDistances)
{
   const auto count = values.size();
   Progress = seek;

   if ((calc_mode IS CMODE::DISCRETE) or (count IS 1)) {
      From = To = discrete_index(count);
      return;
   }

   if (calc_mode IS CMODE::PACED) { // keyTimes and keySplines are ignored
      // Transform keyframes are fixed, but colours and lengths can depend on the current style or viewport.
      if ((not CacheDistances) or distances.empty()) {
         distances.resize(count);
         distances[0] = 0;
         for (size_t i=1; i < count; i++) distances[i] = distances[i-1] + Distance(i-1, i);
      }
   }

   const auto index = select_interval(count, Progress, distances);
   From = index;
   To   = index + 1;
}

//********************************************************************************************************************
// Return an interpolated scalar from the values or from/to/by settings.  Parse converts each keyframe, and the
// underlying value for to-only, by-only and additive animations, to the number space that is interpolated.  It returns
// nullopt for an unreadable value, which counts as zero.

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
      size_t first, second;
      auto distance = [&](size_t A, size_t B) { return std::abs(read(values[B]) - read(values[A])); };
      select_values(distance, first, second, seek_to);
      from_val = read(values[first]);
      to_val = read(values[second]);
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

   if (values.empty()) seek_to = range_progress();

   // To-only and by-only animations already start from the underlying value, so only 'by' accumulates and the additive
   // mode has no further effect.

   const bool underlying_start = values.empty() and from.empty();
   double repeat_offset = to_val;
   if (accumulate and (repeat_index > 0)) {
      if (not values.empty()) repeat_offset = read(values.back());
      else if (underlying_start and to.empty()) repeat_offset = read(by);
   }

   const bool adds_underlying = ApplyAdditive and (additive IS ADD::SUM) and (not underlying_start) and
      (not target_attrib_orig.empty());
   return interpolate_numeric(from_val, to_val, seek_to, repeat_offset, adds_underlying ? read(target_attrib_orig) : 0);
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

//********************************************************************************************************************

FRGB anim_base::get_colour_value(Object &Target)
{
   const auto property = paint_property(strhash(target_attrib));
   auto read = [&](const std::string &Value) {
      std::string value = Value;
      if ((value IS "inherit") or ((property IS SVF_color) and is_current_colour(value))) {
         auto it = svg->LiveStyles.find(Target.UID);
         if (it != svg->LiveStyles.end()) value = resolved_paint(svg, it->second.parent, property);
      }
      else if (is_current_colour(value)) {
         value = style_value(svg, Target.UID, SVF_color);
      }
      VectorPainter painter {};
      vec::ReadPainter(nullptr, value, &painter, nullptr);
      return painter.Colour;
   };

   // Colours are interpolated in linear RGB space.

   auto linear = [](FRGB Colour) {
      glLinearRGB.convert(Colour);
      return Colour;
   };

   FRGB from_col {}, to_col {};
   double seek_to = seek;

   if (values.size() >= 2) {
      auto distance = [&](size_t A, size_t B) {
         const auto a = linear(read(values[A])), b = linear(read(values[B]));
         return std::hypot(std::hypot(b.Red - a.Red, b.Green - a.Green, b.Blue - a.Blue), b.Alpha - a.Alpha);
      };

      size_t first, second;
      select_values(distance, first, second, seek_to);
      from_col = read(values[first]);
      to_col   = read(values[second]);
   }
   else {
      // The original value is the 'from' if none is given.  A single entry in 'values' is equivalent to 'to'.

      const std::string &start = (values.empty() and not from.empty()) ? from : target_attrib_orig;

      if (not values.empty()) {
         from_col = read(start);
         to_col   = read(values.front());
      }
      else if (not to.empty()) {
         from_col = read(start);
         to_col   = read(to);
      }
      else if (not by.empty()) {
         from_col = read(start);
         to_col   = read(by);
         to_col.Red   = std::clamp<float>(to_col.Red   + from_col.Red, 0.0, 1.0);
         to_col.Green = std::clamp<float>(to_col.Green + from_col.Green, 0.0, 1.0);
         to_col.Blue  = std::clamp<float>(to_col.Blue  + from_col.Blue, 0.0, 1.0);
         to_col.Alpha = std::clamp<float>(to_col.Alpha + from_col.Alpha, 0.0, 1.0);
      }
      else return { 0, 0, 0, 0 };

      seek_to = range_progress();
   }

   from_col = linear(from_col);
   to_col   = linear(to_col);

   auto result = FRGB {
      float(from_col.Red   + ((to_col.Red   - from_col.Red) * seek_to)),
      float(from_col.Green + ((to_col.Green - from_col.Green) * seek_to)),
      float(from_col.Blue  + ((to_col.Blue  - from_col.Blue) * seek_to)),
      float(from_col.Alpha + ((to_col.Alpha - from_col.Alpha) * seek_to))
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

   if (not values.empty()) {
      const size_t count = path_values.size();
      if (count IS 1) {
         From = To = &path_values[0];
         return true;
      }

      if (calc_mode IS CMODE::DISCRETE) {
         const auto index = discrete_index(count);
         From = To = &path_values[index];
         return true;
      }

      const auto index = select_interval(count, Progress);
      From = &path_values[index];
      To   = &path_values[index+1];
      return true;
   }

   if (from.empty()) { // to-only and by-only animations start from the underlying path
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

   select_interval(1, Progress);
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
