/*********************************************************************************************************************

Please note that this is not an extension of the Vector class.  It is used for the purposes of gradient definitions only.

-CLASS-
Gradient: Base class for colour gradient paint servers.

Gradient stores the common state shared by all gradient paint servers.  Concrete gradient classes such as
@GradientLinear, @GradientRadial and @GradientGouraud provide the fields that describe a specific gradient shape.

Gradient objects are definition objects and should normally be registered with a @VectorScene via
@VectorScene.AddDef() before being referenced by vector fill or stroke attributes.

-END-

*********************************************************************************************************************/

static ERR init_gradient_linear(void);
static ERR init_gradient_radial(void);
static ERR init_gradient_conic(void);
static ERR init_gradient_diamond(void);
static ERR init_gradient_contour(void);
static ERR init_gradient_gouraud(void);
static ERR init_gradient_mesh(void);
static ERR init_gradient_diffusion(void);
static ERR init_gradient_distal(void);

// Return a gradient table for a vector with its opacity multiplier applied.  The table is cached with the vector so
// that it does not need to be recalculated when required again.

GRADIENT_TABLE * get_gradient_table(extPainter &Painter, double Opacity)
{
   kt::Log log(__FUNCTION__);

   GradientColours *cols = ((extGradient *)Painter.Gradient)->colours();
   if (not cols) {
      log.warning("No colour table in gradient %p.", Painter.Gradient);
      return nullptr;
   }

   if (Opacity >= 1.0) return &cols->table;

   // A painter can inherit its gradient from a host scene outside its own viewport tree.
   auto &table = Painter.GradientTable;
   if (table and (Opacity IS Painter.GradientAlpha) and (table->Revision IS cols->table.Revision)) {
      return table.get();
   }

   if (not table) {
      table.reset(new (std::nothrow) GRADIENT_TABLE());
      if (not table) {
         log.warning("Failed to allocate fill gradient table");
         return nullptr;
      }
   }

   Painter.GradientAlpha = Opacity;
   table->Revision = cols->table.Revision;
   for (unsigned i=0; i < table->size(); i++) {
      const auto &colour = cols->table[i];
      (*table)[i] = agg::rgba8(colour.r, colour.g, colour.b, colour.a * Opacity);
   }

   table->before_start = agg::rgba8(cols->table.before_start, unsigned(cols->table.before_start.a * Opacity));
   return table.get();
}

//********************************************************************************************************************
// Build from the proposed source and settings before replacing any live table.  During construction the source
// and individual fields can arrive in any order, so only Init and atomic edits validate the complete pair.

static ERR build_gradient_ramp(extGradient *Self, const kt::vector<GradientStop> &Stops, std::string_view Map,
   const colour_adjustment::Settings &Adjustment)
{
   colour_adjustment::Transform transform;
   const auto active = Adjustment.Mode != CM::NONE;
   if (active) {
      if (auto error = Adjustment.compile(transform); error != ERR::Okay) return error;
   }

   std::unique_ptr<GradientColours> colours;
   if (not Stops.empty()) {
      colours.reset(new (std::nothrow) GradientColours(Stops, Self->ColourSpace, Self->Interpolation,
         Self->HueMethod, Self->Resolution, Self->Gamma, Self->Easing, active ? &transform : nullptr));
   }
   else if (not Map.empty()) {
      const auto it = glColourMaps.find(Map);
      if (it IS glColourMaps.end()) return ERR::NotFound;
      colours.reset(new (std::nothrow) GradientColours(it->second, Self->Resolution, Self->Gamma, Self->Easing,
         active ? &transform : nullptr));
   }
   else return ERR::Okay;

   if (not colours) return ERR::AllocMemory;
   if (not Self->State) Self->State = new (std::nothrow) GradientState;
   if (not Self->State) return ERR::AllocMemory;
   if (auto previous = Self->colours()) colours->table.Revision = previous->table.Revision + 1;
   Self->State->Colours = std::move(colours);
   Self->State->ChangesAlpha = active and transform.ChangesAlpha;
   return ERR::Okay;
}

static ERR set_gradient_adjustment(extGradient *Self, CM Mode, std::span<const double> Values, bool Validate)
{
   const auto id = Self->classID();
   if ((Mode != CM::NONE) and ((id IS CLASSID::GRADIENTGOURAUD) or (id IS CLASSID::GRADIENTMESH) or
       (id IS CLASSID::GRADIENTDIFFUSION))) return ERR::NoSupport;

   colour_adjustment::Settings next;
   if (auto error = next.assign(Mode, Values, Validate); error != ERR::Okay) return error;
   if (Validate and (not Self->initialised())) {
      // An atomic call before Init must still reject overflowing coefficients.
      colour_adjustment::Transform transform;
      if (auto error = next.compile(transform); error != ERR::Okay) return error;
   }
   if (Self->adjustment() IS next) return ERR::Okay;
   if (Self->initialised()) {
      auto error = build_gradient_ramp(Self, Self->Stops, Self->ColourMap, next);
      if (error != ERR::Okay) return error;
   }

   if (not Self->State) Self->State = new (std::nothrow) GradientState;
   if (not Self->State) return ERR::AllocMemory;
   Self->State->Adjustment = next;
   if (Self->initialised()) Self->modified();
   return ERR::Okay;
}

template<class T>
static ERR update_gradient_ramp_field(extGradient *Self, T &Field, T Value, bool Rebuild)
{
   if (Field IS Value) return ERR::Okay;

   const auto previous = Field;
   Field = Value;
   if (Rebuild and Self->initialised()) {
      auto error = build_gradient_ramp(Self, Self->Stops, Self->ColourMap, Self->adjustment());
      if (error != ERR::Okay) {
         Field = previous;
         return error;
      }
   }

   if (Self->initialised()) Self->modified();
   return ERR::Okay;
}

//********************************************************************************************************************

template <class T>
static void assign_gradient_records(std::vector<T> &Records, std::span<const T> Values)
{
   // The caller may pass the getter's span or any subspan back to the setter.  Copy towards the start
   // before shrinking, since vector::assign cannot take iterators into its own storage.
   if (Values.size() > Records.size()) Records.assign(Values.begin(), Values.end());
   else {
      if (Values.data() != Records.data()) std::copy(Values.begin(), Values.end(), Records.begin());
      Records.resize(Values.size());
   }
}

template <class T>
static ERR register_gradient_class(OBJECTPTR &Class, const ActionArray *Actions, std::span<const FieldArray> Fields)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::GRADIENT),
      fl::ClassID(T::CLASS_ID),
      fl::Name(T::CLASS_NAME),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(Actions),
      fl::Fields(Fields),
      fl::Size(sizeof(T)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

template <class T>
static ERR init_distance_gradient(T *Self)
{
   kt::Log log;

   if (Self->Units IS VUNIT::USERSPACE) {
      log.warning("%s is not compatible with Units.USERSPACE.", T::CLASS_NAME);
      Self->Units = VUNIT::BOUNDING_BOX;
   }

   if (Self->Floor >= Self->Multiplier) return log.warning(ERR::OutOfRange);
   return ERR::Okay;
}

template <class T, void (*Invalidate)(T *)>
static ERR set_gradient_floor(T *Self, double Value)
{
   if (Value < 0) return ERR::OutOfRange;
   Self->Floor = Value;
   Invalidate(Self);
   return ERR::Okay;
}

template <class T, void (*Invalidate)(T *)>
static ERR set_gradient_multiplier(T *Self, double Value)
{
   if ((Value < 0.01) or (Value > 10)) return ERR::OutOfRange;
   Self->Multiplier = Value;
   Invalidate(Self);
   return ERR::Okay;
}

//********************************************************************************************************************
// Gouraud, mesh and diffusion gradients supply their own colours.

static ERR GRADIENT_UNSUPPORTED_Colour(extGradient *, FRGB *)
{
   return kt::Log().warning(ERR::UnsupportedField);
}

static ERR GRADIENT_UNSUPPORTED_ColourMap(extGradient *, const std::string_view &)
{
   return kt::Log().warning(ERR::UnsupportedField);
}

static ERR GRADIENT_UNSUPPORTED_SpreadMethod(extGradient *, VSPREAD)
{
   return kt::Log().warning(ERR::UnsupportedField);
}

static ERR GRADIENT_UNSUPPORTED_Stops(extGradient *, const std::span<const GradientStop> &)
{
   return kt::Log().warning(ERR::UnsupportedField);
}

//********************************************************************************************************************

static ERR GRADIENT_Init(extGradient *Self)
{
   auto error = validate_spread_and_units(Self->SpreadMethod, Self->Units);
   if (error != ERR::Okay) return error;

   colour_adjustment::Settings adjustment;
   error = adjustment.assign(Self->adjustment().Mode, Self->colourValues(), true);
   if (error != ERR::Okay) return error;
   return build_gradient_ramp(Self, Self->Stops, Self->ColourMap, adjustment);
}

/*********************************************************************************************************************

-METHOD-
SetAdjustment: Replaces #ColourMode and #ColourValues together.

Use this method to change the number of parameters in one edit.  Invalid adjustments leave the current ramp
unchanged.  Pass NONE and an empty list to restore the original colours.

-INPUT-
int(CM) Mode: The colour adjustment to apply.
vector(double) Values: The parameters for the adjustment.

-ERRORS-
Okay
NullArgs
InvalidValue
BufferOverflow
Mismatch
OutOfRange
NoSupport

-END-

*********************************************************************************************************************/

static ERR GRADIENT_SetAdjustment(extGradient *Self, struct grad::SetAdjustment *Args)
{
   if ((not Args) or (not Args->Values)) return ERR::NullArgs;
   return set_gradient_adjustment(Self, Args->Mode, *Args->Values, true);
}

/*********************************************************************************************************************

-FIELD-
Colour: The default background colour to use when clipping is enabled.

The colour value in this field is applicable only when a gradient is in clip-mode by specifying the `VSPREAD::CLIP`
flag in #SpreadMethod.  By default, this field has an alpha value of zero to ensure that nothing is drawn outside
the initial bounds of the gradient.  Setting any other colour value will otherwise fill in those areas.

*********************************************************************************************************************/

static ERR GRADIENT_SET_Colour(extGradient *Self, FRGB *Value)
{
   if (Value) Self->Colour = *Value;
   else Self->Colour.Alpha = 0;

   if (Self->initialised()) Self->modified();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ColourMap: Assigns a pre-defined colourmap to the gradient.

An alternative to defining colour #Stops in a gradient is available in the form of named colourmaps.
Declaring a colourmap in this field will automatically populate the gradient with the colours defined in the map.

We currently support the following established colourmaps from the matplotlib and seaborn projects: `cmap:crest`,
`cmap:flare`, `cmap:icefire`, `cmap:inferno`, `cmap:magma`, `cmap:mako`, `cmap:plasma`, `cmap:rocket`,
`cmap:viridis`.

The use of colourmaps and custom stops are mutually exclusive.

*********************************************************************************************************************/

static ERR GRADIENT_SET_ColourMap(extGradient *Self, const std::string_view &Value)
{
   if (Value.empty()) return ERR::NoData;

   if (Self->ColourMap IS Value) return ERR::Okay;
   if (Self->initialised()) {
      if (auto error = build_gradient_ramp(Self, {}, Value, Self->adjustment()); error != ERR::Okay) return error;
   }
   else if (glColourMaps.find(Value) IS glColourMaps.end()) return ERR::NotFound;

   Self->Stops.clear();
   Self->ColourMap = Value;
   if (Self->initialised()) Self->modified();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ColourMode: Selects a colour adjustment for the ramp.
Lookup: CM

The adjustment acts on straight sRGB after interpolation and before resolution banding.  It leaves #Stops and
#ColourMap intact.  Use NONE to disable it.  Gouraud, mesh and diffusion gradients do not support adjustments.
Adjustments that change alpha use rendered byte alpha for height capture.

-FIELD-
ColourValues: Parameters for #ColourMode.

MATRIX takes 20 row-major RGBA coefficients with normalised offsets.  BRIGHTNESS takes a byte offset, CONTRAST
an adjustment from -1 to 1, SATURATE a multiplier and HUE or HUE_ROTATE an angle in degrees.  COLOURISE takes
three RGB multipliers and an optional strength from 0 (unchanged) to 1 (full tint, the default).  Other modes
ignore the values.  Use #SetAdjustment() to replace both fields together.

*********************************************************************************************************************/

static ERR GRADIENT_GET_ColourMode(extGradient *Self, CM *Value)
{
   *Value = Self->adjustment().Mode;
   return ERR::Okay;
}

static ERR GRADIENT_SET_ColourMode(extGradient *Self, CM Value)
{
   return set_gradient_adjustment(Self, Value, Self->colourValues(), Self->initialised());
}

//********************************************************************************************************************

static ERR GRADIENT_GET_ColourValues(extGradient *Self, std::span<double> &Array)
{
   Array = Self->colourValues();
   return ERR::Okay;
}

static ERR GRADIENT_SET_ColourValues(extGradient *Self, std::span<const double> &Array)
{
   return set_gradient_adjustment(Self, Self->adjustment().Mode, Array, Self->initialised());
}

/*********************************************************************************************************************

-FIELD-
ColourSpace: Defines the colour space to use when interpolating gradient colours.
Lookup: VCS

By default, gradient colours are interpolated in sRGB.  Setting `LINEAR_RGB` converts the sRGB stop colours to
linear RGB before interpolation and converts the result back to sRGB.  In both cases, alpha is interpolated
separately from the colour channels (straight alpha).

When #Interpolation is set to a value other than `GCI::DEFAULT`, it takes precedence over this field for gradients
defined by #Stops and for @GradientDiffusion.  Gouraud and mesh gradients always use this field.

-FIELD-
Easing: Selects the easing function for interpolation between gradient stops.
Lookup: GEZ

Easing modifies the interpolation position between each adjacent pair of #Stops.  For gradients sourced from #ColourMap,
it remaps the lookup position through the selected easing function before #Gamma and #Resolution are applied.  The
default `GEZ::LINEAR` mode leaves the gradient unchanged.

*********************************************************************************************************************/

static ERR GRADIENT_SET_Easing(extGradient *Self, GEZ Value)
{
   return update_gradient_ramp_field(Self, Self->Easing, Value, Self->colours() != nullptr);
}

/*********************************************************************************************************************

-FIELD-
HueMethod: Selects the hue arc for OKLCH stop interpolation.
Lookup: GHM

Determines the direction taken around the hue circle when interpolating between two #Stops in OKLCH, following the
CSS Color 4 hue interpolation rules.  The default is `SHORTER`.  If one of the two stops is achromatic (grey, black
or white) or fully transparent, its hue is undefined and the hue of the other stop is used, so this field has no
effect on that segment.

This field is only used when #Interpolation is `GCI::OKLCH` and the gradient is defined by #Stops.  Gouraud, mesh and
diffusion gradients ignore it.

*********************************************************************************************************************/

static ERR GRADIENT_SET_HueMethod(extGradient *Self, GHM Value)
{
   if ((Value < GHM::SHORTER) or (Value > GHM::DECREASING)) return ERR::OutOfRange;
   return update_gradient_ramp_field(Self, Self->HueMethod, Value, not Self->Stops.empty());
}

/*********************************************************************************************************************

-FIELD-
Interpolation: Selects the colour space for interpolation between gradient stops.
Lookup: GCI

`DEFAULT` interpolates in the colour space set by #ColourSpace, with straight alpha.  `OKLAB` and `OKLCH` take
precedence over #ColourSpace and interpolate in a perceptually uniform colour space, which avoids the grey midpoint
that sRGB produces between colours of distant hue.  `OKLAB` is the recommended choice for general use.
`OKLCH` retains more chroma in the midpoint, and the hue path between stops is selected by #HueMethod.

The OKLab and OKLCH modes follow CSS Color 4.  Colour components are premultiplied by alpha during interpolation, so
a fade from a colour to transparent keeps its colour instead of darkening.  Interpolated colours that fall outside
the sRGB gamut are mapped back into it by reducing chroma while preserving lightness and hue.

`PIGMENT` uses the Kubelka-Munk model to mix adjacent sRGB stop colours as pigments.  It takes precedence
over #ColourSpace.  Stop opacity weights each pigment's contribution, and the output alpha is interpolated separately
at the eased position.  A fully transparent stop contributes no pigment.

#Easing and #Gamma apply to stop-based ramps in every mode.  Gradients sourced from #ColourMap, Gouraud gradients
and mesh gradients ignore this field.  @GradientDiffusion supports only `DEFAULT` and `OKLAB` and uses premultiplied
alpha in both modes.

*********************************************************************************************************************/

static ERR GRADIENT_SET_Interpolation(extGradient *Self, GCI Value)
{
   if ((Value < GCI::DEFAULT) or (Value > GCI::PIGMENT)) return ERR::OutOfRange;
   return update_gradient_ramp_field(Self, Self->Interpolation, Value, not Self->Stops.empty());
}

/*********************************************************************************************************************

-FIELD-
Gamma: Applies a gamma curve to the gradient ramp.
Range: (0,)

Gamma remaps the completed colour ramp before #Resolution is applied.  Values greater than `1.0` bias the ramp toward
the first colour, while values between `0.0` and `1.0` bias it toward the last colour.  A value of `1.0` leaves the
gradient unchanged.

*********************************************************************************************************************/

static ERR GRADIENT_SET_Gamma(extGradient *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value <= 0)) return ERR::OutOfRange;
   return update_gradient_ramp_field(Self, Self->Gamma, Value, Self->colours() != nullptr);
}

/*********************************************************************************************************************

-FIELD-
SID: String identifier for a gradient.

The SID field is provided for the purpose of SVG support.  Where possible, we recommend that you use the existing
object name and automatically assigned ID's for identifiers.

*********************************************************************************************************************/

static ERR GRADIENT_SET_SID(extGradient *Self, const std::string_view &Value)
{
   if (not Value.empty()) {
      Self->SID = Value;
      Self->NumericID = strhash(Value);
   }
   else {
      Self->SID.clear();
      Self->NumericID = 0;
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Matrices: Applies one or more transforms to a gradient.

A transform can be applied to a gradient via one or more matrices.  These will influence how gradient fills are
rendered within their vector space.  Each matrix is represented by a !VectorMatrix structure, and the matrices are
linked in the order in which they should be applied.

-FIELD-
NumericID: Numeric identifier for a vector.

The NumericID field is provided for internal use by the SVG and vector modules.  If NumericID is set by the client,
then any value in #SID will be immediately cleared.

*********************************************************************************************************************/

static ERR GRADIENT_SET_NumericID(extGradient *Self, int Value)
{
   Self->NumericID = Value;
   Self->SID.clear();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Resolution: Affects the rate of change for colours in the gradient.
Range: [0,1]

By default, the colours generated for a gradient will be spaced for a smooth transition between stops that maximise
resolution.  The resolution can be reduced by setting the Resolution value to a fraction between 0 and 1.0.

This divides the 256-entry colour table into blocks of `max(1, floor((1 - Resolution) * 256))` entries, giving about
`1 / (1 - Resolution)` bands, and replaces each block with the root mean square of its sRGB-encoded colours and
straight alpha.

Resolution is at its maximum when this value is set to 1 (the default).

*********************************************************************************************************************/

static ERR GRADIENT_SET_Resolution(extGradient *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0) or (Value > 1.0)) return ERR::OutOfRange;
   return update_gradient_ramp_field(Self, Self->Resolution, Value, Self->colours() != nullptr);
}

/*********************************************************************************************************************

-FIELD-
SpreadMethod: Determines the rendering behaviour to use when gradient colours are cycled.

SpreadMethod determines what happens when the first cycle of gradient colours is exhausted and needs to begin again.
The default setting is `VSPREAD::PAD`.

*********************************************************************************************************************/

static ERR GRADIENT_SET_SpreadMethod(extGradient *Self, VSPREAD Value)
{
   Self->SpreadMethod = Value;
   Self->modified();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Stops: Defines the colours to use for the gradient.

The colours that will be used for drawing a gradient are defined by the Stops array.  At least two stops are required
to define a start and end point for interpolating the gradient colours.

*********************************************************************************************************************/

static ERR GRADIENT_SET_Stops(extGradient *Self, std::span<const GradientStop> *Value)
{
   if ((not Value) or (Value->size() < 2)) return ERR::InvalidValue;
   // getStops() exposes writable storage.  Passing it back can commit an in-place edit.
   auto same_stop = [](const GradientStop &A, const GradientStop &B) {
      return (A.Offset IS B.Offset) and (A.RGB.Red IS B.RGB.Red) and (A.RGB.Green IS B.RGB.Green) and
         (A.RGB.Blue IS B.RGB.Blue) and (A.RGB.Alpha IS B.RGB.Alpha);
   };
   if ((Value->data() != Self->Stops.data()) and std::ranges::equal(Self->Stops, *Value, same_stop)) {
      return ERR::Okay;
   }

   kt::vector<GradientStop> stops(Value->begin(), Value->end());
   if (Self->initialised()) {
      if (auto error = build_gradient_ramp(Self, stops, {}, Self->adjustment()); error != ERR::Okay) return error;
   }

   Self->Stops = std::move(stops);
   Self->ColourMap.clear();
   if (Self->initialised()) Self->modified();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Transform: Applies a transform to the gradient.

A transform can be applied to the gradient by setting this field with an SVG compliant transform string.

The transform operates in the coordinate system defined by @Gradient.Units.  For `BOUNDING_BOX` that is the normalised
space of the target's bounding box, as for SVG's `gradientTransform` with `objectBoundingBox`: `translate(0.25 0)` moves
the gradient by a quarter of the target's width, and `rotate(45 0.5 0.5)` rotates it about the centre of the target.
For `USERSPACE`, distances are measured in the target's user coordinates and scale with the viewport.

-FIELD-
XMLDef: Returns an SVG compliant XML element string that describes the gradient type.

Derived gradient classes override this field to return the SVG element name and any shape-specific attributes.
The returned string does not include angle brackets, common gradient attributes, stops or child elements.

-END-

*********************************************************************************************************************/

static ERR GRADIENT_GET_XMLDef(extGradient *, std::string &)
{
   return ERR::NoSupport;
}

static void gradient_xml_attr(std::stringstream &Stream, const std::string_view Name, double Value)
{
   Stream << " " << Name << "=\"" << Value << "\"";
}

static void gradient_xml_attr(std::stringstream &Stream, const std::string_view Name, const Unit &Value)
{
   if (Value.defined()) {
      if (Value.scaled()) Stream << " " << Name << "=\"" << double(Value) * 100.0 << "%\"";
      else gradient_xml_attr(Stream, Name, double(Value));
   }
}

/*********************************************************************************************************************

-FIELD-
Units: Defines the coordinate system for gradient coordinates.

The default coordinate system for gradients is `BOUNDING_BOX`, which positions the gradient around the vector that
references it.  The alternative is `USERSPACE`, which positions the gradient scaled to the current viewport.

*********************************************************************************************************************/

extGradient::~extGradient() {
   delete State;
}

//********************************************************************************************************************

#include "gradient_def.c"

// Gouraud, mesh and diffusion override these inherited fields with the same types as Gradient.

static const FieldArray glUnsupportedColour {
   "Colour", FDF_SYSTEM|FDF_VIRTUAL|FDF_STRUCT|FDF_RW|FDF_PURE, nullptr, GRADIENT_UNSUPPORTED_Colour, "FRGB"
};

static const FieldArray glUnsupportedColourMap {
   "ColourMap", FDF_SYSTEM|FDF_VIRTUAL|FDF_CPPSTRING|FDF_W|FDF_PURE, nullptr, GRADIENT_UNSUPPORTED_ColourMap
};

static const FieldArray glUnsupportedSpreadMethod {
   "SpreadMethod", FDF_SYSTEM|FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW, nullptr,
   GRADIENT_UNSUPPORTED_SpreadMethod, &clGradientSpreadMethod
};

static const FieldArray glUnsupportedStops {
   "Stops", FDF_SYSTEM|FDF_VIRTUAL|FDF_VECTOR|FDF_STRUCT|FDF_RW|FDF_PURE, nullptr,
   GRADIENT_UNSUPPORTED_Stops, "GradientStop"
};

static const FieldArray clGradientFields[] = {
   { "Matrices",      FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, set_painter_matrices<extGradient>, "VectorMatrix" },
   { "Stops",         FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, GRADIENT_SET_Stops, "GradientStop" },
   { "SID",           FDF_CPPSTRING|FDF_RW,      nullptr, GRADIENT_SET_SID },
   { "ColourMap",     FDF_CPPSTRING|FDF_RW,      nullptr, GRADIENT_SET_ColourMap },
   { "Colour",        FDF_STRUCT|FD_RW,          nullptr, GRADIENT_SET_Colour, "FRGB" },
   { "Resolution",    FDF_DOUBLE|FDF_RW,         nullptr, GRADIENT_SET_Resolution },
   { "Gamma",         FDF_DOUBLE|FDF_RW,         nullptr, GRADIENT_SET_Gamma },
   { "SpreadMethod",  FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENT_SET_SpreadMethod, &clGradientSpreadMethod },
   { "Units",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, set_painter_units<extGradient>, &clGradientUnits },
   { "ColourSpace",   FDF_INT|FDF_RI,            nullptr, nullptr, &clGradientColourSpace },
   { "Easing",        FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENT_SET_Easing, &clGradientEasing },
   { "Interpolation", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENT_SET_Interpolation, &clGradientInterpolation },
   { "HueMethod",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENT_SET_HueMethod, &clGradientHueMethod },
   { "NumericID",     FDF_INT|FDF_RW,            nullptr, GRADIENT_SET_NumericID },
   // Virtual fields
   { "ColourMode",    FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW,
      GRADIENT_GET_ColourMode, GRADIENT_SET_ColourMode, &clGradientCM },
   { "ColourValues",  FDF_VIRTUAL|FDF_DOUBLE|FDF_ARRAY|FDF_RW|FDF_PURE,
      GRADIENT_GET_ColourValues, GRADIENT_SET_ColourValues },
   { "Transform",     FDF_VIRTUAL|FDF_CPPSTRING|FDF_W, nullptr, set_painter_transform<extGradient> },
   { "XMLDef",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, GRADIENT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_gradient(void) // The gradient is a definition type for creating gradients and not drawing.
{
   clGradient = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::GRADIENT),
      fl::Name("Gradient"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clGradientActions),
      fl::Methods(clGradientMethods),
      fl::Fields(clGradientFields),
      fl::Size(sizeof(extGradient)),
      fl::Path(MOD_PATH));

   if (!clGradient) return ERR::AddClass;

   ERR error;
   if ((error = init_gradient_linear()) != ERR::Okay) return error;
   if ((error = init_gradient_radial()) != ERR::Okay) return error;
   if ((error = init_gradient_conic()) != ERR::Okay) return error;
   if ((error = init_gradient_diamond()) != ERR::Okay) return error;
   if ((error = init_gradient_contour()) != ERR::Okay) return error;
   if ((error = init_gradient_gouraud()) != ERR::Okay) return error;
   if ((error = init_gradient_mesh()) != ERR::Okay) return error;
   if ((error = init_gradient_diffusion()) != ERR::Okay) return error;
   if ((error = init_gradient_distal()) != ERR::Okay) return error;

   return error;
}
