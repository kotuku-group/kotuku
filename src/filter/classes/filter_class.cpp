/*********************************************************************************************************************

Please note that this is not an extension of the Vector class.  It is used for the purposes of filter definitions only.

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
output.  The last effect supplies the rendered result.  Use @MergeFX to combine multiple branches.

For effects that support parameter maps, use <code>SetKey</code> with <code>effect.parameter</code>.  Identify the
effect by its unique object name or by its numeric object ID prefixed with <code>#</code>.
<code>GetKey</code> returns the canonical binding.  Pass an empty key to list configured bindings by effect ID.

The filter's output is composited into the target with the blend mode resolved for the client vector, as described
for @Vector.ColourSpace, and the filter's #Opacity is applied at the same time.  The filter's own #ColourSpace
governs effect processing only and does not affect how the output is composited.

Effects can read content that lies beyond the edges of the page, within the filter region, so a filtered vector that
touches or crosses a page edge is processed as if the page were larger.  Samples outside of the filter region are
transparent black.  The output is clipped to the page and any clipping imposed by container viewports.

If the processing region or the pipeline exceeds an internal resource limit, the renderer logs the failure and
omits the filter output.  Processing margins are preserved for successful renders.

It is important to note that filter effects are CPU intensive tasks and real-time performance may be disappointing.
If this is an issue, consider pre-rendering the filter effects in advance and caching the results in memory or files.

It is a requirement that VectorFilter objects are owned by the @VectorScene they are targeting.

-END-

*********************************************************************************************************************/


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

/*********************************************************************************************************************
-ACTION-
Clear: Removes all filter effects and releases their working storage.
-END-
*********************************************************************************************************************/

static ERR VECTORFILTER_Clear(extVectorFilter *Self)
{
   kt::Log log;

   if (Self->Render or Self->Composing) return log.warning(ERR::InUse);

   auto detached = std::exchange(Self->Effects, {});
   Self->ParamMaps.clear();
   std::vector<OBJECTID> ids;
   ids.reserve(detached.size());
   for (auto effect : detached) {
      ids.push_back(effect->UID);
      clear_filter_references(effect);
      effect->Filter = nullptr;
      effect->Prev = effect->Next = nullptr;
      effect->Target = nullptr;
   }

   Self->GraphRevision++;
   filter_modified(Self);
   release_filter_surface(Self, Self->LastOutput);
   auto surfaces = std::exchange(Self->FreeSurfaces, nullptr);
   Self->SurfaceBytes = 0;
   auto source_scene = std::exchange(Self->SourceScene, nullptr);
   while (surfaces) {
      auto slot = surfaces;
      surfaces = slot->Next;
      delete slot;
   }
   if (source_scene) FreeResource(source_scene);

   // Callbacks and deferred destruction can change ownership while the detached effects are being freed.
   for (auto id : ids) {
      if (auto effect = GetObjectPtr(id); effect and (effect->Owner IS Self)) FreeResource(id);
   }

   return ERR::Okay;
}

//********************************************************************************************************************

extVectorFilter::~extVectorFilter()
{
   VECTORFILTER_Clear(this);
}

/*********************************************************************************************************************
-ACTION-
GetKey: Read the parameter maps bound to the filter's effects.

GetKey reports parameter maps on behalf of the filter's effects, so that a binding can be read without first
acquiring the effect.  The Key takes the form <code>effect.parameter</code>, where the effect is identified by its
unique object name or by its numeric object ID prefixed with <code>#</code>, e.g. <code>bricks.JointWidth</code> or
<code>#4021.jointWidth</code>.  The Key is split at its last full stop, so effect names that contain a full stop are
permitted.  Effect names and parameter names are case-insensitive.

The binding is returned in the canonical form described for @FilterEffect.GetKey(), e.g.
<code>in=SourceGraphic min=2 max=12</code>.

Pass an empty Key to retrieve a comma-separated list of every binding in the filter, e.g.
<code>#4021.JointWidth,#4021.HueJitter,#4025.Jitter</code>.  Each entry names the effect by object ID and the
parameter by field name, and can be used as a Key.  The list is empty if no parameters are bound.

-INPUT-
strview Key: An <code>effect.parameter</code> reference, or an empty string to list all bindings.
&str Value: The binding or binding list is returned here.

-ERRORS-
Okay
NullArgs: The Key has no full stop, or the effect or parameter part is empty.
Search: No effect matches the reference, or the named parameter has no binding.
InvalidValue: The effect name is ambiguous, or the object ID does not refer to an effect of this filter.
NoSupport: The effect does not support a parameter map for the named parameter.
-END-
*********************************************************************************************************************/

static ERR VECTORFILTER_GetKey(extVectorFilter *Self, struct acGetKey *Args)
{
   if ((not Args) or (not Args->Value)) return ERR::NullArgs;
   auto &value = *Args->Value;
   auto key = Args->Key;
   if (key.empty()) {
      value.clear();
      for (const auto &binding : Self->ParamMaps) {
         if (not value.empty()) value += ',';
         value += '#';
         value += std::to_string(binding.Consumer->UID);
         value += '.';
         value += binding.Desc->Name;
      }
      return ERR::Okay;
   }
   extFilterEffect *effect;
   if (auto error = resolve_filter_param_key(Self, key, effect); error != ERR::Okay) return error;
   return get_filter_param(effect, key, value);
}

/*********************************************************************************************************************
-ACTION-
SetKey: Bind a parameter map to a parameter of one of the filter's effects, or remove an existing binding.

SetKey configures parameter maps on behalf of the filter's effects, which is convenient when the effects are
identified by name.  The Key takes the form <code>effect.parameter</code>, where the effect is identified by its
unique object name or by its numeric object ID prefixed with <code>#</code>, e.g. <code>bricks.JointWidth</code> or
<code>#4021.jointWidth</code>.  The Key is split at its last full stop, so effect names that contain a full stop are
permitted.  Effect names and parameter names are case-insensitive.

The Value and the behaviour of the binding are identical to @FilterEffect.SetKey(), which describes the settings in
full.  For example, the following binds the joint width of a paving effect to the red channel of an earlier effect:

<pre>filter.acSetKey('bricks.JointWidth', 'in=noise min=1 max=6 channel=red')</pre>

Pass an empty Value or <code>none</code> to remove the binding.  Use #GetKey() to read a binding back in canonical
form.

-INPUT-
strview Key: An <code>effect.parameter</code> reference.
strview Value: The binding definition, or an empty string or <code>none</code> to remove the binding.

-ERRORS-
Okay
NullArgs: The Key has no full stop, or the effect or parameter part is empty.
Search: No effect matches the reference, or the <code>in</code> setting names an unknown effect.
InvalidValue: The effect reference is ambiguous or not an effect of this filter, or the Value is invalid.
InUse: The filter is currently rendering.
NoSupport: The effect does not support a parameter map for the named parameter.
Syntax: The Value is malformed.
OutOfRange: An endpoint lies outside the parameter's permitted range.
-END-
*********************************************************************************************************************/

static ERR VECTORFILTER_SetKey(extVectorFilter *Self, struct acSetKey *Args)
{
   if (not Args) return ERR::NullArgs;
   auto key = Args->Key;
   extFilterEffect *effect;
   if (auto error = resolve_filter_param_key(Self, key, effect); error != ERR::Okay) return error;
   return set_filter_param(effect, key, Args->Value);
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

The following effects support `NONE`: @BlurFX, @LightingFX and @OffsetFX.

*********************************************************************************************************************/

static ERR VECTORFILTER_SET_AspectRatio(extVectorFilter *Self, VFA Value)
{
   Self->AspectRatio = Value;
   filter_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ColourSpace: The colour space of the filter graphics (SRGB or linear RGB).

By default, colour filters are processed in SRGB format.  This is the same colour space as used by the rest of the
graphics system, which means that no special conversion is necessary prior to and post filter processing.  However,
linear RGB is better suited for producing high quality results at a cost of speed.

Intermediate images are always stored in sRGB encoding.  When `LINEAR_RGB` is selected, effects that honour this
setting decode their inputs, process them in linear RGB and encode the result for storage.  These are @BlurFX,
@ColourFX, @ConvolveFX, @DisplacementFX (for the displacement map), @LightingFX, @MergeFX, @MorphologyFX, @RemapFX
and the `ARITHMETIC` operator of @CompositeFX.  The other @CompositeFX operators that mix colour components always do so
in linear RGB.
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

static ERR describe_filter_xml(extFilterEffect *Effect, filter_xml_element &Element)
{
   ERR error = ERR::Okay;
   switch (Effect->classID()) {
      case CLASSID::BLURFX:         error = blur_xml(*(extBlurFX *)Effect, Element); break;
      case CLASSID::CELLULARFX:     error = cellular_xml(*(extCellularFX *)Effect, Element); break;
      case CLASSID::COLOURFX:       error = colour_xml(*(extColourFX *)Effect, Element); break;
      case CLASSID::COMPOSITEFX:    error = composite_xml(*(extCompositeFX *)Effect, Element); break;
      case CLASSID::CONVOLVEFX:     error = convolve_xml(*(extConvolveFX *)Effect, Element); break;
      case CLASSID::DISPLACEMENTFX: error = displacement_xml(*(extDisplacementFX *)Effect, Element); break;
      case CLASSID::EDGEFX:         error = edge_xml(*(extEdgeFX *)Effect, Element); break;
      case CLASSID::FLOODFX:        error = flood_xml(*(extFloodFX *)Effect, Element); break;
      case CLASSID::FLOWFX:         error = flow_xml(*(extFlowFX *)Effect, Element); break;
      case CLASSID::GRADIENTMAPFX:  error = gradientmap_xml(*(extGradientMapFX *)Effect, Element); break;
      case CLASSID::IMAGEFX:        error = image_xml(*(extImageFX *)Effect, Element); break;
      case CLASSID::LIGHTINGFX:     error = lighting_xml(*(extLightingFX *)Effect, Element); break;
      case CLASSID::LOOKUPFX:       error = lookup_xml(*(extLookupFX *)Effect, Element); break;
      case CLASSID::CHANNELFX:      error = channel_xml(*(extChannelFX *)Effect, Element); break;
      case CLASSID::MATHFX:         error = math_xml(*(extMathFX *)Effect, Element); break;
      case CLASSID::MERGEFX:        Element.Name = "feMerge"; break;
      case CLASSID::MORPHOLOGYFX:   error = morphology_xml(*(extMorphologyFX *)Effect, Element); break;
      case CLASSID::OFFSETFX:       error = offset_xml(*(extOffsetFX *)Effect, Element); break;
      case CLASSID::PAVINGFX:       error = paving_xml(*(extPavingFX *)Effect, Element); break;
      case CLASSID::PERCENTILEFX:   error = percentile_xml(*(extPercentileFX *)Effect, Element); break;
      case CLASSID::REFRACTIONFX:   error = refraction_xml(*(extRefractionFX *)Effect, Element); break;
      case CLASSID::REMAPFX:        error = remap_xml(*(extRemapFX *)Effect, Element); break;
      case CLASSID::SCATTERFX:      error = scatter_xml(*(extScatterFX *)Effect, Element); break;
      case CLASSID::SOURCEFX:       error = source_xml(*(extSourceFX *)Effect, Element); break;
      case CLASSID::SYMMETRYFX:     error = symmetry_xml(*(extSymmetryFX *)Effect, Element); break;
      case CLASSID::TILEFX:         error = tile_xml(*(extTileFX *)Effect, Element); break;
      case CLASSID::TURBULENCEFX:   error = turbulence_xml(*(extTurbulenceFX *)Effect, Element); break;
      case CLASSID::WAVEFUNCTIONFX: error = wavefunction_xml(*(extWaveFunctionFX *)Effect, Element); break;
      case CLASSID::WEAVEFX:        error = weave_xml(*(extWeaveFX *)Effect, Element); break;
      default: return ERR::NoSupport;
   }
   if (error != ERR::Okay) return error;

   write_filter_xml_subregion(Element, *Effect);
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

static ERR bind_filter_xml_input(filter_xml_element &Element, CSTRING Attribute, VSF Source, objFilterEffect *Producer,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph,
   std::string_view ReferencePrefix = {})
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

static ERR bind_merge_xml(const extMergeFX &Effect, filter_xml_element &Element, const filter_positions &Positions,
   size_t Consumer, std::span<filter_xml_element> Graph = {})
{
   for (size_t i = 0; i < Effect.Layers.size(); i++) {
      const auto &layer = Effect.Layers[i];
      const auto &source = Effect.SourceList[i];
      auto &node = Element.child("feMergeNode");
      if (layer.Opacity != 1.0) node.attribute("xvg:opacity", layer.Opacity);
      if (not layer.Enabled) node.attribute("xvg:enabled", "false");
      const bool unresolved = (source.SourceType IS VSF::REFERENCE) and (not source.Effect);
      const bool inactive = (not layer.Enabled) or (layer.Opacity IS 0);
      if ((source.SourceType IS VSF::NONE) or (unresolved and inactive)) node.attribute("xvg:source", "none");
      else if (auto error = bind_filter_xml_input(node, "in", source.SourceType, source.Effect, Positions,
          Consumer, Graph); error != ERR::Okay) return error;
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// ScatterFX writes its background as an attribute and each particle as an xvg:particle child.  A dormant entry whose
// producer has been removed is written with in="none".

static ERR bind_scatter_xml(const extScatterFX &Effect, filter_xml_element &Element, const filter_positions &Positions,
   size_t Consumer, std::span<filter_xml_element> Graph = {})
{
   const auto &background = Effect.BackgroundInput;
   if (background.Source != VSF::NONE) {
      if (auto error = bind_filter_xml_input(Element, "background", background.Source, background.Reference,
          Positions, Consumer, Graph); error != ERR::Okay) return error;
   }

   for (size_t i = 0; i < Effect.Particles.size(); i++) {
      const auto &particle = Effect.Particles[i];
      auto &node = Element.child("xvg:particle");
      const bool unresolved = (particle.SourceType IS VSF::REFERENCE) and (not Effect.Producers[i]);
      if ((particle.SourceType IS VSF::NONE) or (unresolved and (particle.Weight IS 0))) node.attribute("in", "none");
      else if (auto error = bind_filter_xml_input(node, "in", particle.SourceType, Effect.Producers[i], Positions,
          Consumer, Graph); error != ERR::Okay) return error;

      if ((particle.Width > 0) and (particle.Height > 0)) {
         node.attribute("rect", node.number(particle.X) + ' ' + node.number(particle.Y) + ' ' +
            node.number(particle.Width) + ' ' + node.number(particle.Height));
      }
      if (particle.Weight != 1.0) node.attribute("weight", particle.Weight);
      if (not node.Valid) return ERR::InvalidValue;
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Writes a named input that accepts standard sources as well as earlier results, such as the FlowFX field and the
// RefractionFX height map.  An unbound input is omitted.

static ERR bind_source_input_xml(const filter_named_input &Input, CSTRING Attribute, filter_xml_element &Element,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph = {})
{
   if (Input.Source IS VSF::NONE) return ERR::Okay;
   return bind_filter_xml_input(Element, Attribute, Input.Source, Input.Reference, Positions, Consumer, Graph);
}

static const filter_named_input * source_input_xml(extFilterEffect *Effect, CSTRING &Attribute)
{
   if (Effect->classID() IS CLASSID::FLOWFX) {
      Attribute = "field";
      return &((const extFlowFX *)Effect)->FieldInput;
   }
   else if (Effect->classID() IS CLASSID::REFRACTIONFX) {
      Attribute = "heightMap";
      return &((const extRefractionFX *)Effect)->HeightInput;
   }
   return nullptr;
}

//********************************************************************************************************************
// PavingFX and WeaveFX read optional texture maps from earlier results through their named inputs.

static ERR bind_texture_maps_xml(extFilterEffect *Effect, filter_xml_element &Element,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph = {})
{
   const bool paving = Effect->classID() IS CLASSID::PAVINGFX;
   const CSTRING attributes[] = { paving ? "elementMap" : "warpMap", paving ? "jointMap" : "weftMap" };
   const auto inputs = Effect->FilterExtension->Inputs;

   if (inputs.size() != std::size(attributes)) return ERR::NoSupport;

   for (size_t slot = 0; slot < inputs.size(); slot++) {
      const auto &input = inputs[slot];
      if (input.Source IS VSF::NONE) continue;
      if (input.Source != VSF::REFERENCE) return ERR::NoSupport;
      if (auto error = bind_filter_xml_input(Element, attributes[slot], input.Source, input.Reference, Positions,
          Consumer, Graph); error != ERR::Okay) return error;
   }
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
      write_filter_param_attributes(binding, [&](std::string_view Name, std::string_view Value) {
         node.attribute(Name, Value);
      });
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR bind_filter_xml(std::span<extFilterEffect * const> Effects, std::span<filter_xml_element> Elements)
{
   const auto positions = filter_xml_positions(Effects);
   for (size_t i = 0; i < Effects.size(); i++) {
      auto effect = Effects[i];
      auto &element = Elements[i];

      auto bind = [&](CSTRING Attribute, VSF Source, objFilterEffect *Producer, std::string_view Prefix = {}) {
         return bind_filter_xml_input(element, Attribute, Source, Producer, positions, i, Elements, Prefix);
      };

      const auto operation = describe_filter_operation(effect);
      if (effect->classID() IS CLASSID::MATHFX) {
         // Unset operands fall back to constants.  An explicit in="none" prevents the implicit previous result.

         const auto math = (const extMathFX *)effect;
         const int arity = math_operator_arity(math->Operator);

         // A generating operator reads no operands, so its input is not exported.
         if (arity >= 1) {
            if (effect->SourceType IS VSF::NONE) element.attribute("in", "none");
            else if (auto error = bind("in", effect->SourceType, effect->Input); error != ERR::Okay) return error;
         }

         if ((arity >= 2) and (effect->MixType != VSF::NONE)) {
            if (auto error = bind("in2", effect->MixType, effect->Mix); error != ERR::Okay) return error;
         }

         if ((arity >= 3) and (math->ThirdInput.Source != VSF::NONE)) {
            if (auto error = bind("in3", math->ThirdInput.Source, math->ThirdInput.Reference); error != ERR::Okay) {
               return error;
            }
         }
      }
      else if ((operation.Inputs IS filter_inputs::SINGLE) or (operation.Inputs IS filter_inputs::DUAL)) {
         if (auto error = bind("in", effect->SourceType, effect->Input); error != ERR::Okay) return error;
      }

      if ((operation.Inputs IS filter_inputs::DUAL) and (effect->classID() != CLASSID::MATHFX)) {
         if (auto error = bind("in2", effect->MixType, effect->Mix); error != ERR::Okay) return error;
      }
      else if ((effect->classID() IS CLASSID::LIGHTINGFX) and (effect->MixType != VSF::NONE)) {
         if (auto error = bind("xvg:albedo", effect->MixType, effect->Mix); error != ERR::Okay) return error;
      }

      if (operation.Inputs IS filter_inputs::MERGE) {
         if (auto error = bind_merge_xml(*(extMergeFX *)effect, element, positions, i, Elements);
             error != ERR::Okay) return error;
      }

      if (effect->classID() IS CLASSID::DISPLACEMENTFX) {
         const auto &map = ((const extDisplacementFX *)effect)->VectorMap;
         if (map.Source != VSF::NONE) {
            if (map.Source != VSF::REFERENCE) return ERR::NoSupport;
            if (auto error = bind("xvg:vectorMap", map.Source, map.Reference); error != ERR::Okay) return error;
         }
      }
      else if (effect->classID() IS CLASSID::COMPOSITEFX) {
         const auto &mask = ((extCompositeFX *)effect)->AmountMask;
         if (mask.Source != VSF::NONE) {
            if (auto error = bind("xvg:amountMask", mask.Source, mask.Reference); error != ERR::Okay) return error;
         }
      }
      else if (effect->classID() IS CLASSID::MATHFX) {
         // Operands were bound above.
      }
      else if (effect->classID() IS CLASSID::CHANNELFX) {
         const auto channel = (const extChannelFX *)effect;
         for (size_t slot = 0; slot < channel->MapInputs.size(); slot++) {
            const auto &input = channel->MapInputs[slot];
            if ((input.Source IS VSF::NONE) or (not channel_input_active(channel, slot))) continue;
            if (auto error = bind(glChannelInputAttributes[slot], input.Source, input.Reference); error != ERR::Okay) {
               return error;
            }
         }
      }
      else if (effect->classID() IS CLASSID::LOOKUPFX) {
         const auto lookup = (const extLookupFX *)effect;
         for (const auto &[attribute, map] : { std::pair { "xMap", &lookup->XMapInput },
             std::pair { "yMap", &lookup->YMapInput }, std::pair { "coordinates", &lookup->CoordinatesInput } }) {
            if (map->Source IS VSF::NONE) continue;
            if (map->Source != VSF::REFERENCE) return ERR::NoSupport;
            if (auto error = bind(attribute, map->Source, map->Reference); error != ERR::Okay) return error;
         }
      }
      else if (effect->classID() IS CLASSID::SCATTERFX) {
         if (auto error = bind_scatter_xml(*(extScatterFX *)effect, element, positions, i, Elements);
             error != ERR::Okay) return error;
      }
      else if (CSTRING attribute; auto input = source_input_xml(effect, attribute)) {
         if (auto error = bind_source_input_xml(*input, attribute, element, positions, i, Elements);
             error != ERR::Okay) return error;
      }
      else if (effect->FilterExtension and (not effect->FilterExtension->Inputs.empty())) {
         if ((effect->classID() IS CLASSID::PAVINGFX) or (effect->classID() IS CLASSID::WEAVEFX)) {
            if (auto error = bind_texture_maps_xml(effect, element, positions, i, Elements); error != ERR::Okay) {
               return error;
            }
         }
         else if (effect->classID() IS CLASSID::GRADIENTMAPFX) {
            const auto &gradient = ((const extGradientMapFX *)effect)->GradientInput;
            if (gradient.Source != VSF::NONE) {
               if (gradient.Source != VSF::REFERENCE) return ERR::NoSupport;
               if (auto error = bind("gradient", gradient.Source, gradient.Reference); error != ERR::Okay) {
                  return error;
               }
            }
         }
         else {
            if (effect->classID() != CLASSID::LIGHTINGFX) return ERR::NoSupport;

            const bool combined = ((const extLightingFX *)effect)->Type IS LT::COMBINED;
            const CSTRING attributes[] = { "xvg:normalMap", "xvg:occlusionMap", "xvg:roughnessMap",
               combined ? "xvg:matcap" : "xvg:combinedMatcap" };
            const auto inputs = effect->FilterExtension->Inputs;

            if (inputs.size() != std::size(attributes)) return ERR::NoSupport;

            for (size_t slot = 0; slot < inputs.size(); slot++) {
               const auto &input = inputs[slot];
               if (input.Source IS VSF::NONE) continue;
               if (input.Source != VSF::REFERENCE) return ERR::NoSupport;
               // The matcap attribute also accepts a path, so its result reference takes a '#' prefix.
               const std::string_view prefix = (&input IS &((const extLightingFX *)effect)->MatcapEffect) ? "#" : "";
               if (auto error = bind(attributes[slot], input.Source, input.Reference, prefix); error != ERR::Okay) {
                  return error;
               }
            }
         }
      }

      if (effect->ColourSpace IS VCS::SRGB) element.attribute("color-interpolation-filters", "sRGB");
      else if (effect->ColourSpace IS VCS::LINEAR_RGB) element.attribute("color-interpolation-filters", "linearRGB");

      if (auto error = bind_filter_param_xml(active_filter_params(effect), element, positions, i, Elements);
          error != ERR::Okay) return error;
   }

   return ERR::Okay;
}

//********************************************************************************************************************

static ERR FILTEREFFECT_GET_XMLDef(extFilterEffect *Self, std::string &Value)
{
   filter_xml_element element;
   const bool merge = Self->classID() IS CLASSID::MERGEFX;
   const bool scatter = Self->classID() IS CLASSID::SCATTERFX;
   CSTRING source_attribute = nullptr;
   const auto source_input = source_input_xml(Self, source_attribute);
   const auto weave = (Self->classID() IS CLASSID::WEAVEFX) ? (const extWeaveFX *)Self : nullptr;
   const bool weave_maps = weave and std::ranges::any_of(weave->MapInputs, [](const auto &Input) {
      return Input.Source IS VSF::REFERENCE;
   });
   const auto bindings = active_filter_params(Self);
   filter_positions positions;
   size_t consumer = 0;
   if (merge or scatter or weave_maps or (not bindings.empty()) or
       (source_input and (source_input->Source IS VSF::REFERENCE))) {
      if (not Self->Filter) return ERR::InvalidState;
      positions = filter_xml_positions(Self->Filter->Effects);
      const auto position = positions.find(Self);
      if (position IS positions.end()) return ERR::InvalidState;
      consumer = position->second;
   }
   if (merge) {
      if (auto error = bind_merge_xml(*(extMergeFX *)Self, element, positions, consumer);
          error != ERR::Okay) return error;
   }
   else if (scatter) {
      if (auto error = bind_scatter_xml(*(extScatterFX *)Self, element, positions, consumer);
          error != ERR::Okay) return error;
   }
   else if (source_input) {
      if (auto error = bind_source_input_xml(*source_input, source_attribute, element, positions, consumer);
          error != ERR::Okay) return error;
   }
   else if (weave_maps) {
      if (auto error = bind_texture_maps_xml(Self, element, positions, consumer); error != ERR::Okay) return error;
   }
   if (auto error = bind_filter_param_xml(bindings, element, positions, consumer);
       error != ERR::Okay) return error;
   if (auto error = describe_filter_xml(Self, element); error != ERR::Okay) return error;
   std::string xml;
   const bool fragment = (not element.Complete) and element.Children.empty();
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

An unsupported effect or resource returns `ERR::NoSupport`.  File-backed resources must have a document-relative
reference.  A vector source must be a named definition in the filter's scene.  A broken input binding returns an
error.  An empty filter produces an empty fragment.
-END-

*********************************************************************************************************************/

static ERR VECTORFILTER_GET_EffectXML(extVectorFilter *Self, std::string &Value)
{
   std::vector<filter_xml_element> elements(Self->Effects.size());
   if (auto error = bind_filter_xml(Self->Effects, elements); error != ERR::Okay) return error;

   std::string xml;
   for (size_t i = 0; i < elements.size(); i++) {
      auto &element = elements[i];
      if (not element.Result.empty()) element.attribute("result", element.Result);
      if (auto error = describe_filter_xml(Self->Effects[i], element); error != ERR::Okay) return error;
      if (auto error = element.write(xml); error != ERR::Okay) return error;
   }
   Value = std::move(xml);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Height: The height of the filter area.  Can be expressed as a fixed or scaled coordinate.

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
Inherit: Inherit attributes from a VectorFilter referenced here.

Attributes can be inherited from another filter by referencing that gradient in this field.  This feature is provided
primarily for the purpose of simplifying SVG compatibility and its use may result in an unnecessary performance penalty.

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
Opacity: The opacity of the filter.

The opacity of the filter is defined as a value between 0.0 and 1.0, with 1.0 being fully opaque.  The default value
is 1.0.

*********************************************************************************************************************/

static ERR VECTORFILTER_SET_Opacity(extVectorFilter *Self, double Value)
{
   Self->Opacity = std::clamp(Value, 0.0, 1.0);
   filter_modified(Self);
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
The alternative is `USERSPACE`, which positions the filter relative to the client vector's nearest viewport.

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

#include "filter_def.c"

//********************************************************************************************************************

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
   { "EffectXML",      FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, VECTORFILTER_GET_EffectXML },
   END_FIELD
};

//********************************************************************************************************************

ERR init_filter(void)
{
   clVectorFilter = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::VECTORFILTER),
      fl::Name("VectorFilter"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clVectorFilterActions),
      fl::Fields(clFilterFields),
      fl::Size(sizeof(extVectorFilter)),
      fl::Path(MOD_PATH));

   return clVectorFilter ? ERR::Okay : ERR::AddClass;
}
