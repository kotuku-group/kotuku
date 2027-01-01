/*********************************************************************************************************************

-CLASS-
ColourFX: Support for applying colour transformation effects.

Use ColourFX to perform colour transformations on an input source.  A #Mode must be selected and any required #Values
defined before initialisation.  Use #SetAdjustment() to replace the mode and values together at runtime.

SVG requires that the calculations are performed on non-premultiplied colour values.  If the input graphics consists
of premultiplied colour values, those values are automatically converted into non-premultiplied colour values for
this operation.

The matrix is applied in the effect's colour space, which is the parent @VectorFilter's ColourSpace unless
@FilterEffect.ColourSpace overrides it.  If set to `LINEAR_RGB` (the SVG default) then pixel values are converted to
linear RGB prior to transformation and back to sRGB on output, otherwise the transformation is performed directly on
the sRGB values.  With @VectorFilter.Precision set to `HDR`, the matrix acts on straight linear colour and
preserves negative RGB and values above one.  Alpha is limited to zero through one.

*********************************************************************************************************************/

using colour_adjustment::CM_SIZE;
using colour_adjustment::MATRIX;

//********************************************************************************************************************

class extColourFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::COLOURFX;
   static constexpr CSTRING CLASS_NAME = "ColourFX";
   using create = kt::Create<extColourFX>;

   CM Mode = CM::NONE;
   std::array<double,CM_SIZE> Values = {};
   MATRIX CompiledValues = {}; // The Values getter exposes a writable span, so keep the compiled inputs separately.
   MATRIX Matrix = colour_adjustment::IDENTITY;
   int TotalValues;

   extColourFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      // Configure identity matrix
      Values[0]   = 1;
      Values[6]   = 1;
      Values[12]  = 1;
      Values[18]  = 1;
      TotalValues = CM_SIZE;
   }
};

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.
-END-
*********************************************************************************************************************/

static ERR COLOURFX_Draw(extColourFX *Self, struct acDraw *Args)
{
   if (not Self->initialised()) return ERR::FieldNotSet;
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   if (step->Format IS filter_surface_format::RGBA_F32) {
      filter_surface_view source, target;
      float *data;
      if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;
      if (auto error = get_hdr_target(Self, target, data); error != ERR::Okay) return error;
      auto clip = target.Valid;
      clip.shrinking(source.Valid);
      auto matrix = Self->Matrix;
      // The compiled offsets use byte units for both presets and authored matrices.
      for (int i=4; i < CM_SIZE; i += 5) matrix[i] /= 255.0;
      filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
         for (int y=Start; y < End; ++y) {
            const auto row = (const float *)source.row(y);
            auto out = data + y * (target.Stride / sizeof(float));
            for (int x=clip.left; x < clip.right; ++x) {
               const auto p = row + 4 * x;
               auto dot = [&](int I) {
                  const auto m = matrix.data() + I;
                  return float(p[0] * m[0] + p[1] * m[1] + p[2] * m[2] + p[3] * m[3] + m[4]);
               };
               write_hdr_pixel(out + 4 * x, dot(0), dot(5), dot(10), dot(15));
            }
         }
      });
      return ERR::Okay;
   }
   if ((not Self->Target) or (Self->Target->BytesPerPixel != 4)) return ERR::InvalidState;

   const uint8_t A = Self->Target->ColourFormat->AlphaPos>>3;
   const uint8_t R = Self->Target->ColourFormat->RedPos>>3;
   const uint8_t G = Self->Target->ColourFormat->GreenPos>>3;
   const uint8_t B = Self->Target->ColourFormat->BluePos>>3;

   const auto &matrix = Self->Matrix;

   // The matrix is applied in the colour space defined by the parent filter; LINEAR_RGB is the SVG default and
   // requires sRGB values to be converted to linear before transformation, then inverted on output.

   const bool linear_rgb = effect_colour_space(Self) IS VCS::LINEAR_RGB;

   const objBitmap *in_bmp;
   if (auto error = get_source_bitmap(Self, &in_bmp, filter_input_role::INPUT); error != ERR::Okay) return error;

   auto out_line = Self->Target->Data + (Self->Target->Clip.Left<<2) + (Self->Target->Clip.Top * Self->Target->LineWidth);
   const auto *in_line  = in_bmp->Data + (in_bmp->Clip.Left<<2) + (in_bmp->Clip.Top * in_bmp->LineWidth);

   const int width  = in_bmp->Clip.Right - in_bmp->Clip.Left;
   const int height = in_bmp->Clip.Bottom - in_bmp->Clip.Top;

#ifdef FILTER_SSE2
   // The 4x5 matrix is repacked into column-major register pairs so that the four row dot products are computed
   // in parallel; lane pairs are (red,green) and (blue,alpha) rows.  The accumulation order matches the scalar
   // path below, keeping the output bit-identical across both implementations.

   __m128d col_rg[5], col_ba[5];
   for (int c=0; c < 5; c++) {
      col_rg[c] = _mm_set_pd(matrix[5+c], matrix[c]);
      col_ba[c] = _mm_set_pd(matrix[15+c], matrix[10+c]);
   }
   const __m128d half = _mm_set1_pd(0.5);
   const __m128d byte_max = _mm_set1_pd(255.0);

   for (int y=0; y < height; y++) {
      const uint8_t *pixel = in_line;
      uint8_t *out = out_line;
      for (int x=0; x < width; x++, pixel += 4, out += 4) {
         const auto a = pixel[A];
         const auto red = a ? pixel[R] : 0;
         const auto green = a ? pixel[G] : 0;
         const auto blue = a ? pixel[B] : 0;
         const __m128d r  = _mm_set1_pd(double(linear_rgb ? glLinearRGB.convert(red) : red));
         const __m128d g  = _mm_set1_pd(double(linear_rgb ? glLinearRGB.convert(green) : green));
         const __m128d b  = _mm_set1_pd(double(linear_rgb ? glLinearRGB.convert(blue) : blue));
         const __m128d av = _mm_set1_pd(double(a));

         __m128d rg = _mm_add_pd(half, _mm_mul_pd(r, col_rg[0]));
         rg = _mm_add_pd(rg, _mm_mul_pd(g, col_rg[1]));
         rg = _mm_add_pd(rg, _mm_mul_pd(b, col_rg[2]));
         rg = _mm_add_pd(rg, _mm_mul_pd(av, col_rg[3]));
         rg = _mm_add_pd(rg, col_rg[4]);

         __m128d ba = _mm_add_pd(half, _mm_mul_pd(r, col_ba[0]));
         ba = _mm_add_pd(ba, _mm_mul_pd(g, col_ba[1]));
         ba = _mm_add_pd(ba, _mm_mul_pd(b, col_ba[2]));
         ba = _mm_add_pd(ba, _mm_mul_pd(av, col_ba[3]));
         ba = _mm_add_pd(ba, col_ba[4]);

         // Clamp before conversion so that large matrix values still saturate to the byte range.
         rg = _mm_min_pd(_mm_max_pd(rg, _mm_setzero_pd()), byte_max);
         ba = _mm_min_pd(_mm_max_pd(ba, _mm_setzero_pd()), byte_max);

         // Truncation towards zero matches the scalar double-to-int conversion.

         const int r2 = _mm_cvttsd_si32(rg);
         const int g2 = _mm_cvttsd_si32(_mm_unpackhi_pd(rg, rg));
         const int b2 = _mm_cvttsd_si32(ba);
         const int a2 = _mm_cvttsd_si32(_mm_unpackhi_pd(ba, ba));

         out[A] = uint8_t(a2);
         out[R] = linear_rgb ? glLinearRGB.invert(uint8_t(r2)) : uint8_t(r2);
         out[G] = linear_rgb ? glLinearRGB.invert(uint8_t(g2)) : uint8_t(g2);
         out[B] = linear_rgb ? glLinearRGB.invert(uint8_t(b2)) : uint8_t(b2);
      }
      out_line += Self->Target->LineWidth;
      in_line += in_bmp->LineWidth;
   }
#else
   for (int y=0; y < height; y++) {
      const uint8_t *pixel = in_line;
      uint8_t *out = out_line;
      for (int x=0; x < width; x++, pixel += 4, out += 4) {
         double a = pixel[A];
         const auto red = a ? pixel[R] : 0;
         const auto green = a ? pixel[G] : 0;
         const auto blue = a ? pixel[B] : 0;
         double r = linear_rgb ? glLinearRGB.convert(red) : red;
         double g = linear_rgb ? glLinearRGB.convert(green) : green;
         double b = linear_rgb ? glLinearRGB.convert(blue) : blue;

         double r2 = 0.5 + (r * matrix[0]) + (g * matrix[1]) + (b * matrix[2]) + (a * matrix[3]) + matrix[4];
         double g2 = 0.5 + (r * matrix[5]) + (g * matrix[6]) + (b * matrix[7]) + (a * matrix[8]) + matrix[9];
         double b2 = 0.5 + (r * matrix[10]) + (g * matrix[11]) + (b * matrix[12]) + (a * matrix[13]) + matrix[14];
         double a2 = 0.5 + (r * matrix[15]) + (g * matrix[16]) + (b * matrix[17]) + (a * matrix[18]) + matrix[19];

         const auto red_byte = uint8_t(std::clamp(r2, 0.0, 255.0));
         const auto green_byte = uint8_t(std::clamp(g2, 0.0, 255.0));
         const auto blue_byte = uint8_t(std::clamp(b2, 0.0, 255.0));
         out[A] = uint8_t(std::clamp(a2, 0.0, 255.0));
         out[R] = linear_rgb ? glLinearRGB.invert(red_byte) : red_byte;
         out[G] = linear_rgb ? glLinearRGB.invert(green_byte) : green_byte;
         out[B] = linear_rgb ? glLinearRGB.invert(blue_byte) : blue_byte;
      }
      out_line += Self->Target->LineWidth;
      in_line += in_bmp->LineWidth;
   }
#endif

   return ERR::Okay;
}

//********************************************************************************************************************

static ERR COLOURFX_Init(extColourFX *Self)
{
   if (Self->SourceType IS VSF::NIL) return ERR::FieldNotSet;
   if (auto error = colour_adjustment::build(Self->Mode, Self->Values, Self->Matrix); error != ERR::Okay) return error;
   Self->CompiledValues = Self->Values;
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR set_colour_adjustment(extColourFX *Self, CM Mode, std::span<const double> Values, bool ValidateCount)
{
   MATRIX values;
   auto error = colour_adjustment::validate(Mode, Values, ValidateCount, values);
   const bool initialised = Self->initialised();
   if (error IS ERR::Okay) {
      if (initialised and (Self->Mode IS Mode) and (size_t(Self->TotalValues) IS Values.size()) and
          (Self->CompiledValues IS values)) {
         Self->Values = values;
         return ERR::Okay;
      }
      if (ValidateCount) error = colour_adjustment::build(Mode, values, Self->Matrix);
   }

   if (error != ERR::Okay) {
      if (initialised) Self->Values = Self->CompiledValues;
      return error;
   }

   Self->Mode = Mode;
   Self->Values = values;
   Self->TotalValues = Values.size();
   if (initialised) {
      Self->CompiledValues = values;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SetAdjustment: Replaces the mode and values together.

The supplied values must match the selected mode as described in #Values.  If validation fails, the previous
adjustment remains active.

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

-END-

*********************************************************************************************************************/

static ERR COLOURFX_SetAdjustment(extColourFX *Self, struct cfx::SetAdjustment *Args)
{
   if ((not Args) or (not Args->Values)) return ERR::NullArgs;
   return set_colour_adjustment(Self, Args->Mode, *Args->Values, true);
}

/*********************************************************************************************************************

-FIELD-
Mode: Defines the algorithm that will process the input source.
Lookup: CM

After initialisation, changing Mode requires the current #Values to match the new mode.  #SetAdjustment() changes
both fields in one call.

-FIELD-
Values: A list of input values for the algorithm defined by #Mode.

At runtime, MATRIX requires 20 finite values in row-major RGBA order, with normalised offsets.  SATURATE,
HUE_ROTATE, CONTRAST, BRIGHTNESS and HUE each take one finite value.  COLOURISE takes three colour values with
an optional fourth strength value.  NONE, DESATURATE and LUMINANCE_ALPHA ignore the values.

*********************************************************************************************************************/

static ERR COLOURFX_GET_Values(extColourFX *Self, std::span<double> &Array)
{
   Array = std::span<double>(Self->Values.data(), Self->TotalValues);
   return ERR::Okay;
}

static ERR COLOURFX_SET_Values(extColourFX *Self, std::span<const double> &Array)
{
   return set_colour_adjustment(Self, Self->Mode, Array, Self->initialised());
}

//********************************************************************************************************************

static ERR COLOURFX_SET_Mode(extColourFX *Self, CM Value)
{
   if ((Value < CM::NONE) or (Value > CM::COLOURISE)) return ERR::InvalidValue;
   if (Self->Mode IS Value) return ERR::Okay;
   if (Self->initialised()) {
      return set_colour_adjustment(Self, Value, std::span(Self->Values.data(), size_t(Self->TotalValues)), true);
   }
   Self->Mode = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

ERR colour_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extColourFX &)Base;
   Element.Name = "feColorMatrix";
   int standard_count = 0;
   bool extension = false;

   switch (Effect.Mode) {
      case CM::MATRIX:          Element.attribute("type", "matrix"); standard_count = CM_SIZE; break;
      case CM::SATURATE:        Element.attribute("type", "saturate"); standard_count = 1; break;
      case CM::HUE_ROTATE:      Element.attribute("type", "hueRotate"); standard_count = 1; break;
      case CM::LUMINANCE_ALPHA: Element.attribute("type", "luminanceToAlpha"); break;
      case CM::CONTRAST:        Element.attribute("xvg:type", "contrast"); extension = true; break;
      case CM::BRIGHTNESS:      Element.attribute("xvg:type", "brightness"); extension = true; break;
      case CM::HUE:             Element.attribute("xvg:type", "hue"); extension = true; break;
      case CM::DESATURATE:      Element.attribute("xvg:type", "desaturate"); extension = true; break;
      case CM::COLOURISE:       Element.attribute("xvg:type", "colourise"); extension = true; break;
      case CM::NONE:            Element.attribute("xvg:type", "none"); extension = true; break;
      default:                  return ERR::InvalidValue;
   }

   if (standard_count) Element.list("values", std::span(Effect.Values.data(), size_t(standard_count)));

   if (extension or (Effect.TotalValues != standard_count)) {
      // Preserve the authored array length, including entries unused by the selected mode.
      Element.list("xvg:values", std::span(Effect.Values.data(), size_t(Effect.TotalValues)));
   }

   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_colourmatrix_def.c"

static const FieldArray clColourFXFields[] = {
   { "Mode",   FDF_INT|FDF_LOOKUP|FDF_RW,  nullptr, COLOURFX_SET_Mode, &clColourFXCM },
   { "Values", FDF_VIRTUAL|FDF_DOUBLE|FDF_ARRAY|FDF_RW|FDF_PURE, COLOURFX_GET_Values, COLOURFX_SET_Values },
   { "XMLDef", FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE,  FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_colourfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::COLOURFX),
      fl::Name("ColourFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clColourFXActions),
      fl::Methods(clColourFXMethods),
      fl::Fields(clColourFXFields),
      fl::Size(sizeof(extColourFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}
