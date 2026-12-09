/*********************************************************************************************************************

Unit tests for FilterCurve: the generators and operations, the lookup table, the expression parser and formatter,
parameter paths, and the integration of curves with the filter pipeline through a test effect that reads a curve
slot.  Included by classes/filter_curve.cpp and run through MODTest() with the option "filter:curve".

*********************************************************************************************************************/

#include <functional>
#include <utility>
#include <vector>

#include "unit_filter_scene.h"
#include "unit_filter_check.h"

namespace curve_tests {

using lookup_tests::SIZE;
using lookup_tests::lookup_scene;

bool near(double A, double B, double Tolerance = 1e-9)
{
   return std::abs(A - B) <= Tolerance;
}

// Parses Expression, which must be valid.

bool compile(kt::Log &Log, std::string_view Expression, fcurve::program &Program)
{
   std::string message;
   if (auto error = fcurve::parse(Expression, Program, &message); error != ERR::Okay) {
      Log.error("Failed to parse '%.*s': %s", int(Expression.size()), Expression.data(), message.c_str());
      return false;
   }
   return true;
}

// Checks Program against Expected at each of the given inputs.

bool check_points(kt::Log &Log, std::string_view Expression, std::initializer_list<std::pair<double, double>> Points,
   double Tolerance = 1e-9)
{
   fcurve::program program;
   if (not compile(Log, Expression, program)) return false;
   for (const auto &[t, expected] : Points) {
      const double value = program.evaluate(t);
      CHECK(near(value, expected, Tolerance), "%.*s at %g gave %.12g, expected %.12g", int(Expression.size()),
         Expression.data(), t, value, expected);
   }
   return true;
}

//********************************************************************************************************************
// Generator values at boundary and interior points.

bool test_bezier(kt::Log &Log)
{
   if (not check_points(Log, "Bezier(0, 0, 1, 0)", { { 0, 0 }, { 0.5, 0.125 }, { 1, 1 } })) return false;
   if (not check_points(Log, "ThreePoint(0.5, 1, 0, 0)", { { 0, 0 }, { 0.25, 0.625 }, { 0.5, 1 }, { 1, 0 } })) {
      return false;
   }
   if (not check_points(Log, "Bezier(0,0,0,0,0.5,1,0.5,1,0.5,1,1,0,1,0)",
       { { 0.25, 0.5 }, { 0.5, 1 }, { 0.75, 0.5 } })) return false;
   if (not check_points(Log, "Bezier(0.25,0,0.25,0,0.75,1,0.75,1,continuation=mirror)",
       { { 0, 0.5 }, { 0.25, 0 }, { 0.75, 1 }, { 1, 0.5 } })) return false;
   if (not check_points(Log, "Bezier(0.25,0,0.25,0,0.75,1,0.75,1,continuation=repeat)",
       { { 0.125, 0.75 }, { 0.25, 0 }, { 0.875, 0.25 } })) return false;

   fcurve::program curve;
   CHECK(fcurve::parse("Bezier(0.25, 0, 0, 0, 1, 1, 1, 1)", curve) IS ERR::InvalidValue,
      "Handles before the segment must be rejected");
   CHECK(fcurve::parse("Bezier(0, 0, 0)", curve) IS ERR::InvalidValue, "Incomplete curves must be rejected");
   if (not compile(Log, "Bezier(0.25,0,0.25,0,0.75,1,0.75,1)", curve)) return false;
   fcurve::param_ref ref;
   CHECK(curve.resolve("v0", ref) IS ERR::Okay, "The first anchor must be addressable");
   CHECK(curve.set_value(ref, "0.5") IS ERR::InvalidValue, "An edit cannot leave handles outside the segment");
   CHECK(curve.get_value(ref) IS 0.25, "A rejected edit must preserve the previous anchor");
   return true;
}

bool test_generators(kt::Log &Log)
{
   constexpr double QUARTER_POW = 0.9576032806985737; // 0.5^(1/16), Gamma(gamma=1)

   if (not check_points(Log, "Linear()", { { 0, 0 }, { 0.25, 0.25 }, { 0.5, 0.5 }, { 1, 1 } })) return false;
   if (not check_points(Log, "Linear(start=0.25, end=0.75)", { { 0, 0 }, { 0.25, 0 }, { 0.5, 0.5 }, { 1, 1 } })) {
      return false;
   }
   if (not check_points(Log, "Linear(minimum=0.2, maximum=0.6)", { { 0, 0.2 }, { 0.5, 0.4 }, { 1, 0.6 } })) {
      return false;
   }
   if (not check_points(Log, "Linear(invert=true)", { { 0, 1 }, { 0.25, 0.75 }, { 1, 0 } })) return false;
   if (not check_points(Log, "Bias()", { { 0, 0 }, { 0.3, 0.3 }, { 1, 1 } })) return false;
   if (not check_points(Log, "Gain()", { { 0, 0 }, { 0.3, 0.3 }, { 0.5, 0.5 }, { 1, 1 } })) return false;
   if (not check_points(Log, "Gain(gain=0.7)", { { 0, 0 }, { 0.5, 0.5 }, { 1, 1 } })) return false;
   if (not check_points(Log, "Gamma()", { { 0, 0 }, { 0.3, 0.3 }, { 1, 1 } })) return false;
   if (not check_points(Log, "Gamma(gamma=1)", { { 0, 0 }, { 0.5, QUARTER_POW }, { 1, 1 } })) return false;
   if (not check_points(Log, "Step()", { { 0, 0 }, { 0.49, 0 }, { 0.51, 1 }, { 1, 1 } })) return false;
   if (not check_points(Log, "Step(invert=true)", { { 0.25, 1 }, { 0.75, 0 } })) return false;
   if (not check_points(Log, "Ease(type=in)", { { 0, 0 }, { 0.5, 0.25 }, { 1, 1 } })) return false;
   if (not check_points(Log, "Ease(type=cosine)", { { 0, 0 }, { 0.5, 0.5 }, { 1, 1 } })) return false;
   if (not check_points(Log, "Gaussian()", { { 0.5, 1 } })) return false;
   if (not check_points(Log, "Table(0, 1, 0)", { { 0, 0 }, { 0.25, 0.5 }, { 0.5, 1 }, { 1, 0 } })) return false;
   if (not check_points(Log, "Table(0.2, 0.8, discrete=true)", { { 0.1, 0.2 }, { 0.9, 0.8 }, { 1, 0.8 } })) {
      return false;
   }

   // Bias and Gamma bow upwards for positive values, and Gain steepens the middle.

   fcurve::program up, down, steep;
   if ((not compile(Log, "Bias(bias=0.5)", up)) or (not compile(Log, "Bias(bias=-0.5)", down))) return false;
   CHECK(up.evaluate(0.5) > 0.5, "Bias(bias=0.5) must bow upwards, gave %g", up.evaluate(0.5));
   CHECK(down.evaluate(0.5) < 0.5, "Bias(bias=-0.5) must bow downwards, gave %g", down.evaluate(0.5));
   if (not compile(Log, "Gain(gain=0.5)", steep)) return false;
   CHECK(steep.evaluate(0.25) < 0.25, "Gain(gain=0.5) must flatten the lower half, gave %g", steep.evaluate(0.25));
   CHECK(steep.evaluate(0.75) > 0.75, "Gain(gain=0.5) must steepen the upper half, gave %g", steep.evaluate(0.75));

   // The circular arc at sector 1 is a quarter circle through (0, 0) and (1, 1); sector 0 is a straight line.

   if (not check_points(Log, "CircularArc(sector=0)", { { 0, 0 }, { 0.3, 0.3 }, { 1, 1 } }, 1e-6)) return false;
   if (not check_points(Log, "CircularArc(sector=1)", { { 0, 0 }, { 0.5, std::sqrt(0.75) }, { 1, 1 } }, 1e-6)) {
      return false;
   }

   // Stairs: four steps reach 1 at the end and rise monotonically.

   fcurve::program stairs;
   if (not compile(Log, "Stairs()", stairs)) return false;
   CHECK(near(stairs.evaluate(1.0), 1.0), "Stairs() must end at 1, gave %g", stairs.evaluate(1.0));
   double previous = -1.0;
   int levels = 0;
   for (int i = 0; i <= 400; i++) {
      const double v = stairs.evaluate(i / 400.0);
      CHECK(v >= previous - 1e-12, "Stairs() must not decrease at %g", i / 400.0);
      if (v > previous + 1e-9) levels++;
      previous = v;
   }
   CHECK((levels >= 4) and (levels <= 5), "Stairs() must have 4 risers, found %d levels", levels);

   // Impulse peaks at its position and falls to the minimum at the edges.

   fcurve::program impulse;
   if (not compile(Log, "Impulse()", impulse)) return false;
   CHECK(near(impulse.evaluate(0.5), 1.0, 1e-6), "Impulse() must peak at 0.5, gave %g", impulse.evaluate(0.5));
   CHECK(near(impulse.evaluate(0.0), 0.0, 1e-6), "Impulse() must be 0 at 0, gave %g", impulse.evaluate(0.0));
   CHECK(near(impulse.evaluate(1.0), 0.0, 1e-6), "Impulse() must be 0 at 1, gave %g", impulse.evaluate(1.0));

   // Wave: a sine of 1 cycle starts at its midpoint and peaks a quarter of the way in.

   fcurve::program wave;
   if (not compile(Log, "Wave(frequency=0.01)", wave)) return false;
   double lo = 1.0, hi = 0.0;
   for (int i = 0; i <= 1000; i++) {
      const double v = wave.evaluate(i / 1000.0);
      lo = std::min(lo, v);
      hi = std::max(hi, v);
   }
   CHECK((lo < 0.01) and (hi > 0.99), "Wave(frequency=0.01) must span the output range, got %g to %g", lo, hi);
   return true;
}

//********************************************************************************************************************
// Operations, including nested chains.

bool test_operations(kt::Log &Log)
{
   if (not check_points(Log, "Invert()", { { 0, 1 }, { 0.25, 0.75 }, { 1, 0 } })) return false;
   if (not check_points(Log, "Invert(Ease(type=in))", { { 0.5, 0.75 } })) return false;
   if (not check_points(Log, "Repeat(repeat=2)", { { 0.25, 0.5 }, { 0.5, 1 }, { 0.75, 0.5 }, { 1, 1 } })) {
      return false;
   }
   if (not check_points(Log, "Repeat(repeat=2, mirror=true)", { { 0.25, 0.5 }, { 0.5, 1 }, { 0.75, 0.5 },
      { 1, 0 } })) return false;
   if (not check_points(Log, "Phase(phase=0.25)", { { 0, 0.25 }, { 0.5, 0.75 }, { 0.8, 0.05 } })) return false;
   if (not check_points(Log, "Fade(Step(), percentage=1)", { { 0.25, 0.25 }, { 0.75, 0.75 } })) return false;
   if (not check_points(Log, "Fade(Step(), fadefrom=0.5, fadeto=0.5, percentage=0.5)", { { 0.25, 0.25 },
      { 0.75, 0.75 } })) return false;
   if (not check_points(Log, "Blend(Linear(), Invert(), percentage=0.25)", { { 0, 0.25 }, { 1, 0.75 } })) {
      return false;
   }
   if (not check_points(Log, "Min(Linear(), Invert())", { { 0.25, 0.25 }, { 0.75, 0.25 } })) return false;
   if (not check_points(Log, "Max(Linear(), Invert())", { { 0.25, 0.75 }, { 0.75, 0.75 } })) return false;
   if (not check_points(Log, "Add(Linear(), Linear())", { { 0.25, 0.5 }, { 0.75, 1 } })) return false;
   if (not check_points(Log, "Sub(Linear(), Invert())", { { 0.25, 0 }, { 0.75, 0.5 } })) return false;
   if (not check_points(Log, "Mul(Linear(), Linear())", { { 0.5, 0.25 } })) return false;
   if (not check_points(Log, "Math(Linear(), Invert(), operation=difference)", { { 0.25, 0.5 } })) return false;
   if (not check_points(Log, "Math(Linear(), Invert(), operation=average)", { { 0.1, 0.5 } })) return false;
   if (not check_points(Log, "Math(Linear(), Linear(minimum=0.5, maximum=0.5), operation=divide)", { { 0.25, 0.5 },
      { 0.75, 1 } })) return false;
   if (not check_points(Log, "Math(Linear(), Linear(maximum=0), operation=divide)", { { 0.5, 1 }, { 0, 0 } })) {
      return false; // Division by zero is finite and clamped
   }
   if (not check_points(Log, "RemapAmplitude(Linear(), Ease(type=in))", { { 0.5, 0.25 } })) return false;
   if (not check_points(Log, "Switch(Linear(), Invert(), Step(), selector=2)", { { 0.25, 0.75 } })) return false;
   if (not check_points(Log, "Switch(Linear(), Invert(), selector=12)", { { 0.25, 0.75 } })) return false;

   // Depth-4 nested chains stay within the output range.

   for (auto expression : { "Invert(Switch(Blend(Wave(), Impulse()), Impulse()))",
         "RemapAmplitude(Wave(), Stairs())", "Min(Repeat(Phase(Noise(), phase=0.3), repeat=3), Bias(bias=0.4))" }) {
      fcurve::program program;
      if (not compile(Log, expression, program)) return false;
      for (int i = 0; i <= 200; i++) {
         const double v = program.evaluate(i / 200.0);
         CHECK(std::isfinite(v) and (v >= 0.0) and (v <= 1.0), "%s gave %g at %g", expression, v, i / 200.0);
      }
   }
   return true;
}

//********************************************************************************************************************
// Every parameter of every node at its limits must give finite output in [0, 1], including degenerate windows and
// zero widths.

bool test_extremes(kt::Log &Log)
{
   for (size_t op = 0; op < size_t(fcurve::curve_op::END); op++) {
      const auto &info = fcurve::node_info(fcurve::curve_op(op));
      for (size_t p = 0; p < info.Params.size(); p++) {
         for (double limit : { info.Params[p].Min, info.Params[p].Max }) {
            fcurve::program program;
            const bool table = fcurve::curve_op(op) IS fcurve::curve_op::TABLE;
            if (not compile(Log, table ? std::string("Table(0, 1)") : std::format("{}()", info.Name), program)) {
               return false;
            }
            program.Nodes[0].Params[p] = limit;
            for (int i = 0; i <= 64; i++) {
               const double v = program.evaluate(i / 64.0);
               CHECK(std::isfinite(v) and (v >= 0.0) and (v <= 1.0), "%s(%s=%g) gave %g at %g", info.Name,
                  info.Params[p].Name, limit, v, i / 64.0);
            }
         }
      }
   }

   for (auto expression : { "Linear(start=0.6, end=0.4)", "Linear(start=0.5, end=0.5)", "Bias(bias=1)",
         "Bias(bias=-1)", "Gain(gain=1)", "Gain(gain=-1)", "Gamma(gamma=1)", "Gamma(gamma=-1)",
         "Step(smooth=0)", "Step(smooth=1, shape=1)", "Stairs(steps=1)", "Stairs(steps=100, smooth=1)",
         "Impulse(width=0)", "Impulse(width=1, plateau=1)", "Impulse(balance=0)", "Impulse(balance=1)",
         "Gaussian(width=0)", "Wave(frequency=1, fvariance=1, avariance=1)", "Wave(frequency=0.0001)",
         "Noise(scale=10, details=1, roughness=1, amplitude=1)", "Noise(scale=0.01, details=0)",
         "CircularArc(sector=1, start=0.5, end=0.5)", "Repeat(repeat=100, mirror=true)" }) {
      fcurve::program program;
      if (not compile(Log, expression, program)) return false;
      for (int i = 0; i <= 256; i++) {
         const double v = program.evaluate(i / 256.0);
         CHECK(std::isfinite(v) and (v >= 0.0) and (v <= 1.0), "%s gave %g at %g", expression, v, i / 256.0);
      }
      // Inputs outside the range are clamped.
      for (double t : { -1.0, 2.0, std::numeric_limits<double>::quiet_NaN(),
            std::numeric_limits<double>::infinity() }) {
         const double v = program.evaluate(t);
         CHECK(std::isfinite(v) and (v >= 0.0) and (v <= 1.0), "%s gave %g at %g", expression, v, t);
      }
   }
   return true;
}

//********************************************************************************************************************
// The lookup table is used for smooth curves, where it must be accurate to 1e-3, and is bypassed for hard edges and
// high frequencies.

bool test_lut(kt::Log &Log)
{
   for (auto expression : { "Linear()", "smooth", "Bias(bias=0.6)", "Gain(gain=-0.4)", "Gamma(gamma=-0.3)",
         "Wave(frequency=0.05)", "Impulse(width=0.3, smooth=true)", "Gaussian(width=0.5)", "Step(smooth=0.2)",
         "Noise()", "Ease(type=cubic-in-out)", "Table(0, 0.4, 1)" }) {
      fcurve::program program;
      if (not compile(Log, expression, program)) return false;
      CHECK(program.LUTEligible, "%s must use the lookup table", expression);
      double error = 0.0;
      for (int i = 0; i <= 10007; i++) {
         const double t = i / 10007.0;
         error = std::max(error, std::abs(program.evaluate_static(t) - program.evaluate(t)));
      }
      CHECK(error < 1e-3, "%s lookup table error %g exceeds 1e-3", expression, error);
   }

   for (auto expression : { "Step()", "Stairs()", "Ease(type=circle-in-out)", "Wave(wave=square)", "Wave(wave=saw)",
         "Wave(frequency=1)", "Repeat(repeat=50)", "Table(0, 1, discrete=true)" }) {
      fcurve::program program;
      if (not compile(Log, expression, program)) return false;
      CHECK(not program.LUTEligible, "%s must bypass the lookup table", expression);
      for (double t : { 0.0, 0.123, 0.4999, 0.5001, 0.77, 1.0 }) {
         CHECK(program.evaluate_static(t) IS program.evaluate(t), "%s must be evaluated directly at %g", expression,
            t);
      }
   }

   for (const auto &[expression, peak] : {
         std::pair { "Impulse(position=0.0039215686274509665, width=0.000006)", 128.0 / 255.0 },
         std::pair { "Phase(Gaussian(width=0.0001), phase=0.0002)", 0.4998 },
         std::pair { "Repeat(Impulse(width=0.005), repeat=4)", 0.125 },
         std::pair { "RemapAmplitude(Linear(start=0.5,end=0.5001), Impulse())", 0.50005 } }) {
      fcurve::program program;
      if (not compile(Log, expression, program)) return false;
      CHECK(not program.LUTEligible, "%s must bypass the lookup table", expression);
      CHECK(near(program.evaluate_static(peak), 1.0), "%s must retain its peak at %g", expression, peak);
   }
   return true;
}

//********************************************************************************************************************
// Noise is deterministic, varies by seed, and matches at its ends when periodic.

bool test_noise(kt::Log &Log)
{
   fcurve::program a, b, c, open;
   if ((not compile(Log, "Noise(variation=7)", a)) or (not compile(Log, "Noise(variation=7)", b)) or
       (not compile(Log, "Noise(variation=8)", c)) or (not compile(Log, "Noise(periodic=false)", open))) {
      return false;
   }

   bool differs = false;
   for (int i = 0; i <= 100; i++) {
      const double t = i / 100.0;
      CHECK(a.evaluate(t) IS b.evaluate(t), "Noise must be deterministic at %g", t);
      if (std::abs(a.evaluate(t) - c.evaluate(t)) > 1e-3) differs = true;
   }
   CHECK(differs, "Noise variations 7 and 8 must differ");
   CHECK(near(a.evaluate(0.0), a.evaluate(1.0), 1e-9), "Periodic noise must match at 0 and 1: %g, %g",
      a.evaluate(0.0), a.evaluate(1.0));
   const double h = 1e-5;
   const double slope0 = (a.evaluate(h) - a.evaluate(0.0)) / h, slope1 = (a.evaluate(1.0) - a.evaluate(1.0 - h)) / h;
   CHECK(near(slope0, slope1, 0.05 * std::max(1.0, std::abs(slope0))), "Periodic noise slopes differ: %g, %g",
      slope0, slope1);
   return true;
}

//********************************************************************************************************************
// Parser acceptance, errors and the canonical form.

bool test_parser(kt::Log &Log)
{
   const std::pair<CSTRING, CSTRING> canonical[] = {
      { "", "Linear()" },
      { "linear", "Linear()" },
      { "  wave ( FREQUENCY = 0.5 , Wave = Triangle ) ", "Wave(wave=triangle, frequency=0.5)" },
      { "WaveCurve(0, 0.5)", "Wave(frequency=0.5)" },
      { "smooth", "Ease(type=in-out)" },
      { "circle_in_out", "Ease(type=circle-in-out)" },
      { "CircleInOut", "Ease(type=circle-in-out)" },
      { "flat", "Linear(minimum=1)" },
      { "rings:Wave(frequency=0.05)", "rings:Wave()" },
      { "Min(rings:Wave(frequency=0.02), falloff:Bias(bias=0.4))",
        "Min(rings:Wave(frequency=0.02), falloff:Bias(bias=0.4))" },
      { "Math(Linear(), smooth, operation=max)", "Max(Linear(), Ease(type=in-out))" },
      { "Invert()", "Invert(Linear())" },
      { "Repeat(count=3)", "Repeat(Linear(), repeat=3)" },
      { "Stairs(steps=2.6)", "Stairs(steps=3)" }, // Integers are rounded
      { "Table(0, 0.5, 1)", "Table(0, 0.5, 1)" },
      { "Switch(Linear(), Invert(), selector=2)", "Switch(Linear(), Invert(Linear()), selector=2)" }
   };

   for (const auto &[input, expected] : canonical) {
      fcurve::program program;
      if (not compile(Log, input, program)) return false;
      const auto formatted = program.format();
      CHECK(formatted IS expected, "'%s' formatted as '%s', expected '%s'", input, formatted.c_str(), expected);

      // The canonical form is stable.
      fcurve::program again;
      if (not compile(Log, formatted, again)) return false;
      CHECK(again.format() IS formatted, "'%s' is not stable, reformatted as '%s'", formatted.c_str(),
         again.format().c_str());
   }

   auto nested = [](size_t Count, std::string_view Leaf) {
      std::string expression;
      for (size_t i = 0; i < Count; i++) expression += "Invert(";
      expression += Leaf;
      expression.append(Count, ')');
      return expression;
   };

   std::string table = "Table(0";
   for (size_t i = 1; i < fcurve::MAX_TABLE; i++) table += ",0";
   table += ')';
   const auto long_expression = "Switch(" + table + ',' + table + ',' + table + ',' + table + ',' + table + ',' +
      table + ')';

   for (const auto &expression : { long_expression, nested(fcurve::MAX_DEPTH, ""),
         nested(fcurve::MAX_DEPTH, "flat") }) {
      fcurve::program program, again;
      if (not compile(Log, expression, program)) return false;
      const auto formatted = program.format();
      if (not compile(Log, formatted, again)) return false;
      CHECK(again.format() IS formatted, "Canonical output must round-trip at the expression limits");
   }

   std::string wide = "Table(";
   for (int i = 0; i < 1100; i++) wide += i ? ", 0.5" : "0.5";
   wide += ")";

   std::string many = "Switch(";
   for (int i = 0; i < 13; i++) many += i ? ", Linear()" : "Linear()";
   many += ")";

   std::string nodes;
   for (int i = 0; i < 30; i++) nodes += "Min(Switch(Linear(), Linear(), Linear(), Linear(), Linear(), Linear(), "
      "Linear(), Linear(), Linear(), Linear()), ";
   nodes += "Linear()";
   for (int i = 0; i < 30; i++) nodes += ")";

   const std::pair<std::string, ERR> errors[] = {
      { "Wave(", ERR::Syntax },
      { "Wave() extra", ERR::Syntax },
      { "Unknown()", ERR::Syntax },
      { "Wave(colour=1)", ERR::Syntax },
      { "Wave(frequency=abc)", ERR::Syntax },
      { "Wave(frequency=nan)", ERR::InvalidValue },
      { "Wave(frequency=inf)", ERR::InvalidValue },
      { "Wave(frequency=2)", ERR::OutOfRange },
      { "Bias(bias=-1.5)", ERR::OutOfRange },
      { "Wave(wave=circle)", ERR::InvalidValue },
      { "Wave(frequency=0.5, 0.2)", ERR::Syntax },
      { "Wave(frequency=0.1, frequency=0.2)", ERR::Syntax },
      { "Table(0.5)", ERR::Syntax },
      { "Table(0, 2)", ERR::OutOfRange },
      { "Min(a:Wave(), a:Bias())", ERR::InvalidValue },
      { "wave:Wave()", ERR::InvalidValue },
      { "Invert(Linear(), Linear())", ERR::Syntax },
      { nested(fcurve::MAX_DEPTH + 1, ""), ERR::ArrayFull },
      { nested(fcurve::MAX_DEPTH + 1, "Linear()"), ERR::ArrayFull },
      { wide, ERR::ArrayFull },
      { many, ERR::Syntax },     // Switch has 12 slots
      { nodes, ERR::ArrayFull },
      { std::string(fcurve::MAX_EXPRESSION_BYTES + 1, ' '), ERR::ArrayFull },
      { long_expression + std::string(fcurve::MAX_EXPRESSION_BYTES, ' '), ERR::ArrayFull }
   };

   for (const auto &[expression, expected] : errors) {
      fcurve::program program;
      if (not compile(Log, "rings:Wave()", program)) return false;
      std::string message;
      const auto error = fcurve::parse(expression, program, &message);
      CHECK(error IS expected, "'%.60s' returned %d, expected %d (%s)", expression.c_str(), int(error),
         int(expected), message.c_str());
      CHECK(program.format() IS "rings:Wave()", "A failed parse of '%.60s' must leave the program unchanged",
         expression.c_str());
   }
   return true;
}

//********************************************************************************************************************
// Parameter paths: labels, type names, indices, slots, shorthands and ambiguity.

bool test_paths(kt::Log &Log)
{
   fcurve::program program;
   if (not compile(Log, "Min(rings:Wave(), Max(Blend(Wave(), Wave(wave=triangle)), Table(0, 1)))", program)) {
      return false;
   }

   const std::pair<CSTRING, CSTRING> found[] = {
      { "rings.frequency", "0.05" },
      { "RINGS.Frequency", "0.05" },
      { "min.rings.wave", "sine" },
      { "min.operation", "min" },
      { "min.max.operation", "max" },
      { "min.max.blend.wave[0].wave", "sine" },
      { "min.max.blend.wave[1].wave", "triangle" },
      { "min.max.blend.b.wave", "triangle" },
      { "min.max.blend.sourceb.wave", "triangle" },
      { "min.1.0.1.wave", "triangle" },
      { "min.max.table.v1", "1" },
      { "min.max.table.discrete", "false" }
   };

   for (const auto &[key, expected] : found) {
      fcurve::param_ref ref;
      CHECK(program.resolve(key, ref) IS ERR::Okay, "Key '%s' must resolve", key);
      const auto value = program.format_value(ref);
      CHECK(value IS expected, "Key '%s' gave '%s', expected '%s'", key, value.c_str(), expected);
   }

   const std::pair<CSTRING, ERR> failures[] = {
      { "min.max.blend.wave.wave", ERR::InvalidValue }, // Ambiguous
      { "min.max.blend.wave[2].wave", ERR::Search },
      { "frequency", ERR::Search },                 // Several nodes have a frequency
      { "rings.colour", ERR::Search },
      { "min.max.table.v2", ERR::Search },
      { "unknown.frequency", ERR::Search },
      { "min..operation", ERR::Syntax },
      { "", ERR::NullArgs }
   };

   for (const auto &[key, expected] : failures) {
      fcurve::param_ref ref;
      const auto error = program.resolve(key, ref);
      CHECK(error IS expected, "Key '%s' returned %d, expected %d", key, int(error), int(expected));
   }

   // A single node can be addressed by its parameter name alone.

   fcurve::program single;
   if (not compile(Log, "Wave()", single)) return false;
   fcurve::param_ref ref;
   CHECK(single.resolve("frequency", ref) IS ERR::Okay, "A single node must accept a bare parameter name");
   CHECK(single.set_value(ref, "0.25") IS ERR::Okay, "Setting the frequency must succeed");
   CHECK(single.set_value(ref, "7") IS ERR::OutOfRange, "An out-of-range frequency must be rejected");
   CHECK(single.format() IS "Wave(frequency=0.25)", "The edit must be reflected in the canonical form, got '%s'",
      single.format().c_str());

   // Every listed path resolves to a distinct parameter.

   const auto paths = program.list_paths();
   std::vector<fcurve::param_ref> refs;
   size_t start = 0;
   while (start <= paths.size()) {
      const auto end = std::min(paths.find(',', start), paths.size());
      const auto path = std::string_view(paths).substr(start, end - start);
      fcurve::param_ref listed;
      CHECK(program.resolve(path, listed) IS ERR::Okay, "Listed path '%.*s' must resolve", int(path.size()),
         path.data());
      CHECK(std::ranges::find(refs, listed) IS refs.end(), "Listed path '%.*s' is a duplicate", int(path.size()),
         path.data());
      refs.push_back(listed);
      start = end + 1;
   }
   CHECK(refs.size() > 20, "Expected every parameter to be listed, found %d", int(refs.size()));
   return true;
}

//********************************************************************************************************************
// A filter effect whose Draw is supplied by the test, with a single curve slot named Profile.

struct extCurveTestFX : extFilterEffect {
   static constexpr CSTRING CLASS_NAME = glFilterSurfaceTestClass;
   static constexpr CLASSID CLASS_ID = CLASSID(kt::strihash(CLASS_NAME));
   using create = kt::Create<extCurveTestFX>;
   using extFilterEffect::extFilterEffect;

   extFilterCurve *Profile = nullptr;
   std::function<ERR(extCurveTestFX *)> DrawRoutine;

   static ERR draw(extCurveTestFX *Self, struct acDraw *) {
      if ((not active_filter_step(Self)) or (not Self->DrawRoutine)) return ERR::InvalidState;
      return Self->DrawRoutine(Self);
   }
};

constexpr uint16_t PROFILE_SLOT = 1;

const filter_curve_slot glProfileSlot[] = {
   make_filter_curve_slot<extCurveTestFX, &extCurveTestFX::Profile>("Profile", "profile", PROFILE_SLOT)
};

const filter_effect_extension glCurveConsumer = { .Curves = glProfileSlot };
const filter_effect_extension glScalarField = { {}, filter_surface_format::SCALAR_F32 };

objMetaClass::create register_test_class()
{
   static const ActionArray actions[] = {
      { AC::New, +[](extCurveTestFX *Self) {
         new (Self) extCurveTestFX(Self->Class, Self->UID);
         return ERR::Okay;
      } },
      { AC::Free, +[](extCurveTestFX *Self) {
         Self->~extCurveTestFX();
         return ERR::Okay;
      } },
      { AC::Draw, extCurveTestFX::draw },
      { AC::NIL, nullptr }
   };
   static const FieldArray fields[] = { END_FIELD };
   return objMetaClass::create({ fl::Name(extCurveTestFX::CLASS_NAME), fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(extCurveTestFX::CLASS_ID), fl::Size(sizeof(extCurveTestFX)), fl::Actions(actions),
      fl::Fields(fields) });
}

// A scalar producer whose value at page pixel (X, Y) is X / (SIZE - 1).

extCurveTestFX * ramp_producer(lookup_scene &Scene, CSTRING Name)
{
   auto effect = extCurveTestFX::create::local(Scene.owner(), fl::Name(Name));
   if (not effect) return nullptr;
   effect->FilterExtension = &glScalarField;
   effect->DrawRoutine = [](extCurveTestFX *Self) -> ERR {
      filter_surface_view layout;
      float *data;
      if (auto error = get_numeric_target(Self, layout, data); error != ERR::Okay) return error;
      for (int y = 0; y < layout.Height; y++) {
         auto row = (float *)((uint8_t *)data + std::ptrdiff_t(y) * layout.Stride);
         for (int x = 0; x < layout.Width; x++) row[x] = float(x + layout.OriginX) / float(SIZE - 1);
      }
      return ERR::Okay;
   };
   return effect;
}

// The last effect of a test filter.  It evaluates its curve at T for every page pixel and records the results.

struct curve_capture {
   std::vector<double> Values;
   double T = 1.0;
   int Draws = 0;
   bool Spatial = false;

   extCurveTestFX * create(lookup_scene &Scene, CSTRING Name) {
      auto effect = extCurveTestFX::create::local(Scene.owner(), fl::Name(Name));
      if (not effect) return nullptr;
      effect->FilterExtension = &glCurveConsumer;
      effect->DrawRoutine = [this](extCurveTestFX *Self) -> ERR {
         filter_curve_sampler sampler;
         if (auto error = prepare_curve_sampler(Self, PROFILE_SLOT, sampler); error != ERR::Okay) return error;
         Spatial = sampler.Spatial;
         Values.assign(SIZE * SIZE, std::numeric_limits<double>::quiet_NaN());
         for (int y = 0; y < SIZE; y++) {
            for (int x = 0; x < SIZE; x++) Values[y * SIZE + x] = sampler.eval_pixel(T, x, y);
         }
         Draws++;
         return ERR::Okay;
      };
      return effect;
   }

   double at(int X, int Y) const { return Values[Y * SIZE + X]; }
};

extFilterCurve * create_curve(OBJECTID Owner, CSTRING Name, std::string_view Expression)
{
   auto curve = extFilterCurve::create::local(fl::Owner(Owner), fl::Name(Name));
   if (not curve) return nullptr;
   if (FILTERCURVE_SET_Expression(curve, Expression) != ERR::Okay) {
      FreeResource(curve);
      return nullptr;
   }
   return curve;
}

//********************************************************************************************************************
// A pending curve stores map settings locally and joins the final filter only when initialised.

bool test_curve_initialisation(kt::Log &Log)
{
   lookup_scene scene;
   lookup_scene other_scene;
   CHECK(scene.ready() and other_scene.ready(), "Scene setup failed");
   CHECK(CheckAction(scene.Filter, AC::Clear) IS ERR::False, "VectorFilter must not expose the Clear action");
   auto producer = ramp_producer(scene, "ramp");
   CHECK(producer, "Producer creation failed");

   extFilterCurve::create curve;
   extFilterCurve::create moved;
   CHECK(curve.ok() and moved.ok(), "Curve creation failed");
   for (auto object : { curve.get(), moved.get() }) {
      CHECK(object->setOwner(scene.Filter) IS ERR::Okay, "Curve assignment failed");
      CHECK(FILTERCURVE_SET_Expression(object, "Bias(bias=0.25)") IS ERR::Okay, "Expression setup failed");
      CHECK(set_filter_curve_key(object, "bias", "ramp -1 1") IS ERR::Okay, "Pre-init map setup failed");
   }
   CHECK(scene.Filter->Curves.empty() and scene.Filter->MappedCurves.empty(), "Pending curves must stay local");

   std::string value;
   CHECK(get_filter_curve_key(curve.get(), "bias", value) IS ERR::Okay and value.starts_with("in=#"),
      "Reading a pending map must resolve its producer");
   CHECK(curve->init() IS ERR::Okay, "Curve initialisation failed");
   CHECK(scene.Filter->Curves.size() IS 1 and scene.Filter->MappedCurves.size() IS 1,
      "Initialisation must register the curve and its map");
   CHECK(curve->MapBindings.front().Binding.Reference IS producer, "Initialisation must resolve the producer");

   CHECK(moved->setOwner(other_scene.Filter) IS ERR::Okay and moved->init() IS ERR::Okay,
      "Initialising in another filter failed");
   CHECK(moved->Filter IS other_scene.Filter and moved->MapBindings.empty(), "A foreign map must be discarded");

   extFilterCurve::create pending(NF::LOCAL);
   CHECK(pending.ok() and pending->setOwner(scene.Filter) IS ERR::Okay, "Pending curve setup failed");
   const auto pending_id = pending.detach()->UID;
   (void)curve.detach();
   CHECK(FreeResource(std::exchange(scene.Filter, nullptr)) IS ERR::Okay, "Filter destruction failed");
   CHECK(not GetObjectPtr(pending_id), "Destroying the filter must free pending children");
   return true;
}

//********************************************************************************************************************
// A shared curve must retain the same filter as its consumer for the lifetime of the attachment.

bool test_attachment_ownership(kt::Log &Log)
{
   lookup_scene scene;
   lookup_scene other_scene;
   CHECK(scene.ready() and other_scene.ready(), "Scene setup failed");
   curve_capture capture;
   auto consumer = capture.create(scene, "consumer");
   CHECK(consumer, "Effect creation failed");

   kt::Create<extFilterCurve> standalone({ fl::Name("standalone") });
   auto shared = create_curve(scene.Filter->UID, "shared", "Linear()");
   auto foreign = create_curve(other_scene.Filter->UID, "foreign", "Invert()");
   CHECK(standalone.ok() and shared and foreign, "Curve creation failed");
   CHECK(set_effect_curve(consumer, PROFILE_SLOT, shared) IS ERR::Okay, "Same-filter attachment failed");
   CHECK(set_effect_curve(consumer, PROFILE_SLOT, standalone.get()) IS ERR::InvalidValue,
      "A standalone curve must be rejected");
   CHECK(set_effect_curve(consumer, PROFILE_SLOT, foreign) IS ERR::InvalidValue,
      "A curve from another filter must be rejected");
   CHECK(filter_effect_curve(consumer, PROFILE_SLOT) IS shared, "A rejected attachment must preserve the slot");
   CHECK(shared->setOwner(other_scene.Filter) IS ERR::Immutable, "A shared curve must retain its owner");

   kt::Create<extCurveTestFX> pending;
   CHECK(pending.ok() and (pending->setOwner(scene.Filter) IS ERR::Okay), "Pending effect creation failed");
   pending->FilterExtension = &glCurveConsumer;
   auto child = create_curve(pending->UID, "child", "Invert()");
   CHECK(child, "Effect-owned curve creation failed");
   CHECK(set_effect_curve(consumer, PROFILE_SLOT, child) IS ERR::InvalidValue,
      "Sharing requires an initialised owning effect");
   CHECK(set_effect_curve(pending.get(), PROFILE_SLOT, shared) IS ERR::Okay, "Pre-init attachment failed");
   CHECK(std::ranges::find(shared->Consumers, pending->UID) != shared->Consumers.end(),
      "A pending curve assignment must register a consumer");
   CHECK(pending->setOwner(other_scene.Filter) IS ERR::Okay, "Moving to another filter failed");
   CHECK(not filter_effect_curve(pending.get(), PROFILE_SLOT), "The old filter's curve must be detached");
   CHECK(std::ranges::find(shared->Consumers, pending->UID) IS shared->Consumers.end(),
      "Moving to another filter must unregister the consumer");
   CHECK(set_effect_curve(pending.get(), PROFILE_SLOT, foreign) IS ERR::Okay, "New filter attachment failed");
   CHECK(pending->setOwner(scene.Scene.get()) IS ERR::Okay, "Moving out of a filter failed");
   CHECK(not filter_effect_curve(pending.get(), PROFILE_SLOT), "Leaving a filter must detach its shared curve");
   CHECK(std::ranges::find(foreign->Consumers, pending->UID) IS foreign->Consumers.end(),
      "Leaving a filter must unregister the consumer");
   FreeResource(foreign);
   CHECK(pending->setOwner(other_scene.Filter) IS ERR::Okay, "Moving back into a filter failed");
   CHECK(not filter_effect_curve(pending.get(), PROFILE_SLOT), "A deleted curve must not resolve after moving back");
   CHECK(set_effect_curve(pending.get(), PROFILE_SLOT, child) IS ERR::Okay, "Effect-owned attachment failed");
   CHECK(pending->setOwner(scene.Filter) IS ERR::Okay, "Returning to the original filter failed");
   CHECK(filter_effect_curve(pending.get(), PROFILE_SLOT) IS child, "An effect-owned curve must follow its effect");
   CHECK(pending->init() IS ERR::Okay, "Effect initialisation failed");
   CHECK(std::ranges::find(child->Consumers, pending->UID) != child->Consumers.end(),
      "Effect must remain registered as a consumer after initialisation");
   CHECK(set_effect_curve(consumer, PROFILE_SLOT, child) IS ERR::Okay, "Effect-owned sharing failed");
   return true;
}

//********************************************************************************************************************
// A curve parameter mapped to an earlier effect varies per pixel.  Edits reach the consumer, and removing the map
// restores the constant.

bool test_map_binding(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Scene setup failed");
   auto producer = ramp_producer(scene, "ramp");
   curve_capture capture;
   auto consumer = capture.create(scene, "consumer");
   CHECK(producer and consumer, "Effect creation failed");
   auto curve = create_curve(scene.Filter->UID, "shape", "Linear()");
   CHECK(curve, "Curve creation failed");
   CHECK(std::ranges::find(scene.Filter->Curves, curve) != scene.Filter->Curves.end(),
      "A filter-owned curve must be registered with the filter");
   CHECK(attach_filter_curve(consumer, PROFILE_SLOT, curve) IS ERR::Okay, "Attaching the curve failed");
   CHECK(std::ranges::find(curve->Consumers, consumer->UID) != curve->Consumers.end(),
      "The consumer must be recorded by the curve");

   // An unmapped curve is evaluated through its constant parameters.

   CHECK(scene.draw() IS ERR::Okay, "Unmapped draw failed");
   CHECK((capture.Draws IS 1) and (not capture.Spatial), "The unmapped curve must draw without maps");
   CHECK(near(capture.at(3, 4), 1.0, 1e-6), "Linear() at 1 must be 1, got %g", capture.at(3, 4));

   // Map the maximum to the ramp.

   const auto revision = consumer->EditRevision;
   const auto graph = scene.Filter->GraphRevision.load();
   CHECK(set_filter_curve_key(curve, "maximum", "in=ramp min=0 max=1") IS ERR::Okay, "Binding the map failed");
   CHECK(consumer->EditRevision > revision, "Binding a map must mark the consumer as modified");
   CHECK(scene.Filter->GraphRevision.load() > graph, "Binding a map must change the graph revision");

   std::string value;
   CHECK(get_filter_curve_key(curve, "maximum", value) IS ERR::Okay, "Reading the binding failed");
   CHECK(value.starts_with(std::format("in=#{} ", producer->UID)), "Unexpected canonical binding '%s'",
      value.c_str());

   capture.T = 1.0;
   CHECK(scene.draw() IS ERR::Okay, "Mapped draw failed");
   CHECK(capture.Spatial, "The mapped curve must be spatial");
   for (int x = 0; x < SIZE; x++) {
      const double expected = double(x) / double(SIZE - 1);
      CHECK(near(capture.at(x, 5), expected, 1e-6), "Pixel %d gave %g, expected %g", x, capture.at(x, 5), expected);
   }

   capture.T = 0.5;
   CHECK(scene.draw() IS ERR::Okay, "Second mapped draw failed");
   CHECK(near(capture.at(15, 2), 0.5, 1e-6) and near(capture.at(0, 2), 0.0, 1e-6),
      "Linear at 0.5 must scale with the mapped maximum, got %g and %g", capture.at(15, 2), capture.at(0, 2));

   // A constant replaces the map.

   CHECK(set_filter_curve_key(curve, "maximum", "0.4") IS ERR::Okay, "Setting a constant failed");
   CHECK(curve->MapBindings.empty(), "A constant must replace the map");
   capture.T = 1.0;
   CHECK(scene.draw() IS ERR::Okay, "Constant draw failed");
   CHECK(near(capture.at(9, 9), 0.4, 1e-6), "The constant maximum must apply, got %g", capture.at(9, 9));

   // Removing a map that does not exist is not an error, and an enumerated parameter cannot be mapped.

   CHECK(set_filter_curve_key(curve, "maximum", "none") IS ERR::Okay, "Removing an absent map must succeed");
   CHECK(set_filter_curve_key(curve, "invert", "in=ramp min=0 max=1") IS ERR::NoSupport,
      "A boolean parameter must not accept a map");
   CHECK(set_filter_curve_key(curve, "maximum", "in=ramp min=0 max=2") IS ERR::OutOfRange,
      "Map endpoints must lie within the parameter's range");
   CHECK(set_filter_curve_key(curve, "maximum", "in=unknown min=0 max=1") IS ERR::Search,
      "An unknown producer must be rejected");

   // Freeing the producer removes the map.

   CHECK(set_filter_curve_key(curve, "maximum", "ramp 0 1") IS ERR::Okay, "Rebinding the map failed");
   CHECK(curve->MapBindings.size() IS 1, "Expected one map");
   FreeResource(producer);
   CHECK(curve->MapBindings.empty(), "Freeing the producer must remove the map");
   CHECK(get_filter_curve_key(curve, "maximum", value) IS ERR::Okay, "Reading the constant failed");
   CHECK(value IS "0.4", "The constant must be restored, got '%s'", value.c_str());
   CHECK(scene.draw() IS ERR::Okay, "Draw after freeing the producer failed");
   CHECK(near(capture.at(2, 2), 0.4, 1e-6), "The constant must apply after the producer is freed");

   // Freeing the curve detaches the consumer, which then reads the identity.

   FreeResource(curve);
   CHECK(not consumer->Profile, "Freeing the curve must detach the consumer");
   CHECK(scene.Filter->Curves.empty(), "Freeing the curve must unregister it");
   capture.T = 0.3;
   CHECK(scene.draw() IS ERR::Okay, "Draw after freeing the curve failed");
   CHECK(near(capture.at(2, 2), 0.3, 1e-6), "An unbound slot must be the identity, got %g", capture.at(2, 2));
   return true;
}

//********************************************************************************************************************
// The planner rejects forward references, self references and non-NONE compliance.

bool test_graph_rules(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Scene setup failed");
   curve_capture capture;
   auto consumer = capture.create(scene, "consumer");
   auto producer = ramp_producer(scene, "ramp"); // After the consumer
   CHECK(producer and consumer, "Effect creation failed");
   FreeResource(producer);
   producer = nullptr;

   auto curve = create_curve(scene.Filter->UID, "shape", "Linear()");
   CHECK(curve, "Curve creation failed");
   CHECK(attach_filter_curve(consumer, PROFILE_SLOT, curve) IS ERR::Okay, "Attaching the curve failed");

   CHECK(scene.draw() IS ERR::Okay, "The valid filter must draw");
   CHECK(capture.Draws IS 1, "The consumer must draw");

   // A self reference is diagnosed at draw time.

   CHECK(set_filter_curve_key(curve, "maximum", "consumer 0 1") IS ERR::Okay, "The self binding must be accepted");
   scene.draw();
   CHECK(capture.Draws IS 1, "A curve mapped to its own consumer must not draw");
   CHECK(set_filter_curve_key(curve, "maximum", "") IS ERR::Okay, "Clearing the self binding failed");

   // A producer that follows its consumer is a forward reference.

   auto late = ramp_producer(scene, "late");
   curve_capture tail; // Keeps an image result last
   CHECK(late and tail.create(scene, "tail"), "Late producer creation failed");
   CHECK(set_filter_curve_key(curve, "maximum", "late 0 1") IS ERR::Okay, "The late binding must be accepted");
   scene.draw();
   CHECK(capture.Draws IS 1, "A forward reference must not draw");
   CHECK(set_filter_curve_key(curve, "maximum", "none") IS ERR::Okay, "Clearing the late binding failed");
   CHECK(scene.draw() IS ERR::Okay, "The repaired filter must draw");
   CHECK(capture.Draws IS 2, "The repaired filter must reach the consumer");

   // Curves are an extension, so a compliant scene rejects them.

   scene.Scene->Compliance = VSC::SVG2;
   scene.Filter->GraphRevision++;
   scene.draw();
   CHECK(capture.Draws IS 2, "A curve must not draw in an SVG2 scene");
   CHECK(attach_filter_curve(consumer, PROFILE_SLOT, nullptr) IS ERR::Okay, "Detaching the curve failed");
   CHECK(scene.draw() IS ERR::Okay, "The filter without a curve must draw in an SVG2 scene");
   CHECK(capture.Draws IS 3, "The detached consumer must draw in an SVG2 scene");
   CHECK(std::ranges::find(curve->Consumers, consumer->UID) IS curve->Consumers.end(),
      "Detaching must remove the consumer from the curve");
   return true;
}

//********************************************************************************************************************
// The step cache key follows the curve's identity and edits.

bool test_cache_key(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Scene setup failed");
   curve_capture capture;
   auto consumer = capture.create(scene, "consumer");
   CHECK(consumer, "Effect creation failed");
   auto curve = create_curve(scene.Filter->UID, "shape", "Wave()");
   auto other = create_curve(scene.Filter->UID, "other", "Wave()");
   CHECK(curve and other, "Curve creation failed");

   filter_render_context render = {};
   filter_step step = {};
   step.Effect = consumer;
   step.Format = filter_surface_format::RGBA8;

   const auto unbound = compute_step_cache_key(render, step, VCS::SRGB, {});
   CHECK(attach_filter_curve(consumer, PROFILE_SLOT, curve) IS ERR::Okay, "Attaching the curve failed");
   consumer->EditRevision = 1; // Isolate the curve's contribution from the attachment's effect_modified()
   const auto bound = compute_step_cache_key(render, step, VCS::SRGB, {});
   CHECK(bound != unbound, "Binding a curve must change the key");
   CHECK(compute_step_cache_key(render, step, VCS::SRGB, {}) IS bound, "The key must be deterministic");

   CHECK(set_filter_curve_key(curve, "frequency", "0.1") IS ERR::Okay, "Editing the curve failed");
   consumer->EditRevision = 1;
   const auto edited = compute_step_cache_key(render, step, VCS::SRGB, {});
   CHECK(edited != bound, "Editing the curve must change the key");

   CHECK(attach_filter_curve(consumer, PROFILE_SLOT, other) IS ERR::Okay, "Switching curves failed");
   consumer->EditRevision = 1;
   other->EditRevision = curve->EditRevision;
   CHECK(compute_step_cache_key(render, step, VCS::SRGB, {}) != edited, "Switching curves must change the key");

   // An edit to a curve that the step does not read leaves the key unchanged.

   const auto current = compute_step_cache_key(render, step, VCS::SRGB, {});
   CHECK(set_filter_curve_key(curve, "frequency", "0.2") IS ERR::Okay, "Editing the unused curve failed");
   consumer->EditRevision = 1;
   CHECK(compute_step_cache_key(render, step, VCS::SRGB, {}) IS current, "An unused curve must not affect the key");
   return true;
}

//********************************************************************************************************************
// SetKey and GetKey forwarding through the effect and filter, curve reset, and filter destruction.

bool test_forwarding(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Scene setup failed");
   curve_capture capture;
   auto consumer = capture.create(scene, "bricks");
   CHECK(consumer, "Effect creation failed");

   std::string value;
   CHECK(acSetKey(consumer, "Profile.frequency", "0.1") IS ERR::FieldNotSet, "An empty slot must report FieldNotSet");

   auto curve = create_curve(scene.Filter->UID, "rings", "Min(edge:Wave(), Bias())");
   CHECK(curve, "Curve creation failed");
   CHECK(attach_filter_curve(consumer, PROFILE_SLOT, curve) IS ERR::Okay, "Attaching the curve failed");

   CHECK(acSetKey(consumer, "Profile.edge.frequency", "0.1") IS ERR::Okay, "Effect forwarding failed");
   CHECK(acGetKey(consumer, "profile.EDGE.frequency", value) IS ERR::Okay, "Effect forwarding read failed");
   CHECK(value IS "0.1", "Effect forwarding read gave '%s'", value.c_str());

   CHECK(acSetKey(scene.Filter, "bricks.Profile.min.bias.bias", "0.25") IS ERR::Okay, "Filter slot forwarding failed");
   CHECK(acGetKey(curve, "min.bias.bias", value) IS ERR::Okay, "Curve read failed");
   CHECK(value IS "0.25", "Filter slot forwarding gave '%s'", value.c_str());

   CHECK(acSetKey(scene.Filter, "rings.edge.wave", "triangle") IS ERR::Okay, "Filter curve forwarding failed");
   CHECK(acSetKey(scene.Filter, std::format("#{}.edge.phase", curve->UID), "0.5") IS ERR::Okay,
      "Filter curve forwarding by ID failed");
   CHECK(acGetKey(scene.Filter, "rings.edge.wave", value) IS ERR::Okay, "Filter curve read failed");
   CHECK(value IS "triangle", "Filter curve read gave '%s'", value.c_str());
   CHECK(curve->ExpressionText IS "Min(edge:Wave(wave=triangle, frequency=0.1, phase=0.5), Bias(bias=0.25))",
      "Unexpected expression '%s'", curve->ExpressionText.c_str());

   CHECK(acSetKey(scene.Filter, "rings.edge.colour", "1") IS ERR::Search, "An unknown curve key must fail");
   CHECK(acSetKey(scene.Filter, "nothing.edge.wave", "sine") IS ERR::Search, "An unknown curve must fail");
   CHECK(acSetKey(consumer, "Profile.edge.frequency", "5") IS ERR::OutOfRange, "Range errors must be forwarded");

   // A map set through the filter is listed by the filter's GetKey.

   auto ramp = ramp_producer(scene, "ramp");
   CHECK(ramp, "Producer creation failed");
   CHECK(acMoveToBack(ramp) IS ERR::Okay, "Reordering the producer failed");
   CHECK(acSetKey(scene.Filter, "rings.edge.shape", "ramp -1 1") IS ERR::Okay, "Filter map forwarding failed");
   CHECK(acGetKey(scene.Filter, "", value) IS ERR::Okay, "Listing filter keys failed");
   const auto listed = std::format("#{}.edge.shape", curve->UID);
   CHECK(value.find(listed) != std::string::npos, "The filter's key list '%s' must include '%s'", value.c_str(),
      listed.c_str());

   // Clear resets the curve and drops its maps.  Destroying the filter frees its curves.

   CHECK(acClear(curve) IS ERR::Okay, "Clearing the curve failed");
   CHECK((curve->ExpressionText IS "Linear()") and curve->MapBindings.empty(), "Clear must reset the curve");
   const auto curve_id = curve->UID;
   CHECK(FreeResource(std::exchange(scene.Filter, nullptr)) IS ERR::Okay, "Filter destruction failed");
   CHECK(not GetObjectPtr(curve_id), "Destroying the filter must free its curves");
   return true;
}

} // namespace curve_tests

//********************************************************************************************************************

void filter_curve_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterCurveTests");
   log.branch("Running FilterCurve unit tests...");

   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> math_tests[] = {
      { "generators", curve_tests::test_generators },
      { "bezier", curve_tests::test_bezier },
      { "operations", curve_tests::test_operations },
      { "extremes", curve_tests::test_extremes },
      { "lut", curve_tests::test_lut },
      { "noise", curve_tests::test_noise },
      { "parser", curve_tests::test_parser },
      { "paths", curve_tests::test_paths }
   };

   for (const auto &[name, test] : math_tests) {
      Total++;
      if (test(log)) Passed++;
      else log.error("Test '%s' failed.", name);
   }

   auto test_class = curve_tests::register_test_class();
   if (not test_class.ok()) {
      Total++;
      log.error("The test effect class could not be registered.");
      return;
   }

   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> filter_tests[] = {
      { "curve_initialisation", curve_tests::test_curve_initialisation },
      { "attachment_ownership", curve_tests::test_attachment_ownership },
      { "map_binding", curve_tests::test_map_binding },
      { "graph_rules", curve_tests::test_graph_rules },
      { "cache_key", curve_tests::test_cache_key },
      { "forwarding", curve_tests::test_forwarding }
   };

   for (const auto &[name, test] : filter_tests) {
      Total++;
      if (test(log)) Passed++;
      else log.error("Test '%s' failed.", name);
   }

   log.msg("Passed %d of %d FilterCurve tests.", Passed, Total);
}

#undef CHECK
