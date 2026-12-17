/*********************************************************************************************************************

Unit tests for FilterCurve internals: node parameter limits, the lookup table, the expression limits, and the
integration of curves with the filter pipeline through a test effect that reads a curve slot.  Behaviour that is
visible through the FilterCurve interface (generator and operation values, canonical formatting, parse errors and
parameter paths) is tested in test_filter_curve.tiri.  Included by classes/filter_curve.cpp and run through MODTest() with the option "filter:curve".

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

//********************************************************************************************************************
// Every parameter of every node at its limits must give finite output in [0, 1], including degenerate windows and
// zero widths.  Authored extremes and out-of-range inputs are tested in test_filter_curve.tiri.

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
// The expression limits of filter_curve_eval.h: canonical output round-trips at each limit and is rejected beyond it.
// Ordinary canonical forms and parse errors are tested in test_filter_curve.tiri.

bool test_parser_limits(kt::Log &Log)
{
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

   std::string nodes;
   for (int i = 0; i < 30; i++) nodes += "Min(Switch(Linear(), Linear(), Linear(), Linear(), Linear(), Linear(), "
      "Linear(), Linear(), Linear(), Linear()), ";
   nodes += "Linear()";
   for (int i = 0; i < 30; i++) nodes += ")";

   const std::pair<std::string, ERR> errors[] = {
      { nested(fcurve::MAX_DEPTH + 1, ""), ERR::ArrayFull },
      { nested(fcurve::MAX_DEPTH + 1, "Linear()"), ERR::ArrayFull },
      { wide, ERR::ArrayFull },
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
      { "extremes", curve_tests::test_extremes },
      { "lut", curve_tests::test_lut },
      { "parser_limits", curve_tests::test_parser_limits }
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
