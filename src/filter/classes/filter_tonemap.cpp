/*********************************************************************************************************************

-CLASS-
ToneMapFX: Maps linear colour to the display range while preserving straight alpha.

ToneMapFX decodes sRGB input or reads linear floating-point input directly.  It applies #Exposure before the
selected #Operator.  Negative and non-finite input components become zero.  Pixels with zero alpha are transparent
black.  The filter's colour interpolation setting has no effect on this calculation.

The default #OutputMode writes an 8-bit sRGB image.  Select `HDR` to keep the mapped values in a linear
floating-point image for further processing or inspection with @VectorFilter.Evaluate().  Both modes produce RGB
in the range 0 to 1.  Use this effect with @VectorScene.Compliance set to `NONE`.

In an SVG document, use `xvg:feToneMap` with the Kōtuku namespace.  For example,
`<xvg:feToneMap in="lit" operator="reinhard" exposure="0.5" whitePoint="4"/>` adds half a stop before mapping.

-END-

*********************************************************************************************************************/

#include "filter_tonemap.h"

class extToneMapFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::TONEMAPFX;
   static constexpr CSTRING CLASS_NAME = "ToneMapFX";
   using create = kt::Create<extToneMapFX>;

   double Exposure = 0;
   double WhitePoint = 4;
   TMO Operator = TMO::PBR_NEUTRAL;
   FOM OutputMode = FOM::IMAGE;

   extToneMapFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::PREVIOUS;
   }
};

/*********************************************************************************************************************
-ACTION-
Draw: Map an image into the display range.
-END-
*********************************************************************************************************************/

static ERR TONEMAPFX_Draw(extToneMapFX *Self, struct acDraw *)
{
   filter_surface_view source;
   if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;
   if ((not is_colour_format(source.Format)) or (source.Alpha != filter_alpha::STRAIGHT)) return ERR::NoSupport;

   const auto target = Self->Target;
   auto clip = source.Valid;
   float *data = nullptr;
   filter_surface_view layout;
   if (target) clip.shrinking({ target->Clip.Left, target->Clip.Top, target->Clip.Right, target->Clip.Bottom });
   else {
      if (auto error = get_hdr_target(Self, layout, data); error != ERR::Okay) return error;
      clip.shrinking(layout.Valid);
   }
   if (not clip.valid()) return ERR::Okay;

   const auto channels = [](const objBitmap *Bitmap) {
      if (not Bitmap) return std::array<int, 4>{ 0, 1, 2, 3 };
      const auto &f = *Bitmap->ColourFormat;
      return std::array<int, 4>{ f.RedPos >> 3, f.GreenPos >> 3, f.BluePos >> 3, f.AlphaPos >> 3 };
   };
   const auto [sr, sg, sb, sa] = channels(source.Bitmap);
   const auto [dr, dg, db, da] = channels(target);
   const auto &linear = filter_linear_lut();
   const tone_map::transform map(Self->Operator, Self->Exposure, Self->WhitePoint);

   filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         const auto row = source.row(y);
         auto dst = target ? target->Data + std::ptrdiff_t(y) * target->LineWidth :
            (uint8_t *)data + std::ptrdiff_t(y) * layout.Stride;
         for (int x = clip.left; x < clip.right; ++x) {
            tone_map::rgba pixel;
            if (source.Bitmap) {
               const auto in = row + x * 4;
               pixel = map(linear[in[sr]], linear[in[sg]], linear[in[sb]], in[sa] / 255.0f);
            }
            else {
               const auto in = (const float *)row + x * 4;
               pixel = map(in[0], in[1], in[2], in[3]);
            }
            if (target) {
               auto out = dst + x * 4;
               out[da] = uint8_t(pixel[3] * 255 + 0.5f);
               out[dr] = out[da] ? tone_map::encode(pixel[0]) : 0;
               out[dg] = out[da] ? tone_map::encode(pixel[1]) : 0;
               out[db] = out[da] ? tone_map::encode(pixel[2]) : 0;
            }
            else std::memcpy(dst + x * sizeof(pixel), pixel.data(), sizeof(pixel));
         }
      }
   });
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Exposure: Adjusts brightness in EV stops before tone mapping.  Defaults to zero.

A value of 1 doubles the light level and -1 halves it.  This field accepts finite values.

*********************************************************************************************************************/

static ERR TONEMAPFX_SET_Exposure(extToneMapFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_effect(Self, Self->Exposure, Value);
}

/*********************************************************************************************************************

-FIELD-
Operator: Selects the tone curve.  Defaults to `PBR_NEUTRAL`.
Lookup: TMO

The neutral curve uses the Khronos PBR Neutral highlight compression and desaturation with a linear response
through 0.8.  The ACES option uses the Narkowicz fit.  AgX applies a sigmoid in log exposure space.

*********************************************************************************************************************/

static ERR TONEMAPFX_SET_Operator(extToneMapFX *Self, TMO Value)
{
   if ((Value < TMO::CLAMP) or (Value > TMO::PBR_NEUTRAL)) return ERR::OutOfRange;
   return update_effect(Self, Self->Operator, Value);
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects `IMAGE` for sRGB bytes (default) or `HDR` for linear floating-point colour.
Lookup: FOM

The selected format takes precedence over @VectorFilter.Precision.  Both modes preserve straight alpha.

*********************************************************************************************************************/

static ERR TONEMAPFX_SET_OutputMode(extToneMapFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::HDR)) return ERR::OutOfRange;
   if (filter_assign(Self->OutputMode, Value)) {
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
WhitePoint: Sets the linear luminance mapped to white by extended Reinhard.  Defaults to 4.

A non-positive value selects the classic Reinhard curve.  The other operators ignore this field.

*********************************************************************************************************************/

static ERR TONEMAPFX_SET_WhitePoint(extToneMapFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_effect(Self, Self->WhitePoint, Value);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

ERR tonemap_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &fx = (const extToneMapFX &)Base;
   Element.Name = "xvg:feToneMap";
   switch (fx.Operator) {
      case TMO::CLAMP:    Element.attribute("operator", "clamp"); break;
      case TMO::REINHARD: Element.attribute("operator", "reinhard"); break;
      case TMO::ACES:     Element.attribute("operator", "aces"); break;
      case TMO::AGX:      Element.attribute("operator", "agx"); break;
      default: break;
   }
   if (fx.Exposure != 0) Element.attribute("exposure", fx.Exposure);
   if (fx.WhitePoint != 4) Element.attribute("whitePoint", fx.WhitePoint);
   if (fx.OutputMode IS FOM::HDR) Element.attribute("outputMode", "hdr");
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_tonemap_def.c"

static const FieldArray clToneMapFXFields[] = {
   { "Exposure",   FDF_DOUBLE|FDF_RW, nullptr, TONEMAPFX_SET_Exposure },
   { "WhitePoint", FDF_DOUBLE|FDF_RW, nullptr, TONEMAPFX_SET_WhitePoint },
   { "Operator",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, TONEMAPFX_SET_Operator, &clToneMapFXTMO },
   { "OutputMode", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, TONEMAPFX_SET_OutputMode, &clToneMapFXFOM },
   { "XMLDef",     FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

ERR init_tonemapfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::TONEMAPFX),
      fl::Name("ToneMapFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clToneMapFXActions),
      fl::Fields(clToneMapFXFields),
      fl::Size(sizeof(extToneMapFX)),
      fl::Path(MOD_PATH));
   return Class ? ERR::Okay : ERR::AddClass;
}

filter_operation describe_tonemapfx(const extFilterEffect *Effect)
{
   const bool hdr = ((const extToneMapFX *)Effect)->OutputMode IS FOM::HDR;
   return {
      .Inputs = filter_inputs::SINGLE,
      .Format = hdr ? filter_surface_format::RGBA_F32 : filter_surface_format::RGBA8,
      .SupportsHDR = true,
      .ExplicitColourFormat = true,
      .LocalCoordinates = true
   };
}
