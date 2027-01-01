/*********************************************************************************************************************

Note: This is not an extension of the Vector class.  It is used for the purposes of filter definitions only.

-CLASS-
VectorFilter: Constructs filter pipelines that alter rendered vector graphics.

The VectorFilter class allows post-effect filters to be applied to vectors as they are being rendered.  Filter
support is closely modelled around the SVG standard, and effect results are intended to match that of the standard.
Once created, a filter can be utilised by vector objects through their @Vector.Filter field.  By way of example in
SVG:

<pre>
&lt;circle cx="160" cy="50" r="40" fill="#f00" filter="url(&#35;EffectPipeline)"/&gt;
</pre>

Filter pipelines are constructed from effects based on the @FilterEffect class, such as @CompositeFX and @FloodFX.
Construct a new pipeline by creating effect objects and placing them under the ownership of the VectorFilter that
will be supporting them.  The VectorFilter will detect the filter objects and they will be processed in the order
in which they are added.  It is most optimal to create each pipeline in advance, and a new VectorFilter object should
be created for each pipeline as necessary.

Each reference must name an earlier effect owned by the same filter.  Before drawing the pipeline, the renderer
validates the inputs and effect order.  If validation fails, it logs the affected effect and omits the filter's
output.  By default the last effect supplies the rendered result.  Use @MergeFX to combine multiple branches.

#OutputMode selects an individual surface map for rendering.  #AvailableMaps reports the maps supplied through
#BindMap() or inferred from the first `COMBINED` @LightingFX with both height and albedo inputs.  If no such pair
exists, the first combined light supplies the maps.  Changing the selection preserves cached inputs.

For effects that support parameter maps, use <code>SetKey</code> with <code>effect.parameter</code>.  Identify the
effect by its unique object name or by its numeric object ID prefixed with <code>#</code>.
<code>GetKey</code> returns the canonical binding.  Pass an empty key to list configured bindings by effect ID.

@FilterCurve objects owned by the filter define reusable curve profiles that effects can share.  Their parameters are
addressed through the filter with <code>curve.path</code>, and through an effect's curve slot with
<code>effect.slot.path</code>, e.g. <code>noise.OctaveProfile.rings.frequency</code>.

The filter's output is composited into the target with the blend mode resolved for the client vector, as described
for @Vector.ColourSpace, and the filter's #Opacity is applied at the same time.  The filter's own #ColourSpace
governs effect processing only and does not affect how the output is composited.

#Precision defaults to `SDR`.  Set it to `HDR` to enable floating-point colour on effects that support it.
Other colour effects continue to use 8-bit images.  Before an 8-bit effect
or scene composition, linear RGB is clamped to the range 0 to 1 and encoded as sRGB.  Use #Evaluate() to read the
unclipped values of a floating-point result.

Effects can read content that lies beyond the edges of the page, within the filter region, so a filtered vector that
touches or crosses a page edge is processed as if the page were larger.  Samples outside of the filter region are
transparent black.  The output is clipped to the page and any clipping imposed by container viewports.

If the processing region or the pipeline exceeds an internal resource limit, the renderer logs the failure and
omits the filter output.  Processing margins are preserved for successful renders.

A pipeline can also be drawn independently of any vector.  #RenderTo() draws the result into a bitmap, and
#Evaluate() reads it as floating point samples, which includes the scalar fields and vector maps produced by numerical
effects.  #ExtractPaths() converts scalar fields into vector contour paths at selected levels.  These methods allow
a filter to serve as a general purpose image and field processor, for instance to bake textures, height maps and
distance fields in advance.

It is important to note that filter effects are CPU intensive tasks and real-time performance may be disappointing.
If this is an issue, consider pre-rendering the filter effects in advance and caching the results in memory or files.

It is a requirement that VectorFilter objects are owned by the @VectorScene they are targeting.

-END-

*********************************************************************************************************************/

#include "marching_squares.h"

static ERR access_offscene_target(objBitmap *, std::optional<ScopedObjectAccess> &);
static ERR access_offscene_source(objBitmap *, std::optional<ScopedObjectAccess> &);
static size_t offscene_components(filter_surface_format);
template<class FUNCTION>
static void for_offscene_pixels(const filter_surface_view &, int, int, FUNCTION);
static void write_offscene_bitmap(const filter_surface_view &, objBitmap *, NMC);
static void write_offscene_grey16(const filter_surface_view &, objBitmap *);
static ERR extract_offscene_paths(const filter_surface_view &, int, int, std::span<const double>, double, double,
   std::vector<PathCommand> &, std::vector<size_t> &);

//********************************************************************************************************************

extVectorFilter::extVectorFilter(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept :
   objVectorFilter(ClassPtr, ObjectID), Interface(&glFilterInterface)
{
   Units          = VUNIT::BOUNDING_BOX;
   PrimitiveUnits = VUNIT::UNDEFINED;
   Opacity        = 1.0;
   X              = Unit(-0.1, FD_SCALED); // -10% default as per SVG requirements
   Y              = Unit(-0.1, FD_SCALED);
   Width          = Unit(1.2, FD_SCALED);  // +120% default as per SVG requirements
   Height         = Unit(1.2, FD_SCALED);
   AspectRatio    = VFA::MEET; // Scale X/Y values independently
   ColourSpace    = VCS::SRGB; // sRGB is preferred for speed.  The SVG class changes this to linear by default.
}

//********************************************************************************************************************

extVectorFilter::~extVectorFilter()
{
   if (Render or Composing) {
      kt::Log().warning(ERR::InUse);
      return;
   }

   release_filter_curves(this); // Before Effects is detached, so that effect-owned curves lose their maps
   auto detached = std::exchange(Effects, {});
   ParamMaps.clear();
   std::vector<OBJECTID> ids;
   ids.reserve(detached.size());
   for (auto effect : detached) {
      ids.push_back(effect->UID);
      clear_filter_references(effect);
      release_feedbackfx_state(effect);
      effect->Filter = nullptr;
      effect->Prev   = effect->Next = nullptr;
      effect->Target = nullptr;
   }

   GraphRevision++;

   filter_modified(this);

   release_filter_surface(this, LastOutput);

   if (ComposingCacheEntry) StepCache->unpin(std::exchange(ComposingCacheEntry, nullptr));
   if (StepCache) StepCache->clear();

   auto surfaces = std::exchange(FreeSurfaces, nullptr);
   SurfaceBytes = 0;
   FeedbackBytes = 0;
   auto source_scene = std::exchange(SourceScene, nullptr);

   while (surfaces) {
      auto slot = surfaces;
      surfaces = slot->Next;
      delete slot;
   }

   if (source_scene) FreeResource(source_scene);

   // Callbacks and deferred destruction can change ownership while the detached effects are being freed.
   for (auto id : ids) {
      if (auto effect = GetObjectPtr(id); effect and (effect->Owner IS this)) FreeResource(id);
   }
}

/*********************************************************************************************************************

-METHOD-
BindMap: Associates a surface map with an effect owned by this filter.

BindMap names the effect that supplies one of the surface maps that can be selected with #OutputMode.  By default the
filter discovers its maps from the first @LightingFX of type `COMBINED`, preferring one that references both a height
input and an albedo.  The first explicit binding disables that discovery for every map, so all of the maps that
are required must then be bound by the client.  If `NORMAL` is not bound, normals are derived from the `BUMP` height
field.

Discovered material maps are the results bound to the lighting effect, read before any transfer curve or lighting is
applied.  A uniform setting such as @LightingFX.Roughness has no map to discover, and neither the range of a parameter
map nor the fallback for its uncovered pixels is exported.  Bind a @MathFX or @FloodFX result to export those values.

Binding a map replaces any previous binding for it.  Set `Effect` to `NULL` to clear one binding while keeping
discovery disabled.  Call BindMap with `FINAL` and a `NULL` `Effect` to clear all bindings and restore discovery.

`Effect` must be an initialised effect of this filter.  `DIFFUSE` and `NORMAL` require an effect that produces an
image; the other maps also accept a scalar field.  The effect's result is exported as it stands, so a bound effect
need not be the last in the pipeline.  A bound `NORMAL` image is read with Y-down image axes and is converted to the
application's normal convention on export.  If the effect is later removed from the filter, its binding is cleared.

`Channel` selects the channel to read from an image for `AO`, `ROUGHNESS`, `METALLIC` and `REFLECTIVITY`.  It is
ignored for the other maps; `BUMP` always reads height from the alpha channel.  Channel values are:

!MCH

If the current #OutputMode is no longer available after the change, it reverts to `FINAL`.

-INPUT-
int(VFM) Map: A single surface map to bind, or `FINAL` to clear all bindings.
obj(FilterEffect) Effect: The effect that supplies the map, or `NULL` to clear the binding.
int(MCH) Channel: The channel to read from an image for a material map.

-ERRORS-
Okay
NullArgs
InvalidValue: `Map` or `Channel` is invalid, or `Effect` is not an initialised effect of this filter.
NoSupport: The effect produces an incompatible format.
InUse: The filter is drawing.
-END-

*********************************************************************************************************************/

static ERR VECTORFILTER_BindMap(extVectorFilter *Self, struct vf::BindMap *Args)
{
   if (not Args) return ERR::NullArgs;
   if (Self->Render or Self->Composing) return ERR::InUse;

   auto &maps = Self->SurfaceMaps;
   if (Args->Map IS VFM::FINAL) {
      if (Args->Effect) return ERR::InvalidValue;
      maps.Maps = {};
      maps.Explicit = false;
   }
   else {
      if ((not filter_map_bindings::valid(Args->Map)) or (Args->Channel < MCH::RED) or
          (Args->Channel > MCH::LUMINANCE)) return ERR::InvalidValue;

      if (auto effect = Args->Effect) {
         if ((std::ranges::find(Self->Effects, effect) IS Self->Effects.end()) or effect->collecting() or
             (not effect->initialised())) return ERR::InvalidValue;
         const auto kind = ((Args->Map IS VFM::DIFFUSE) or (Args->Map IS VFM::NORMAL)) ?
            filter_input_kind::IMAGE : filter_input_kind::SCALAR_MAP;

         if (auto error = validate_filter_producer_format(Self, { .Kind = kind }, effect); error != ERR::Okay) {
            return error;
         }
      }

      maps.Explicit = true;
      maps[Args->Map] = { Args->Effect, Args->Channel };
   }

   if ((Self->OutputMode & available_filter_maps(Self)) IS VFM::NIL) Self->OutputMode = VFM::FINAL;
   filter_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
Evaluate: Computes the pipeline's result as an array of floating point samples, without a scene.

Evaluate draws the pipeline off-scene, as described for #RenderTo(), over an output area of `Width` x `Height` pixels,
and copies the result of the last effect into `Samples`.  This is the means of reading numerical results such as
scalar fields and vector maps, and the last effect can produce any result format.

Samples are stored in rows from the top-left of the output area, with `Width` pixels per row and no padding.  The
number of floats per pixel depends on the result format of the last effect:

<list type="bullet">
<li>A scalar field stores one float per pixel.</li>
<li>A vector map stores two floats per pixel, X followed by Y.</li>
<li>An RGBA image stores four floats per pixel in red, green, blue and alpha order.  Alpha is straight and
ranges from 0 to 1.  A floating-point colour result returns unclipped linear RGB.  An 8-bit result returns sRGB
components scaled to the range 0 to 1.</li>
</list>

`Samples` must hold exactly `Width * Height` times the number of floats per pixel.  Image pixels that lie outside of the
filter region or the last effect's subregion are transparent black.  Numerical pixels outside of those areas hold the
last effect's clipping value, which is NaN for most effects and zero for effects that fill their output, such as
@FlowFX and @ScatterFX.

The following reads a 64 x 64 scalar field:

<pre>
local field = array&lt;float, 64 * 64&gt;
check filter.mtEvaluate(64, 64, nil, field)
</pre>

-INPUT-
int Width: Width of the output area in pixels, from 1 to 65535.
int Height: Height of the output area in pixels, from 1 to 65535.
obj(Bitmap) Source: Optional packed 32-bit bitmap for `SourceGraphic` and `SourceAlpha`, aligned to the top-left.
^array(float) Samples: Receives the result, in rows of `Width` pixels.

-ERRORS-
Okay
NullArgs
Args: `Samples` does not hold exactly the number of floats that the result requires.
NotInitialised: The filter has not been initialised.
FieldNotSet: The filter has no effects.
OutOfRange: `Width` or `Height` is outside of the permitted range.
InvalidObject: `Source` is not a packed 32-bit bitmap with 8-bit channels.
Recursion: The filter is already drawing.
AllocMemory: The output area exceeds the filter's storage limits.
-END-

*********************************************************************************************************************/

static ERR VECTORFILTER_Evaluate(extVectorFilter *Self, struct vf::Evaluate *Args)
{
   kt::Log log;

   if (not Args) return log.warning(ERR::NullArgs);
   if (not Self->initialised()) return log.warning(ERR::NotInitialised);
   if (Self->Effects.empty()) return log.warning(ERR::FieldNotSet);
   if ((Args->Width < 1) or (Args->Height < 1) or (Args->Width > 0xffff) or (Args->Height > 0xffff)) {
      return log.warning(ERR::OutOfRange);
   }

   std::optional<ScopedObjectAccess> source_lock;
   if (auto error = access_offscene_source(Args->Source, source_lock); error != ERR::Okay) return error;

   // Check the sample count before drawing, using the result format of the current graph.

   filter_plan plan;
   if (auto error = prepare_filter_plan(Self, plan, filter_output_format::ANY); error != ERR::Okay) return error;
   const auto pixels = size_t(Args->Width) * size_t(Args->Height);
   const auto expected = pixels * offscene_components(plan.Final->Format);
   if (Args->Samples.size() != expected) {
      log.warning("Samples holds %zu floats; a %dx%d result requires %zu.", Args->Samples.size(), Args->Width,
         Args->Height, expected);
      return ERR::Args;
   }

   const int width = Args->Width, height = Args->Height;
   auto samples = Args->Samples;

   filter_offscene_request request = {
      .Width = width, .Height = height, .Source = Args->Source, .Output = filter_output_format::ANY,
      .Time = Self->Scene->Time,
      .Deliver = [&](const filter_step &Step) -> ERR {
         const auto components = offscene_components(Step.Format);
         if (samples.size() != pixels * components) return log.warning(ERR::InvalidState);

         const auto &view = Step.Result;
         if (Step.Format IS filter_surface_format::RGBA8) {
            std::fill(samples.begin(), samples.end(), 0.0f);
            if (not view.Bitmap) return ERR::Okay;
            const auto &format = *view.Bitmap->ColourFormat;
            const int r = format.RedPos >> 3, g = format.GreenPos >> 3;
            const int b = format.BluePos >> 3, a = format.AlphaPos >> 3;
            for_offscene_pixels(view, width, height, [&](int X, int Y, int LX, int LY) {
               const auto pixel = view.row(LY) + std::ptrdiff_t(LX) * 4;
               auto out = samples.data() + (std::ptrdiff_t(Y) * width + X) * 4;
               out[0] = pixel[r] * (1.0f / 255.0f);
               out[1] = filter_output_green(Step.Operation.NormalOutput, pixel[g], pixel[a]) * (1.0f / 255.0f);
               out[2] = pixel[b] * (1.0f / 255.0f);
               out[3] = pixel[a] * (1.0f / 255.0f);
            });
            return ERR::Okay;
         }

         std::fill(samples.begin(), samples.end(), filter_clip_value(Step));
         for_offscene_pixels(view, width, height, [&](int X, int Y, int LX, int LY) {
            const auto pixel = (const float *)view.row(LY) + std::ptrdiff_t(LX) * components;
            std::copy_n(pixel, components, samples.data() + (std::ptrdiff_t(Y) * width + X) * components);
         });

         return ERR::Okay;
      }
   };

   return render_filter_offscene(Self, request);
}

/*********************************************************************************************************************

-METHOD-
ExtractPaths: Extracts vector contour paths from a scalar-field filter pipeline, without a scene.

ExtractPaths evaluates the pipeline off-scene as described for #RenderTo(), and traces the result of its last effect
at each value in `Levels`.  The last effect must produce a scalar field.  To trace an image channel, append a
@ChannelFX in `EXTRACT` mode.  The owning @VectorScene is not drawn, and strict SVG compliance does not prevent this
method from evaluating an otherwise compliant pipeline.

The output area maps to user coordinates from (0, 0) to (`Width`, `Height`), with samples at pixel centres.  A final
effect with a reduced resolution is reconstructed on this grid before extraction.  Contours remain open where they
meet the output or filter region boundary, or cells containing NaN or infinite samples.  Closed contours include a
`ClosePath` command.  Polylines do not repeat the first vertex; a fitted loop ends its final curve at the start
before closing.

`Target` must be an initialised @VectorPath, @VectorGroup or @VectorViewport.  For a path, all levels replace its
commands; no crossings clears the path.  For a container, one new child VectorPath is appended for every requested
level, in the supplied order, including an empty path for a level without crossings.  Existing children are retained.
The coordinates are authored in the target's local space; its existing placement, transforms and styling still apply.

`Tolerance` controls iterative Douglas-Peucker simplification in user units.  Zero removes only redundant collinear
vertices.  Positive `Smoothness` fits cubic Bezier curves before simplification, preserving turns over 60 degrees.
The fitting error in user units is `max(Tolerance, 0.05) * (1 + 3 * Smoothness)`.  Smooth closed loops have matching
first derivatives at their seam.  At most 256 levels and 1,000,000 output commands are accepted per call.  Contour
collection is also bounded before simplification, so a complex field can exceed the limit even when the simplified
paths would be small.

Evaluation and extraction finish before the target is changed.  On failure, existing target geometry is retained;
any children created by this call are removed.  The filter's #Opacity is not applied to the resulting geometry.

<pre>
local group = viewport.new('VectorGroup', {})
check filter.mtExtractPaths(256, 256, source, group, array&lt;double&gt; { -4, 0, 8 }, 0.5, 0)
</pre>

-INPUT-
int Width: Width of the evaluation area in pixels, from 1 to 65535.
int Height: Height of the evaluation area in pixels, from 1 to 65535.
obj(Bitmap) Source: Optional packed 32-bit bitmap for `SourceGraphic` and `SourceAlpha`, aligned to the top-left.
obj(Vector) Target: Initialised VectorPath, VectorGroup or VectorViewport that receives the extracted paths.
array(double) Levels: From 1 to 256 finite iso-values, in the desired output order.
double Tolerance: Simplification tolerance in user units, at least zero.
double Smoothness: Curve smoothing factor from 0 to 1.  Zero emits polylines; positive values fit cubic Bezier curves.

-ERRORS-
Okay
NullArgs
NotInitialised: The filter has not been initialised.
FieldNotSet: The filter has no effects.
Args: `Levels` is empty.
OutOfRange: Dimensions, level count, tolerance or smoothness are outside their permitted ranges.
InvalidValue: A level, tolerance or smoothness is not finite.
InvalidObject: `Target` is not an initialised supported vector, or `Source` is not a packed 32-bit bitmap.
NoSupport: The final effect is not scalar.
Recursion: The filter is already drawing.
BufferOverflow: Contour collection or output commands exceed the safety ceiling.
AllocMemory: Evaluation exceeds the filter's storage limits.
MarkedForDeletion

-TAGS-
mutates-input, creates-resource, copies-input
-END-

*********************************************************************************************************************/

static ERR VECTORFILTER_ExtractPaths(extVectorFilter *Self, struct vf::ExtractPaths *Args)
{
   kt::Log log;

   if (not Args or not Args->Target) return log.warning(ERR::NullArgs);
   if (not Self->initialised()) return log.warning(ERR::NotInitialised);
   if (Self->Effects.empty()) return log.warning(ERR::FieldNotSet);
   if (Self->Render or Self->Composing) return log.warning(ERR::Recursion);

   if (Args->Width < 1 or Args->Height < 1 or Args->Width > 0xffff or Args->Height > 0xffff) {
      return log.warning(ERR::OutOfRange);
   }

   if (Args->Levels.empty()) return log.warning(ERR::Args);
   if (Args->Levels.size() > 256) return log.warning(ERR::OutOfRange);

   if (not std::isfinite(Args->Tolerance) or not std::isfinite(Args->Smoothness)) {
      return log.warning(ERR::InvalidValue);
   }

   if (Args->Tolerance < 0 or Args->Smoothness < 0 or Args->Smoothness > 1) return log.warning(ERR::OutOfRange);

   for (double level : Args->Levels) if (not std::isfinite(level)) return log.warning(ERR::InvalidValue);

   auto target = Args->Target;
   ScopedObjectAccess target_lock(target);
   if (not target_lock.granted()) return log.warning(target_lock.error);
   if (not target->initialised() or (target->classID() != CLASSID::VECTORPATH and
       target->classID() != CLASSID::VECTORGROUP and target->classID() != CLASSID::VECTORVIEWPORT)) {
      return log.warning(ERR::InvalidObject);
   }
   std::optional<ScopedObjectAccess> source_lock;
   if (auto error = access_offscene_source(Args->Source, source_lock); error != ERR::Okay) return error;

   filter_plan plan;
   if (auto error = prepare_filter_plan(Self, plan, filter_output_format::ANY); error != ERR::Okay) return error;
   if (plan.Final->Format != filter_surface_format::SCALAR_F32) {
      return log.warning(ERR::NoSupport);
   }

   // Copy caller-owned levels before drawing, since draw callbacks can edit the original array.

   const std::vector<double> levels(Args->Levels.begin(), Args->Levels.end());
   std::vector<PathCommand> commands;
   std::vector<size_t> offsets;
   filter_offscene_request request = {
      .Width = Args->Width, .Height = Args->Height, .Source = Args->Source, .Output = filter_output_format::ANY,
      .Time = Self->Scene->Time,
      .Deliver = [&](const filter_step &Step) -> ERR {
         if (Step.Format != filter_surface_format::SCALAR_F32) return ERR::InvalidState;
         return extract_offscene_paths(Step.Result, Args->Width, Args->Height, levels, Args->Tolerance,
            Args->Smoothness, commands, offsets);
      }
   };
   if (auto error = render_filter_offscene(Self, request); error != ERR::Okay) return error;
   if (target->collecting()) return ERR::MarkedForDeletion;

   if (target->classID() IS CLASSID::VECTORPATH) {
      return commands.empty() ? acClear(target) : ((objVectorPath *)target)->setCommandList(commands);
   }

   std::vector<OBJECTID> children;
   children.reserve(levels.size());
   bool committed = false;
   auto rollback = kt::Defer([&]() {
      if (not committed) for (auto i = children.rbegin(); i != children.rend(); ++i) FreeResource(*i);
   });
   for (size_t i = 0; i < levels.size(); ++i) {
      objVectorPath::create child { fl::Owner(target->UID) };
      if (not child.ok()) return child.error;
      const auto level_commands = std::span<const PathCommand>(commands).subspan(offsets[i],
         offsets[i + 1] - offsets[i]);
      if (not level_commands.empty()) {
         if (auto error = child->setCommandList(level_commands); error != ERR::Okay) return error;
      }
      children.push_back(child->UID);
      child.detach();
   }
   committed = true;
   return ERR::Okay;
}

/*********************************************************************************************************************

-ACTION-
GetKey: Read the parameter maps bound to the filter's effects, or the parameters of its curves.

GetKey reports parameter maps on behalf of the filter's effects, so that a binding can be read without first
acquiring the effect.  The Key takes the form <code>effect.parameter</code>, where the effect is identified by its
unique object name or by its numeric object ID prefixed with <code>#</code>, e.g. <code>bricks.JointWidth</code> or
<code>#4021.jointWidth</code>.  The Key is first split at its last full stop, so effect names that contain a full stop
are permitted.  Effect names and parameter names are case-insensitive.

The binding is returned in the canonical form described for @FilterEffect.GetKey(), e.g.
<code>in=SourceGraphic min=2 max=12</code>.

Curve parameters are read with the key forms described for #SetKey(), and are returned as described for
@FilterCurve.GetKey().

Pass an empty Key to retrieve a comma-separated list of every binding in the filter, e.g.
<code>#4021.JointWidth,#4021.HueJitter,#4025.Jitter</code>.  Each entry names the effect by object ID and the
parameter by field name, and can be used as a Key.  The parameter maps of the filter's curves follow, each named by
the curve's object ID and the canonical path of the parameter, e.g. <code>#4030.rings.shape</code>.  The list is
empty if no parameters are bound.

-INPUT-
strview Key: An <code>effect.parameter</code> or curve reference, or an empty string to list all bindings.
&str Value: The binding or binding list is returned here.

-ERRORS-
Okay
NullArgs: The Key has no full stop, or the effect or parameter part is empty.
Search: No effect matches the reference, or the named parameter has no binding.
InvalidValue: The effect name is ambiguous, or the object ID does not refer to an effect of this filter.
NoSupport: The effect does not support a parameter map for the named parameter.
FieldNotSet: The effect's curve slot has no curve.
-END-

*********************************************************************************************************************/

static ERR VECTORFILTER_GetKey(extVectorFilter *Self, struct acGetKey *Args)
{
   if ((not Args) or (not Args->Value)) return ERR::NullArgs;

   auto &value = *Args->Value;
   auto key = Args->Key;
   #ifdef UNIT_TESTS
      if (key IS "@test-cache-bytes") {
         value = std::to_string(Self->StepCache ? Self->StepCache->bytes() : 0);
         return ERR::Okay;
      }
      if ((key IS "@test-cache-hits") or (key IS "@test-cache-misses")) {
         const auto cache = Self->StepCache.get();
         const auto hits = key IS "@test-cache-hits";
         value = std::to_string(cache ? (hits ? cache->TestLastHits : cache->TestLastMisses) : 0);
         return ERR::Okay;
      }
      if (key IS "@test-feedback-bytes") {
         value = std::to_string(Self->FeedbackBytes);
         return ERR::Okay;
      }
      if (key IS "@test-surface-bytes") {
         value = std::to_string(Self->SurfaceBytes);
         return ERR::Okay;
      }
   #endif

   if (key.empty()) {
      value.clear();
      for (const auto &binding : Self->ParamMaps) {
         if (not value.empty()) value += ',';
         value += '#';
         value += std::to_string(binding.Consumer->UID);
         value += '.';
         value += binding.Desc->Name;
      }
      for (const auto curve : Self->Curves) {
         for (const auto &binding : curve->MapBindings) {
            if (not value.empty()) value += ',';
            value += '#';
            value += std::to_string(curve->UID);
            value += '.';
            value += curve->Program->param_path(binding.Ref);
         }
      }
      return ERR::Okay;
   }

   filter_key_route route;
   if (auto error = resolve_filter_key(Self, key, route); error != ERR::Okay) return error;
   if (route.Curve) return get_filter_curve_key(route.Curve, route.Key, value);
   return get_filter_param(route.Effect, route.Key, value);
}

/*********************************************************************************************************************

-ACTION-
SetKey: Bind a parameter map to a parameter of one of the filter's effects, or configure one of its curves.

SetKey configures parameter maps on behalf of the filter's effects, which is convenient when the effects are
identified by name.  The Key takes the form <code>effect.parameter</code>, where the effect is identified by its
unique object name or by its numeric object ID prefixed with <code>#</code>, e.g. <code>bricks.JointWidth</code> or
<code>#4021.jointWidth</code>.  The Key is first split at its last full stop, so effect names that contain a full stop
are permitted.  Effect names and parameter names are case-insensitive.

The Value and the behaviour of the binding are identical to @FilterEffect.SetKey(), which describes the settings in
full.  For example, the following binds the joint width of a paving effect to the red channel of an earlier effect:

<pre>filter.acSetKey('bricks.JointWidth', 'in=noise min=1 max=6 channel=red')</pre>

Pass an empty Value or <code>none</code> to remove the binding.  Use #GetKey() to read a binding back in canonical
form.

If the Key does not name a parameter map of an effect, it can address the parameters of a @FilterCurve in one of
two forms.  <code>effect.slot.path</code> forwards <code>slot.path</code> to @FilterEffect.SetKey(), which passes the
path to the curve bound to the named curve slot of the effect, e.g. <code>noise.OctaveProfile.rings.frequency</code>.
<code>curve.path</code> addresses a curve owned by the filter by its name or by its numeric object ID prefixed with
<code>#</code>.  The path and the Value are interpreted as described for @FilterCurve.SetKey().

-INPUT-
strview Key: An <code>effect.parameter</code> or curve reference.
strview Value: The binding definition, a curve parameter value, or an empty string or <code>none</code> to remove the
binding.

-ERRORS-
Okay
NullArgs: The Key has no full stop, or the effect or parameter part is empty.
Search: No effect matches the reference, or the <code>in</code> setting names an unknown effect.
InvalidValue: The effect reference is ambiguous or not an effect of this filter, or the Value is invalid.
InUse: The filter is currently rendering.
NoSupport: The effect does not support a parameter map for the named parameter.
Syntax: The Value is malformed.
OutOfRange: An endpoint lies outside the parameter's permitted range.
FieldNotSet: The effect's curve slot has no curve.
-END-

*********************************************************************************************************************/

static ERR VECTORFILTER_SetKey(extVectorFilter *Self, struct acSetKey *Args)
{
   if (not Args) return ERR::NullArgs;
   filter_key_route route;

   if (auto error = resolve_filter_key(Self, Args->Key, route); error != ERR::Okay) return error;
   if (route.Curve) return set_filter_curve_key(route.Curve, route.Key, Args->Value);
   return set_filter_param(route.Effect, route.Key, Args->Value);
}

//********************************************************************************************************************

static ERR VECTORFILTER_Init(extVectorFilter *Self)
{
   kt::Log log;

   if ((int(Self->Units) <= 0) or (int(Self->Units) >= int(VUNIT::END))) {
      return log.warning(ERR::OutOfRange);
   }

   if (not Self->Scene) {
      if (Self->Owner->classID() IS CLASSID::VECTORSCENE) Self->Scene = (extVectorScene *)Self->Owner;
      else return log.warning(ERR::UnsupportedOwner);
   }

   return ERR::Okay;
}

//********************************************************************************************************************

static ERR VECTORFILTER_NewChild(extVectorFilter *Self, struct acNewChild *Args)
{
   if ((not Args) or (not Args->Object)) return ERR::NullArgs;

   if (Self->collecting()) return ERR::MarkedForDeletion;

   if (Args->Object->Class->BaseClassID IS CLASSID::FILTEREFFECT) {
      auto effect = (extFilterEffect *)Args->Object;
      if (effect->Filter IS Self) return ERR::Okay;

      if (effect->initialised()) return ERR::Immutable;

      if (effect->Filter) {
         clear_filter_references(effect);
         unlink_filter_effect(effect);
      }

      auto prev = Self->Effects.empty() ? nullptr : Self->Effects.back();
      Self->Effects.push_back(effect);
      effect->Filter = Self;
      effect->Prev = prev;
      effect->Next = nullptr;
      if (prev) prev->Next = effect;
      Self->GraphRevision++;
   }

   return ERR::Okay;
}

//********************************************************************************************************************

static ERR VECTORFILTER_NewOwner(extVectorFilter *Self, struct acNewOwner *Args)
{
   if (Args->NewOwner->classID() IS CLASSID::VECTORSCENE) {
      Self->Scene = (extVectorScene *)Args->NewOwner;
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
RenderTo: Draws the pipeline into a bitmap, without a scene.

RenderTo draws the filter pipeline independently of any vector, and replaces the content of `Target` with the result.
This allows a filter to be used as a general purpose image processor, for instance to bake textures, height maps and
normal maps in advance.  The filter must be initialised, but it does not need to be referenced by a vector and the
@VectorScene that owns it is not drawn.

The dimensions of `Target` define the output area, and the user space of the pipeline maps one-to-one to its pixels
from the top-left corner.  The output area also serves as the bounding box of the client, so the default filter
region of an SVG filter extends 10% beyond each side of the bitmap.  Effects are processed as they would be for a
vector at (0, 0) of the same size on a page with the dimensions of `Target`, including processing margins beyond its
edges.

If a `Source` bitmap is provided, its pixels supply `SourceGraphic` and `SourceAlpha`, aligned to the top-left of the
output area.  Its clipping region is respected and its colour space and alpha representation are converted as
necessary.  Without a `Source`, `SourceGraphic` is transparent.  `BackgroundImage` and `BackgroundAlpha` are always
transparent.  `Source` and `Target` can refer to the same bitmap.

Every pixel within the clipping region of `Target` is replaced, including transparent results.  The #Opacity of the
filter is not applied.  The colour space and premultiplied state of `Target` are respected.

A packed 32-bit target accepts an image or a surface map.  A 16-bit `BMF::GREYSCALE` target accepts a scalar
final effect or a bump, occlusion, roughness, metallic or reflectivity map selected with #OutputMode.  Scalar
samples are clamped to [0,1] and rounded to the nearest 16-bit grey value.  Unpainted and non-finite samples
become zero.  Use #Evaluate() to read unclamped values or vector fields.

-INPUT-
obj(Bitmap) Target: A packed 32-bit or 16-bit `BMF::GREYSCALE` bitmap whose dimensions define the output area.
obj(Bitmap) Source: Optional.  A packed 32-bit bitmap that supplies `SourceGraphic` and `SourceAlpha`.

-ERRORS-
Okay
NullArgs
NotInitialised: The filter has not been initialised.
FieldNotSet: The filter has no effects.
InvalidObject: The target or source bitmap has an unsupported format.
OutOfRange: The dimensions of `Target` are outside of the permitted range.
NoSupport: The selected result is incompatible with the target format.
Recursion: The filter is already drawing.
AllocMemory: The output area exceeds the filter's storage limits.
-END-

*********************************************************************************************************************/

static ERR VECTORFILTER_RenderTo(extVectorFilter *Self, struct vf::RenderTo *Args)
{
   kt::Log log;

   if ((not Args) or (not Args->Target)) return log.warning(ERR::NullArgs);
   if (not Self->initialised()) return log.warning(ERR::NotInitialised);
   if (Self->Effects.empty()) return log.warning(ERR::FieldNotSet);

   std::optional<ScopedObjectAccess> target_lock;
   if (auto error = access_offscene_target(Args->Target, target_lock); error != ERR::Okay) return error;

   auto target = Args->Target;
   if ((target->Width < 1) or (target->Height < 1) or (target->Width > 0xffff) or (target->Height > 0xffff)) {
      return log.warning(ERR::OutOfRange);
   }

   std::optional<ScopedObjectAccess> source_lock;
   if (auto error = access_offscene_source(Args->Source, source_lock); error != ERR::Okay) return error;

   const bool grey16 = (target->Flags & BMF::GREYSCALE) != BMF::NIL;
   filter_offscene_request request = {
      .Width = target->Width, .Height = target->Height, .Source = Args->Source,
      .Output = grey16 ? filter_output_format::SCALAR_F32 : filter_output_format::RGBA8,
      .Time = Self->Scene->Time,
      .Deliver = [&](const filter_step &Step) -> ERR {
         if (grey16) write_offscene_grey16(Step.Result, target);
         else if (Step.Format IS filter_surface_format::RGBA_F32) write_hdr_bitmap(Step.Result, target);
         else write_offscene_bitmap(Step.Result, target, Step.Operation.NormalOutput);
         return ERR::Okay;
      }
   };

   return render_filter_offscene(Self, request);
}

/*********************************************************************************************************************

-FIELD-
AspectRatio: Selects per-axis or diagonal scaling for bounding box units.

AspectRatio affects the filter region when #Units is `BOUNDING_BOX`, and the effects that support it when
#PrimitiveUnits is `BOUNDING_BOX`.  The default is `MEET`, which scales horizontal values by the width of the bounding
box and vertical values by its height, as per the SVG standard.

The `NONE` option is a Kōtuku extension that scales all values by the normalised diagonal of the bounding box, i.e.
`sqrt(width^2 + height^2) / sqrt(2)`.  This is the same formula used by a scaled stroke width.  A blur radius or
offset then covers the same distance on both axes for any shape, which is preferable for effects such as glows and
drop shadows.  For the filter region, the #X, #Y, #Width and #Height values are measured from the edges of the
bounding box, so the default region adds a margin of 10% of the normalised diagonal to every side.

The following effects support `NONE`: @BlurFX, @CellStructureFX (with a @CellStructureFX.CellSize), @LightingFX and
@TransformFX.

*********************************************************************************************************************/

static ERR VECTORFILTER_SET_AspectRatio(extVectorFilter *Self, VFA Value)
{
   Self->AspectRatio = Value;
   filter_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
AvailableMaps: Surface maps that can be selected with #OutputMode.
Lookup: VFM

*********************************************************************************************************************/

static ERR VECTORFILTER_GET_AvailableMaps(extVectorFilter *Self, VFM &Value)
{
   Value = available_filter_maps(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ColourSpace: The colour space of the filter graphics (SRGB or linear RGB).

By default, colour filters are processed in SRGB format.  This is the same colour space as used by the rest of the
graphics system, which means that no special conversion is necessary prior to and post filter processing.  However,
linear RGB is better suited for producing high quality results at a cost of speed.

8-bit intermediate images use sRGB encoding.  When `LINEAR_RGB` is selected, effects that honour this
setting decode their inputs, process them in linear RGB and encode the result for storage.  These are @BlurFX,
@ColourFX, @CompositeFX, @ConvolveFX, @DisplacementFX (for the displacement map), @LightingFX, @MergeFX,
@MorphologyFX, @RemapFX, @GradeFX and @ScatterFX.

Floating-point colour images use linear RGB.  @ToneMapFX always processes colour in linear RGB and selects its
output encoding with @ToneMapFX.OutputMode.

Colours that are input values, such as the colour of a @FloodFX, are stored as given and are not converted.

This setting applies only to the processing of effects within the pipeline.  The composite of the filter's output into
the target is governed by the client vector's @Vector.ColourSpace.

An effect can override this setting with its own @FilterEffect.ColourSpace, which is the SVG equivalent of
`color-interpolation-filters` on a filter primitive.

The SVG standard defaults to linear RGB for filter effects, so the SVG parser selects `LINEAR_RGB` unless the
`color-interpolation-filters` attribute states otherwise.  Filters created through the API retain the SRGB default.

*********************************************************************************************************************/

static ERR VECTORFILTER_SET_ColourSpace(extVectorFilter *Self, VCS Value)
{
   Self->ColourSpace = Value;
   filter_modified(Self);
   return ERR::Okay;
}

static void write_filter_xml_resolution(filter_xml_element &Element, const extFilterEffect &Effect)
{
   const bool kotuku = Element.Name.starts_with("xvg:");
   const auto resolution_scale = kotuku ? "resolutionScale" : "xvg:resolutionScale";
   const auto scale_filter = kotuku ? "scaleFilter" : "xvg:scaleFilter";
   if (Effect.ResolutionScale != 1.0) Element.attribute(resolution_scale, Effect.ResolutionScale);

   switch (Effect.ScaleFilter) {
      case VSM::NEIGHBOUR: Element.attribute(scale_filter, "neighbour"); break;
      case VSM::BILINEAR:  Element.attribute(scale_filter, "bilinear"); break;
      case VSM::BICUBIC:   Element.attribute(scale_filter, "bicubic"); break;
      default: break;
   }
}

static ERR describe_filter_xml(extFilterEffect *Effect, filter_xml_element &Element)
{
   ERR error = ERR::Okay;
   switch (Effect->classID()) {
      case CLASSID::BLURFX:         error = blur_xml(*Effect, Element); break;
      case CLASSID::CELLULARFX:     error = cellular_xml(*Effect, Element); break;
      case CLASSID::CELLSTRUCTUREFX: error = cellstructure_xml(*Effect, Element); break;
      case CLASSID::CONTOURFX:       error = contour_xml(*Effect, Element); break;
      case CLASSID::DIFFUSIONFX:     error = diffusion_xml(*Effect, Element); break;
      case CLASSID::COLOURFX:       error = colour_xml(*Effect, Element); break;
      case CLASSID::COMPOSITEFX:    error = composite_xml(*Effect, Element); break;
      case CLASSID::CONVOLVEFX:     error = convolve_xml(*Effect, Element); break;
      case CLASSID::DISPLACEMENTFX: error = displacement_xml(*Effect, Element); break;
      case CLASSID::EDGEFX:         error = edge_xml(*Effect, Element); break;
      case CLASSID::FEEDBACKFX:     error = feedback_xml(*Effect, Element); break;
      case CLASSID::FLOODFX:        error = flood_xml(*Effect, Element); break;
      case CLASSID::GABORFX:        error = gabor_xml(*Effect, Element); break;
      case CLASSID::FLOWFX:         error = flow_xml(*Effect, Element); break;
      case CLASSID::GRADIENTMAPFX:  error = gradientmap_xml(*Effect, Element); break;
      case CLASSID::HALFTONEFX:     error = halftone_xml(*Effect, Element); break;
      case CLASSID::IMAGEFX:        error = image_xml(*Effect, Element); break;
      case CLASSID::ISOLINEFX:      error = isoline_xml(*Effect, Element); break;
      case CLASSID::LIGHTINGFX:     error = lighting_xml(*Effect, Element); break;
      case CLASSID::LOOKUPFX:       error = lookup_xml(*Effect, Element); break;
      case CLASSID::CHANNELFX:      error = channel_xml(*Effect, Element); break;
      case CLASSID::GRADEFX:        error = grade_xml(*Effect, Element); break;
      case CLASSID::TONEMAPFX:      error = tonemap_xml(*Effect, Element); break;
      case CLASSID::MATHFX:         error = math_xml(*Effect, Element); break;
      case CLASSID::MERGEFX:        Element.Name = "feMerge"; break;
      case CLASSID::MORPHOLOGYFX:   error = morphology_xml(*Effect, Element); break;
      case CLASSID::MOTIONBLURFX:   error = motionblur_xml(*Effect, Element); break;
      case CLASSID::SLOPEBLURFX:    error = slopeblur_xml(*Effect, Element); break;
      case CLASSID::TRANSFORMFX:    error = transform_xml(*Effect, Element); break;
      case CLASSID::PAVINGFX:       error = paving_xml(*Effect, Element); break;
      case CLASSID::PERCENTILEFX:   error = percentile_xml(*Effect, Element); break;
      case CLASSID::RADIALBLURFX:   error = radialblur_xml(*Effect, Element); break;
      case CLASSID::REFRACTIONFX:   error = refraction_xml(*Effect, Element); break;
      case CLASSID::REMAPFX:        error = remap_xml(*Effect, Element); break;
      case CLASSID::SCATTERFX:      error = scatter_xml(*Effect, Element); break;
      case CLASSID::SOURCEFX:       error = source_xml(*Effect, Element); break;
      case CLASSID::SYMMETRYFX:     error = symmetry_xml(*Effect, Element); break;
      case CLASSID::TILEFX:         error = tile_xml(*Effect, Element); break;
      case CLASSID::TURBULENCEFX:   error = turbulence_xml(*Effect, Element); break;
      case CLASSID::WEAVEFX:        error = weave_xml(*Effect, Element); break;
      default: return ERR::NoSupport;
   }
   if (error != ERR::Okay) return error;

   write_filter_xml_subregion(Element, *Effect);
   write_filter_xml_resolution(Element, *Effect);
   return ERR::Okay;
}

//********************************************************************************************************************

static filter_positions filter_xml_positions(std::span<extFilterEffect * const> Effects)
{
   filter_positions positions;
   for (size_t i = 0; i < Effects.size(); i++) positions.emplace(Effects[i], i);
   return positions;
}

//********************************************************************************************************************

ERR bind_filter_xml_input(filter_xml_element &Element, CSTRING Attribute, VSF Source, objFilterEffect *Producer,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph,
   std::string_view ReferencePrefix)
{
   switch (Source) {
      case VSF::GRAPHIC:    Element.attribute(Attribute, "SourceGraphic"); break;
      case VSF::ALPHA:      Element.attribute(Attribute, "SourceAlpha"); break;
      case VSF::BKGD:       Element.attribute(Attribute, "BackgroundImage"); break;
      case VSF::BKGD_ALPHA: Element.attribute(Attribute, "BackgroundAlpha"); break;
      case VSF::FILL:       Element.attribute(Attribute, "FillPaint"); break;
      case VSF::STROKE:     Element.attribute(Attribute, "StrokePaint"); break;
      case VSF::REFERENCE: {
         if (not Producer) return ERR::FieldNotSet;
         const auto position = Positions.find(Producer);
         if ((position IS Positions.end()) or (position->second >= Consumer)) return ERR::InvalidValue;
         const auto name = "effect" + std::to_string(position->second);
         if (not Graph.empty()) Graph[position->second].Result = name;
         Element.attribute(Attribute, std::string(ReferencePrefix) + name);
         break;
      }
      case VSF::NONE: return ERR::FieldNotSet;
      default: return ERR::NoSupport;
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// A FeedbackFX source is read after the draw, so unlike an input it can follow its consumer.  An unset source
// retains the final result and is omitted.

static ERR bind_feedback_xml(const extFilterEffect &Effect, filter_xml_element &Element,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph)
{
   objFilterEffect *source;
   bool paused;
   feedbackfx_capture_settings(&Effect, source, paused);
   if (not source) return ERR::Okay;

   const auto position = Positions.find(source);
   if ((position IS Positions.end()) or (position->second IS Consumer)) return ERR::InvalidValue;
   const auto name = "effect" + std::to_string(position->second);
   if (not Graph.empty()) Graph[position->second].Result = name;
   Element.attribute("source", name);
   return ERR::Okay;
}

//********************************************************************************************************************
// Writes the same named attributes and child bindings for a single primitive and for the complete pipeline.

static ERR bind_filter_xml_inputs(const extFilterEffect &Effect, filter_xml_element &Element,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph = {})
{
   if (Effect.Class->ClassID IS CLASSID::FEEDBACKFX) {
      return bind_feedback_xml(Effect, Element, Positions, Consumer, Graph);
   }

   const auto extension = Effect.FilterExtension;
   if (not extension) return ERR::Okay;

   const auto active = extension->XMLActiveOnly ? extension->Active : nullptr;
   for (size_t slot = 0; slot < extension->Inputs.size(); slot++) {
      const auto &input = extension->Inputs[slot];
      if ((not input.XMLName) or (input.Source IS VSF::NONE)) continue;
      if (active and (not active(&Effect, slot))) continue;
      if (input.ReferenceOnly and (input.Source != VSF::REFERENCE)) return ERR::NoSupport;
      if (auto error = bind_filter_xml_input(Element, input.XMLName, input.Source, input.Reference, Positions,
          Consumer, Graph); error != ERR::Okay) return error;
   }
   if (extension->BindXML) return extension->BindXML(Effect, Element, Positions, Consumer, Graph);
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR bind_filter_param_xml(std::span<const filter_param_binding> Bindings, filter_xml_element &Element,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph = {})
{
   for (const auto &binding : Bindings) {
      auto &node = Element.child("xvg:param");
      node.attribute("target", binding.Desc->XMLName);
      if (auto error = bind_filter_xml_input(node, "in", binding.Source, binding.Reference, Positions, Consumer,
          Graph); error != ERR::Okay) return error;
      write_filter_param_xml_attributes(binding, node);
   }
   return ERR::Okay;
}

//********************************************************************************************************************

// Collect named and shared curves once per fragment.  An inline curve without maps can stay on its primitive.

struct filter_xml_curves {
   struct definition {
      const extFilterCurve *Curve;
      std::string Name;
      size_t FirstConsumer;
   };
   std::vector<definition> Definitions;

   void add(const extFilterCurve *Curve, size_t Consumer) {
      const auto existing = std::ranges::find(Definitions, Curve, &definition::Curve);
      if (existing != Definitions.end()) {
         existing->FirstConsumer = std::min(existing->FirstConsumer, Consumer);
         return;
      }
      auto used = [&](std::string_view Name) {
         return std::ranges::any_of(Definitions, [&](const auto &Entry) { return kt::iequals(Entry.Name, Name); });
      };
      auto letter = [](char C) { return ((C >= 'a') and (C <= 'z')) or ((C >= 'A') and (C <= 'Z')) or (C IS '_'); };
      std::string name(Curve->Name);
      if (name.empty() or (not letter(name.front())) or std::ranges::any_of(name, [&](char C) {
         return (not letter(C)) and ((C < '0') or (C > '9')) and (C != '-') and (C != '.');
      }) or used(name)) {
         size_t suffix = Definitions.size();
         do { name = "curve" + std::to_string(suffix++); } while (used(name));
      }
      Definitions.push_back({ Curve, std::move(name), Consumer });
   }

   void collect(const extFilterEffect *Effect, size_t Index, size_t End) {
      if (not Effect->FilterExtension) return;
      const auto slots = Effect->FilterExtension->Curves;
      for (const auto &slot : slots) {
         const auto curve = slot.Get(Effect);
         if (not curve) continue;
         if ((not curve->Implicit) or (not curve->MapBindings.empty()) or (live_curve_consumers(curve) > 1) or
             (std::ranges::count_if(slots, [&](const auto &Slot) { return Slot.Get(Effect) IS curve; }) > 1)) {
            add(curve, filter_effect_curve(Effect, slot.CurveSlotID) ? Index : End);
         }
      }
   }

   void attributes(const extFilterEffect *Effect, filter_xml_element &Element) const {
      if (not Effect->FilterExtension) return;
      for (const auto &slot : Effect->FilterExtension->Curves) {
         const auto curve = slot.Get(Effect);
         if ((not curve) or (not slot.XMLName)) continue;
         const auto existing = std::ranges::find(Definitions, curve, &definition::Curve);
         const bool occupied = std::ranges::any_of(Element.Attributes, [&](const auto &Attribute) {
            return Attribute.first IS slot.XMLName;
         });
         const bool qualified = (not Element.Name.starts_with("xvg:")) or occupied;
         const std::string name = qualified ? std::string("xvg:") + slot.XMLName : slot.XMLName;
         if (existing != Definitions.end()) Element.attribute(name, '#' + existing->Name);
         else Element.attribute(name, curve->ExpressionText);
      }
   }

   ERR write(std::string &XML, const filter_positions &Positions, std::span<filter_xml_element> Graph = {}) const {
      for (const auto &[curve, name, consumer] : Definitions) {
         filter_xml_element definition { .Name = "xvg:curve" };
         definition.attribute("id", name);
         definition.attribute("expression", curve->ExpressionText);
         for (const auto &map : curve->MapBindings) {
            auto &child = definition.child("xvg:param");
            child.attribute("target", curve->Program->param_path(map.Ref));
            const auto &binding = map.Binding;
            if (auto error = bind_filter_xml_input(child, "in", binding.Source, binding.Reference, Positions,
                consumer, Graph); error != ERR::Okay) return error;
            write_filter_param_xml_attributes(binding, child);
         }
         if (auto error = definition.write(XML); error != ERR::Okay) return error;
      }
      return ERR::Okay;
   }
};

//********************************************************************************************************************

static ERR bind_filter_xml(std::span<extFilterEffect * const> Effects, std::span<filter_xml_element> Elements,
   const filter_positions &Positions)
{
   for (size_t i = 0; i < Effects.size(); i++) {
      auto effect = Effects[i];
      auto &element = Elements[i];

      const auto operation = describe_filter_operation(effect);
      if (operation.ActivePrimary and
          ((operation.Inputs IS filter_inputs::SINGLE) or (operation.Inputs IS filter_inputs::DUAL))) {
         if (operation.PrimaryOptional and (effect->SourceType IS VSF::NONE)) element.attribute("in", "none");
         else if (auto error = bind_filter_xml_input(element, "in", effect->SourceType, effect->Input, Positions,
             i, Elements); error != ERR::Okay) return error;
      }
      if (operation.ActiveSecondary and (operation.Inputs IS filter_inputs::DUAL) and
          ((not operation.SecondaryOptional) or (effect->MixType != VSF::NONE))) {
         if (auto error = bind_filter_xml_input(element, "in2", effect->MixType, effect->Mix, Positions,
             i, Elements); error != ERR::Okay) return error;
      }
      if (auto error = bind_filter_xml_inputs(*effect, element, Positions, i, Elements); error != ERR::Okay) {
         return error;
      }

      if (effect->ColourSpace IS VCS::SRGB) element.attribute("color-interpolation-filters", "sRGB");
      else if (effect->ColourSpace IS VCS::LINEAR_RGB) element.attribute("color-interpolation-filters", "linearRGB");

      if (auto error = bind_filter_param_xml(active_filter_params(effect), element, Positions, i, Elements);
          error != ERR::Okay) return error;
   }

   return ERR::Okay;
}

//********************************************************************************************************************

ERR FILTEREFFECT_GET_XMLDef(extFilterEffect *Self, std::string &Value)
{
   filter_xml_element element;
   const auto extension = Self->FilterExtension;
   const auto bindings = active_filter_params(Self);
   const size_t end = Self->Filter ? Self->Filter->Effects.size() : 0;
   filter_xml_curves curves;
   filter_positions positions;
   size_t consumer = 0;
   const bool has_input_references = extension and std::ranges::any_of(extension->Inputs, [](const auto &Input) {
      return Input.Source IS VSF::REFERENCE;
   });
   if (has_input_references or (not bindings.empty()) or
       (Self->Filter and (Self->classID() IS CLASSID::FEEDBACKFX)) or
       (Self->Filter and extension and (extension->BindXML or (not extension->Curves.empty())))) {
      if (not Self->Filter) return ERR::InvalidState;
      positions = filter_xml_positions(Self->Filter->Effects);
      const auto position = positions.find(Self);
      if (position IS positions.end()) return ERR::InvalidState;
      consumer = position->second;
   }

   if (auto error = bind_filter_xml_inputs(*Self, element, positions, consumer); error != ERR::Okay) return error;
   if (auto error = bind_filter_param_xml(bindings, element, positions, consumer);
       error != ERR::Okay) return error;
   if (auto error = describe_filter_xml(Self, element); error != ERR::Okay) return error;
   curves.collect(Self, consumer, end);
   curves.attributes(Self, element);
   std::string xml;
   if (auto error = curves.write(xml, positions); error != ERR::Okay) return error;
   const bool fragment = xml.empty() and (not element.Complete) and element.Children.empty();
   if (auto error = element.write(xml, fragment); error != ERR::Okay) return error;
   Value = std::move(xml);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
EffectXML: Serialises the filter's primitives as an XML fragment.

The fragment contains complete elements in pipeline order, including primitive bounds, input references and any
required Kōtuku extensions.  Embed it in an SVG filter element with the required Kōtuku and XLink namespace
declarations.  Result names are derived from the authored pipeline order and are local to this fragment.
Parameter maps are included as <code>xvg:param</code> children, with the same result names used for their sources.
Shared curves are included as <code>xvg:curve</code> definitions before the primitives that reference them.
Explicit surface maps are included as an <code>xvg:maps</code> declaration using the same result names.

An unsupported effect or resource returns `ERR::NoSupport`.  File-backed resources must have a document-relative
reference.  A vector source must be a named definition in the filter's scene.  A broken input binding returns an
error.  An empty filter produces an empty fragment.
-END-

*********************************************************************************************************************/

static ERR VECTORFILTER_GET_EffectXML(extVectorFilter *Self, std::string &Value)
{
   std::vector<filter_xml_element> elements(Self->Effects.size());
   const auto positions = filter_xml_positions(Self->Effects);
   if (auto error = bind_filter_xml(Self->Effects, elements, positions); error != ERR::Okay) return error;

   std::string xml;
   if (Self->SurfaceMaps.Explicit or Self->SurfaceMaps.BumpScale) {
      if (auto error = write_filter_xml_maps(xml, Self->SurfaceMaps, positions, elements); error != ERR::Okay) {
         return error;
      }
   }
   filter_xml_curves curves;
   for (auto curve : Self->Curves) curves.add(curve, elements.size());
   for (size_t i = 0; i < elements.size(); i++) curves.collect(Self->Effects[i], i, elements.size());
   if (not curves.Definitions.empty()) {
      if (auto error = curves.write(xml, positions, elements); error != ERR::Okay) return error;
   }
   for (size_t i = 0; i < elements.size(); i++) {
      auto &element = elements[i];
      if (not element.Result.empty()) element.attribute("result", element.Result);
      if (auto error = describe_filter_xml(Self->Effects[i], element); error != ERR::Okay) return error;
      curves.attributes(Self->Effects[i], element);
      if (auto error = element.write(xml); error != ERR::Okay) return error;
   }
   Value = std::move(xml);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Height: The height of the filter area.  Can be expressed as a fixed or scaled coordinate.
Range: (0,)

The height of the filter area is expressed here as a fixed or scaled coordinate.  The #Width and Height effectively
restrain the working space for the effect processing, making them an important consideration for efficiency.

The coordinate system for the width and height depends on the value for #Units.  In bounding-box mode, the
#AspectRatio determines whether the value is relative to the bounding box or its normalised diagonal.

The default values for #Width and Height is `120%`, as per the SVG standard.  This provides a buffer space for the
filter algorithms to work with, and is usually a sufficient default.

*********************************************************************************************************************/

static ERR VECTORFILTER_SET_Height(extVectorFilter *Self, Unit &Value)
{
   if (Value > 0) {
      Self->Height = Value;
      filter_modified(Self);
      return ERR::Okay;
   }
   else return ERR::InvalidValue;
}

/*********************************************************************************************************************
-FIELD-
Inherit: Reference to another VectorFilter for attribute inheritance.

This field is provided for SVG filter compatibility.

*********************************************************************************************************************/

static ERR VECTORFILTER_SET_Inherit(extVectorFilter *Self, extVectorFilter *Value)
{
   if (Value) {
      if (Value->Class->BaseClassID IS CLASSID::VECTORFILTER) Self->Inherit = Value;
      else return ERR::InvalidValue;
   }
   else Self->Inherit = nullptr;
   filter_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
BumpScale: Physical height range of the exported bump map, in filter user units.

Declares the physical elevation range corresponding to the full 0 to 1 span of the filter's exported bump map.
Setting this to 0 marks the material as flat.  Assigning NaN clears the explicit value so that reading BumpScale
falls back to inference from an @EdgeFX normal producer or twice the derived normal scale, or returns
`ERR::FieldNotSet` when no bump scale can be determined.

*********************************************************************************************************************/

static ERR VECTORFILTER_GET_BumpScale(extVectorFilter *Self, double &Value)
{
   if (const auto scale = resolve_filter_bump_scale(Self)) {
      Value = *scale;
      return ERR::Okay;
   }
   return ERR::FieldNotSet;
}

static ERR VECTORFILTER_SET_BumpScale(extVectorFilter *Self, double Value)
{
   if (std::isnan(Value)) {
      Self->SurfaceMaps.BumpScale.reset();
      filter_modified(Self);
      return ERR::Okay;
   }
   if ((not std::isfinite(Value)) or (Value < 0.0)) return ERR::InvalidValue;
   Self->SurfaceMaps.BumpScale = Value;
   filter_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
NormalEdge: Edge sampling for normals derived from a bump map.
Lookup: FEM

*********************************************************************************************************************/

static ERR VECTORFILTER_GET_NormalEdge(extVectorFilter *Self, FEM &Value)
{
   Value = Self->SurfaceMaps.NormalEdge;
   return ERR::Okay;
}

static ERR VECTORFILTER_SET_NormalEdge(extVectorFilter *Self, FEM Value)
{
   if ((Value != FEM::CLAMP) and (Value != FEM::REPEAT)) return ERR::InvalidValue;
   Self->SurfaceMaps.NormalEdge = Value;
   filter_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
NormalScale: Height scale for normals derived from an explicitly bound bump map.

The default is 1.  Inferred maps use the scale and kernel units of the lighting effect.

A normal derived from an explicitly bound bump map uses the slope features (`DEQUANTISE`, `DEQUANTISE_WIDE`, `SHARPEN`
and `DETAIL`) of the first LightingFX whose input is the same bump map, so that the exported normals match the
document's own shading.  Without such an effect, the LightingFX defaults apply.

*********************************************************************************************************************/

static ERR VECTORFILTER_GET_NormalScale(extVectorFilter *Self, double &Value)
{
   Value = Self->SurfaceMaps.NormalScale;
   return ERR::Okay;
}

static ERR VECTORFILTER_SET_NormalScale(extVectorFilter *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   Self->SurfaceMaps.NormalScale = Value;
   filter_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Opacity: The opacity of the filter.
Range: [0,1]

The opacity of the filter is defined as a value between 0.0 and 1.0, with 1.0 being fully opaque.  The default value
is 1.0.  Values outside this range are clamped.

*********************************************************************************************************************/

static ERR VECTORFILTER_SET_Opacity(extVectorFilter *Self, double Value)
{
   Self->Opacity = std::clamp(Value, 0.0, 1.0);
   filter_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects one surface map or the default `FINAL` result.
Lookup: VFM

*********************************************************************************************************************/

static ERR VECTORFILTER_GET_OutputMode(extVectorFilter *Self, VFM &Value)
{
   Value = Self->OutputMode;
   return ERR::Okay;
}

static ERR VECTORFILTER_SET_OutputMode(extVectorFilter *Self, VFM Value)
{
   if ((Value != VFM::FINAL) and ((not filter_map_bindings::valid(Value)) or
       ((available_filter_maps(Self) & Value) IS VFM::NIL))) return ERR::NoSupport;

   Self->OutputMode = Value;
   filter_modified(Self);
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR set_filter_padding(extVectorFilter *Self, double &Edge, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Value < 0) return ERR::OutOfRange;
   if (Edge != Value) {
      Edge = Value;
      Self->GraphRevision++;
      filter_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
PadBottom: Extends the bottom edge of the filter region in local user units.
Range: [0,)

The default is zero.  The value must be finite.  See #PadTop for how @VectorScene.Compliance affects padding.

*********************************************************************************************************************/

static ERR VECTORFILTER_GET_PadBottom(extVectorFilter *Self, double &Value)
{
   Value = Self->PadBottom;
   return ERR::Okay;
}

static ERR VECTORFILTER_SET_PadBottom(extVectorFilter *Self, double Value)
{
   return set_filter_padding(Self, Self->PadBottom, Value);
}

/*********************************************************************************************************************

-FIELD-
PadLeft: Extends the left edge of the filter region in local user units.
Range: [0,)

The default is zero.  The value must be finite.  See #PadTop for how @VectorScene.Compliance affects padding.

*********************************************************************************************************************/

static ERR VECTORFILTER_GET_PadLeft(extVectorFilter *Self, double &Value)
{
   Value = Self->PadLeft;
   return ERR::Okay;
}

static ERR VECTORFILTER_SET_PadLeft(extVectorFilter *Self, double Value)
{
   return set_filter_padding(Self, Self->PadLeft, Value);
}

/*********************************************************************************************************************

-FIELD-
PadRight: Extends the right edge of the filter region in local user units.
Range: [0,)

The default is zero.  The value must be finite.  See #PadTop for how @VectorScene.Compliance affects padding.

*********************************************************************************************************************/

static ERR VECTORFILTER_GET_PadRight(extVectorFilter *Self, double &Value)
{
   Value = Self->PadRight;
   return ERR::Okay;
}

static ERR VECTORFILTER_SET_PadRight(extVectorFilter *Self, double Value)
{
   return set_filter_padding(Self, Self->PadRight, Value);
}

/*********************************************************************************************************************

-FIELD-
PadTop: Extends the top edge of the filter region in local user units.
Range: [0,)

Padding defaults to zero.  With @VectorScene.Compliance set to `NONE`, the filter applies #PadTop, #PadRight,
#PadBottom and #PadLeft after resolving #X, #Y, #Width and #Height.  The padding transforms with the client and
leaves its bounding box unchanged.  Each value must be finite.

*********************************************************************************************************************/

static ERR VECTORFILTER_GET_PadTop(extVectorFilter *Self, double &Value)
{
   Value = Self->PadTop;
   return ERR::Okay;
}

static ERR VECTORFILTER_SET_PadTop(extVectorFilter *Self, double Value)
{
   return set_filter_padding(Self, Self->PadTop, Value);
}

/*********************************************************************************************************************

-FIELD-
Precision: Selects the colour precision of effects that support floating-point images.
Lookup: VFP

*********************************************************************************************************************/

static ERR VECTORFILTER_GET_Precision(extVectorFilter *Self, VFP &Value)
{
   Value = Self->Precision;
   return ERR::Okay;
}

static ERR VECTORFILTER_SET_Precision(extVectorFilter *Self, VFP Value)
{
   if ((Value != VFP::SDR) and (Value != VFP::HDR)) return ERR::OutOfRange;
   if (Self->Precision != Value) {
      Self->Precision = Value;
      Self->GraphRevision++;
      filter_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
PrimitiveUnits: Alters the behaviour of some effects that support alternative position calculations.

PrimitiveUnits alters the behaviour of some effects when their dimensions are calculated.  The default value is
`USERSPACE`.  When set to `BOUNDING_BOX`, the effect may calculate its dimensions strictly based on the client vector
using a scaled coordinate space of `(0, 0, 100%, 100%)`.

*********************************************************************************************************************/

static ERR VECTORFILTER_SET_PrimitiveUnits(extVectorFilter *Self, VUNIT Value)
{
   Self->PrimitiveUnits = Value;
   filter_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ResX: Stores the requested horizontal filter resolution for compatibility.

Filter surfaces are sized in scene device pixels.  This field and #ResY have no effect on rendering.

-FIELD-
ResY: Stores the requested vertical filter resolution for compatibility.

Filter surfaces are sized in scene device pixels.  This field and #ResX have no effect on rendering.

-FIELD-
Units: Defines the coordinate system for #X, #Y, #Width and #Height.

The default coordinate system is `BOUNDING_BOX`, which positions the filter within the client vector.
The alternative is `USERSPACE`, which positions the filter relative to the client vector's nearest viewport.  When
the client is itself a @VectorViewport and either its scene or the filter's scene has a @VectorScene.Compliance of
`NONE`, scaled `USERSPACE` coordinates resolve against that viewport's own dimensions rather than its parent's;
negative offsets and sizes above 100% can still extend past the viewport into its parent.  Under strict SVG
compliance (`SVG1` or `SVG2`), scaled coordinates remain relative to the parent viewport.

*********************************************************************************************************************/

static ERR VECTORFILTER_SET_Units(extVectorFilter *Self, VUNIT Value)
{
   Self->Units = Value;
   filter_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Width: The width of the filter area.  Can be expressed as a fixed or scaled coordinate.
Range: (0,)

The width of the filter area is expressed here as a fixed or scaled coordinate.  The Width and #Height effectively
restrain the working space for the effect processing, making them an important consideration for efficiency.

The coordinate system for the width and height depends on the value for #Units.  In bounding-box mode, the
#AspectRatio determines whether the value is relative to the bounding box or its normalised diagonal.

The default values for #Width and Height is `120%`, as per the SVG standard.  This provides a buffer space for the
filter algorithms to work with, and is usually a sufficient default.

*********************************************************************************************************************/

static ERR VECTORFILTER_SET_Width(extVectorFilter *Self, Unit &Value)
{
   if (Value > 0) {
      Self->Width = Value;
      filter_modified(Self);
      return ERR::Okay;
   }
   else return ERR::InvalidValue;
}

/*********************************************************************************************************************
-FIELD-
X: X coordinate for the filter.

The meaning of the (X, #Y) field values depend on the value for #Units.  In userspace mode, the filter position will be
relative to the client vector's parent viewport.  In bounding-box mode, the filter position is relative to the
vector's position, and the #AspectRatio determines whether the value is relative to the bounding box or its
normalised diagonal.  It is important to note that coordinates are measured before any transforms are applied.

The default values for X and #Y is `10%`, as per the SVG standard.  This provides a buffer space for the filter
algorithms to work with, and is usually a sufficient default.

*********************************************************************************************************************/

static ERR VECTORFILTER_SET_X(extVectorFilter *Self, Unit &Value)
{
   Self->X = Value;
   filter_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Y: Y coordinate for the filter.

The meaning of the (#X, Y) field values depend on the value for #Units.  In userspace mode, the filter position will be
relative to the client vector's parent viewport.  In bounding-box mode, the filter position is relative to the
vector's position, and the #AspectRatio determines whether the value is relative to the bounding box or its
normalised diagonal.  It is important to note that coordinates are measured before any transforms are applied.

The default values for #X and Y is `10%`, as per the SVG standard.  This provides a buffer space for the filter
algorithms to work with, and is usually a sufficient default.

-END-
*********************************************************************************************************************/

static ERR VECTORFILTER_SET_Y(extVectorFilter *Self, Unit &Value)
{
   Self->Y = Value;
   filter_modified(Self);
   return ERR::Okay;
}

//********************************************************************************************************************
// Helpers for the off-scene methods.  A bitmap argument must be an initialised bitmap of packed 32-bit pixels, and is
// locked for the duration of the call.  The pixel loops address each channel as a whole byte at RedPos/8 etc. within a
// four-byte pixel, so planar storage and any channel that is not a byte-aligned 8-bit field are refused.

static bool packed_channel(uint8_t Mask, uint8_t Shift, uint8_t Pos)
{
   return (Mask IS 0xff) and (Shift IS 0) and ((Pos & 7) IS 0) and (Pos < 32);
}

static bool packed_offscene_format(const objBitmap *Bitmap)
{
   if ((Bitmap->Type != BMP::CHUNKY) or (Bitmap->BitsPerPixel != 32) or (Bitmap->BytesPerPixel != 4)) return false;
   if ((not Bitmap->Data) or (not Bitmap->ColourFormat)) return false;
   if (Bitmap->LineWidth < Bitmap->Width * 4) return false;

   const auto &cf = *Bitmap->ColourFormat;
   if (not packed_channel(cf.RedMask, cf.RedShift, cf.RedPos)) return false;
   if (not packed_channel(cf.GreenMask, cf.GreenShift, cf.GreenPos)) return false;
   if (not packed_channel(cf.BlueMask, cf.BlueShift, cf.BluePos)) return false;

   uint32_t used = (1u << (cf.RedPos >> 3)) | (1u << (cf.GreenPos >> 3)) | (1u << (cf.BluePos >> 3));
   if (std::popcount(used) != 3) return false;

   if ((Bitmap->Flags & BMF::ALPHA_CHANNEL) != BMF::NIL) {
      if (not packed_channel(cf.AlphaMask, cf.AlphaShift, cf.AlphaPos)) return false;
      if (used & (1u << (cf.AlphaPos >> 3))) return false;
   }
   return true;
}

//********************************************************************************************************************

static bool grey16_offscene_format(const objBitmap *Bitmap)
{
   return (Bitmap->Type IS BMP::CHUNKY) and (Bitmap->BitsPerPixel IS 16) and (Bitmap->BytesPerPixel IS 2) and
      ((Bitmap->Flags & BMF::GREYSCALE) != BMF::NIL) and Bitmap->Data and (Bitmap->LineWidth >= Bitmap->Width * 2);
}

static ERR lock_offscene_bitmap(objBitmap *Bitmap, std::optional<ScopedObjectAccess> &Lock)
{
   kt::Log log(__FUNCTION__);

   if ((Bitmap->classID() != CLASSID::BITMAP) or (not Bitmap->initialised())) return log.warning(ERR::InvalidObject);
   Lock.emplace(Bitmap);
   if (not Lock->granted()) return log.warning(Lock->error);
   return ERR::Okay;
}

static ERR access_offscene_target(objBitmap *Target, std::optional<ScopedObjectAccess> &Lock)
{
   if (auto error = lock_offscene_bitmap(Target, Lock); error != ERR::Okay) return error;
   return (packed_offscene_format(Target) or grey16_offscene_format(Target)) ? ERR::Okay : ERR::InvalidObject;
}

static ERR access_offscene_source(objBitmap *Source, std::optional<ScopedObjectAccess> &Lock)
{
   if (not Source) return ERR::Okay;
   if (auto error = lock_offscene_bitmap(Source, Lock); error != ERR::Okay) return error;
   return packed_offscene_format(Source) ? ERR::Okay : ERR::InvalidObject;
}

static size_t offscene_components(filter_surface_format Format)
{
   return size_t(filter_components(Format));
}

//********************************************************************************************************************
// Calls Function(X, Y, LocalX, LocalY) for each output pixel in the area of Width x Height that has a valid sample in
// View.  Output coordinates match scene pixels.

template <class FUNCTION>
static void for_offscene_pixels(const filter_surface_view &View, int Width, int Height, FUNCTION Function)
{
   const int x0 = std::max(0, View.OriginX + View.Valid.left);
   const int y0 = std::max(0, View.OriginY + View.Valid.top);
   const int x1 = std::min(Width, View.OriginX + View.Valid.right);
   const int y1 = std::min(Height, View.OriginY + View.Valid.bottom);

   for (int y = y0; y < y1; y++) {
      for (int x = x0; x < x1; x++) Function(x, y, x - View.OriginX, y - View.OriginY);
   }
}

//********************************************************************************************************************
// Replace the clipped output, including empty regions and invalid scalar samples.

static void write_offscene_grey16(const filter_surface_view &View, objBitmap *Target)
{
   const int left = std::max(0, Target->Clip.Left), right = std::min(Target->Width, Target->Clip.Right);
   const int top = std::max(0, Target->Clip.Top), bottom = std::min(Target->Height, Target->Clip.Bottom);
   if ((left >= right) or (top >= bottom)) return;

   filter_rows(right - left, top, bottom, [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         auto dst = (uint16_t *)(Target->Data + std::ptrdiff_t(y) * Target->LineWidth);
         const int ly = y - View.OriginY;
         const auto src = View.Data and (ly >= View.Valid.top) and (ly < View.Valid.bottom) ?
            (const float *)View.row(ly) : nullptr;

         for (int x = left; x < right; ++x) {
            const int lx = x - View.OriginX;
            dst[x] = src and (lx >= View.Valid.left) and (lx < View.Valid.right) ? quantise_grey16(src[lx]) : 0;
         }
      }
   });
}

//********************************************************************************************************************
// Replaces the pixels within the Target's clipping region with an RGBA8 result, which is straight sRGB.  Pixels
// without a result are cleared, as is the entire region if the result is empty (View.Bitmap is null).  The Target's
// colour space and alpha representation are honoured.

static void write_offscene_bitmap(const filter_surface_view &View, objBitmap *Target, NMC NormalOutput)
{
   const auto &clip = Target->Clip;
   const int left   = std::max(0, clip.Left), top = std::max(0, clip.Top);
   const int right  = std::min(Target->Width, clip.Right), bottom = std::min(Target->Height, clip.Bottom);

   if (not View.Bitmap) {
      for (int y = top; y < bottom; y++) {
         auto dest = (uint32_t *)(Target->Data + std::ptrdiff_t(y) * Target->LineWidth);
         std::fill(dest + left, dest + std::max(right, left), 0u);
      }

      return;
   }

   const auto &sf       = *View.Bitmap->ColourFormat;
   const auto &df       = *Target->ColourFormat;
   const int sr         = sf.RedPos >> 3, sg = sf.GreenPos >> 3, sb = sf.BluePos >> 3, sa = sf.AlphaPos >> 3;
   const int dr         = df.RedPos >> 3, dg = df.GreenPos >> 3, db = df.BluePos >> 3, da = df.AlphaPos >> 3;
   const bool has_alpha = (Target->Flags & BMF::ALPHA_CHANNEL) != BMF::NIL;
   const bool premul    = has_alpha and ((Target->Flags & BMF::PREMUL) != BMF::NIL);
   const bool linear    = Target->ColourSpace IS CS::LINEAR_RGB;

   for (int y = top; y < bottom; y++) {
      auto dest    = Target->Data + std::ptrdiff_t(y) * Target->LineWidth;
      const int ly = y - View.OriginY;
      const bool row_valid = (ly >= View.Valid.top) and (ly < View.Valid.bottom);
      for (int x = left; x < right; x++) {
         auto pixel   = dest + std::ptrdiff_t(x) * 4;
         const int lx = x - View.OriginX;

         if ((not row_valid) or (lx < View.Valid.left) or (lx >= View.Valid.right)) {
            ((uint32_t *)pixel)[0] = 0;
            continue;
         }

         const auto src = View.row(ly) + std::ptrdiff_t(lx) * 4;
         const int alpha = src[sa];
         int red = src[sr], green = filter_output_green(NormalOutput, src[sg], src[sa]), blue = src[sb];
         if (linear) {
            red   = glLinearRGB.convert(red);
            green = glLinearRGB.convert(green);
            blue  = glLinearRGB.convert(blue);
         }

         if (premul) {
            red   = (red * alpha + 127) / 255;
            green = (green * alpha + 127) / 255;
            blue  = (blue * alpha + 127) / 255;
         }

         if (has_alpha) pixel[da] = uint8_t(alpha);
         else ((uint32_t *)pixel)[0] = 0;
         pixel[dr] = uint8_t(red);
         pixel[dg] = uint8_t(green);
         pixel[db] = uint8_t(blue);
      }
   }
}

//********************************************************************************************************************
// Collects commands before changing any vector.  Offsets delimit each level in a single bounded command buffer.
// Restrict the view to valid samples within the requested area; samples outside it cannot extend a contour.

static ERR extract_offscene_paths(const filter_surface_view &View, int Width, int Height,
   std::span<const double> Levels, double Tolerance, double Smoothness, std::vector<PathCommand> &Commands,
   std::vector<size_t> &Offsets)
{
   constexpr size_t max_commands = 1'000'000;
   Offsets.assign(Levels.size() + 1, 0);
   if (not View.Data) return ERR::Okay;

   const int x0 = std::max(0, View.OriginX + View.Valid.left);
   const int y0 = std::max(0, View.OriginY + View.Valid.top);
   const int x1 = std::min(Width, View.OriginX + View.Valid.right);
   const int y1 = std::min(Height, View.OriginY + View.Valid.bottom);
   if (x1 <= x0 or y1 <= y0) return ERR::Okay;

   const int width = x1 - x0, height = y1 - y0;
   const size_t stride = size_t(View.Stride) / sizeof(float);
   const auto data = (const float *)View.row(y0 - View.OriginY) + (x0 - View.OriginX);
   const std::span<const float> samples(data, size_t(height - 1) * stride + width);
   marching_squares::extract_options options { .OriginX = double(x0), .OriginY = double(y0),
      .Tolerance = Tolerance, .Smoothness = Smoothness };
   std::vector<marching_squares::curve_segment> segments;

   for (size_t i = 0; i < Levels.size(); ++i) {
      options.MaxVertices = max_commands - Commands.size();
      switch (marching_squares::extract_curves(samples, width, height, stride, Levels[i], options, segments)) {
         case marching_squares::status::OKAY: break;
         case marching_squares::status::BUFFER_OVERFLOW: return ERR::BufferOverflow;
         case marching_squares::status::NO_SUPPORT: return ERR::NoSupport;
         case marching_squares::status::INVALID_ARGUMENT: return ERR::InvalidState;
      }

      for (const auto &segment : segments) {
         PathCommand command = {};
         switch (segment.Type) {
            case marching_squares::segment_type::MOVE: command.Type = PE::Move; break;
            case marching_squares::segment_type::LINE: command.Type = PE::Line; break;
            case marching_squares::segment_type::CUBIC: command.Type = PE::Curve; break;
            case marching_squares::segment_type::CLOSE: command.Type = PE::ClosePath; break;
         }
         command.X = segment.X;
         command.Y = segment.Y;
         command.X2 = segment.X2;
         command.Y2 = segment.Y2;
         command.X3 = segment.X3;
         command.Y3 = segment.Y3;
         Commands.push_back(command);
      }
      Offsets[i + 1] = Commands.size();
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// The SVG parser brackets primitive construction with ShareImages and releases each render cache after its last tag.

static ERR VECTORFILTER_SET_ShareImages(extVectorFilter *Self, int Value)
{
   if (Value) Self->ImageSources = std::make_unique<filter_image_sources>();
   else Self->ImageSources.reset();
   return ERR::Okay;
}

static ERR VECTORFILTER_SET_ReleaseImage(extVectorFilter *Self, const std::string_view &Path)
{
   if (Self->ImageSources) Self->ImageSources->release(Path);
   return ERR::Okay;
}

static ERR VECTORFILTER_SET_ShareDocument(extVectorFilter *Self, OBJECTPTR Value)
{
   if ((not Value) or (Value->classID() != CLASSID::SVG)) return ERR::InvalidValue;
   return share_filter_svg(Self, (objSVG *)Value);
}

//********************************************************************************************************************

#include "filter_def.c"

static const FieldArray clFilterFields[] = {
   { "X",              FDF_UNIT|FDF_RW, nullptr, VECTORFILTER_SET_X },
   { "Y",              FDF_UNIT|FDF_RW, nullptr, VECTORFILTER_SET_Y },
   { "Width",          FDF_UNIT|FDF_RW, nullptr, VECTORFILTER_SET_Width },
   { "Height",         FDF_UNIT|FDF_RW, nullptr, VECTORFILTER_SET_Height },
   { "Opacity",        FDF_DOUBLE|FDF_RW, nullptr, VECTORFILTER_SET_Opacity },
   { "Inherit",        FDF_OBJECT|FDF_RW, nullptr, VECTORFILTER_SET_Inherit },
   { "ResX",           FDF_INT|FDF_RI },
   { "ResY",           FDF_INT|FDF_RI },
   { "Units",          FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VECTORFILTER_SET_Units, &clVectorFilterUnits },
   { "PrimitiveUnits", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VECTORFILTER_SET_PrimitiveUnits, &clVectorFilterPrimitiveUnits },
   { "ColourSpace",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VECTORFILTER_SET_ColourSpace, &clVectorFilterColourSpace },
   { "AspectRatio",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, VECTORFILTER_SET_AspectRatio, &clVectorFilterAspectRatio },
   // Virtual fields
   { "AvailableMaps",  FDF_VIRTUAL|FDF_INTFLAGS|FDF_R|FDF_PURE, VECTORFILTER_GET_AvailableMaps, nullptr, &clVectorFilterVFM },
   { "BumpScale",      FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, VECTORFILTER_GET_BumpScale, VECTORFILTER_SET_BumpScale },
   { "EffectXML",      FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, VECTORFILTER_GET_EffectXML },
   { "NormalEdge",     FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, VECTORFILTER_GET_NormalEdge, VECTORFILTER_SET_NormalEdge, &clVectorFilterFEM },
   { "NormalScale",    FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, VECTORFILTER_GET_NormalScale, VECTORFILTER_SET_NormalScale },
   { "OutputMode",     FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, VECTORFILTER_GET_OutputMode, VECTORFILTER_SET_OutputMode, &clVectorFilterVFM },
   { "PadBottom",      FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, VECTORFILTER_GET_PadBottom, VECTORFILTER_SET_PadBottom },
   { "PadLeft",        FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, VECTORFILTER_GET_PadLeft, VECTORFILTER_SET_PadLeft },
   { "PadRight",       FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, VECTORFILTER_GET_PadRight, VECTORFILTER_SET_PadRight },
   { "PadTop",         FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, VECTORFILTER_GET_PadTop, VECTORFILTER_SET_PadTop },
   { "Precision",      FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, VECTORFILTER_GET_Precision,
                       VECTORFILTER_SET_Precision, &clVectorFilterVFP },
   { "ShareImages",    FDF_VIRTUAL|FDF_SYSTEM|FDF_INT|FDF_W|FDF_PURE, nullptr, VECTORFILTER_SET_ShareImages },
   { "ShareDocument",  FDF_VIRTUAL|FDF_SYSTEM|FDF_OBJECT|FDF_W|FDF_PURE, nullptr, VECTORFILTER_SET_ShareDocument },
   { "ReleaseImage",   FDF_VIRTUAL|FDF_SYSTEM|FDF_CPPSTRING|FDF_W|FDF_PURE, nullptr, VECTORFILTER_SET_ReleaseImage },
   END_FIELD
};

//********************************************************************************************************************

ERR init_filter(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::VECTORFILTER),
      fl::Name("VectorFilter"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clVectorFilterActions),
      fl::Methods(clVectorFilterMethods),
      fl::Fields(clFilterFields),
      fl::Size(sizeof(extVectorFilter)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}
