/*********************************************************************************************************************

-CLASS-
GradeFX: Adjusts levels, brightness, contrast, hue, saturation and lightness in a single pass.

GradeFX applies #Exposure and normalises @FilterEffect.Input between #BlackPoint and #WhitePoint.  It applies
#Gamma and maps the result between #OutputBlack and #OutputWhite.  It then applies #Contrast around 0.5 and adds
#Brightness.  #PreserveColour selects whether these operations act on individual channels, luminance or luma.

Finally #Hue, #Saturation and #Lightness adjust the colour using #ColourModel.  Byte output uses encoded sRGB.
With @VectorFilter.Precision set to `HDR`, all adjustments use linear RGB.  Levels extrapolate outside the input
range, gamma preserves the sign, and saturation scales chroma around HSL lightness or HSY luma without clipping.
All intermediate values use double precision.  The result retains straight alpha and clears invisible pixels.
A scalar input produces a scalar field, skipping colour adjustments and preserving invalid samples.

All numeric controls accept per-pixel parameter maps through @FilterEffect.SetKey() or `xvg:param` children
of `xvg:feGrade`.  Map values replace the corresponding constants.  All adjustments default to identity.
Use this effect in a @VectorScene with compliance set to `NONE`.

-END-

*********************************************************************************************************************/

#include "colour_grade.h"

enum grade_param : uint16_t {
   GRADE_HUE, GRADE_SATURATION, GRADE_LIGHTNESS, GRADE_BRIGHTNESS, GRADE_CONTRAST,
   GRADE_GAMMA, GRADE_BLACKPOINT, GRADE_WHITEPOINT, GRADE_OUTPUTBLACK, GRADE_OUTPUTWHITE, GRADE_EXPOSURE
};

static constexpr double GRADE_LIMIT = std::numeric_limits<double>::max();
static constexpr std::array glGradeParams {
   filter_param_desc { "Hue", "hue", GRADE_HUE,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -GRADE_LIMIT, GRADE_LIMIT, FEM::CLAMP, nullptr, true },
   filter_param_desc { "Saturation", "saturation", GRADE_SATURATION,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -1.0, GRADE_LIMIT, FEM::CLAMP, nullptr, true },
   filter_param_desc { "Lightness", "lightness", GRADE_LIGHTNESS,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -1.0, 1.0, FEM::CLAMP, nullptr, true },
   filter_param_desc { "Brightness", "brightness", GRADE_BRIGHTNESS,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -GRADE_LIMIT, GRADE_LIMIT, FEM::CLAMP },
   filter_param_desc { "Contrast", "contrast", GRADE_CONTRAST,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -1.0, GRADE_LIMIT, FEM::CLAMP },
   filter_param_desc { "Gamma", "gamma", GRADE_GAMMA,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.01, 100.0, FEM::CLAMP },
   filter_param_desc { "BlackPoint", "blackPoint", GRADE_BLACKPOINT,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -GRADE_LIMIT, GRADE_LIMIT, FEM::CLAMP },
   filter_param_desc { "WhitePoint", "whitePoint", GRADE_WHITEPOINT,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -GRADE_LIMIT, GRADE_LIMIT, FEM::CLAMP },
   filter_param_desc { "OutputBlack", "outputBlack", GRADE_OUTPUTBLACK,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -GRADE_LIMIT, GRADE_LIMIT, FEM::CLAMP },
   filter_param_desc { "OutputWhite", "outputWhite", GRADE_OUTPUTWHITE,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -GRADE_LIMIT, GRADE_LIMIT, FEM::CLAMP },
   filter_param_desc { "Exposure", "exposure", GRADE_EXPOSURE,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -GRADE_LIMIT, GRADE_LIMIT, FEM::CLAMP }
};

// Map each descriptor to its value in the per-pixel copy of the settings.

static constexpr std::array glGradeMembers {
   &colour_grade::params::Hue,
   &colour_grade::params::Saturation,
   &colour_grade::params::Lightness,
   &colour_grade::params::Brightness,
   &colour_grade::params::Contrast,
   &colour_grade::params::Gamma,
   &colour_grade::params::BlackPoint,
   &colour_grade::params::WhitePoint,
   &colour_grade::params::OutputBlack,
   &colour_grade::params::OutputWhite,
   &colour_grade::params::Exposure
};

static_assert(glGradeMembers.size() IS glGradeParams.size());

class extGradeFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADEFX;
   static constexpr CSTRING CLASS_NAME = "GradeFX";
   using create = kt::Create<extGradeFX>;

   // The exported fields follow the field table, with eight-byte fields before four-byte fields.
   double Hue = 0.0;
   double Saturation = 0.0;
   double Lightness = 0.0;
   double Brightness = 0.0;
   double Contrast = 0.0;
   double Gamma = 1.0;
   double BlackPoint = 0.0;
   double WhitePoint = 1.0;
   double OutputBlack = 0.0;
   double OutputWhite = 1.0;
   PCM PreserveColour = PCM::NONE;
   GCM ColourModel = GCM::HSL;
   double Exposure = 0.0;

   filter_effect_extension Extension = { .Params = glGradeParams };

   colour_grade::params params() const {
      return { Hue, Saturation, Lightness, Brightness, Contrast, Gamma, BlackPoint, WhitePoint,
         OutputBlack, OutputWhite, PreserveColour, ColourModel, Exposure };
   }

   extGradeFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::PREVIOUS;
      FilterExtension = &Extension;
   }
};

/*********************************************************************************************************************
-ACTION-
Draw: Grade the input image or scalar field.
-END-
*********************************************************************************************************************/

static ERR GRADEFX_Draw(extGradeFX *Self, struct acDraw *Args)
{
   filter_surface_view source;
   if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;

   const auto base = Self->params();
   const bool scalar = source.Format IS filter_surface_format::SCALAR_F32;
   struct grade_map {
      double colour_grade::params::*Field;
      filter_param_sampler Sampler;
   };

   std::vector<grade_map> maps;
   for (const auto &binding : planned_filter_params(Self, source.Format)) {
      const auto id = binding.Desc->ParamID;
      auto &map = maps.emplace_back();
      map.Field = glGradeMembers[id];
      if (auto error = prepare_param_sampler(Self, id, base.*map.Field, map.Sampler); error != ERR::Okay) return error;
   }

   const auto sample = [&](int X, int Y) {
      auto p = base;
      for (const auto &map : maps) p.*map.Field = map.Sampler.sample_pixel(X, Y);
      return p;
   };

   if (scalar) {
      filter_surface_view target;
      float *data;
      if (auto error = get_numeric_target(Self, target, data); error != ERR::Okay) return error;
      auto clip = target.Valid;
      clip.shrinking(source.Valid);
      if (not clip.valid()) return ERR::Okay;

      const bool identity = maps.empty() and (not base.tonal());
      filter_rows(clip.width(), clip.top, clip.bottom, [&](int StartY, int EndY) {
         for (int y = StartY; y < EndY; y++) {
            const auto in = (const float *)source.row(y);
            auto out = data + std::ptrdiff_t(y) * (target.Stride / sizeof(float));
            if (identity) std::copy_n(in + clip.left, clip.width(), out + clip.left);
            else for (int x = clip.left; x < clip.right; x++) {
               out[x] = colour_grade::grade_scalar(in[x], sample(target.OriginX + x, target.OriginY + y));
            }
         }
      });
      return ERR::Okay;
   }

   if (source.Format IS filter_surface_format::RGBA_F32) {
      filter_surface_view target;
      float *data;
      if (auto error = get_hdr_target(Self, target, data); error != ERR::Okay) return error;
      auto clip = target.Valid;
      clip.shrinking(source.Valid);
      filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
         for (int y=Start; y < End; ++y) {
            const auto row = (const float *)source.row(y);
            auto out = data + y * (target.Stride / sizeof(float));
            for (int x=clip.left; x < clip.right; ++x) {
               const auto p = row + 4 * x;
               const auto params = sample(target.OriginX + x, target.OriginY + y);
               const auto rgb = colour_grade::grade_hdr({ p[0], p[1], p[2] }, params);
               write_hdr_pixel(out + 4 * x, float(rgb[0]), float(rgb[1]), float(rgb[2]), p[3]);
            }
         }
      });
      return ERR::Okay;
   }
   if (source.Format != filter_surface_format::RGBA8) return ERR::NoSupport;
   auto target = Self->Target;
   if ((not target) or (target->BytesPerPixel != 4)) return ERR::InvalidState;

   filter_surface_view straight;
   if (auto error = working_input(Self, source, CS::SRGB, filter_alpha::STRAIGHT, straight);
       error != ERR::Okay) return error;
   if ((not straight.Bitmap) or (straight.Bitmap->BytesPerPixel != 4)) return ERR::InvalidState;

   TClipRectangle<int> clip = { target->Clip.Left, target->Clip.Top, target->Clip.Right, target->Clip.Bottom };
   clip.shrinking(source.Valid);
   if (not clip.valid()) return ERR::Okay;

   const auto &src = *straight.Bitmap->ColourFormat;
   const auto &dst = *target->ColourFormat;
   const int sr = src.RedPos >> 3, sg = src.GreenPos >> 3, sb = src.BluePos >> 3, sa = src.AlphaPos >> 3;
   const int dr = dst.RedPos >> 3, dg = dst.GreenPos >> 3, db = dst.BluePos >> 3, da = dst.AlphaPos >> 3;
   const bool linear = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   const bool fixed = maps.empty() and (not base.chromatic());
   const bool identity = fixed and (not base.tonal());
   const bool use_lut = fixed and (not identity) and (base.PreserveColour IS PCM::NONE);
   std::array<uint8_t, 256> lut;
   if (use_lut) colour_grade::build_tonal_lut(base, linear, lut);

   filter_rows(clip.width(), clip.top, clip.bottom, [&](int StartY, int EndY) {
      for (int y = StartY; y < EndY; y++) {
         auto in = straight.row(y) + std::ptrdiff_t(clip.left) * 4;
         auto out = target->Data + std::ptrdiff_t(y) * target->LineWidth + std::ptrdiff_t(clip.left) * 4;
         for (int x = clip.left; x < clip.right; x++, in += 4, out += 4) {
            out[da] = in[sa];
            if (not out[da]) out[dr] = out[dg] = out[db] = 0;
            else if (identity) {
               out[dr] = in[sr];
               out[dg] = in[sg];
               out[db] = in[sb];
            }
            else if (use_lut) {
               out[dr] = lut[in[sr]];
               out[dg] = lut[in[sg]];
               out[db] = lut[in[sb]];
            }
            else {
               const auto p = sample(source.OriginX + x, source.OriginY + y);
               const auto rgb = colour_grade::grade_rgb(in[sr] / 255.0, in[sg] / 255.0, in[sb] / 255.0, p, linear);
               out[dr] = colour_grade::quantise(rgb[0]);
               out[dg] = colour_grade::quantise(rgb[1]);
               out[db] = colour_grade::quantise(rgb[2]);
            }
         }
      }
   });
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR update_grade(extGradeFX *Self, grade_param Param, double &Field, double Value)
{
   const auto &desc = glGradeParams[Param];
   if (auto error = filter_check_range(Value, desc.MinLimit, desc.MaxLimit); error != ERR::Okay) return error;
   return update_effect(Self, Field, Value);
}

/*********************************************************************************************************************

-FIELD-
BlackPoint: Sets the input value mapped to #OutputBlack.  Defaults to zero.

Changing either input endpoint or #Gamma clamps normalised samples to [0, 1].  Otherwise scalar fields can
extend beyond that interval, including signed height and distance fields.

*********************************************************************************************************************/

static ERR GRADEFX_SET_BlackPoint(extGradeFX *Self, double Value)
{
   return update_grade(Self, GRADE_BLACKPOINT, Self->BlackPoint, Value);
}

/*********************************************************************************************************************

-FIELD-
Exposure: Scales input light by two raised to this value in EV stops before levels are applied.

The default is zero.  One stop doubles the input and minus one stop halves it.  This field accepts a parameter map.

*********************************************************************************************************************/

static ERR GRADEFX_GET_Exposure(extGradeFX *Self, double &Value)
{
   Value = Self->Exposure;
   return ERR::Okay;
}

static ERR GRADEFX_SET_Exposure(extGradeFX *Self, double Value)
{
   return update_grade(Self, GRADE_EXPOSURE, Self->Exposure, Value);
}

/*********************************************************************************************************************

-FIELD-
Brightness: Adds a finite offset after contrast.  The default is zero and scalar offsets may exceed one.

*********************************************************************************************************************/

static ERR GRADEFX_SET_Brightness(extGradeFX *Self, double Value)
{
   return update_grade(Self, GRADE_BRIGHTNESS, Self->Brightness, Value);
}

/*********************************************************************************************************************

-FIELD-
ColourModel: Chooses the model for #Hue, #Saturation and #Lightness.
Lookup: GCM

`HSL` (default) uses conventional lightness.  `HSY` preserves Rec. 601 luma during hue and saturation changes.
Both use linear colour in HDR filters and encoded sRGB for byte output.

*********************************************************************************************************************/

static ERR GRADEFX_SET_ColourModel(extGradeFX *Self, GCM Value)
{
   if ((Value < GCM::HSL) or (Value > GCM::HSY)) return ERR::OutOfRange;
   return update_effect(Self, Self->ColourModel, Value);
}

/*********************************************************************************************************************

-FIELD-
Contrast: Scales the distance from 0.5 by one plus this value.
Range: [-1,)

The default is zero.  A value of -1 gives flat mid-grey and 1 doubles contrast.

*********************************************************************************************************************/

static ERR GRADEFX_SET_Contrast(extGradeFX *Self, double Value)
{
   return update_grade(Self, GRADE_CONTRAST, Self->Contrast, Value);
}

/*********************************************************************************************************************

-FIELD-
Gamma: Controls midtones by raising the normalised input to the reciprocal of this value.
Range: [0.01,100]

The default is 1.  Values above 1 brighten midtones and values below 1 darken them.

*********************************************************************************************************************/

static ERR GRADEFX_SET_Gamma(extGradeFX *Self, double Value)
{
   return update_grade(Self, GRADE_GAMMA, Self->Gamma, Value);
}

/*********************************************************************************************************************

-FIELD-
Hue: Rotates hue in degrees, wrapping every 360 degrees.  The default is zero.

*********************************************************************************************************************/

static ERR GRADEFX_SET_Hue(extGradeFX *Self, double Value)
{
   return update_grade(Self, GRADE_HUE, Self->Hue, Value);
}

/*********************************************************************************************************************

-FIELD-
Lightness: Blends towards black at -1 or white at 1.  The default is zero.
Range: [-1,1]

`HSL` blends the adjusted RGB channels.  `HSY` adjusts luma before reconstructing the colour.

*********************************************************************************************************************/

static ERR GRADEFX_SET_Lightness(extGradeFX *Self, double Value)
{
   return update_grade(Self, GRADE_LIGHTNESS, Self->Lightness, Value);
}

/*********************************************************************************************************************

-FIELD-
OutputBlack: Sets the shadow output level before contrast.  Defaults to zero.

*********************************************************************************************************************/

static ERR GRADEFX_SET_OutputBlack(extGradeFX *Self, double Value)
{
   return update_grade(Self, GRADE_OUTPUTBLACK, Self->OutputBlack, Value);
}

/*********************************************************************************************************************

-FIELD-
OutputWhite: Sets the highlight output level before contrast.  Defaults to one.

Set this below #OutputBlack to invert the tonal range.

*********************************************************************************************************************/

static ERR GRADEFX_SET_OutputWhite(extGradeFX *Self, double Value)
{
   return update_grade(Self, GRADE_OUTPUTWHITE, Self->OutputWhite, Value);
}

/*********************************************************************************************************************

-FIELD-
PreserveColour: Chooses how to apply tonal adjustments to colour images.
Lookup: PCM

`NONE` (default) adjusts each channel in the effect colour space.  `LUMINANCE` scales linear RGB by a common
gain limited by the brightest channel.  `HSY` shifts encoded sRGB to the adjusted Rec. 601 luma and reduces
chroma only where needed to stay in gamut.

*********************************************************************************************************************/

static ERR GRADEFX_SET_PreserveColour(extGradeFX *Self, PCM Value)
{
   if ((Value < PCM::NONE) or (Value > PCM::HSY)) return ERR::OutOfRange;
   return update_effect(Self, Self->PreserveColour, Value);
}

/*********************************************************************************************************************

-FIELD-
Saturation: Scales saturation by one plus this value.
Range: [-1,)

Zero leaves saturation unchanged, -1 removes colour and 1 doubles saturation.  Neutral greys stay neutral.

*********************************************************************************************************************/

static ERR GRADEFX_SET_Saturation(extGradeFX *Self, double Value)
{
   return update_grade(Self, GRADE_SATURATION, Self->Saturation, Value);
}

/*********************************************************************************************************************

-FIELD-
WhitePoint: Sets the input value mapped to #OutputWhite.  Defaults to one.

At or below #BlackPoint the range becomes a step.  Only values above #BlackPoint select #OutputWhite.

*********************************************************************************************************************/

static ERR GRADEFX_SET_WhitePoint(extGradeFX *Self, double Value)
{
   return update_grade(Self, GRADE_WHITEPOINT, Self->WhitePoint, Value);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

ERR grade_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto p = ((const extGradeFX &)Base).params();
   const colour_grade::params defaults;

   Element.Name = "xvg:feGrade";
   for (const auto &desc : glGradeParams) {
      const auto field = glGradeMembers[desc.ParamID];
      if (p.*field != defaults.*field) Element.attribute(desc.XMLName, p.*field);
   }

   if (p.PreserveColour IS PCM::LUMINANCE) Element.attribute("preserveColour", "luminance");
   else if (p.PreserveColour IS PCM::HSY) Element.attribute("preserveColour", "hsy");
   if (p.ColourModel IS GCM::HSY) Element.attribute("colourModel", "hsy");
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_grade_def.c"

static const FieldArray clGradeFXFields[] = {
   { "Hue",            FDF_DOUBLE|FDF_RW, nullptr, GRADEFX_SET_Hue },
   { "Saturation",     FDF_DOUBLE|FDF_RW, nullptr, GRADEFX_SET_Saturation },
   { "Lightness",      FDF_DOUBLE|FDF_RW, nullptr, GRADEFX_SET_Lightness },
   { "Brightness",     FDF_DOUBLE|FDF_RW, nullptr, GRADEFX_SET_Brightness },
   { "Contrast",       FDF_DOUBLE|FDF_RW, nullptr, GRADEFX_SET_Contrast },
   { "Gamma",          FDF_DOUBLE|FDF_RW, nullptr, GRADEFX_SET_Gamma },
   { "BlackPoint",     FDF_DOUBLE|FDF_RW, nullptr, GRADEFX_SET_BlackPoint },
   { "WhitePoint",     FDF_DOUBLE|FDF_RW, nullptr, GRADEFX_SET_WhitePoint },
   { "OutputBlack",    FDF_DOUBLE|FDF_RW, nullptr, GRADEFX_SET_OutputBlack },
   { "OutputWhite",    FDF_DOUBLE|FDF_RW, nullptr, GRADEFX_SET_OutputWhite },
   { "PreserveColour", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADEFX_SET_PreserveColour, &clGradeFXPCM },
   { "ColourModel",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADEFX_SET_ColourModel, &clGradeFXGCM },
   // Virtual fields
   { "Exposure",       FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, GRADEFX_GET_Exposure, GRADEFX_SET_Exposure },
   { "XMLDef",         FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_gradefx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::GRADEFX),
      fl::Name("GradeFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clGradeFXActions),
      fl::Fields(clGradeFXFields),
      fl::Size(sizeof(extGradeFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_gradefx(const extFilterEffect *)
{
   return {
      .Inputs = filter_inputs::SINGLE,
      .Primary = filter_input_kind::SCALAR_MAP,
      .SupportsHDR = true,
      .InputFormat = true,
      .LocalCoordinates = true
   };
}
