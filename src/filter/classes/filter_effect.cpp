#include "filter_resample.h"

/*********************************************************************************************************************

-CLASS-
FilterEffect: FilterEffect is a support class for managing effects hosted by the VectorFilter class.

The FilterEffect class provides base-class functionality for effect classes.  FilterEffect objects must not be
instantiated directly by the client.

The documented fields and actions here are integral to all effects that utilise this class.

The #Target bitmap is available while the effect renders and while a later effect still needs its result.
After the last consumer finishes, the renderer clears #Target and can reuse the storage.  The final effect's
target remains available through scene composition and can be retained internally until the next draw.

For effects that support parameter maps, use <code>SetKey</code> with a case-insensitive parameter name.  A binding
takes <code>in=source min=value max=value</code> with optional <code>channel</code>, <code>transfer</code> and
<code>edge</code> settings.  The positional form is <code>source min max [channel] [transfer] [edge]</code>.
Use <code>SourceGraphic</code>, <code>SourceAlpha</code>, <code>BackgroundImage</code> or <code>BackgroundAlpha</code>,
or identify an earlier effect by its unique name or numeric object ID prefixed with <code>#</code>.

The map interpolates between the two endpoints.  Length parameters accept percentages.  Pass an empty value or
<code>none</code> to restore the constant field value.  <code>GetKey</code> returns the canonical binding or lists
the configured parameters when the key is empty.

Effects that read a @FilterCurve through a curve slot, such as a <code>Profile</code> field, forward keys of the form
<code>slot.path</code> to the bound curve, e.g. <code>Profile.min.wave.shape</code>.

-END-

*********************************************************************************************************************/

/*********************************************************************************************************************

-ACTION-
GetKey: Read the parameter map bound to an effect parameter.

GetKey reports the parameter maps configured with #SetKey().  Name a mappable parameter in the Key to retrieve its
binding in canonical key-value form, for example <code>in=#4021 min=0 max=10% channel=red</code>.  The
<code>in</code>, <code>min</code> and <code>max</code> settings are always present.  The <code>channel</code>,
<code>transfer</code> and <code>edge</code> settings are included only when they differ from their defaults.
Standard sources are reported by their full names, such as <code>SourceGraphic</code>, and references to other
effects are reported by numeric object ID prefixed with <code>#</code>.  The result can be passed back to #SetKey()
unchanged.

Parameter names are case-insensitive and accept either the field name or the SVG attribute name of the parameter,
e.g. <code>JointWidth</code> or <code>jointWidth</code>.

Pass an empty Key to retrieve a comma-separated list of the parameters that currently have a binding, e.g.
<code>JointWidth,HueJitter</code>.  The list uses field names and is empty if no parameters are bound.

If the effect reads a @FilterCurve through a curve slot, a Key of the form <code>slot.path</code> is forwarded to
@FilterCurve.GetKey() for the curve bound to the slot, e.g. <code>Profile.rings.shape</code>.

-INPUT-
strview Key: The name of a mappable parameter or a curve slot path, or an empty string to list the bound parameters.
&str Value: The binding or parameter list is returned here.

-ERRORS-
Okay
NullArgs
InvalidState: The effect is not attached to a live VectorFilter.
TimeOut: The parent VectorFilter is locked by another thread, e.g. while it is being drawn.
NoSupport: The effect does not support a parameter map for the named parameter.
Search: The named parameter has no binding.
FieldNotSet: The named curve slot has no curve.
-END-

*********************************************************************************************************************/

static ERR FILTEREFFECT_GetKey(extFilterEffect *Self, struct acGetKey *Args)
{
   if ((not Args) or (not Args->Value)) return ERR::NullArgs;
   auto filter = Self->Filter;
   if (not filter) return ERR::InvalidState;

   // Drawing locks the filter before the effect.  Avoid waiting for the parent while holding the child lock.

   if (auto error = filter->lock(0); error != ERR::Okay) return error;
   const auto unlock = kt::Defer([&]() { filter->unlock(); });
   #ifdef UNIT_TESTS
      if (Args->Key IS "@test-draw-count") {
         *Args->Value = std::to_string(Self->TestDrawCount);
         return ERR::Okay;
      }
   #endif
   extFilterCurve *curve;
   std::string_view path;
   if (auto error = resolve_effect_curve_key(Self, Args->Key, curve, path); error != ERR::NoSupport) {
      if (error != ERR::Okay) return error;
      return get_filter_curve_key(curve, path, *Args->Value);
   }
   return get_filter_param(Self, Args->Key, *Args->Value);
}

//********************************************************************************************************************

static ERR FILTEREFFECT_Init(extFilterEffect *Self)
{
   kt::Log log;

   if ((not Self->Filter) or (Self->Owner != Self->Filter)) return log.warning(ERR::UnsupportedOwner);
   auto filter = Self->Filter;
   if (auto error = filter->lock(0); error != ERR::Okay) return error;
   const auto unlock = kt::Defer([&]() { filter->unlock(); });

   // Resolve the implicit input once, using the current authored order.
   if (Self->SourceType IS VSF::PREVIOUS) {
      const auto &effects = filter->Effects;

      auto position = std::ranges::find(effects, Self);
      if (position IS effects.end()) return log.warning(ERR::InvalidState);

      if (position != effects.begin()) {
         Self->Input = *std::prev(position);
         Self->SourceType = VSF::REFERENCE;
      }
      else Self->SourceType = VSF::GRAPHIC;
   }

   filter_modified(filter); // An effect added to a live filter changes its output
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
MoveToBack: Move an effect to the back of the VectorFilter's list order.
-END-
*********************************************************************************************************************/

static ERR FILTEREFFECT_MoveToBack(extFilterEffect *Self)
{
   auto filter = Self->Filter;
   if (not filter) return ERR::UnsupportedOwner;

   // Drawing locks the filter before the effect.  Avoid waiting for the parent while holding the child lock.

   if (auto error = filter->lock(0); error != ERR::Okay) return error;
   const auto unlock = kt::Defer([&]() { filter->unlock(); });
   if (filter->Render or filter->Composing) return ERR::InUse;

   auto &effects = filter->Effects;
   auto position = std::ranges::find(effects, Self);
   if (position IS effects.end()) return ERR::InvalidState;

   std::rotate(effects.begin(), position, std::next(position));
   update_filter_links(filter);
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
MoveToFront: Move an effect to the front of the VectorFilter's list order.
-END-
*********************************************************************************************************************/

static ERR FILTEREFFECT_MoveToFront(extFilterEffect *Self)
{
   auto filter = Self->Filter;
   if (not filter) return ERR::UnsupportedOwner;
   if (auto error = filter->lock(0); error != ERR::Okay) return error;
   const auto unlock = kt::Defer([&]() { filter->unlock(); });
   if (filter->Render or filter->Composing) return ERR::InUse;

   auto &effects = filter->Effects;
   auto position = std::ranges::find(effects, Self);
   if (position IS effects.end()) return ERR::InvalidState;

   std::rotate(position, std::next(position), effects.end());
   update_filter_links(filter);
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR FILTEREFFECT_NewOwner(extFilterEffect *Self, struct acNewOwner *Args)
{
   if ((not Args) or (not Args->NewOwner)) return ERR::NullArgs;
   if (Self->initialised() and (Args->NewOwner != Self->Owner)) return ERR::Immutable;

   // Edge-case handling if the owner changes prior to initialisation

   if (Self->Filter and (Args->NewOwner != Self->Filter)) {
      clear_filter_references(Self);
      unlink_filter_effect(Self);
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-ACTION-
SetKey: Bind a parameter map to an effect parameter, or remove an existing binding.

A parameter map replaces the constant value of an effect parameter with a value that varies by pixel.  Each pixel
samples one channel of a source image and interpolates between two endpoints: a sample of 0 produces the
<code>min</code> value and a sample of 1 produces the <code>max</code> value.  Setting <code>min</code> higher than
<code>max</code> inverts the map.  Pixels that have no sample use the constant field value.  Only some effects support
parameter maps, and each documents the parameters that can be mapped.

The Key names the parameter to bind.  Names are case-insensitive and accept either the field name or the SVG
attribute name of the parameter, e.g. <code>JointWidth</code> or <code>jointWidth</code>.

The Value is a whitespace-separated list of settings in either key-value form or positional form.  The two forms
cannot be mixed, and the form is chosen by the first setting.

<pre>in=SourceGraphic min=2 max=12 channel=red edge=clamp
SourceGraphic 2 12 red stored clamp</pre>

The positional order is <code>in min max [channel] [transfer] [edge]</code>.  The <code>in</code>, <code>min</code>
and <code>max</code> settings are mandatory, and each setting may appear only once.

<types type="Setting">
<type name="in">The source image.  Use <code>SourceGraphic</code>, <code>SourceAlpha</code>, <code>BackgroundImage</code> or <code>BackgroundAlpha</code> (these names are case-sensitive), or identify an earlier effect in the same filter by its unique name or by its numeric object ID prefixed with <code>#</code>.</type>
<type name="min">The parameter value for a sample of 0.  An optional leading <code>+</code> is permitted.  Length parameters also accept percentages.  The value must lie within the parameter's permitted range.</type>
<type name="max">The parameter value for a sample of 1, following the same rules as <code>min</code>.</type>
<type name="channel">The channel to sample: <code>red</code>, <code>green</code>, <code>blue</code>, <code>alpha</code> or <code>luminance</code>.  The default is <code>luminance</code>.</type>
<type name="transfer">How colour samples are decoded: <code>stored</code> uses the stored value and <code>linear</code> converts sRGB values to linear light.  The default is <code>linear</code> for <code>luminance</code> and <code>stored</code> for the other channels.  The <code>luminance</code> and <code>alpha</code> channels accept only their default.</type>
<type name="edge">Sampling outside the source bounds: <code>transparent</code>, <code>clamp</code>, <code>repeat</code> or <code>mirror</code>.  The default is set by the parameter.</type>
</types>

Option names and values, other than standard source names, are case-insensitive.  A new binding replaces any
existing binding for the same parameter.  Pass an empty Value or <code>none</code> to remove the binding and
restore the constant field value.  Removing a binding that does not exist is not an error.

Bindings cannot be changed while the parent filter is rendering.  A successful change marks the effect as modified
so that the filter is redrawn.  Use #GetKey() to read a binding back in canonical form.

If the effect reads a @FilterCurve through a curve slot, a Key of the form <code>slot.path</code> is forwarded to
@FilterCurve.SetKey() for the curve bound to the slot, e.g. <code>Profile.min.wave.shape</code>.  The slot name is
case-insensitive.  Keys without a full stop, or whose first part does not name a curve slot, are parameter names.

-INPUT-
strview Key: The name of a mappable parameter.
strview Value: The binding definition, or an empty string or <code>none</code> to remove the binding.

-ERRORS-
Okay
NullArgs: The Key is empty.
InvalidState: The effect is not attached to a live VectorFilter.
TimeOut: The parent VectorFilter is locked by another thread, e.g. while it is being drawn.
InUse: The parent VectorFilter is currently rendering.
NoSupport: The parameter cannot be mapped, or the referenced effect's output format is incompatible.
Syntax: The Value is malformed, a setting is repeated, or a mandatory setting is missing.
InvalidValue: An option or percentage is invalid, or the reference is ambiguous or not an earlier live sibling.
OutOfRange: An endpoint lies outside the parameter's permitted range.
Search: No effect in the filter matches the <code>in</code> reference.
Recursion: The effect references itself.
ArrayFull: The filter has reached its limit of parameter bindings.
FieldNotSet: The named curve slot has no curve.
-END-

*********************************************************************************************************************/

static ERR FILTEREFFECT_SetKey(extFilterEffect *Self, struct acSetKey *Args)
{
   if (not Args) return ERR::NullArgs;
   auto filter = Self->Filter;
   if (not filter) return ERR::InvalidState;

   if (auto error = filter->lock(0); error != ERR::Okay) return error;
   const auto unlock = kt::Defer([&]() { filter->unlock(); });

   extFilterCurve *curve;
   std::string_view path;

   if (auto error = resolve_effect_curve_key(Self, Args->Key, curve, path); error != ERR::NoSupport) {
      if (error != ERR::Okay) return error;
      return set_filter_curve_key(curve, path, Args->Value);
   }

   return set_filter_param(Self, Args->Key, Args->Value);
}

/*********************************************************************************************************************

-FIELD-
Input: Reference to another effect to be used as an input source.

If another effect should be used as a source input, it must be referenced here.  The #SourceType will be automatically
set to `REFERENCE` as a result.

This field is the SVG equivalent to `in`.  If the Input is not defined by the client then it will default to the
previous effect at initialisation if available, otherwise the source graphic is used.

Attach both effects to the same filter before setting this field.  The referenced effect must precede its consumer
when the pipeline is drawn.  If the producer is removed, this field is cleared and #SourceType retains
`REFERENCE`.  Set a new input or a supported standard source to repair the pipeline.

*********************************************************************************************************************/

ERR FILTEREFFECT_SET_Input(extFilterEffect *Self, extFilterEffect *Value)
{
   if (Value) {
      if (auto error = check_filter_reference(Self, Value, filter_input_role::INPUT); error != ERR::Okay) {
         return error;
      }
   }

   Self->Input = Value;
   Self->SourceType = Value ? VSF::REFERENCE : VSF::NIL;
   if (Self->Filter) Self->Filter->GraphRevision++;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ColourSpace: The colour space in which this effect processes its inputs.

By default the effect inherits @VectorFilter.ColourSpace.  Set `SRGB` or `LINEAR_RGB` to override it for this
effect alone.  Effects in different colour spaces can be chained freely, because every effect stores its result in
sRGB and decodes its inputs in its own colour space.  This field is the SVG equivalent of the
`color-interpolation-filters` property on a filter primitive.

*********************************************************************************************************************/

static ERR FILTEREFFECT_GET_ColourSpace(extFilterEffect *Self, VCS &Value)
{
   Value = Self->ColourSpace;
   return ERR::Okay;
}

static ERR FILTEREFFECT_SET_ColourSpace(extFilterEffect *Self, VCS Value)
{
   if ((Value != VCS::INHERIT) and (Value != VCS::SRGB) and (Value != VCS::LINEAR_RGB)) return ERR::OutOfRange;
   Self->ColourSpace = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Height: Primitive height of the effect area.

The `(Width, Height)` field values define the dimensions of the effect within the target clipping area.

*********************************************************************************************************************/

static ERR FILTEREFFECT_SET_Height(extFilterEffect *Self, Unit &Value)
{
   Self->Height = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Mix: Reference to another effect to be used as a mixer with Input.

If another effect should be used as a mixed source input, it must be referenced here.  The #MixType will be
automatically set to `REFERENCE` as a result.

This field is the SVG equivalent to `in2`.  Effects that support a mixed source require an earlier producer in the
same filter or a standard source selected through #MixType.  Removing a referenced producer clears this field and
leaves #MixType set to `REFERENCE` until the input is repaired.

*********************************************************************************************************************/

static ERR FILTEREFFECT_SET_Mix(extFilterEffect *Self, extFilterEffect *Value)
{
   if (Value) {
      if (auto error = check_filter_reference(Self, Value, filter_input_role::MIX); error != ERR::Okay) {
         return error;
      }
   }

   Self->Mix = Value;
   Self->MixType = Value ? VSF::REFERENCE : VSF::NIL;
   if (Self->Filter) Self->Filter->GraphRevision++;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
MixType: If a secondary mix input is required for the effect, specify it here.
Lookup: VSF

Some effects support a secondary mix input for compositing, such as the @CompositeFX class.  If the mixing source is
a reference to another effect, set the #Mix field instead and this field will be set to `REFERENCE` automatically.

*********************************************************************************************************************/

static ERR FILTEREFFECT_SET_MixType(extFilterEffect *Self, VSF Value)
{
   if (filter_assign(Self->MixType, Value) and Self->Filter) Self->Filter->GraphRevision++;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ResolutionScale: Sets the pixel density at which this effect runs.
Range: [0.125,4]

The default is 1.0, which uses the composition's pixel grid.  Use a smaller scale for a coarse intermediate
or a larger scale for supersampling.  The accepted range is 0.125 to 4.0, inclusive.  Values within 0.000001
of 1.0 are rounded to 1.0.

Rendering at other scales requires @VectorScene.Compliance to be `NONE`.  The renderer adapts inputs to the
effect's grid according to #ScaleFilter and resolves the final result to the composition's pixel grid.  @LookupFX
is the exception: it samples its Input at the producer's own scale, so a dense source can supply detail to a
magnifying lookup that runs at a lower scale.

Lengths given in user space, such as blur deviations and lighting coordinates, keep their size in the scene at any
scale.  Effects that default to device pixels do not: @ConvolveFX without @ConvolveFX.UnitX and @ConvolveFX.UnitY,
and @PercentileFX without @PercentileFX.RadiusX and @PercentileFX.RadiusY, cover a larger part of the scene when
the scale is reduced.  Set explicit lengths if the footprint must not change with the scale.  @ContourFX returns
`PIXELS` distances in composition pixels at any scale.

Reducing the scale to 0.5 cuts the work and memory of a step by about four times, which suits wide blurs, deep
distance fields and smooth procedural textures.  Each doubling of the scale quadruples the step's memory use.

In SVG, set `resolutionScale` on Kōtuku filter primitives and `xvg:resolutionScale` on standard SVG filter
primitives.

-ERRORS-
Okay
InvalidValue: The scale is non-finite or non-positive.
OutOfRange: The scale is outside the accepted range.
-END-

*********************************************************************************************************************/

static ERR FILTEREFFECT_GET_ResolutionScale(extFilterEffect *Self, double &Value)
{
   Value = Self->ResolutionScale;
   return ERR::Okay;
}

static ERR FILTEREFFECT_SET_ResolutionScale(extFilterEffect *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value <= 0.0)) return ERR::InvalidValue;
   if (not filter_resample::valid_scale(Value)) return ERR::OutOfRange;
   const double scale = ((Value >= 1.0 - 1e-6) and (Value <= 1.0 + 1e-6)) ? 1.0 : Value;
   if (Self->ResolutionScale != scale) {
      Self->ResolutionScale = scale;
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ScaleFilter: Selects the kernel for adapting inputs from other resolutions.
Lookup: VSM

`AUTO` and `BILINEAR` average source pixel coverage when reducing resolution and use bilinear interpolation
when increasing it.  `NEIGHBOUR` selects the nearest source pixel.  `BICUBIC` uses the Catmull-Rom kernel.
The default is `AUTO`.  The final effect also uses this kernel when resolving to the composition's pixel grid.
The setter accepts only these four `VSM` values.

When a scene filter shares a supersampled `SourceGraphic` or `SourceAlpha` capture, lower-resolution effects
read that capture with `AUTO` to preserve pixel coverage.

In SVG, set `scaleFilter` on Kōtuku filter primitives and `xvg:scaleFilter` on standard SVG filter primitives.
The attribute accepts `auto`, `neighbour` (or `neighbor`), `bilinear` and `bicubic`.

-ERRORS-
Okay
OutOfRange: The kernel is outside the supported set.
-END-

*********************************************************************************************************************/

static ERR FILTEREFFECT_GET_ScaleFilter(extFilterEffect *Self, VSM &Value)
{
   Value = Self->ScaleFilter;
   return ERR::Okay;
}

static ERR FILTEREFFECT_SET_ScaleFilter(extFilterEffect *Self, VSM Value)
{
   if (not filter_resample::valid_method(Value)) return ERR::OutOfRange;
   if (Self->ScaleFilter != Value) {
      Self->ScaleFilter = Value;
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
SourceType: Specifies an input source for the effect algorithm, if required.
Lookup: VSF

If an effect requires an input source for processing, it must be specified here.  If the source is a reference to
another effect, set the #Input field instead and this field will be set to `REFERENCE` automatically.

*********************************************************************************************************************/

ERR FILTEREFFECT_SET_SourceType(extFilterEffect *Self, VSF Value)
{
   if (filter_assign(Self->SourceType, Value) and Self->Filter) Self->Filter->GraphRevision++;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Width: Primitive width of the effect area.

The (Width,Height) field values define the dimensions of the effect within the target clipping area.

If a primitive subregion value is undefined, it defaults to the union of the subregions of the effects referenced as
inputs.  If the effect has no referenced inputs, or uses a standard input such as `SourceGraphic`, the default is the
filter region.  Output that falls outside of the primitive subregion is cleared.

*********************************************************************************************************************/

static ERR FILTEREFFECT_SET_Width(extFilterEffect *Self, Unit &Value)
{
   Self->Width = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
X: Primitive X coordinate for the effect.

The (X,Y) field values define the offset of the effect within the target clipping area.  Undefined values default
as described for #Width.

*********************************************************************************************************************/

static ERR FILTEREFFECT_SET_X(extFilterEffect *Self, Unit &Value)
{
   Self->X = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes an individual filter primitive in SVG syntax.

For most primitives the string contains the element name and attributes, without angle brackets.  Lighting,
component transfer and primitives with child nodes return complete elements.

Named inputs, merge layers and parameter maps use the same result names as @VectorFilter.EffectXML.  Use that field to
export the complete pipeline with its primary and secondary inputs and result declarations.

Expressions specific to Kōtuku use the Kōtuku XML namespace.  Declare the `kotuku` prefix and, for image
references, the `xlink` prefix on the enclosing document.  Unsupported effects and resources return
`ERR::NoSupport`.

-FIELD-
Y: Primitive Y coordinate for the effect.

The (X,Y) field values define the offset of the effect within the target clipping area.
-END-

*********************************************************************************************************************/

static ERR FILTEREFFECT_SET_Y(extFilterEffect *Self, Unit &Value)
{
   Self->Y = Value;
   effect_modified(Self);
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_effect_def.c"

static const FieldArray clFilterEffectFields[] = {
   { "Next",            FDF_OBJECT|FDF_RW, nullptr, nullptr, CLASSID::FILTEREFFECT },
   { "Prev",            FDF_OBJECT|FDF_RW, nullptr, nullptr, CLASSID::FILTEREFFECT },
   { "Target",          FDF_OBJECT|FDF_RW, nullptr, nullptr, CLASSID::BITMAP },
   { "Input",           FDF_OBJECT|FDF_RW, nullptr, FILTEREFFECT_SET_Input, CLASSID::FILTEREFFECT },
   { "Mix",             FDF_OBJECT|FDF_RW, nullptr, FILTEREFFECT_SET_Mix, CLASSID::FILTEREFFECT },
   { "X",               FDF_UNIT|FDF_RW, nullptr, FILTEREFFECT_SET_X },
   { "Y",               FDF_UNIT|FDF_RW, nullptr, FILTEREFFECT_SET_Y },
   { "Width",           FDF_UNIT|FDF_RW, nullptr, FILTEREFFECT_SET_Width },
   { "Height",          FDF_UNIT|FDF_RW, nullptr, FILTEREFFECT_SET_Height },
   { "SourceType",      FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FILTEREFFECT_SET_SourceType, &clFilterEffectSourceType },
   { "MixType",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FILTEREFFECT_SET_MixType, &clFilterEffectMixType },
   { "ColourSpace",     FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, FILTEREFFECT_GET_ColourSpace, FILTEREFFECT_SET_ColourSpace, &clFilterEffectVCS },
   { "ResolutionScale", FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, FILTEREFFECT_GET_ResolutionScale, FILTEREFFECT_SET_ResolutionScale },
   { "ScaleFilter",     FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, FILTEREFFECT_GET_ScaleFilter, FILTEREFFECT_SET_ScaleFilter, &clFilterEffectVSM },
   { "XMLDef",          FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_filtereffect(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::ClassVersion(VER_FILTEREFFECT),
      fl::Name("FilterEffect"),
      fl::Category(CCF::GRAPHICS),
      fl::Flags(CLF::FIXED_OWNER),
      fl::Actions(clFilterEffectActions),
      fl::Fields(clFilterEffectFields),
      fl::Size(sizeof(extFilterEffect)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}
