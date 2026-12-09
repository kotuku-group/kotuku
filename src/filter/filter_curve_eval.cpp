/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

*********************************************************************************************************************/

#include "filter.h"
#include "../vector/easing.h"
#include <bitset>
#include <charconv>
#include <cmath>
#include <numbers>

namespace filter_curve {

//********************************************************************************************************************
// The node catalogue.

namespace spec {

constexpr double SEED_MAX = 2147483647.0;

#define CURVE_UNIT(NAME, DEFAULT) { NAME, param_kind::NUMBER, DEFAULT, 0.0, 1.0 }
#define CURVE_SIGNED(NAME, DEFAULT) { NAME, param_kind::NUMBER, DEFAULT, -1.0, 1.0 }
#define CURVE_BOOL(NAME, DEFAULT) { NAME, param_kind::BOOL, DEFAULT, 0.0, 1.0 }
#define CURVE_WINDOW CURVE_UNIT("start", 0), CURVE_UNIT("end", 1), CURVE_UNIT("minimum", 0), \
   CURVE_UNIT("maximum", 1), CURVE_BOOL("invert", 0)

inline constexpr const char * WAVE_TOKENS[] = { "sine", "triangle", "saw|sawtooth", "square" };
inline constexpr const char * MATH_TOKENS[] = { "min", "max", "add", "subtract|sub", "multiply|mul", "divide|div",
   "difference|diff", "average|avg" };
inline constexpr const char * EASE_TOKENS[] = { "linear", "in", "out", "in-out", "cubic-in", "cubic-out",
   "cubic-in-out", "circle-in", "circle-out", "circle-in-out", "cosine" };

inline constexpr param_spec LINEAR[] = { CURVE_WINDOW };
inline constexpr param_spec BIAS[] = { CURVE_SIGNED("bias", 0), CURVE_WINDOW };
inline constexpr param_spec GAIN[] = { CURVE_SIGNED("gain", 0), CURVE_WINDOW };
inline constexpr param_spec GAMMA[] = { CURVE_SIGNED("gamma", 0), CURVE_WINDOW };
inline constexpr param_spec STEP[] = {
   CURVE_UNIT("threshold", 0.5), CURVE_UNIT("smooth", 0), CURVE_SIGNED("shape", 0), CURVE_BOOL("linear", 0),
   CURVE_BOOL("invert", 0)
};
inline constexpr param_spec STAIRS[] = {
   { "steps", param_kind::INTEGER, 4, 1, 100 }, CURVE_UNIT("threshold", 0.5), CURVE_UNIT("smooth", 0),
   CURVE_UNIT("start", 0), CURVE_UNIT("end", 1), CURVE_UNIT("minimum", 0), CURVE_UNIT("maximum", 1),
   CURVE_BOOL("linear", 0), CURVE_BOOL("invert", 0)
};
inline constexpr param_spec IMPULSE[] = {
   CURVE_SIGNED("position", 0), CURVE_UNIT("width", 0.5), CURVE_UNIT("plateau", 0), CURVE_UNIT("balance", 0.5),
   CURVE_SIGNED("shape1", 0), CURVE_SIGNED("shape2", 0), CURVE_BOOL("smooth", 0), CURVE_UNIT("minimum", 0),
   CURVE_UNIT("maximum", 1), CURVE_BOOL("invert", 0)
};
inline constexpr param_spec GAUSSIAN[] = {
   CURVE_UNIT("width", 1), CURVE_UNIT("minimum", 0), CURVE_UNIT("maximum", 1), CURVE_BOOL("invert", 0)
};
inline constexpr param_spec CIRCULAR_ARC[] = { CURVE_UNIT("sector", 0.5), CURVE_WINDOW };
inline constexpr param_spec WAVE[] = {
   { "wave", param_kind::ENUM, 0, 0, 3, WAVE_TOKENS }, { "frequency", param_kind::NUMBER, 0.05, 0.0001, 1 },
   CURVE_SIGNED("phase", 0), CURVE_SIGNED("shape", 0), CURVE_UNIT("avariance", 0), CURVE_UNIT("fvariance", 0),
   { "variation", param_kind::INTEGER, 1, 0, SEED_MAX }, CURVE_UNIT("minimum", 0), CURVE_UNIT("maximum", 1),
   CURVE_BOOL("invert", 0)
};
inline constexpr param_spec NOISE[] = {
   { "scale", param_kind::NUMBER, 1, 0.01, 10 }, CURVE_UNIT("roughness", 0.5), CURVE_UNIT("details", 0.5),
   CURVE_UNIT("amplitude", 0.5), CURVE_BOOL("periodic", 1), { "variation", param_kind::INTEGER, 1, 0, SEED_MAX },
   CURVE_UNIT("minimum", 0), CURVE_UNIT("maximum", 1)
};
inline constexpr param_spec TABLE[] = { CURVE_BOOL("discrete", 0) };
inline constexpr param_spec EASE[] = {
   { "type", param_kind::ENUM, 0, 0, 10, EASE_TOKENS }, CURVE_WINDOW
};
inline constexpr param_spec INVERT[] = { CURVE_BOOL("invert", 1) };
inline constexpr param_spec PHASE[] = { CURVE_SIGNED("phase", 0), CURVE_UNIT("phasemax", 1) };
inline constexpr param_spec REPEAT[] = {
   { "repeat", param_kind::NUMBER, 1, 1, 100, {}, "count" }, CURVE_BOOL("mirror", 0)
};
inline constexpr param_spec FADE[] = {
   CURVE_UNIT("fadefrom", 0), CURVE_UNIT("fadeto", 1), CURVE_UNIT("percentage", 0.5)
};
inline constexpr param_spec BLEND[] = { CURVE_UNIT("percentage", 0.5) };
inline constexpr param_spec MATH[] = { { "operation", param_kind::ENUM, 0, 0, 7, MATH_TOKENS } };
inline constexpr param_spec SWITCH[] = { { "selector", param_kind::INTEGER, 1, 1, 12 } };
inline constexpr const char * CONTINUATION_TOKENS[] = { "hold|clamp", "linear", "repeat", "mirror|reflect" };
inline constexpr param_spec BEZIER[] = {
   { "continuation", param_kind::ENUM, 0, 0, 3, CONTINUATION_TOKENS }
};
inline constexpr param_spec THREE_POINT[] = {
   { "x", param_kind::NUMBER, 0.5, 1e-6, 1.0 - 1e-6 }, CURVE_UNIT("y", 0.5),
   CURVE_UNIT("start", 0), CURVE_UNIT("end", 1)
};

#undef CURVE_UNIT
#undef CURVE_SIGNED
#undef CURVE_BOOL
#undef CURVE_WINDOW

inline constexpr slot_spec SOURCE[] = { { "source" } };
inline constexpr slot_spec PAIR[] = { { "sourcea", "a" }, { "sourceb", "b" } };
inline constexpr slot_spec REMAP[] = { { "source" }, { "remap" } };
inline constexpr slot_spec SWITCH_SLOTS[] = {
   { "source1" }, { "source2" }, { "source3" }, { "source4" }, { "source5" }, { "source6" },
   { "source7" }, { "source8" }, { "source9" }, { "source10" }, { "source11" }, { "source12" }
};

inline constexpr const char * A_LINEAR[] = { "linear", "linearcurve" };
inline constexpr const char * A_BIAS[] = { "bias", "biascurve" };
inline constexpr const char * A_GAIN[] = { "gain", "gaincurve" };
inline constexpr const char * A_GAMMA[] = { "gamma", "gammacurve" };
inline constexpr const char * A_STEP[] = { "step", "stepcurve" };
inline constexpr const char * A_STAIRS[] = { "stairs", "stairscurve" };
inline constexpr const char * A_IMPULSE[] = { "impulse", "impulsecurve" };
inline constexpr const char * A_GAUSSIAN[] = { "gaussian", "gaussiancurve" };
inline constexpr const char * A_ARC[] = { "circulararc", "arc", "circulararccurve" };
inline constexpr const char * A_WAVE[] = { "wave", "wavecurve" };
inline constexpr const char * A_NOISE[] = { "noise", "noisecurve" };
inline constexpr const char * A_TABLE[] = { "table" };
inline constexpr const char * A_EASE[] = { "ease", "easecurve" };
inline constexpr const char * A_INVERT[] = { "invert", "invertcurve" };
inline constexpr const char * A_PHASE[] = { "phase", "phasecurve" };
inline constexpr const char * A_REPEAT[] = { "repeat", "repeatcurve" };
inline constexpr const char * A_FADE[] = { "fade", "fadecurve" };
inline constexpr const char * A_BLEND[] = { "blend", "blendcurve" };
inline constexpr const char * A_MATH[] = { "math", "mathcurve" };
inline constexpr const char * A_REMAP[] = { "remapamplitude", "remap", "remapamplitudecurve" };
inline constexpr const char * A_SWITCH[] = { "switch", "switchcurve", "switchcurve2" };
inline constexpr const char * A_BEZIER[] = { "bezier", "beziercurve" };
inline constexpr const char * A_THREE_POINT[] = { "threepoint", "threepointcurve" };

} // namespace spec

inline constexpr node_spec glNodeSpecs[] = {
   { curve_op::LINEAR, "Linear", spec::A_LINEAR, spec::LINEAR },
   { curve_op::BIAS, "Bias", spec::A_BIAS, spec::BIAS },
   { curve_op::GAIN, "Gain", spec::A_GAIN, spec::GAIN },
   { curve_op::GAMMA, "Gamma", spec::A_GAMMA, spec::GAMMA },
   { curve_op::STEP, "Step", spec::A_STEP, spec::STEP },
   { curve_op::STAIRS, "Stairs", spec::A_STAIRS, spec::STAIRS },
   { curve_op::IMPULSE, "Impulse", spec::A_IMPULSE, spec::IMPULSE },
   { curve_op::GAUSSIAN, "Gaussian", spec::A_GAUSSIAN, spec::GAUSSIAN },
   { curve_op::CIRCULAR_ARC, "CircularArc", spec::A_ARC, spec::CIRCULAR_ARC },
   { curve_op::WAVE, "Wave", spec::A_WAVE, spec::WAVE },
   { curve_op::NOISE, "Noise", spec::A_NOISE, spec::NOISE },
   { curve_op::TABLE, "Table", spec::A_TABLE, spec::TABLE },
   { curve_op::EASE, "Ease", spec::A_EASE, spec::EASE },
   { curve_op::INVERT, "Invert", spec::A_INVERT, spec::INVERT, spec::SOURCE },
   { curve_op::PHASE, "Phase", spec::A_PHASE, spec::PHASE, spec::SOURCE },
   { curve_op::REPEAT, "Repeat", spec::A_REPEAT, spec::REPEAT, spec::SOURCE },
   { curve_op::FADE, "Fade", spec::A_FADE, spec::FADE, spec::SOURCE },
   { curve_op::BLEND, "Blend", spec::A_BLEND, spec::BLEND, spec::PAIR },
   { curve_op::MATH, "Math", spec::A_MATH, spec::MATH, spec::PAIR },
   { curve_op::REMAP_AMPLITUDE, "RemapAmplitude", spec::A_REMAP, {}, spec::REMAP },
   { curve_op::SWITCH, "Switch", spec::A_SWITCH, spec::SWITCH, spec::SWITCH_SLOTS, 1, true },
   { curve_op::BEZIER, "Bezier", spec::A_BEZIER, spec::BEZIER },
   { curve_op::THREE_POINT, "ThreePoint", spec::A_THREE_POINT, spec::THREE_POINT }
};

static_assert(std::size(glNodeSpecs) IS size_t(curve_op::END));


const node_spec & node_info(curve_op Op) { return glNodeSpecs[size_t(Op)]; }
// Math shorthands.  Each names a Math node with a preset operation.

struct math_shorthand {
   const char *Name;
   math_op Operation;
};

inline constexpr math_shorthand glMathShorthands[] = {
   { "Min", math_op::MIN }, { "Max", math_op::MAX }, { "Add", math_op::ADD }, { "Sub", math_op::SUBTRACT },
   { "Mul", math_op::MULTIPLY }
};

// Built-in presets, expanded to their expressions on parsing.  The GEZ names and the FLP cross-section profiles
// reproduce gez_ease() and the FLP heights exactly, with t measured from the strand edge (0) to its centre (1).

struct preset_spec {
   const char *Name;
   const char *Expression;
};

inline constexpr preset_spec glPresets[] = {
   { "linear", "Linear()" },
   { "identity", "Linear()" },
   { "smooth", "Ease(type=in-out)" },
   { "peaks", "Impulse(shape1=-0.5, shape2=-0.5)" },
   { "plateaus", "Impulse(plateau=0.5, smooth=true)" },
   { "stairs", "Stairs(steps=5, smooth=0.1)" },
   { "cosine", "Ease(type=cosine)" },
   { "cylinder", "Ease(type=circle-out)" },
   { "parabola", "Ease(type=out)" },
   { "flat", "Linear(minimum=1)" },
   { "in", "Ease(type=in)" },
   { "out", "Ease(type=out)" },
   { "in-out", "Ease(type=in-out)" },
   { "cubic-in", "Ease(type=cubic-in)" },
   { "cubic-out", "Ease(type=cubic-out)" },
   { "cubic-in-out", "Ease(type=cubic-in-out)" },
   { "circle-in", "Ease(type=circle-in)" },
   { "circle-out", "Ease(type=circle-out)" },
   { "circle-in-out", "Ease(type=circle-in-out)" }
};

//********************************************************************************************************************
// Name comparison ignores case, hyphens and underscores, so that 'CircleInOut', 'circle-in-out' and 'CIRCLE_IN_OUT'
// are equivalent.

inline bool name_equals(std::string_view A, std::string_view B)
{
   size_t i = 0, j = 0;
   while (true) {
      while ((i < A.size()) and ((A[i] IS '-') or (A[i] IS '_'))) i++;
      while ((j < B.size()) and ((B[j] IS '-') or (B[j] IS '_'))) j++;
      if ((i IS A.size()) or (j IS B.size())) return (i IS A.size()) and (j IS B.size());
      auto a = A[i++], b = B[j++];
      if ((a >= 'A') and (a <= 'Z')) a += 'a' - 'A';
      if ((b >= 'A') and (b <= 'Z')) b += 'a' - 'A';
      if (a != b) return false;
   }
}

inline bool label_equals(std::string_view A, std::string_view B)
{
   if (A.size() != B.size()) return false;
   for (size_t i = 0; i < A.size(); i++) {
      auto a = A[i], b = B[i];
      if ((a >= 'A') and (a <= 'Z')) a += 'a' - 'A';
      if ((b >= 'A') and (b <= 'Z')) b += 'a' - 'A';
      if (a != b) return false;
   }
   return true;
}

// Returns the canonical name of an enumeration token, which precedes any '|' aliases.

inline std::string_view token_name(const char *Token)
{
   std::string_view token(Token);
   return token.substr(0, token.find('|'));
}

inline bool token_matches(const char *Token, std::string_view Name)
{
   std::string_view token(Token);
   while (true) {
      const auto split = token.find('|');
      if (name_equals(token.substr(0, split), Name)) return true;
      if (split IS std::string_view::npos) return false;
      token.remove_prefix(split + 1);
   }
}

inline bool is_function_name(std::string_view Name)
{
   for (const auto &spec : glNodeSpecs) {
      for (auto alias : spec.Aliases) if (name_equals(alias, Name)) return true;
   }
   for (const auto &shorthand : glMathShorthands) if (name_equals(shorthand.Name, Name)) return true;
   return false;
}

inline const preset_spec * find_preset(std::string_view Name)
{
   for (const auto &preset : glPresets) if (name_equals(preset.Name, Name)) return &preset;
   return nullptr;
}

inline int find_param(const node_spec &Spec, std::string_view Name)
{
   for (size_t i = 0; i < Spec.Params.size(); i++) {
      const auto &param = Spec.Params[i];
      if (name_equals(param.Name, Name) or (param.Alias and name_equals(param.Alias, Name))) return int(i);
   }
   return -1;
}

inline int find_slot(const node_spec &Spec, std::string_view Name)
{
   for (size_t i = 0; i < Spec.Slots.size(); i++) {
      const auto &slot = Spec.Slots[i];
      if (name_equals(slot.Name, Name) or (slot.Alias and name_equals(slot.Alias, Name))) return int(i);
   }
   return -1;
}

//********************************************************************************************************************
// Numbers accept an optional leading '+'.  Non-finite values are rejected with InvalidValue.

inline ERR parse_number(std::string_view Text, double &Value)
{
   if (Text.starts_with('+')) {
      Text.remove_prefix(1);
      if (Text.starts_with('-') or Text.starts_with('+')) return ERR::Syntax;
   }
   if (Text.empty()) return ERR::Syntax;
   const auto end = Text.data() + Text.size();
   const auto result = std::from_chars(Text.data(), end, Value);
   if (result.ec IS std::errc::result_out_of_range) return ERR::InvalidValue;
   if ((result.ec != std::errc()) or (result.ptr != end)) return ERR::Syntax;
   return std::isfinite(Value) ? ERR::Okay : ERR::InvalidValue;
}

inline bool is_non_finite_name(std::string_view Name)
{
   return name_equals(Name, "nan") or name_equals(Name, "inf") or name_equals(Name, "infinity");
}

inline void append_number(std::string &Output, double Value)
{
   if (Value IS 0.0) Value = 0.0; // Avoid "-0"
   char buffer[32];
   const auto result = std::to_chars(buffer, buffer + sizeof(buffer), Value);
   Output.append(buffer, result.ptr);
}

// Validates and normalises a value for a parameter.  Integers are rounded to the nearest whole number.

inline ERR check_param_value(const param_spec &Spec, double &Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   switch (Spec.Kind) {
      case param_kind::BOOL:
         if ((Value != 0.0) and (Value != 1.0)) return ERR::InvalidValue;
         return ERR::Okay;
      case param_kind::ENUM:
         if (Value != std::trunc(Value)) return ERR::InvalidValue;
         if ((Value < 0) or (Value >= double(Spec.Tokens.size()))) return ERR::OutOfRange;
         return ERR::Okay;
      case param_kind::INTEGER:
         Value = std::round(Value);
         [[fallthrough]];
      case param_kind::NUMBER:
         if ((Value < Spec.Min) or (Value > Spec.Max)) return ERR::OutOfRange;
         return ERR::Okay;
   }
   return ERR::InvalidValue;
}

// Parses a scalar parameter value: a number, true/false, or an enumeration token.

inline ERR parse_param_value(const param_spec &Spec, std::string_view Text, double &Value)
{
   if (Text.empty()) return ERR::Syntax;
   const bool numeric = ((Text[0] >= '0') and (Text[0] <= '9')) or (Text[0] IS '.') or (Text[0] IS '+') or
      (Text[0] IS '-');
   if (numeric) {
      if (auto error = parse_number(Text, Value); error != ERR::Okay) {
         // '-inf' and '+nan' are non-finite rather than malformed.
         if ((Text.size() > 1) and is_non_finite_name(Text.substr(1))) return ERR::InvalidValue;
         return error;
      }
      return check_param_value(Spec, Value);
   }

   if (is_non_finite_name(Text)) return ERR::InvalidValue;
   if (Spec.Kind IS param_kind::BOOL) {
      if (name_equals(Text, "true")) Value = 1.0;
      else if (name_equals(Text, "false")) Value = 0.0;
      else return ERR::InvalidValue;
      return ERR::Okay;
   }
   if (Spec.Kind IS param_kind::ENUM) {
      for (size_t i = 0; i < Spec.Tokens.size(); i++) {
         if (token_matches(Spec.Tokens[i], Text)) {
            Value = double(i);
            return ERR::Okay;
         }
      }
      return ERR::InvalidValue;
   }
   return ERR::Syntax;
}

inline void format_param_value(std::string &Output, const param_spec &Spec, double Value)
{
   switch (Spec.Kind) {
      case param_kind::BOOL: Output += (Value != 0.0) ? "true" : "false"; break;
      case param_kind::ENUM: {
         const auto index = std::clamp(size_t(std::max(0.0, Value)), size_t(0), Spec.Tokens.size() - 1);
         Output += token_name(Spec.Tokens[index]);
         break;
      }
      case param_kind::INTEGER: {
         char buffer[32];
         const auto result = std::to_chars(buffer, buffer + sizeof(buffer), int64_t(std::round(Value)));
         Output.append(buffer, result.ptr);
         break;
      }
      case param_kind::NUMBER: append_number(Output, Value); break;
   }
}

//********************************************************************************************************************
// Shared shaping functions.

inline bool valid_bezier(std::span<const double> Points)
{
   if (Points.empty() or (Points.size() IS 4)) return true;
   if ((Points.size() < 8) or (((Points.size() - 2) % 6) != 0)) return false;
   for (size_t i = 0; i + 6 < Points.size(); i += 6) {
      const double start = Points[i], end = Points[i + 6];
      if ((end <= start) or (Points[i + 2] < start) or (Points[i + 2] > end) or
          (Points[i + 4] < start) or (Points[i + 4] > end)) return false;
   }
   return true;
}

inline double cubic_bezier(double A, double B, double C, double D, double U)
{
   const double v = 1.0 - U;
   return (v * v * v * A) + (3.0 * v * v * U * B) + (3.0 * v * U * U * C) + (U * U * U * D);
}

inline double bezier_value(std::span<const double> Points, double T, bezier_continuation Continuation)
{
   if (Points.empty()) return T;
   const std::array<double, 8> single = { 0, 0, Points[0], Points[1], Points[2], Points[3], 1, 1 };
   if (Points.size() IS 4) Points = single;
   const double start = Points[0], end = Points[Points.size() - 2];
   if ((T < start) or (T > end)) {
      const bool left = T < start;
      if ((Continuation IS bezier_continuation::HOLD) or (Continuation IS bezier_continuation::LINEAR)) {
         const size_t anchor = left ? 0 : Points.size() - 2;
         if (Continuation IS bezier_continuation::LINEAR) {
            for (size_t offset = 2; offset <= 6; offset += 2) {
               const size_t handle = left ? anchor + offset : anchor - offset;
               const double dx = Points[handle] - Points[anchor];
               if (dx != 0.0) {
                  const double dy = Points[handle + 1] - Points[anchor + 1];
                  return (dy IS 0.0) ? Points[anchor + 1] : Points[anchor + 1] + ((T - Points[anchor]) / dx) * dy;
               }
            }
         }
         return Points[anchor + 1];
      }

      const double span = end - start;
      const bool mirror = Continuation IS bezier_continuation::MIRROR;
      const double period = mirror ? 2.0 * span : span;
      double offset = std::fmod(T - start, period);
      if (offset < 0.0) offset += period;
      T = start + ((mirror and (offset > span)) ? period - offset : offset);
   }
   if (T <= start) return Points[1];
   if (T >= end) return Points.back();

   size_t first = 0, last = (Points.size() - 2) / 6;
   while (first + 1 < last) {
      const size_t mid = (first + last) / 2;
      if (T < Points[mid * 6]) last = mid;
      else first = mid;
   }
   const auto segment = Points.subspan(first * 6, 8);
   if (T IS segment[0]) return segment[1];

   // Bisection remains stable for vertical endpoint tangents and coincident handles.
   double lo = 0.0, hi = 1.0;
   for (int i = 0; i < 40; i++) {
      const double u = (lo + hi) * 0.5;
      if (cubic_bezier(segment[0], segment[2], segment[4], segment[6], u) < T) lo = u;
      else hi = u;
   }
   return cubic_bezier(segment[1], segment[3], segment[5], segment[7], (lo + hi) * 0.5);
}

// Monotone cubic interpolation through (0, Start), (X, Y) and (1, End).

inline double three_point_value(double T, double X, double Y, double Start, double End)
{
   const double left = (Y - Start) / X, right = (End - Y) / (1.0 - X);
   const double tangent = (left * right > 0.0) ? 2.0 * left * right / (left + right) : 0.0;
   if (T <= X) return cubic_bezier(Start, Start + (Y - Start) / 3.0, Y - X * tangent / 3.0, Y, T / X);
   return cubic_bezier(Y, Y + (1.0 - X) * tangent / 3.0, End - (End - Y) / 3.0, End, (T - X) / (1.0 - X));
}

// Schlick's bias function for B in (0, 1).  B = 0.5 is the identity.

inline double schlick_bias(double X, double B)
{
   return X / ((((1.0 / B) - 2.0) * (1.0 - X)) + 1.0);
}

// Maps a signed shape in [-1, 1] to a Schlick bias parameter in (0, 1).

inline double signed_bias(double Shape)
{
   constexpr double EPSILON = 1e-6;
   return 0.5 + (0.5 * std::clamp(Shape, -1.0 + EPSILON, 1.0 - EPSILON));
}

inline double smoothstep(double X)
{
   return X * X * (3.0 - (2.0 * X));
}

// Domain window: maps [Start, End] to [0, 1].  A degenerate window is a step at Start.

inline double curve_window(double T, double Start, double End)
{
   if (End > Start) return clamp01((T - Start) / (End - Start));
   return (T >= Start) ? 1.0 : 0.0;
}

inline double curve_finish(double V, double Minimum, double Maximum, bool Invert)
{
   V = clamp01(V);
   if (Invert) V = 1.0 - V;
   return std::lerp(Minimum, Maximum, V);
}

// A transition from 0 to 1 centred at Threshold, Smooth wide, shaped by a signed Schlick bias and an optional cubic
// smoothstep.  A zero width is a hard step.

inline double step_transition(double U, double Threshold, double Smooth, double Shape, bool Linear)
{
   if (Smooth <= 0.0) return (U >= Threshold) ? 1.0 : 0.0;
   const double start = Threshold - (Smooth * 0.5);
   double s = clamp01((U - start) / Smooth);
   if (Shape != 0.0) s = schlick_bias(s, signed_bias(Shape));
   return Linear ? s : smoothstep(s);
}

// A circular arc through (0, 0) and (1, 1), bowing upwards.  Sector 1 is a quarter circle with a vertical tangent at
// zero, and the arc flattens to the diagonal as Sector approaches zero.

inline double circular_arc(double U, double Sector)
{
   const double theta = std::clamp(Sector, 0.0, 1.0) * (std::numbers::pi * 0.5);
   if (theta < 1e-6) return U;
   const double radius = (std::numbers::sqrt2 * 0.5) / std::sin(theta * 0.5);
   const double offset = radius * std::cos(theta * 0.5) / std::numbers::sqrt2;
   const double cx = 0.5 + offset, cy = 0.5 - offset;
   const double dx = U - cx;
   return cy + std::sqrt(std::max(0.0, (radius * radius) - (dx * dx)));
}

inline double ease_curve(int Type, double U)
{
   if (Type IS EASE_COSINE) return 0.5 - (0.5 * std::cos(std::numbers::pi * U));
   return gez_ease(GEZ(Type), U);
}

// Wraps X to [0, 1] with positive whole numbers mapping to 1, so that each period is closed at its end.

inline double wrap_closed(double X)
{
   const double fraction = X - std::floor(X);
   return ((fraction IS 0.0) and (X > 0.0)) ? 1.0 : fraction;
}

inline uint64_t mix64(uint64_t X)
{
   X += 0x9e3779b97f4a7c15ULL;
   X = (X ^ (X >> 30)) * 0xbf58476d1ce4e5b9ULL;
   X = (X ^ (X >> 27)) * 0x94d049bb133111ebULL;
   return X ^ (X >> 31);
}

// Deterministic value in [0, 1) for an integer coordinate, seed and stream.

inline double hash01(int64_t K, uint32_t Seed, uint32_t Stream)
{
   const uint64_t key = mix64((uint64_t(Seed) << 32) | Stream);
   return double(mix64(uint64_t(K) ^ key) >> 11) * 0x1p-53;
}


//********************************************************************************************************************


void program::reset() {
   Nodes.assign(1, make_node(curve_op::LINEAR));
   Meta.assign(1, {});
   Table.clear();
   MapCount = 0;
   bake();
}


node program::make_node(curve_op Op) {
   node result;
   result.Op = Op;
   const auto &params = node_info(Op).Params;
   for (size_t i = 0; i < params.size(); i++) result.Params[i] = params[i].Default;
   return result;
}


// Rebuilds the lookup table when the curve's features are wide enough to sample.  Check the interpolation
// error at each midpoint once the curve has passed that test.

void program::bake() {
   LUTEligible = not requires_direct_evaluation(0);
   if (not LUTEligible) return;
   for (size_t i = 0; i <= LUT_INTERVALS; i++) LUT[i] = float(evaluate(double(i) / double(LUT_INTERVALS)));
   for (size_t i = 0; i < LUT_INTERVALS; i++) {
      const double mid = (double(i) + 0.5) / double(LUT_INTERVALS);
      const double interpolated = (double(LUT[i]) + double(LUT[i + 1])) * 0.5;
      if (std::abs(interpolated - evaluate(mid)) > LUT_TOLERANCE) {
         LUTEligible = false;
         return;
      }
   }
}


bool program::requires_direct_evaluation(uint16_t Index, double Scale) const {
   using namespace idx;
   const auto &n = Nodes[Index];
   const auto &p = n.Params;
   const double interval = Scale / LUT_INTERVALS;
   // Schlick bias can compress one end of the transition by this factor.
   auto transition_width = [](double Width, double Shape) {
      const double skew = std::abs(Shape);
      return Width * (1.0 - skew) / (1.0 + skew);
   };

   switch (n.Op) {
      case curve_op::STEP:
         if (transition_width(p[STEP_SMOOTH], p[STEP_SHAPE]) < interval) return true;
         break;
      case curve_op::STAIRS:
         if ((p[STAIRS_END] - p[STAIRS_START]) * p[STAIRS_SMOOTH] < interval * p[STAIRS_STEPS]) return true;
         break;
      case curve_op::IMPULSE: {
         const double flank = p[IMP_WIDTH] * (1.0 - p[IMP_PLATEAU]);
         if (transition_width(flank * p[IMP_BALANCE], p[IMP_SHAPE1]) < interval) return true;
         if (transition_width(flank * (1.0 - p[IMP_BALANCE]), p[IMP_SHAPE2]) < interval) return true;
         break;
      }
      case curve_op::GAUSSIAN:
         if (p[GAUSS_WIDTH] < 6.0 * interval) return true;
         break;
      case curve_op::WAVE: {
         const auto form = wave_form(p[WAVE_WAVE]);
         if ((form IS wave_form::SQUARE) or (form IS wave_form::SAW)) return true;
         if (100.0 * p[WAVE_FREQUENCY] * Scale > LUT_MAX_CYCLES) return true;
         break;
      }
      case curve_op::REPEAT:
         Scale *= p[REPEAT_REPEAT];
         if (Scale > LUT_MAX_CYCLES) return true;
         break;
      case curve_op::REMAP_AMPLITUDE:
         // The source can compress a remap feature between samples, including the midpoints checked by bake().
         return true;
      case curve_op::TABLE:
         if (p[TABLE_DISCRETE] != 0.0) return true;
         break;
      case curve_op::BEZIER:
         // Explicit segments can have closely spaced anchors that fall within the same LUT interval.
         if (n.TableCount > 4) return true;
         break;
      default: break;
   }

   for (size_t i = 0; i < n.ChildCount; i++) {
      if (requires_direct_evaluation(n.Children[i], Scale)) return true;
   }
   return false;
}


double program::node_value(uint16_t Index, double T, const double *Mapped) const {
   const auto &n = Nodes[Index];
   auto p = [&](size_t Param) { return param(n, Param, Mapped); };
   auto flag = [&](size_t Param) { return n.Params[Param] != 0.0; };
   auto child = [&](size_t Slot, double X) { return clamp01(node_value(n.Children[Slot], X, Mapped)); };
   using namespace idx;

   switch (n.Op) {
      case curve_op::LINEAR:
         return curve_finish(curve_window(T, p(LIN_START), p(LIN_END)), p(LIN_MINIMUM), p(LIN_MAXIMUM),
            flag(LIN_INVERT));

      case curve_op::BIAS:
      case curve_op::GAIN:
      case curve_op::GAMMA:
      case curve_op::CIRCULAR_ARC:
      case curve_op::EASE: {
         const double u = curve_window(T, p(W_START), p(W_END));
         const double shape = p(W_SHAPE);
         double v;
         switch (n.Op) {
            case curve_op::BIAS: v = schlick_bias(u, signed_bias(shape)); break;
            case curve_op::GAIN: {
               const double b = 1.0 - signed_bias(shape);
               v = (u < 0.5) ? (0.5 * schlick_bias(2.0 * u, b)) : (1.0 - (0.5 * schlick_bias(2.0 - (2.0 * u), b)));
               break;
            }
            case curve_op::GAMMA: v = std::pow(u, std::exp2(-4.0 * shape)); break;
            case curve_op::CIRCULAR_ARC: v = circular_arc(u, shape); break;
            default: v = ease_curve(int(n.Params[W_SHAPE]), u); break;
         }
         return curve_finish(v, p(W_MINIMUM), p(W_MAXIMUM), flag(W_INVERT));
      }

      case curve_op::STEP: {
         const double v = step_transition(T, p(STEP_THRESHOLD), p(STEP_SMOOTH), p(STEP_SHAPE), flag(STEP_LINEAR));
         return curve_finish(v, 0.0, 1.0, flag(STEP_INVERT));
      }

      case curve_op::STAIRS: {
         const double u = curve_window(T, p(STAIRS_START), p(STAIRS_END));
         const double steps = std::clamp(std::round(p(STAIRS_STEPS)), 1.0, 100.0);
         const double x = u * steps;
         const double k = std::floor(x);
         const double v = (k >= steps) ? 1.0 : ((k + step_transition(x - k, p(STAIRS_THRESHOLD),
            p(STAIRS_SMOOTH), 0.0, flag(STAIRS_LINEAR))) / steps);
         return curve_finish(v, p(STAIRS_MINIMUM), p(STAIRS_MAXIMUM), flag(STAIRS_INVERT));
      }

      case curve_op::IMPULSE: {
         const double centre = 0.5 + (0.5 * p(IMP_POSITION));
         const double width = p(IMP_WIDTH);
         double v = 0.0;
         if (width > 0.0) {
            const double start = centre - (width * 0.5), end = centre + (width * 0.5);
            const double flank = width * (1.0 - clamp01(p(IMP_PLATEAU)));
            const double rise = flank * clamp01(p(IMP_BALANCE)), fall = flank - rise;
            auto shaped = [&](double S, double Shape) {
               S = clamp01(S);
               if (Shape != 0.0) S = schlick_bias(S, signed_bias(Shape));
               return flag(IMP_SMOOTH) ? smoothstep(S) : S;
            };
            if ((T < start) or (T > end)) v = 0.0;
            else if (T < start + rise) v = shaped((T - start) / rise, p(IMP_SHAPE1));
            else if (T <= end - fall) v = 1.0;
            else v = shaped((end - T) / fall, p(IMP_SHAPE2));
         }
         return curve_finish(v, p(IMP_MINIMUM), p(IMP_MAXIMUM), flag(IMP_INVERT));
      }

      case curve_op::GAUSSIAN: {
         const double sigma = p(GAUSS_WIDTH) / 6.0;
         const double d = T - 0.5;
         const double v = (sigma > 0.0) ? std::exp(-(d * d) / (2.0 * sigma * sigma)) : ((d IS 0.0) ? 1.0 : 0.0);
         return curve_finish(v, p(GAUSS_MINIMUM), p(GAUSS_MAXIMUM), flag(GAUSS_INVERT));
      }

      case curve_op::WAVE:
         return curve_finish(wave_value(n, T, Mapped), p(WAVE_MINIMUM), p(WAVE_MAXIMUM), flag(WAVE_INVERT));

      case curve_op::NOISE:
         return std::lerp(p(NOISE_MINIMUM), p(NOISE_MAXIMUM), noise_value(n, T, Mapped));

      case curve_op::TABLE: {
         const auto values = std::span(Table).subspan(n.TableOffset, n.TableCount);
         const size_t count = values.size();
         if (count < 2) return count ? values[0] : T;
         if (flag(TABLE_DISCRETE)) return values[std::min(count - 1, size_t(T * double(count)))];
         const double x = T * double(count - 1);
         const size_t k = std::min(count - 2, size_t(x));
         return std::lerp(values[k], values[k + 1], x - double(k));
      }

      case curve_op::BEZIER:
         return bezier_value(std::span(Table).subspan(n.TableOffset, n.TableCount), T, bezier_continuation(p(0)));

      case curve_op::THREE_POINT:
         return three_point_value(T, p(THREE_X), p(THREE_Y), p(THREE_START), p(THREE_END));

      case curve_op::INVERT: {
         const double a = child(0, T);
         return flag(INVERT_INVERT) ? (1.0 - a) : a;
      }

      case curve_op::PHASE: {
         const double shift = p(PHASE_PHASE) * p(PHASE_PHASEMAX);
         return child(0, (shift IS 0.0) ? T : wrap_closed(T + shift));
      }

      case curve_op::REPEAT: {
         const double x = T * std::max(1.0, p(REPEAT_REPEAT));
         if (flag(REPEAT_MIRROR)) {
            const double m = std::fmod(x, 2.0);
            return child(0, (m <= 1.0) ? m : (2.0 - m));
         }
         return child(0, wrap_closed(x));
      }

      case curve_op::FADE:
         return std::lerp(child(0, T), std::lerp(p(FADE_FROM), p(FADE_TO), T), p(FADE_PERCENTAGE));

      case curve_op::BLEND:
         return std::lerp(child(0, T), child(1, T), p(BLEND_PERCENTAGE));

      case curve_op::MATH: {
         const double a = child(0, T), b = child(1, T);
         switch (math_op(n.Params[MATH_OPERATION])) {
            case math_op::MIN: return std::min(a, b);
            case math_op::MAX: return std::max(a, b);
            case math_op::ADD: return clamp01(a + b);
            case math_op::SUBTRACT: return clamp01(a - b);
            case math_op::MULTIPLY: return a * b;
            case math_op::DIVIDE: return (b > 0.0) ? clamp01(a / b) : ((a > 0.0) ? 1.0 : 0.0);
            case math_op::DIFFERENCE: return std::abs(a - b);
            case math_op::AVERAGE: return (a + b) * 0.5;
         }
         return a;
      }

      case curve_op::REMAP_AMPLITUDE:
         return child(1, child(0, T));

      case curve_op::SWITCH: {
         const double selector = std::round(p(SWITCH_SELECTOR));
         const size_t index = size_t(std::clamp(selector, 1.0, double(n.ChildCount))) - 1;
         return child(index, T);
      }

      case curve_op::END: break;
   }
   return T;
}


// Periodic waveform with optional per-cycle amplitude and frequency jitter.

double program::wave_value(const node &N, double T, const double *Mapped) {
   using namespace idx;
   const double cycles = 100.0 * param(N, WAVE_FREQUENCY, Mapped);
   const double x = (T * cycles) + param(N, WAVE_PHASE, Mapped);
   const auto seed = uint32_t(std::clamp(std::round(param(N, WAVE_VARIATION, Mapped)), 0.0, spec::SEED_MAX));
   const double fvariance = param(N, WAVE_FVARIANCE, Mapped);

   int64_t k = int64_t(std::floor(x));
   double p = x - double(k);
   if (fvariance > 0.0) {
      // Jitter each cycle boundary by less than half a cycle, which keeps the boundaries in order.
      auto boundary = [&](int64_t K) {
         return double(K) + (fvariance * 0.45 * ((2.0 * hash01(K, seed, 1)) - 1.0));
      };
      if (x < boundary(k)) k--;
      else if (x >= boundary(k + 1)) k++;
      const double b0 = boundary(k), b1 = boundary(k + 1);
      p = clamp01((x - b0) / (b1 - b0));
   }

   const double shape = param(N, WAVE_SHAPE, Mapped);
   if (shape != 0.0) {
      // Move the midpoint of the cycle to skew the waveform.
      const double m = std::clamp(0.5 + (0.5 * shape), 0.01, 0.99);
      p = (p < m) ? (0.5 * p / m) : (0.5 + (0.5 * (p - m) / (1.0 - m)));
   }

   double v;
   switch (wave_form(N.Params[WAVE_WAVE])) {
      case wave_form::TRIANGLE: v = 1.0 - std::abs((2.0 * p) - 1.0); break;
      case wave_form::SAW: v = p; break;
      case wave_form::SQUARE: v = (p < 0.5) ? 0.0 : 1.0; break;
      default: v = 0.5 - (0.5 * std::cos(2.0 * std::numbers::pi * p)); break;
   }

   if (const double avariance = param(N, WAVE_AVARIANCE, Mapped); avariance > 0.0) {
      v *= 1.0 - (avariance * hash01(k, seed, 2));
   }
   return v;
}


// Fractal 1D gradient noise.  When periodic, the lattice of every octave wraps so that the curve and its slope
// match at t = 0 and t = 1.  Each octave is offset by a random fraction of a cell so that lattice points do not
// coincide between octaves.

double program::noise_value(const node &N, double T, const double *Mapped) {
   using namespace idx;
   const auto seed = uint32_t(std::clamp(std::round(param(N, NOISE_VARIATION, Mapped)), 0.0, spec::SEED_MAX));
   const int64_t cells = std::max(int64_t(1), int64_t(std::round(4.0 * param(N, NOISE_SCALE, Mapped))));
   const int octaves = 1 + int(std::round(7.0 * clamp01(param(N, NOISE_DETAILS, Mapped))));
   const double roughness = clamp01(param(N, NOISE_ROUGHNESS, Mapped));
   const bool periodic = N.Params[NOISE_PERIODIC] != 0.0;

   double sum = 0.0, norm = 0.0, amplitude = 1.0;
   for (int octave = 0; octave < octaves; octave++) {
      const int64_t count = cells << octave;
      const double position = (T * double(count)) + hash01(octave, seed, 3);
      const int64_t i0 = int64_t(std::floor(position));
      const double f = position - double(i0);
      auto gradient = [&](int64_t I) {
         if (periodic) I = ((I % count) + count) % count;
         return (2.0 * hash01(I, seed, 16 + uint32_t(octave))) - 1.0;
      };
      const double fade = f * f * f * ((f * ((f * 6.0) - 15.0)) + 10.0);
      sum += amplitude * std::lerp(gradient(i0) * f, gradient(i0 + 1) * (f - 1.0), fade);
      norm += amplitude;
      amplitude *= roughness;
   }
   return clamp01(0.5 + (2.0 * param(N, NOISE_AMPLITUDE, Mapped) * sum / norm));
}


//*****************************************************************************************************************
// Canonical formatting.  Child curves are positional, followed by the parameters that differ from their defaults.

const char * program::math_shorthand_name(const node &N) {
   if (N.Op != curve_op::MATH) return nullptr;
   for (const auto &shorthand : glMathShorthands) {
      if (double(shorthand.Operation) IS N.Params[idx::MATH_OPERATION]) return shorthand.Name;
   }
   return nullptr;
}


const char * program::function_name(uint16_t Index) const {
   const auto shorthand = math_shorthand_name(Nodes[Index]);
   return shorthand ? shorthand : spec(Index).Name;
}


void program::format_node(std::string &Output, uint16_t Index) const {
   const auto &n = Nodes[Index];
   const auto &info = spec(Index);
   if (not Meta[Index].Label.empty()) {
      Output += Meta[Index].Label;
      Output += ':';
   }
   Output += function_name(Index);
   Output += '(';
   bool first = true;
   auto separate = [&]() {
      if (not first) Output += ", ";
      first = false;
   };

   for (size_t i = 0; i < n.ChildCount; i++) {
      separate();
      format_node(Output, n.Children[i]);
   }

   for (uint32_t i = 0; i < n.TableCount; i++) {
      separate();
      append_number(Output, Table[n.TableOffset + i]);
   }

   const bool shorthand = math_shorthand_name(n) != nullptr;
   for (size_t i = 0; i < info.Params.size(); i++) {
      const auto &param = info.Params[i];
      if (n.Params[i] IS param.Default) continue;
      if (shorthand and (i IS idx::MATH_OPERATION)) continue;
      separate();
      Output += param.Name;
      Output += '=';
      format_param_value(Output, param, n.Params[i]);
   }
   Output += ')';
}


std::string program::format() const {
   std::string result;
   format_node(result, 0);
   return result;
}


//*****************************************************************************************************************
// Key paths.  A node is addressed by its label, or by a dot-separated path from the root through child slot
// names, child indices, child labels or child type names.  A type name is followed by [N] to select between
// siblings of the same type.

// The type name used in canonical paths.  Math nodes use their shorthand where one exists.

std::string program::type_name(uint16_t Index) const {
   std::string name(function_name(Index));
   for (auto &c : name) if ((c >= 'A') and (c <= 'Z')) c += 'a' - 'A';
   return name;
}


bool program::type_matches(uint16_t Index, std::string_view Name) const {
   for (auto alias : spec(Index).Aliases) if (name_equals(alias, Name)) return true;
   if (const auto shorthand = math_shorthand_name(Nodes[Index]); shorthand) return name_equals(shorthand, Name);
   return false;
}


uint16_t program::find_label(std::string_view Label) const {
   for (size_t i = 0; i < Meta.size(); i++) {
      if ((not Meta[i].Label.empty()) and label_equals(Meta[i].Label, Label)) return uint16_t(i);
   }
   return NO_NODE;
}


// Splits 'name[3]' into its name and index.  Index is -1 if absent.

ERR program::split_index(std::string_view Segment, std::string_view &Name, int &Index) {
   Index = -1;
   Name = Segment;
   const auto open = Segment.find('[');
   if (open IS std::string_view::npos) return ERR::Okay;
   if ((not Segment.ends_with(']')) or (open IS 0)) return ERR::Syntax;
   const auto digits = Segment.substr(open + 1, Segment.size() - open - 2);
   const auto end = digits.data() + digits.size();
   if (digits.empty() or (std::from_chars(digits.data(), end, Index).ptr != end) or (Index < 0)) {
      return ERR::Syntax;
   }
   Name = Segment.substr(0, open);
   return ERR::Okay;
}


ERR program::find_child(uint16_t Parent, std::string_view Segment, uint16_t &Result) const {
   Result = NO_NODE;
   const auto &n = Nodes[Parent];
   std::string_view name;
   int index;
   if (auto error = split_index(Segment, name, index); error != ERR::Okay) return error;

   if (index < 0) {
      int position = -1;
      const auto end = name.data() + name.size();
      if ((std::from_chars(name.data(), end, position).ptr IS end) and (position >= 0)) {
         if (position >= n.ChildCount) return ERR::Search;
         Result = n.Children[position];
         return ERR::Okay;
      }

      if (const auto slot = find_slot(spec(Parent), name); (slot >= 0) and (slot < n.ChildCount)) {
         Result = n.Children[slot];
         return ERR::Okay;
      }

      for (size_t i = 0; i < n.ChildCount; i++) {
         const auto &label = Meta[n.Children[i]].Label;
         if ((not label.empty()) and label_equals(label, name)) {
            Result = n.Children[i];
            return ERR::Okay;
         }
      }
   }

   int matches = 0;
   for (size_t i = 0; i < n.ChildCount; i++) {
      if (not type_matches(n.Children[i], name)) continue;
      if (index >= 0) {
         if (matches IS index) {
            Result = n.Children[i];
            return ERR::Okay;
         }
      }
      else if (Result != NO_NODE) {
         Result = NO_NODE;
         return ERR::InvalidValue; // Ambiguous: index the type name, or use a slot name or label
      }
      else Result = n.Children[i];
      matches++;
   }
   return (Result != NO_NODE) ? ERR::Okay : ERR::Search;
}


// Resolves a key path to a parameter.  Returns Search if nothing matches, InvalidValue if a type name matches
// more than one sibling, and Syntax for a malformed path.

ERR program::resolve(std::string_view Key, param_ref &Result) const {
   Result = {};
   if (Key.empty()) return ERR::NullArgs;

   const auto last_dot = Key.rfind('.');
   const auto param_name = (last_dot IS std::string_view::npos) ? Key : Key.substr(last_dot + 1);
   if (param_name.empty()) return ERR::Syntax;

   uint16_t node_index = 0;
   if (last_dot IS std::string_view::npos) {
      if (Nodes.size() != 1) return ERR::Search; // Omitting the path is limited to single-node curves
   }
   else {
      auto path = Key.substr(0, last_dot);
      bool first = true;
      while (true) {
         const auto dot = path.find('.');
         const auto segment = path.substr(0, dot);
         if (segment.empty()) return ERR::Syntax;
         if (first) {
            node_index = find_label(segment);
            if (node_index IS NO_NODE) {
               std::string_view name;
               int index;
               if (auto error = split_index(segment, name, index); error != ERR::Okay) return error;
               if ((index > 0) or (not type_matches(0, name))) return ERR::Search;
               node_index = 0;
            }
            first = false;
         }
         else if (auto error = find_child(node_index, segment, node_index); error != ERR::Okay) return error;

         if (dot IS std::string_view::npos) break;
         path.remove_prefix(dot + 1);
      }
   }

   Result.Node = node_index;
   const auto &n = Nodes[node_index];
   if (const auto param = find_param(spec(node_index), param_name); param >= 0) {
      Result.Param = uint8_t(param);
      return ERR::Okay;
   }

   if (n.TableCount and ((param_name[0] IS 'v') or (param_name[0] IS 'V'))) {
      int index = -1;
      const auto digits = param_name.substr(1);
      const auto end = digits.data() + digits.size();
      if ((not digits.empty()) and (std::from_chars(digits.data(), end, index).ptr IS end) and (index >= 0) and
          (uint32_t(index) < n.TableCount)) {
         Result.TableIndex = index;
         return ERR::Okay;
      }
   }
   return ERR::Search;
}


// The canonical path of a node: its label, the root's type name, or its parent's path followed by its type name.
// An index is added when the type name matches more than one sibling.

std::string program::node_path(uint16_t Index) const {
   const auto &meta = Meta[Index];
   if (not meta.Label.empty()) return meta.Label;
   if (meta.Parent IS NO_NODE) return type_name(Index);

   const auto name = type_name(Index);
   const auto &parent = Nodes[meta.Parent];
   int position = 0, matches = 0;
   for (size_t i = 0; i < parent.ChildCount; i++) {
      if (not type_matches(parent.Children[i], name)) continue;
      if (parent.Children[i] IS Index) position = matches;
      matches++;
   }

   auto result = node_path(meta.Parent) + '.' + name;
   if (matches > 1) result += '[' + std::to_string(position) + ']';
   return result;
}


std::string program::param_path(const param_ref &Ref) const {
   auto result = node_path(Ref.Node) + '.';
   if (Ref.TableIndex >= 0) result += 'v' + std::to_string(Ref.TableIndex);
   else result += spec(Ref.Node).Params[Ref.Param].Name;
   return result;
}


// Lists the canonical path of every parameter, in node order.

std::string program::list_paths() const {
   std::string result;
   for (uint16_t i = 0; i < Nodes.size(); i++) {
      const auto &n = Nodes[i];
      for (size_t p = 0; p < spec(i).Params.size(); p++) {
         if (not result.empty()) result += ',';
         result += param_path({ .Node = i, .Param = uint8_t(p) });
      }
      for (uint32_t t = 0; t < n.TableCount; t++) {
         if (not result.empty()) result += ',';
         result += param_path({ .Node = i, .TableIndex = int32_t(t) });
      }
   }
   return result;
}


const param_spec * program::ref_spec(const param_ref &Ref) const {
   if (Ref.TableIndex >= 0) return nullptr;
   return &spec(Ref.Node).Params[Ref.Param];
}


double program::get_value(const param_ref &Ref) const {
   if (Ref.TableIndex >= 0) return Table[Nodes[Ref.Node].TableOffset + Ref.TableIndex];
   return Nodes[Ref.Node].Params[Ref.Param];
}


std::string program::format_value(const param_ref &Ref) const {
   std::string result;
   if (const auto spec = ref_spec(Ref)) format_param_value(result, *spec, get_value(Ref));
   else append_number(result, get_value(Ref));
   return result;
}


// Parses and assigns a scalar value.  Table values must lie in [0, 1].

ERR program::set_value(const param_ref &Ref, std::string_view Text) {
   double value;
   if (Ref.TableIndex >= 0) {
      static constexpr param_spec TABLE_VALUE = { "v", param_kind::NUMBER, 0, 0, 1 };
      if (auto error = parse_param_value(TABLE_VALUE, Text, value); error != ERR::Okay) return error;
      const auto &n = Nodes[Ref.Node];
      auto &coordinate = Table[n.TableOffset + Ref.TableIndex];
      const auto previous = std::exchange(coordinate, value);
      if ((n.Op IS curve_op::BEZIER) and (not valid_bezier(std::span(Table).subspan(n.TableOffset, n.TableCount)))) {
         coordinate = previous;
         return ERR::InvalidValue;
      }
   }
   else {
      if (auto error = parse_param_value(*ref_spec(Ref), Text, value); error != ERR::Okay) return error;
      Nodes[Ref.Node].Params[Ref.Param] = value;
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Recursive descent parser.  The grammar is:
//
//   expr     := [ label ":" ] ( name "(" [ args ] ")" | preset )
//   args     := arg { "," arg }
//   arg      := name "=" value | value
//   value    := expr | number | true | false | enum-token
//
// Positional arguments precede named arguments.  A positional curve expression fills the next free child slot and
// a positional scalar fills the next parameter in declaration order.  A bare identifier is read as a preset if the
// node has a free child slot and the identifier names a preset, otherwise as a scalar.

class parser {
   enum class token { END, IDENT, NUMBER, LPAREN, RPAREN, COMMA, EQUALS, COLON, INVALID };

   std::string_view Text;
   size_t Pos = 0;
   program &Out;

   struct lexeme {
      token Type = token::END;
      std::string_view Text;
      size_t Start = 0;
   };

   static bool is_space(char C) { return (C IS ' ') or (C IS '\t') or (C IS '\r') or (C IS '\n'); }
   static bool is_alpha(char C) { return ((C >= 'a') and (C <= 'z')) or ((C >= 'A') and (C <= 'Z')) or (C IS '_'); }
   static bool is_digit(char C) { return (C >= '0') and (C <= '9'); }

   lexeme scan(size_t &Position) const {
      while ((Position < Text.size()) and is_space(Text[Position])) Position++;
      lexeme result { .Start = Position };
      if (Position >= Text.size()) return result;

      const char c = Text[Position];
      auto single = [&](token Type) {
         result.Type = Type;
         result.Text = Text.substr(Position++, 1);
         return result;
      };

      switch (c) {
         case '(': return single(token::LPAREN);
         case ')': return single(token::RPAREN);
         case ',': return single(token::COMMA);
         case '=': return single(token::EQUALS);
         case ':': return single(token::COLON);
         default: break;
      }

      const size_t start = Position;
      if (is_alpha(c)) {
         while ((Position < Text.size()) and (is_alpha(Text[Position]) or is_digit(Text[Position]) or
            (Text[Position] IS '-'))) Position++;
         result.Type = token::IDENT;
      }
      else if (is_digit(c) or (c IS '.') or (c IS '+') or (c IS '-')) {
         Position++;
         while (Position < Text.size()) {
            const char n = Text[Position];
            const char prev = Text[Position - 1];
            if (is_alpha(n) or is_digit(n) or (n IS '.') or (((n IS '+') or (n IS '-')) and
                ((prev IS 'e') or (prev IS 'E')))) Position++;
            else break;
         }
         result.Type = token::NUMBER;
      }
      else {
         Position++;
         result.Type = token::INVALID;
      }
      result.Text = Text.substr(start, Position - start);
      return result;
   }

   lexeme peek(size_t Ahead = 0) const {
      size_t position = Pos;
      lexeme result = scan(position);
      while (Ahead-- > 0) result = scan(position);
      return result;
   }

   lexeme next() { return scan(Pos); }

   ERR fail(ERR Error, std::string_view Reason, size_t Position) {
      if (Message) {
         *Message = std::string(Reason) + " at offset " + std::to_string(Position);
      }
      return Error;
   }

   ERR new_node(curve_op Op, uint16_t &Index, size_t Position) {
      if (Out.Nodes.size() >= MAX_NODES) return fail(ERR::ArrayFull, "Too many curve nodes", Position);
      Index = uint16_t(Out.Nodes.size());
      Out.Nodes.push_back(program::make_node(Op));
      Out.Meta.emplace_back();
      return ERR::Okay;
   }

   void attach(uint16_t Parent, size_t Slot, uint16_t Child) {
      auto &n = Out.Nodes[Parent];
      n.Children[Slot] = Child;
      n.ChildCount = uint8_t(std::max(size_t(n.ChildCount), Slot + 1));
      Out.Meta[Child].Parent = Parent;
      Out.Meta[Child].ParentSlot = uint8_t(Slot);
   }

   ERR parse_scalar(uint16_t Index, size_t Param, const lexeme &Value) {
      double value;
      const auto &param = Out.spec(Index).Params[Param];
      if ((Value.Type != token::NUMBER) and (Value.Type != token::IDENT)) {
         return fail(ERR::Syntax, "Expected a value", Value.Start);
      }
      if (auto error = parse_param_value(param, Value.Text, value); error != ERR::Okay) {
         return fail(error, "Invalid value for '" + std::string(param.Name) + "'", Value.Start);
      }
      Out.Nodes[Index].Params[Param] = value;
      return ERR::Okay;
   }

   ERR parse_table_value(uint16_t Index, const lexeme &Value) {
      auto &n = Out.Nodes[Index];
      if (Value.Type != token::NUMBER) {
         if ((Value.Type IS token::IDENT) and is_non_finite_name(Value.Text)) {
            return fail(ERR::InvalidValue, "Non-finite table value", Value.Start);
         }
         return fail(ERR::Syntax, "Expected a table value", Value.Start);
      }
      if (n.TableCount >= MAX_TABLE) return fail(ERR::ArrayFull, "Too many table values", Value.Start);
      double value;
      if (auto error = parse_number(Value.Text, value); error != ERR::Okay) {
         if ((Value.Text.size() > 1) and is_non_finite_name(Value.Text.substr(1))) error = ERR::InvalidValue;
         return fail(error, "Invalid table value", Value.Start);
      }
      if ((value < 0.0) or (value > 1.0)) return fail(ERR::OutOfRange, "Table values must lie in [0, 1]", Value.Start);
      if (not n.TableCount) n.TableOffset = uint32_t(Out.Table.size());
      Out.Table.push_back(value);
      n.TableCount++;
      return ERR::Okay;
   }

   ERR parse_arguments(uint16_t Index, size_t Depth) {
      const auto &info = Out.spec(Index);
      std::bitset<MAX_PARAMS> params_set;
      std::bitset<MAX_CHILDREN> children_set;
      size_t next_param = 0, next_child = 0;
      bool named = false;

      const bool empty = peek().Type IS token::RPAREN;
      if (empty) next();

      while (not empty) {
         const auto first = peek();
         if ((first.Type IS token::IDENT) and (peek(1).Type IS token::EQUALS)) {
            named = true;
            next();
            next();
            if (const auto param = find_param(info, first.Text); param >= 0) {
               if (params_set[param]) return fail(ERR::Syntax, "Repeated parameter", first.Start);
               params_set[param] = true;
               if (auto error = parse_scalar(Index, size_t(param), next()); error != ERR::Okay) return error;
            }
            else if (const auto slot = find_slot(info, first.Text); slot >= 0) {
               if (children_set[slot]) return fail(ERR::Syntax, "Repeated child curve", first.Start);
               children_set[slot] = true;
               uint16_t child;
               if (auto error = parse_expr(child, Depth + 1); error != ERR::Okay) return error;
               attach(Index, size_t(slot), child);
            }
            else return fail(ERR::Syntax, "Unknown parameter '" + std::string(first.Text) + "'", first.Start);
         }
         else if (named) return fail(ERR::Syntax, "Positional argument after a named argument", first.Start);
         else if ((info.Op IS curve_op::TABLE) or (info.Op IS curve_op::BEZIER)) {
            if (auto error = parse_table_value(Index, next()); error != ERR::Okay) return error;
         }
         else {
            const auto after = peek(1).Type;
            const bool free_child = next_child < info.Slots.size();
            const bool curve = (first.Type IS token::IDENT) and ((after IS token::LPAREN) or
               (after IS token::COLON) or (free_child and find_preset(first.Text)));
            if (curve) {
               if (not free_child) return fail(ERR::Syntax, "Too many child curves", first.Start);
               uint16_t child;
               if (auto error = parse_expr(child, Depth + 1); error != ERR::Okay) return error;
               children_set[next_child] = true;
               attach(Index, next_child++, child);
            }
            else {
               if (next_param >= info.Params.size()) return fail(ERR::Syntax, "Too many arguments", first.Start);
               params_set[next_param] = true;
               if (auto error = parse_scalar(Index, next_param++, next()); error != ERR::Okay) return error;
            }
         }

         const auto separator = next();
         if (separator.Type IS token::RPAREN) break;
         if (separator.Type != token::COMMA) return fail(ERR::Syntax, "Expected ',' or ')'", separator.Start);
      }

      if ((Out.Nodes[Index].Op IS curve_op::TABLE) and (Out.Nodes[Index].TableCount < 2)) {
         return fail(ERR::Syntax, "Table() requires at least two values", Pos);
      }
      if (info.Op IS curve_op::BEZIER) {
         const auto &n = Out.Nodes[Index];
         if (not valid_bezier(std::span(Out.Table).subspan(n.TableOffset, n.TableCount))) {
            return fail(ERR::InvalidValue, "Bezier() requires four handle coordinates or ordered cubic segments", Pos);
         }
      }

      // Unconnected child slots default to the identity curve.

      size_t required = info.Slots.size();
      if (info.Variadic) {
         required = info.MinChildren;
         for (size_t i = 0; i < info.Slots.size(); i++) if (children_set[i]) required = std::max(required, i + 1);
      }
      for (size_t slot = 0; slot < required; slot++) {
         if (Out.Nodes[Index].Children[slot] != NO_NODE) continue; // new_node() invalidates references
         if (Depth IS MAX_DEPTH) return fail(ERR::ArrayFull, "Curve nesting is too deep", Pos);
         uint16_t child;
         if (auto error = new_node(curve_op::LINEAR, child, Pos); error != ERR::Okay) return error;
         attach(Index, slot, child);
      }
      return ERR::Okay;
   }

public:
   std::string *Message = nullptr;

   parser(std::string_view pText, program &pOut) : Text(pText), Out(pOut) {}

   ERR parse_expr(uint16_t &Index, size_t Depth) {
      auto name = next();
      if (Depth > MAX_DEPTH) return fail(ERR::ArrayFull, "Curve nesting is too deep", name.Start);
      if (name.Type != token::IDENT) {
         if ((name.Type IS token::NUMBER) and (name.Text.size() > 1) and is_non_finite_name(name.Text.substr(1))) {
            return fail(ERR::InvalidValue, "Non-finite value", name.Start);
         }
         return fail(ERR::Syntax, "Expected a curve", name.Start);
      }

      std::string_view label;
      if (peek().Type IS token::COLON) {
         label = name.Text;
         if (is_function_name(label)) return fail(ERR::InvalidValue, "Labels cannot be function names", name.Start);
         if (Out.find_label(label) != NO_NODE) return fail(ERR::InvalidValue, "Duplicate label", name.Start);
         next();
         name = next();
         if (name.Type != token::IDENT) return fail(ERR::Syntax, "Expected a curve after the label", name.Start);
      }

      if (peek().Type IS token::LPAREN) {
         next();
         const node_spec *info = nullptr;
         const math_shorthand *shorthand = nullptr;
         for (const auto &spec : glNodeSpecs) {
            for (auto alias : spec.Aliases) {
               if (name_equals(alias, name.Text)) info = &spec;
            }
         }
         if (not info) {
            for (const auto &entry : glMathShorthands) if (name_equals(entry.Name, name.Text)) shorthand = &entry;
            if (shorthand) info = &node_info(curve_op::MATH);
         }
         if (not info) return fail(ERR::Syntax, "Unknown curve function '" + std::string(name.Text) + "'", name.Start);

         if (auto error = new_node(info->Op, Index, name.Start); error != ERR::Okay) return error;
         if (shorthand) Out.Nodes[Index].Params[idx::MATH_OPERATION] = double(shorthand->Operation);
         if (not label.empty()) Out.Meta[Index].Label = label;
         return parse_arguments(Index, Depth);
      }

      if (is_non_finite_name(name.Text)) return fail(ERR::InvalidValue, "Non-finite value", name.Start);
      const auto preset = find_preset(name.Text);
      if (not preset) return fail(ERR::Syntax, "Unknown curve preset '" + std::string(name.Text) + "'", name.Start);

      parser expansion(preset->Expression, Out);
      expansion.Message = Message;
      if (auto error = expansion.parse_expr(Index, Depth); error != ERR::Okay) return error;
      if (not label.empty()) Out.Meta[Index].Label = label;
      return ERR::Okay;
   }

   ERR parse() {
      if (Text.size() > MAX_CANONICAL_EXPRESSION_BYTES) return fail(ERR::ArrayFull, "Expression is too long", 0);
      Out.Nodes.clear();
      Out.Meta.clear();
      Out.Table.clear();
      Out.MapCount = 0;
      uint16_t root;
      if (auto error = parse_expr(root, 0); error != ERR::Okay) return error;
      const auto trailing = next();
      if (trailing.Type != token::END) return fail(ERR::Syntax, "Unexpected text after the curve", trailing.Start);
      // Canonical output can include expanded children, longer parameter names and additional whitespace.
      if ((Text.size() > MAX_EXPRESSION_BYTES) and (Out.format() != Text)) {
         return fail(ERR::ArrayFull, "Expression is too long", 0);
      }
      Out.bake();
      return ERR::Okay;
   }
};

// Parses an expression into Output, which is left unchanged on failure.  An empty expression is the identity curve.
// Message, if provided, receives a description of any error.

ERR parse(std::string_view Expression, program &Output, std::string *Message)
{
   const auto first = Expression.find_first_not_of(" \t\r\n");
   if (first IS std::string_view::npos) {
      if (Expression.size() > MAX_EXPRESSION_BYTES) return ERR::ArrayFull;
      Output.reset();
      return ERR::Okay;
   }

   program result;
   parser state(Expression, result);
   state.Message = Message;
   if (auto error = state.parse(); error != ERR::Okay) return error;
   Output = std::move(result);
   return ERR::Okay;
}

} // namespace filter_curve
