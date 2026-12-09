/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
FilterCurve: Defines a reusable curve profile that filter effects use to reshape values.

A FilterCurve maps an input value in the range 0 to 1 to an output value in the same range.  Curves shape noise
octaves, gradient transitions, bevel cross-sections and tonal adjustments, and a single curve can be shared by any
number of effects.  The curve is defined by its #Expression, which composes curve generators and operations, e.g.
<code>Min(rings:Wave(frequency=0.05), falloff:Bias(bias=0.4))</code>.

A curve can be created without an owner for direct evaluation with #Evaluate() and #Sample().  To assign a curve to
an effect, initialise it as a child of the consuming @VectorFilter or one of its effects.  When sharing an
effect-owned curve, initialise the owning effect before assigning the curve to another effect.  The curve retains
its owner after initialisation.  Parameter maps require a curve that belongs to a filter, either directly or
through an effect.

<header>Expressions</header>

An expression is a function call or a preset name.  Calls take positional arguments, followed by optional named
arguments in any order.  Child curves are positional and fill the operation's child slots in order, and numeric
arguments fill the node's parameters in the order listed below.  Every parameter has a default, so <code>Wave()</code>
and <code>Wave(frequency=0.5)</code> are both valid.  Names, parameters, enumeration values and presets are
case-insensitive, and hyphens and underscores in them are ignored, so <code>CircleInOut</code> and
<code>circle-in-out</code> are equivalent.  A call may be preceded by a label, as in <code>rings:Wave()</code>, which
gives the node a unique name for addressing its parameters.  Labels cannot be function names.

Generators map their input <code>t</code> to an output in the range 0 to 1.  Generators that declare
<code>start</code> and <code>end</code> first map that window of <code>t</code> to the range 0 to 1, and those that
declare <code>minimum</code>, <code>maximum</code> and <code>invert</code> optionally invert the shaped value before
scaling it to the output range.

<types type="Generator">
<type name="Linear(start=0, end=1, minimum=0, maximum=1, invert=false)">The identity curve.</type>
<type name="Bias(bias=0, ...)">Schlick bias.  Positive values in the range -1 to 1 bow the curve upwards and negative
values bow it downwards.  Accepts the window and output parameters of Linear.</type>
<type name="Gain(gain=0, ...)">Schlick gain, an S-curve that is symmetric about 0.5.  Positive values steepen the
middle and negative values flatten it.</type>
<type name="Gamma(gamma=0, ...)">A power curve with the exponent <code>2^(-4 * gamma)</code>.</type>
<type name="CircularArc(sector=0.5, ...)">A circular arc through (0, 0) and (1, 1).  A sector of 1 is a quarter
circle, and the arc flattens to a straight line as the sector approaches 0.</type>
<type name="Ease(type=linear, ...)">An easing curve: <code>linear</code>, <code>in</code>, <code>out</code>,
<code>in-out</code>, <code>cubic-in</code>, <code>cubic-out</code>, <code>cubic-in-out</code>,
<code>circle-in</code>, <code>circle-out</code>, <code>circle-in-out</code> or <code>cosine</code>.  These match the
easing of gradients exactly.</type>
<type name="Step(threshold=0.5, smooth=0, shape=0, linear=false, invert=false)">A transition from 0 to 1 centred on
the threshold.  The smooth parameter sets the width of the transition, shaped by a bias and a smoothstep unless linear
is true.</type>
<type name="Stairs(steps=4, threshold=0.5, smooth=0, start, end, minimum, maximum, linear=false, invert=false)">Quantises
the input into the given number of steps, each of which rises with a Step transition.</type>
<type name="Impulse(position=0, width=0.5, plateau=0, balance=0.5, shape1=0, shape2=0, smooth=false, minimum, maximum, invert)">A
bump centred at <code>0.5 + 0.5 * position</code>.  The plateau is the flat-topped fraction of the width, balance
divides the remainder between the rising and falling flanks, and the shapes bias each flank.</type>
<type name="Gaussian(width=1, minimum, maximum, invert)">A bell curve centred at 0.5, with a standard deviation of one
sixth of the width.</type>
<type name="Wave(wave=sine, frequency=0.05, phase=0, shape=0, avariance=0, fvariance=0, variation=1, minimum, maximum, invert)">A
periodic <code>sine</code>, <code>triangle</code>, <code>saw</code> or <code>square</code> wave with
<code>100 * frequency</code> cycles over the input range.  The phase shifts the wave by a fraction of a cycle, and the
shape skews each cycle.  The variance parameters jitter the amplitude and length of each cycle, seeded by the
variation.</type>
<type name="Noise(scale=1, roughness=0.5, details=0.5, amplitude=0.5, periodic=true, variation=1, minimum, maximum)">Fractal
gradient noise.  The scale sets the size of the features, details the number of octaves and roughness the weight of
each octave relative to the last.  A periodic curve matches in value and slope at 0 and 1.</type>
<type name="Table(v0, v1, ..., discrete=false)">Interpolates two or more values in the range 0 to 1, spaced evenly
over the input range.  A discrete table steps between the values instead.</type>
<type name="Bezier(x1, y1, x2, y2, ..., continuation=hold)">A cubic Bezier through (0, 0) and (1, 1), or a sequence of
explicit anchor and handle coordinates.  See #Expression for segment layout and continuation modes.</type>
<type name="ThreePoint(x=0.5, y=0.5, start=0, end=1)">A smooth curve through (0, start), (x, y) and (1, end).</type>
</types>

Operations reshape or combine other curves.  An omitted child curve is the identity.

<types type="Operation">
<type name="Invert(source, invert=true)">Inverts the source curve.</type>
<type name="Phase(source, phase=0, phasemax=1)">Shifts the input of the source curve by <code>phase * phasemax</code>,
wrapping at the end of the range.</type>
<type name="Repeat(source, repeat=1, mirror=false)">Repeats the source curve.  Mirroring reverses every other
repetition.</type>
<type name="Fade(source, fadefrom=0, fadeto=1, percentage=0.5)">Blends the source curve towards a straight line from
fadefrom to fadeto.</type>
<type name="Blend(sourcea, sourceb, percentage=0.5)">Blends between two curves.</type>
<type name="Math(sourcea, sourceb, operation=min)">Combines two curves with <code>min</code>, <code>max</code>,
<code>add</code>, <code>subtract</code>, <code>multiply</code>, <code>divide</code>, <code>difference</code> or
<code>average</code>.  The shorthands <code>Min(a, b)</code>, <code>Max(a, b)</code>, <code>Add(a, b)</code>,
<code>Sub(a, b)</code> and <code>Mul(a, b)</code> are also accepted.</type>
<type name="RemapAmplitude(source, remap)">Passes the output of the source curve through the remap curve.</type>
<type name="Switch(source1, ..., source12, selector=1)">Selects one of up to 12 curves by number.</type>
</types>

The following presets can be used in place of a call: <code>linear</code>, <code>identity</code>, <code>smooth</code>,
<code>peaks</code>, <code>plateaus</code>, <code>stairs</code>, <code>cosine</code>, <code>cylinder</code>,
<code>parabola</code> and <code>flat</code>, and each of the easing names accepted by <code>Ease()</code>.  The
<code>cosine</code>, <code>cylinder</code>, <code>parabola</code> and <code>flat</code> presets reproduce the strand
profiles of @FlowFX, measured from the edge of the strand at 0 to its centre at 1.

Authored expressions are limited to 16384 bytes.  Canonical expressions may be up to 524288 bytes so that expanded
expressions can be read back.  Both forms are limited to 256 nodes and 32 levels of nesting below the root.

<header>Parameter keys</header>

Each parameter of a curve can be read and written with #GetKey() and #SetKey() through a dot-separated path that ends
with the parameter name.  A labelled node is addressed by its label alone, e.g. <code>rings.frequency</code>.  Other
nodes are addressed from the root through their type names, e.g. <code>min.wave.frequency</code>.  If siblings share
a type, an index selects between them, e.g. <code>blend.wave[1].frequency</code>.  Child slot names and indices are
also accepted, e.g. <code>blend.b.frequency</code> or <code>blend.1.frequency</code>.  The path can be omitted if the
curve has a single node, e.g. <code>frequency</code> for <code>Wave()</code>.  The values of a Table are named
<code>v0</code>, <code>v1</code> and so on.

Numeric parameters can also be driven by a parameter map, which replaces the constant value of the parameter with a
value that varies by pixel.  The map is defined in the same form as for @FilterEffect.SetKey(), e.g.
<code>in=noise min=-1 max=1 channel=red</code>, and the producer can be any effect of the curve's filter.  Each step
that reads the curve then depends on the producer, which must precede it.  Pixels without a map sample use the
constant value.

Curves are a Kōtuku extension, and filters that use them require a @VectorScene.Compliance of `NONE`.

-END-

*********************************************************************************************************************/

namespace fcurve = filter_curve;

//********************************************************************************************************************
// Shared by every curve until its first edit.

static std::shared_ptr<const fcurve::program> identity_program()
{
   static const auto glIdentity = std::make_shared<const fcurve::program>();
   return glIdentity;
}

//********************************************************************************************************************
// Map descriptors for curve parameters.  Desc pointers are retained by bindings, so the table is static.

static const filter_param_desc & curve_param_desc(fcurve::curve_op Op, size_t Param)
{
   static const auto glTable = []() {
      std::array<std::array<filter_param_desc, fcurve::MAX_PARAMS>, size_t(fcurve::curve_op::END)> result = {};
      for (size_t op = 0; op < result.size(); op++) {
         const auto &params = fcurve::node_info(fcurve::curve_op(op)).Params;
         for (size_t i = 0; i < params.size(); i++) {
            result[op][i] = { params[i].Name, params[i].Name, uint16_t((op * fcurve::MAX_PARAMS) + i),
               filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, params[i].Min, params[i].Max };
         }
      }
      return result;
   }();
   return glTable[size_t(Op)][Param];
}

//********************************************************************************************************************

extFilterCurve::extFilterCurve(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept :
   objFilterCurve(ClassPtr, ObjectID), Program(identity_program())
{
   ExpressionText = Program->format();
}

//********************************************************************************************************************
// Returns the filter whose effects can produce the curve's parameter maps: the owning filter, or the filter of the
// owning effect.

extVectorFilter * curve_filter(const extFilterCurve *Curve)
{
   if (Curve->Filter) return Curve->Filter;
   if (auto owner = Curve->Owner) {
      if (owner->baseClassID() IS CLASSID::FILTEREFFECT) return ((extFilterEffect *)owner)->Filter;
      if ((not Curve->initialised()) and (owner->classID() IS CLASSID::VECTORFILTER)) return (extVectorFilter *)owner;
   }
   return nullptr;
}

//********************************************************************************************************************

const filter_curve_slot * find_filter_curve_slot(const extFilterEffect *Effect, std::string_view Name)
{
   if (not Effect->FilterExtension) return nullptr;
   for (const auto &slot : Effect->FilterExtension->Curves) {
      if (kt::iequals(slot.Name, Name) or (slot.XMLName and kt::iequals(slot.XMLName, Name))) return &slot;
   }
   return nullptr;
}

const filter_curve_slot * find_filter_curve_slot(const extFilterEffect *Effect, uint16_t CurveSlotID)
{
   if (not Effect->FilterExtension) return nullptr;
   for (const auto &slot : Effect->FilterExtension->Curves) {
      if (slot.CurveSlotID IS CurveSlotID) return &slot;
   }
   return nullptr;
}

// Returns the curve that the effect reads through a slot, or null if the slot is unset or inactive.

extFilterCurve * filter_effect_curve(const extFilterEffect *Effect, uint16_t CurveSlotID)
{
   const auto slot = find_filter_curve_slot(Effect, CurveSlotID);
   if (not slot) return nullptr;
   const auto active = Effect->FilterExtension->CurveActive;
   if (active and (not active(Effect, CurveSlotID))) return nullptr;
   return slot->Get(Effect);
}

//********************************************************************************************************************
// Consumers are held by ID, so that an effect that is freed without detaching is skipped rather than dereferenced.

static extFilterEffect * curve_consumer(OBJECTID ID)
{
   auto object = GetObjectPtr(ID);
   if ((not object) or object->collecting() or (object->Class->BaseClassID != CLASSID::FILTEREFFECT)) return nullptr;
   return (extFilterEffect *)object;
}

static bool reads_curve(const extFilterEffect *Effect, const extFilterCurve *Curve)
{
   if (not Effect->FilterExtension) return false;
   for (const auto &slot : Effect->FilterExtension->Curves) {
      if (slot.Read(Effect) IS Curve) return true;
   }
   return false;
}

size_t live_curve_consumers(const extFilterCurve *Curve)
{
   size_t count = 0;
   for (auto id : Curve->Consumers) {
      if (curve_consumer(id)) count++;
   }
   return count;
}

//********************************************************************************************************************
// Marks the curve as edited.  GraphChanged indicates that parameter maps were added, removed or retargeted, which
// changes the draw plan of every consumer.

static void curve_modified(extFilterCurve *Curve, bool GraphChanged)
{
   Curve->EditRevision++;
   if (not Curve->initialised()) return;
   const auto filter = curve_filter(Curve);
   if (GraphChanged and filter) filter->GraphRevision++;

   std::erase_if(Curve->Consumers, [&](OBJECTID ID) {
      const auto effect = curve_consumer(ID);
      if (not effect) return true;
      if (not effect->initialised()) return false;
      if ((not filter) or (effect->Filter != filter) or (not reads_curve(effect, Curve))) return true;
      effect_modified(effect);
      return false;
   });
}

//********************************************************************************************************************
// Track mapped curves independently of their ownership and of the slots that currently read them.

static void track_curve_maps(extFilterCurve *Curve, extVectorFilter *Filter)
{
   if (Curve->MapFilter IS Filter) return;
   if (auto previous = std::exchange(Curve->MapFilter, Filter)) std::erase(previous->MappedCurves, Curve);
   if (Filter) Filter->MappedCurves.push_back(Curve);
}

//********************************************************************************************************************
// Installs Program as the curve's definition, assigning a map slot to each parameter map.  Program must already be
// baked if its scalar values changed.

static void install_program(extFilterCurve *Curve, fcurve::program &&Program, std::string Expression = {})
{
   for (auto &node : Program.Nodes) node.MapSlots.fill(-1);
   for (size_t i = 0; i < Curve->MapBindings.size(); i++) {
      const auto &ref = Curve->MapBindings[i].Ref;
      Program.Nodes[ref.Node].MapSlots[ref.Param] = int16_t(i);
   }
   Program.MapCount = uint16_t(Curve->MapBindings.size());
   if (not Expression.empty()) Curve->ExpressionText = std::move(Expression);
   Curve->Program = std::make_shared<const fcurve::program>(std::move(Program));
   if (Curve->MapBindings.empty()) Curve->PendingMapFilter = 0;
   if (Curve->initialised()) track_curve_maps(Curve, Curve->MapBindings.empty() ? nullptr : curve_filter(Curve));
}

//********************************************************************************************************************
// Removes maps that reference Producer.  Remove all maps when the curve leaves its filter or its owner is removed.

static void clear_curve_maps(extFilterCurve *Curve, objFilterEffect *Producer)
{
   if (Curve->MapBindings.empty()) return;
   const auto removed = std::erase_if(Curve->MapBindings, [&](const filter_curve_binding &Entry) {
      return (not Producer) or (Curve->Owner IS Producer) or (Entry.Binding.Reference IS Producer);
   });
   if (not removed) return;
   install_program(Curve, fcurve::program(*Curve->Program));
   curve_modified(Curve, true);
}

// Called when a producer is removed from a filter, or with a null Producer when the filter is cleared.

void clear_curve_references(extVectorFilter *Filter, objFilterEffect *Producer)
{
   // A curve drops out of the registry when its last map is cleared.
   const auto curves = Filter->MappedCurves;
   for (auto curve : curves) clear_curve_maps(curve, Producer);
}

//********************************************************************************************************************
// Detaches and frees initialised curves.  Core frees any uninitialised children after filter teardown.

void release_filter_curves(extVectorFilter *Filter)
{
   clear_curve_references(Filter, nullptr);
   auto curves = std::exchange(Filter->Curves, {});
   std::vector<OBJECTID> ids;
   ids.reserve(curves.size());

   for (auto curve : curves) {
      curve->Filter = nullptr;
      ids.push_back(curve->UID);
   }

   for (auto id : ids) {
      if (auto curve = GetObjectPtr(id); curve and (curve->Owner IS Filter)) FreeResource(id);
   }
}

//********************************************************************************************************************

extFilterCurve::~extFilterCurve()
{
   track_curve_maps(this, nullptr);
   if (Filter) {
      std::erase(Filter->Curves, this);
      if (not MapBindings.empty()) Filter->GraphRevision++;
      Filter = nullptr;
   }

   // Effects that read the curve are left without one.

   for (auto id : std::exchange(Consumers, {})) {
      auto effect = curve_consumer(id);
      if ((not effect) or (not effect->FilterExtension)) continue;
      bool detached = false;
      for (const auto &slot : effect->FilterExtension->Curves) {
         if (slot.Read(effect) IS this) {
            slot.Write(effect, nullptr);
            detached = true;
         }
      }
      if (detached and effect->Filter and effect->initialised()) {
         effect->Filter->GraphRevision++;
         effect_modified(effect);
      }
   }
}

//********************************************************************************************************************

static void register_curve_consumer(extFilterCurve *Curve, const extFilterEffect *Effect)
{
   if (std::ranges::find(Curve->Consumers, Effect->UID) IS Curve->Consumers.end()) {
      Curve->Consumers.push_back(Effect->UID);
   }
}

//********************************************************************************************************************
// Binds a curve to one of an effect's curve slots, or detaches the slot's curve if Curve is null.

ERR attach_filter_curve(extFilterEffect *Effect, uint16_t CurveSlotID, extFilterCurve *Curve)
{
   const auto slot = find_filter_curve_slot(Effect, CurveSlotID);
   if (not slot) return ERR::NoSupport;
   if (Effect->Filter and (Effect->Filter->Render or Effect->Filter->Composing)) return ERR::InUse;

   // Curve edits and draws must use the same filter lock.  An inline curve follows its own effect's filter.

   if (Curve) {
      const auto owner = Curve->Owner;
      if ((not Curve->initialised()) or (not owner)) return ERR::InvalidValue;
      if (owner != Effect) {
         if ((not Effect->Filter) or (curve_filter(Curve) != Effect->Filter)) return ERR::InvalidValue;
         if ((owner->baseClassID() IS CLASSID::FILTEREFFECT) and (not owner->initialised())) return ERR::InvalidValue;
      }
   }

   const auto current = slot->Read(Effect);
   if (current IS Curve) return ERR::Okay;
   const auto previous = live_filter_curve(current);
   slot->Write(Effect, Curve);

   const bool detached = previous and (not reads_curve(Effect, previous));
   if (detached) {
      std::erase_if(previous->Consumers, [&](OBJECTID ID) {
         return (ID IS Effect->UID) or (not curve_consumer(ID));
      });
   }
   if (Curve) register_curve_consumer(Curve, Effect);

   if (Effect->initialised() and Effect->Filter) {
      Effect->Filter->GraphRevision++;
      effect_modified(Effect);
   }
   if (detached and previous->Implicit and (previous->Owner IS Effect) and previous->Consumers.empty()) {
      FreeResource(previous->UID);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Detaches curve slots owned by Producer, or all non-effect-owned curve slots when Producer is null.

void detach_filter_curves(extFilterEffect *Effect, objFilterEffect *Producer)
{
   if (not Effect->FilterExtension) return;
   for (const auto &slot : Effect->FilterExtension->Curves) {
      auto curve = slot.Read(Effect);
      if (not curve) continue;
      if (Producer ? (curve->Owner != Producer) : (curve->Owner IS Effect)) continue;
      slot.Write(Effect, nullptr);
      if ((not curve->collecting()) and (not reads_curve(Effect, curve))) {
         std::erase(curve->Consumers, Effect->UID);
      }
   }
}

//********************************************************************************************************************
// Finds a live curve of the filter by name or by #ID.

ERR find_filter_curve(const extVectorFilter *Filter, std::string_view Key, extFilterCurve *&Result)
{
   Result = nullptr;
   if (Key.empty()) return ERR::NullArgs;
   OBJECTID id = 0;
   if (Key.starts_with('#')) {
      Key.remove_prefix(1);
      const auto end = Key.data() + Key.size();
      const auto parsed = std::from_chars(Key.data(), end, id);
      if ((parsed.ec != std::errc()) or (parsed.ptr != end) or (id <= 0)) return ERR::Search;
   }

   for (const auto curve : Filter->Curves) {
      if (curve->collecting()) continue;
      if (id ? (curve->UID IS id) : kt::iequals(curve->Name, Key)) {
         if (Result) return ERR::InvalidValue;
         Result = curve;
         if (id) break;
      }
   }
   return Result ? ERR::Okay : ERR::Search;
}

//********************************************************************************************************************
// Assigns a scalar value or a parameter map to a curve parameter.  The caller is responsible for locking.

static std::string_view trim_curve_whitespace(std::string_view Value)
{
   static constexpr char glCurveWhitespace[] = " \t\r\n\f\v";
   Value = Value.substr(0, Value.find_last_not_of(glCurveWhitespace) + 1);
   Value.remove_prefix(std::min(Value.size(), Value.find_first_not_of(glCurveWhitespace)));
   return Value;
}

static ERR resolve_curve_key(extFilterCurve *Curve, std::string_view Key, fcurve::param_ref &Ref)
{
   const auto error = Curve->Program->resolve(Key, Ref);
   if (error IS ERR::InvalidValue) {
      kt::Log("FilterCurve").warning("Key '%.*s' is ambiguous in curve #%d; index the type name, e.g. wave[1].",
         int(Key.size()), Key.data(), Curve->UID);
   }
   return error;
}

static extFilterEffect * pending_map_producer(const extVectorFilter *Filter, OBJECTID ID)
{
   for (auto effect : Filter->Effects) {
      if ((effect->UID IS ID) and (effect->Owner IS Filter) and (not effect->collecting())) return effect;
   }
   return nullptr;
}

ERR set_filter_curve_key(extFilterCurve *Curve, std::string_view Key, std::string_view Value)
{
   auto filter = curve_filter(Curve);
   if (filter and (filter->Render or filter->Composing)) return ERR::InUse;
   if (Key.empty()) return ERR::NullArgs;

   fcurve::param_ref ref;
   if (auto error = resolve_curve_key(Curve, Key, ref); error != ERR::Okay) return error;

   Value = trim_curve_whitespace(Value);
   auto &bindings = Curve->MapBindings;
   bool sync_program = false;
   if (Curve->PendingMapFilter and ((not filter) or (Curve->PendingMapFilter != filter->UID))) {
      bindings.clear();
      Curve->PendingMapFilter = 0;
      sync_program = true;
   }
   const auto flush_program = kt::Defer([&]() {
      if (sync_program) install_program(Curve, fcurve::program(*Curve->Program));
   });

   const auto existing = std::ranges::find(bindings, ref, &filter_curve_binding::Ref);

   if (Value.empty() or kt::iequals(Value, "none")) {
      if (existing IS bindings.end()) return ERR::Okay;
      bindings.erase(existing);
      sync_program = false;
      install_program(Curve, fcurve::program(*Curve->Program));
      curve_modified(Curve, true);
      return ERR::Okay;
   }

   if (Value.find_first_of(" \t\r\n\f\v=") != std::string_view::npos) { // A parameter map
      if (not filter) return ERR::InvalidState;
      const auto spec = Curve->Program->ref_spec(ref);
      if ((not spec) or ((spec->Kind != fcurve::param_kind::NUMBER) and (spec->Kind != fcurve::param_kind::INTEGER))) {
         return ERR::NoSupport;
      }

      if ((existing IS bindings.end()) and (bindings.size() >= fcurve::MAX_MAPS)) return ERR::ArrayFull;

      filter_param_binding parsed { .Desc = &curve_param_desc(Curve->Program->Nodes[ref.Node].Op, ref.Param) };
      if (auto error = parse_filter_param_binding(filter, Value, parsed); error != ERR::Okay) return error;
      filter_curve_binding binding { ref, parsed };
      if (not Curve->initialised()) {
         Curve->PendingMapFilter = filter->UID;
         if (auto producer = std::exchange(binding.Binding.Reference, nullptr)) binding.PendingProducer = producer->UID;
      }

      const bool added = existing IS bindings.end();
      if (added) bindings.push_back(binding);
      else *existing = binding;
      if (added or sync_program) {
         sync_program = false;
         install_program(Curve, fcurve::program(*Curve->Program));
      }
      curve_modified(Curve, true);
      return ERR::Okay;
   }

   fcurve::program program(*Curve->Program);
   if (auto error = program.set_value(ref, Value); error != ERR::Okay) return error;
   auto expression = program.format();

   if (expression.size() > fcurve::MAX_CANONICAL_EXPRESSION_BYTES) return ERR::ArrayFull;

   program.bake();
   const bool unmapped = existing != bindings.end();
   if (unmapped) bindings.erase(existing);

   sync_program = false;
   install_program(Curve, std::move(program), std::move(expression));
   curve_modified(Curve, unmapped);
   return ERR::Okay;
}

ERR get_filter_curve_key(extFilterCurve *Curve, std::string_view Key, std::string &Value)
{
   if (Key.empty()) {
      Value = Curve->Program->list_paths();
      return ERR::Okay;
   }

   fcurve::param_ref ref;
   if (auto error = resolve_curve_key(Curve, Key, ref); error != ERR::Okay) return error;
   const auto &bindings = Curve->MapBindings;
   if (const auto binding = std::ranges::find(bindings, ref, &filter_curve_binding::Ref); binding != bindings.end()) {
      auto map = binding->Binding;
      bool valid = true;
      if (Curve->PendingMapFilter) {
         const auto filter = curve_filter(Curve);
         valid = filter and (Curve->PendingMapFilter IS filter->UID);
         if (valid and binding->PendingProducer) {
            map.Reference = pending_map_producer(filter, binding->PendingProducer);
         }
      }

      if (valid and ((map.Source != VSF::REFERENCE) or map.Reference)) {
         format_filter_param_binding(map, Value);
         return ERR::Okay;
      }
   }

   Value = Curve->Program->format_value(ref);
   return ERR::Okay;
}

//********************************************************************************************************************
// Runs Function with Filter locked, if it is non-null.  Drawing locks the filter before reading the curve.
// Avoid waiting for the filter while holding the curve's lock.

template <class T> static ERR with_filter_lock(extVectorFilter *Filter, bool CheckInUse, T Function)
{
   if (not Filter) return Function();
   if (auto error = Filter->lock(0); error != ERR::Okay) return error;
   const auto unlock = kt::Defer([&]() { Filter->unlock(); });
   if (CheckInUse and (Filter->Render or Filter->Composing)) return ERR::InUse;
   return Function();
}

template <class T> static ERR with_curve_filter(extFilterCurve *Self, T Function)
{
   return with_filter_lock(curve_filter(Self), true, Function);
}

/*********************************************************************************************************************

-ACTION-
Clear: Resets the curve to the identity curve, removing all parameter maps.
-END-

*********************************************************************************************************************/

static ERR FILTERCURVE_Clear(extFilterCurve *Self)
{
   return with_curve_filter(Self, [&]() -> ERR {
      const bool mapped = not Self->MapBindings.empty();
      Self->MapBindings.clear();
      Self->PendingMapFilter = 0;
      track_curve_maps(Self, nullptr);
      Self->Program = identity_program();
      Self->ExpressionText = Self->Program->format();
      curve_modified(Self, mapped);
      return ERR::Okay;
   });
}

/*********************************************************************************************************************

-METHOD-
Evaluate: Computes the curve's output for an input value.

Evaluate returns the output of the curve for input `X`, which is clamped to the range 0 to 1.  Parameters that are
driven by parameter maps use their constant values.  The result lies in the range 0 to 1.

-INPUT-
double X: The input value, from 0 to 1.
&double Result: The output of the curve.

-ERRORS-
Okay
NullArgs
-END-

*********************************************************************************************************************/

static ERR FILTERCURVE_Evaluate(extFilterCurve *Self, struct fc::Evaluate *Args)
{
   if (not Args) return ERR::NullArgs;
   Args->Result = Self->Program->evaluate(Args->X);
   return ERR::Okay;
}

/*********************************************************************************************************************

-ACTION-
GetKey: Reads a curve parameter or its parameter map.

GetKey returns the value of the parameter that the Key addresses, as described in the class documentation.  If the
parameter is driven by a parameter map, the map is returned in the canonical form described for
@FilterEffect.GetKey(), e.g. <code>in=#4021 min=-1 max=1</code>.  Otherwise the value is returned as a number,
<code>true</code> or <code>false</code>, or an enumeration name such as <code>triangle</code>.

Pass an empty Key to retrieve a comma-separated list of the canonical path of every parameter, e.g.
<code>min.operation,rings.wave,rings.frequency,...</code>.  Each entry can be used as a Key.

-INPUT-
strview Key: The path of a parameter, or an empty string to list every parameter.
&str Value: The parameter value, map or path list is returned here.

-ERRORS-
Okay
NullArgs
Search: The Key does not address a parameter.
InvalidValue: A type name in the Key matches more than one sibling.
Syntax: The Key is malformed.
TimeOut: The curve's VectorFilter is locked by another thread, e.g. while it is being drawn.
-END-

*********************************************************************************************************************/

static ERR FILTERCURVE_GetKey(extFilterCurve *Self, struct acGetKey *Args)
{
   if ((not Args) or (not Args->Value)) return ERR::NullArgs;
   return with_filter_lock(curve_filter(Self), false, [&]() {
      return get_filter_curve_key(Self, Args->Key, *Args->Value);
   });
}

//********************************************************************************************************************

static ERR FILTERCURVE_Init(extFilterCurve *Self)
{
   auto filter = curve_filter(Self);
   const bool register_curve = filter and (Self->Owner IS filter) and (Self->Filter != filter);
   if ((not Self->PendingMapFilter) and (not register_curve)) return ERR::Okay;

   return with_filter_lock(filter, false, [&]() {
      if (Self->PendingMapFilter) {
         auto &maps = Self->MapBindings;
         const auto count = maps.size();

         if ((not filter) or (filter->UID != Self->PendingMapFilter)) maps.clear();
         else {
            for (auto &map : maps) {
               if (auto id = std::exchange(map.PendingProducer, 0)) {
                  map.Binding.Reference = pending_map_producer(filter, id);
               }
            }

            std::erase_if(maps, [](const auto &Map) {
               return (Map.Binding.Source IS VSF::REFERENCE) and (not Map.Binding.Reference);
            });
         }

         if (maps.size() != count) install_program(Self, fcurve::program(*Self->Program));
         Self->PendingMapFilter = 0;
         if (not maps.empty()) track_curve_maps(Self, filter);
      }

      if (filter and (Self->Owner IS filter) and (Self->Filter != filter)) {
         filter->Curves.push_back(Self);
         Self->Filter = filter;
      }

      return ERR::Okay;
   });
}

/*********************************************************************************************************************

-METHOD-
ResolveKey: Resolves a curve parameter key to its canonical path.

ResolveKey resolves `Key` using the same rules as #GetKey() and #SetKey(), returning the canonical dot-separated
parameter path in `Result` (for example, `bias` resolves to `bias.bias`).  This is useful for canonicalising key
aliases before comparing or deduplicating bindings.

-INPUT-
strview Key: The parameter path to resolve.
^&string Result: The canonical parameter path is returned here.

-ERRORS-
Okay
NullArgs
Search: The Key does not address a parameter.
InvalidValue: A type name in the Key matches more than one sibling.
Syntax: The Key is malformed.
TimeOut: The curve's VectorFilter is locked by another thread, e.g. while it is being drawn.
-END-

*********************************************************************************************************************/

static ERR FILTERCURVE_ResolveKey(extFilterCurve *Self, struct fc::ResolveKey *Args)
{
   if ((not Args) or (not Args->Result)) return ERR::NullArgs;
   if (Args->Key.empty()) return ERR::NullArgs;

   return with_filter_lock(curve_filter(Self), false, [&]() {
      fcurve::param_ref ref;
      if (auto error = resolve_curve_key(Self, Args->Key, ref); error != ERR::Okay) return error;
      *Args->Result = Self->Program->param_path(ref);
      return ERR::Okay;
   });
}

/*********************************************************************************************************************

-METHOD-
Sample: Evaluates the curve at evenly spaced inputs.

Sample fills `Values` with the output of the curve at inputs spaced evenly from `Min` to `Max` inclusive, which suits
plotting the curve and building lookup tables.  A single value is sampled at `Min`.  If `Min` and `Max` are equal, as
when both are omitted, the range 0 to 1 is used.  Inputs are clamped to the range 0 to 1, and parameters that are
driven by parameter maps use their constant values.

-INPUT-
^array(double) Values: Receives the samples.
double Min: The first input value.
double Max: The last input value.

-ERRORS-
Okay
NullArgs
Args: `Values` is empty.
InvalidValue: `Min` or `Max` is not finite.
-END-

*********************************************************************************************************************/

static ERR FILTERCURVE_Sample(extFilterCurve *Self, struct fc::Sample *Args)
{
   if (not Args) return ERR::NullArgs;
   if (Args->Values.empty()) return ERR::Args;

   double min = Args->Min, max = Args->Max;
   if ((not std::isfinite(min)) or (not std::isfinite(max))) return ERR::InvalidValue;
   if (min IS max) {
      min = 0.0;
      max = 1.0;
   }

   const auto &program = *Self->Program;
   const size_t count = Args->Values.size();
   for (size_t i = 0; i < count; i++) {
      const double x = (count IS 1) ? min : std::lerp(min, max, double(i) / double(count - 1));
      Args->Values[i] = program.evaluate(x);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-ACTION-
SetKey: Sets a curve parameter, or binds a parameter map to it.

SetKey changes the parameter that the Key addresses, as described in the class documentation.  The Value is either a
constant or a parameter map:

<list type="bullet">
<li>A constant is a number, <code>true</code> or <code>false</code>, or an enumeration name such as
<code>triangle</code>.  It must lie within the parameter's range, and replaces any parameter map of the parameter.</li>
<li>A parameter map takes the form described for @FilterEffect.SetKey(), e.g. <code>in=noise min=-1 max=1</code> or
<code>noise -1 1</code>, and is recognised by its spaces or equals signs.  Only numeric parameters can be mapped, and
the endpoints must lie within the parameter's range.  The curve must belong to a @VectorFilter or to an effect within
one, and the producer can be any effect of that filter.</li>
</list>

Pass an empty Value or <code>none</code> to remove a parameter map, restoring the parameter's constant value.
Removing a map that does not exist is not an error.

Changes cannot be made while the curve's filter is rendering.  A successful change marks every effect that reads the
curve as modified, so that the filter is redrawn.  Changing the #Expression removes all parameter maps.

-INPUT-
strview Key: The path of a parameter.
strview Value: A constant, a parameter map definition, or an empty string or <code>none</code> to remove the map.

-ERRORS-
Okay
NullArgs
Search: The Key does not address a parameter, or the <code>in</code> setting names an unknown effect.
InvalidValue: A type name in the Key matches more than one sibling, or the Value is invalid.
OutOfRange: The value or a map endpoint lies outside the parameter's range.
Syntax: The Key or Value is malformed.
NoSupport: The parameter cannot be mapped, or the producer's output format is incompatible.
InvalidState: A parameter map was given for a curve that does not belong to a VectorFilter.
ArrayFull: The curve has reached its limit of 32 parameter maps or its canonical expression would be too long.
InUse: The curve's VectorFilter is currently rendering.
TimeOut: The curve's VectorFilter is locked by another thread, e.g. while it is being drawn.
-END-

*********************************************************************************************************************/

static ERR FILTERCURVE_SetKey(extFilterCurve *Self, struct acSetKey *Args)
{
   if (not Args) return ERR::NullArgs;
   return with_curve_filter(Self, [&]() { return set_filter_curve_key(Self, Args->Key, Args->Value); });
}

/*********************************************************************************************************************

-FIELD-
Expression: The curve definition.

The Expression defines the curve with the language described in the class documentation, e.g.
<code>Min(rings:Wave(frequency=0.05), falloff:Bias(bias=0.4))</code> or a preset such as <code>smooth</code>.  An empty
expression is the identity curve.

Reading the Expression returns the curve in canonical form: presets are expanded, child curves are positional, and
only the parameters that differ from their defaults are listed, including any changes made with #SetKey().  The
canonical form can be assigned to another curve to copy it, excluding parameter maps.

Assigning an Expression removes all parameter maps.  An invalid expression is rejected and the curve is unchanged.

`Bezier(x1, y1, x2, y2)` defines a cubic through (0, 0) and (1, 1) with two control handles.  For explicit
endpoints and multiple segments, supply the first anchor as a pair of coordinates followed by six values per
segment, in the order first handle, second handle, end anchor.  Coordinates range from 0 to 1.  Anchors must
increase in X, and each handle's X must lie between the adjacent anchors.  For input outside the explicit
endpoints, set <code>continuation</code> to `hold` (the default), `linear`, `repeat` or `mirror`.

`ThreePoint(x, y, start, end)` defines a smooth curve through (0, start), (x, y) and (1, end).  All coefficients
are in the unit interval.  The middle X lies between 0.000001 and 0.999999.  The defaults give a straight line.

*********************************************************************************************************************/

static ERR FILTERCURVE_GET_Expression(extFilterCurve *Self, std::string_view &Value)
{
   Value = Self->ExpressionText;
   return ERR::Okay;
}

static ERR FILTERCURVE_SET_Expression(extFilterCurve *Self, const std::string_view &Value)
{
   return with_curve_filter(Self, [&]() -> ERR {
      fcurve::program program;
      std::string message;

      if (auto error = fcurve::parse(Value, program, &message); error != ERR::Okay) {
         kt::Log("FilterCurve").warning("Invalid curve expression: %s.", message.c_str());
         return error;
      }

      const bool mapped = not Self->MapBindings.empty();
      Self->MapBindings.clear();
      auto expression = program.format();
      install_program(Self, std::move(program), std::move(expression));
      curve_modified(Self, mapped);
      return ERR::Okay;
   });
}

//********************************************************************************************************************

static bool effect_curves_allowed(const extFilterEffect *Effect)
{
   const auto filter = Effect->Filter;
   if (filter and filter->Scene and (filter->Scene->Compliance != VSC::NONE)) return false;
   const auto allowed = Effect->FilterExtension->CurvesAllowed;
   return (not allowed) or allowed(Effect);
}

ERR set_effect_curve(extFilterEffect *Effect, uint16_t Slot, objFilterCurve *Value)
{
   return with_filter_lock(Effect->Filter, true, [&]() {
      if (Value) {
         if (Value->classID() != CLASSID::FILTERCURVE) return ERR::InvalidValue;
         if (Value->collecting()) return ERR::MarkedForDeletion;
         if (not effect_curves_allowed(Effect)) return ERR::NoSupport;
      }

      return attach_filter_curve(Effect, Slot, (extFilterCurve *)Value);
   });
}

ERR set_effect_curve_expression(extFilterEffect *Effect, uint16_t Slot, std::string_view Value)
{
   Value = trim_curve_whitespace(Value);
   return with_filter_lock(Effect->Filter, true, [&]() {
      if (Value.empty()) return attach_filter_curve(Effect, Slot, nullptr);
      if (not effect_curves_allowed(Effect)) return ERR::NoSupport;

      if (Value.starts_with('#')) {
         if (not Effect->Filter) return ERR::InvalidState;
         extFilterCurve *curve = nullptr;

         auto error = find_filter_curve(Effect->Filter, Value, curve);
         if (error IS ERR::Search) error = find_filter_curve(Effect->Filter, Value.substr(1), curve);
         if (error != ERR::Okay) return error;
         return attach_filter_curve(Effect, Slot, curve);
      }

      kt::Create<extFilterCurve> curve;
      if (not curve.ok()) return curve.error;

      if (auto error = curve->setOwner(Effect); error != ERR::Okay) return error;
      if (auto error = FILTERCURVE_SET_Expression(curve.get(), Value); error != ERR::Okay) return error;
      if (auto error = InitObject(curve.get()); error != ERR::Okay) return error;

      curve->Implicit = true;

      if (auto error = attach_filter_curve(Effect, Slot, curve.get()); error != ERR::Okay) return error;

      (void)curve.detach();
      return ERR::Okay;
   });
}

//********************************************************************************************************************

#include "filter_curve_def.c"

static const FieldArray clFilterCurveFields[] = {
   { "Expression", FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, FILTERCURVE_GET_Expression, FILTERCURVE_SET_Expression },
   END_FIELD
};

//********************************************************************************************************************

ERR init_filtercurve(void)
{
   clFilterCurve = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTERCURVE),
      fl::Name("FilterCurve"),
      fl::Category(CCF::GRAPHICS),
      fl::Flags(CLF::FIXED_OWNER),
      fl::Actions(clFilterCurveActions),
      fl::Methods(clFilterCurveMethods),
      fl::Fields(clFilterCurveFields),
      fl::Size(sizeof(extFilterCurve)),
      fl::Path(MOD_PATH));

   return clFilterCurve ? ERR::Okay : ERR::AddClass;
}

#ifdef UNIT_TESTS
#include "../tests/unit_filter_curve.cpp"
#endif
