/*********************************************************************************************************************

-CLASS-
RemapFX: Provides pixel remapping; equivalent to feComponentTransfer in SVG.

The transfer fields implement SVG `feComponentTransfer`.  A #Profile can instead remap RGB channels or a scalar
field through a shared @FilterCurve.  Use #PreserveColour to adjust luminance or luma.

Internally the pixel rendering process is implemented using pixel lookup tables.  As such this particular effect
carries minimal overhead compared to most other effect classes.

-END-

*********************************************************************************************************************/

#include "channel_colour.h"

class Component {
   public:
   Component() { configure({ .Type = RFT::IDENTITY }); }

   RemapTransfer Transfer;
   uint8_t Lookup[256], ILookup[256];

   ERR configure(const RemapTransfer &Value) {
      RemapTransfer next { .Type = Value.Type };
      switch (Value.Type) {
         case RFT::IDENTITY:
         case RFT::INVERT: break;
         case RFT::MASK:
            if ((Value.Mask < 0) or (Value.Mask > 255)) return ERR::InvalidValue;
            next.Mask = Value.Mask;
            break;

         case RFT::LINEAR:
            if ((not std::isfinite(Value.Slope)) or (not std::isfinite(Value.Intercept))) return ERR::InvalidValue;
            next.Slope = Value.Slope;
            next.Intercept = Value.Intercept;
            break;

         case RFT::GAMMA:
            if ((not std::isfinite(Value.Amplitude)) or (not std::isfinite(Value.Exponent)) or
                (not std::isfinite(Value.Offset))) return ERR::InvalidValue;
            next.Amplitude = Value.Amplitude;
            next.Exponent  = Value.Exponent;
            next.Offset    = Value.Offset;
            break;

         case RFT::DISCRETE:
         case RFT::TABLE:
            if ((Value.Count < 1) or (Value.Count > std::ssize(Value.Values))) return ERR::InvalidValue;
            for (int i = 0; i < Value.Count; i++) {
               if (not std::isfinite(Value.Values[i])) return ERR::InvalidValue;
               next.Values[i] = Value.Values[i];
            }
            next.Count = Value.Count;
            break;

         default: return ERR::InvalidValue;
      }

      for (int i = 0; i < 256; i++) {
         double value = i;
         const double x = double(i) / 255.0;
         switch (next.Type) {
            case RFT::INVERT: value = 255 - i; break;
            case RFT::MASK:   value = i & next.Mask; break;
            case RFT::LINEAR:
               value = (double(i) * next.Slope) + next.Intercept * 255.0;
               if (not std::isfinite(value)) value = 255.0 * std::fma(x, next.Slope, next.Intercept);
               break;

            case RFT::GAMMA:
               value = next.Offset;
               if (next.Amplitude != 0) value += next.Amplitude * std::pow(double(i) * (1.0/255.0), next.Exponent);
               value *= 255.0;
               break;

            case RFT::DISCRETE:
               value = 255.0 * next.Values[std::min(int((i * next.Count) / 255.0), next.Count - 1)];
               break;

            case RFT::TABLE: {
               const double position = x * (next.Count - 1);
               const int index       = int(position);
               const double start    = next.Values[index], end = next.Values[std::min(index + 1, next.Count - 1)];
               const double fraction = position - index;
               value = 255.0 * (start + fraction * (end - start));
               if (not std::isfinite(value)) value = 255.0 * std::lerp(start, end, fraction);
               break;
            }

            default: break;
         }

         Lookup[i] = uint8_t(std::fmax(0.0, std::fmin(255.0, value)));
      }

      for (int i = 0; i < 256; i++) {
         ILookup[i] = glLinearRGB.invert(Lookup[glLinearRGB.convert(i)]);
      }

      Transfer = next;
      return ERR::Okay;
   }
};

//********************************************************************************************************************

class extRemapFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::REMAPFX;
   static constexpr CSTRING CLASS_NAME = "RemapFX";
   using create = kt::Create<extRemapFX>;

   Component Red;
   Component Green;
   Component Blue;
   Component Alpha;
   extFilterCurve *ProfileCurve = nullptr;
   FXC Compliance = FXC::INHERIT;
   PCM PreserveColour = PCM::NONE;

   enum : uint16_t { PROFILE };
   static const std::array<filter_curve_slot, 1> CurveSlots;
   filter_effect_extension Extension = {
      .Curves = CurveSlots,
      .CurvesAllowed = [](const extFilterEffect *Effect) {
         return ((const extRemapFX *)Effect)->Compliance <= FXC::NONE;
      }
   };

   extRemapFX(objMetaClass *ClassPtr, OBJECTID ObjectID) :
      extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }

   Component * getComponent(CMP Component) {
      switch(Component) {
         case CMP::RED:   return &Red;
         case CMP::GREEN: return &Green;
         case CMP::BLUE:  return &Blue;
         case CMP::ALPHA: return &Alpha;
         default: return nullptr;
      }
   }
};

const std::array<filter_curve_slot, 1> extRemapFX::CurveSlots {
   make_filter_curve_slot<extRemapFX, &extRemapFX::ProfileCurve>("Profile", "profile", PROFILE)
};

using REMAPFX_Profile = filter_curve_fields<extRemapFX::PROFILE>;

//********************************************************************************************************************

static ERR set_remap_transfer(extRemapFX *Self, Component *Channel, const RemapTransfer &Value)
{
   if (not Channel) return ERR::Args;
   if (auto error = Channel->configure(Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR select_remap_table(extRemapFX *Self, CMP Channel, RFT Type, const kt::vector<double> *Values)
{
   if (not Values) return ERR::NullArgs;
   RemapTransfer transfer { .Type = Type };
   if (Values->empty() or (Values->size() > std::size(transfer.Values))) return ERR::Args;
   transfer.Count = int(Values->size());
   std::ranges::copy(*Values, transfer.Values);
   return set_remap_transfer(Self, Self->getComponent(Channel), transfer);
}

//********************************************************************************************************************

static bool remap_extensions_allowed(const extRemapFX *Self)
{
   const auto scene = Self->Filter ? Self->Filter->Scene : nullptr;
   return (Self->Compliance <= FXC::NONE) and ((not scene) or (scene->Compliance IS VSC::NONE));
}

static ERR draw_remap_profile(extRemapFX *Self, extFilterCurve *Profile)
{
   filter_curve_sampler curve;
   if (auto error = prepare_curve_sampler(Self, extRemapFX::PROFILE, curve, Profile); error != ERR::Okay) return error;

   filter_surface_view source;
   if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;

   if (source.Format IS filter_surface_format::SCALAR_F32) {
      filter_surface_view target;
      float *data;
      if (auto error = get_numeric_target(Self, target, data); error != ERR::Okay) return error;
      auto clip = target.Valid;
      clip.shrinking(source.Valid);
      if (not clip.valid()) return ERR::Okay;

      filter_rows(clip.width(), clip.top, clip.bottom, [&](int StartY, int EndY) {
         for (int y = StartY; y < EndY; y++) {
            const auto in = (const float *)source.row(y);
            auto out = data + std::ptrdiff_t(y) * (target.Stride / sizeof(float));
            for (int x = clip.left; x < clip.right; x++) {
               const float sample = in[x];
               out[x] = std::isfinite(sample) ?
                  float(curve.eval_pixel(sample, target.OriginX + x, target.OriginY + y)) : sample;
            }
         }
      });
      return ERR::Okay;
   }

   if (source.Format != filter_surface_format::RGBA8) return ERR::NoSupport;
   auto target = Self->Target;
   if ((not target) or (target->BytesPerPixel != 4)) return ERR::InvalidState;

   filter_surface_view straight;
   if (auto error = working_input(Self, source, source.Encoding, filter_alpha::STRAIGHT, straight);
       error != ERR::Okay) return error;
   if ((not straight.Bitmap) or (straight.Bitmap->BytesPerPixel != 4)) return ERR::InvalidState;

   TClipRectangle<int> clip = { target->Clip.Left, target->Clip.Top, target->Clip.Right, target->Clip.Bottom };
   clip.shrinking(source.Valid);
   if (not clip.valid()) return ERR::Okay;

   const auto &src = *straight.Bitmap->ColourFormat;
   const auto &dst = *target->ColourFormat;
   const int sr = src.RedPos >> 3, sg = src.GreenPos >> 3, sb = src.BluePos >> 3, sa = src.AlphaPos >> 3;
   const int dr = dst.RedPos >> 3, dg = dst.GreenPos >> 3, db = dst.BluePos >> 3, da = dst.AlphaPos >> 3;
   const bool preserve = Self->PreserveColour != PCM::NONE;
   const bool hsy = Self->PreserveColour IS PCM::HSY;
   const bool linear = (not hsy) and (preserve or (effect_colour_space(Self) IS VCS::LINEAR_RGB));
   const bool src_linear = straight.Encoding IS CS::LINEAR_RGB;
   const auto encode = [linear](double Value) {
      return uint8_t(std::lround(255.0 * (linear ? filter_linear_to_srgb(Value) : Value)));
   };

   std::array<double, 256> decode;
   std::array<uint8_t, 256> lut;
   const bool use_lut = (not preserve) and (not curve.Spatial);
   for (int i = 0; i < 256; i++) {
      const double value = double(i) / 255.0;
      if (linear) decode[i] = src_linear ? value : filter_srgb_to_linear(value);
      else decode[i] = src_linear ? filter_linear_to_srgb(value) : value;
      if (use_lut) lut[i] = encode(curve.eval(decode[i]));
   }

   if (use_lut) {
      for (int y = clip.top; y < clip.bottom; y++) {
         auto in = straight.row(y) + std::ptrdiff_t(clip.left) * 4;
         auto out = target->Data + std::ptrdiff_t(y) * target->LineWidth + std::ptrdiff_t(clip.left) * 4;
         for (int x = clip.left; x < clip.right; x++, in += 4, out += 4) {
            if ((out[da] = in[sa])) {
               out[dr] = lut[in[sr]];
               out[dg] = lut[in[sg]];
               out[db] = lut[in[sb]];
            }
            else out[dr] = out[dg] = out[db] = 0;
         }
      }
      return ERR::Okay;
   }

   filter_rows(clip.width(), clip.top, clip.bottom, [&](int StartY, int EndY) {
      for (int y = StartY; y < EndY; y++) {
         const int sy = source.OriginY + y;
         auto in = straight.row(y) + std::ptrdiff_t(clip.left) * 4;
         auto out = target->Data + std::ptrdiff_t(y) * target->LineWidth + std::ptrdiff_t(clip.left) * 4;
         for (int x = clip.left; x < clip.right; x++, in += 4, out += 4) {
            out[da] = in[sa];
            if (not out[da]) {
               out[dr] = out[dg] = out[db] = 0;
               continue;
            }
            const int sx = source.OriginX + x;
            const double r = decode[in[sr]], g = decode[in[sg]], b = decode[in[sb]];
            if (hsy) {
               const double mapped = curve.eval_pixel(channel_colour::hsy_luma(r, g, b), sx, sy);
               const auto rgb = channel_colour::hsy_set_luma(r, g, b, mapped);
               out[dr] = encode(rgb[0]);
               out[dg] = encode(rgb[1]);
               out[db] = encode(rgb[2]);
            }
            else if (preserve) {
               const double luminance = 0.2126 * r + 0.7152 * g + 0.0722 * b;
               const double mapped = curve.eval_pixel(luminance, sx, sy);
               if (luminance > 0.0) {
                  // A common gain keeps the channel ratios intact when the requested luminance exceeds gamut.
                  const double gain = std::min(mapped / luminance, 1.0 / std::max({r, g, b}));
                  out[dr] = encode(r * gain);
                  out[dg] = encode(g * gain);
                  out[db] = encode(b * gain);
               }
               else out[dr] = out[dg] = out[db] = encode(mapped);
            }
            else {
               out[dr] = encode(curve.eval_pixel(r, sx, sy));
               out[dg] = encode(curve.eval_pixel(g, sx, sy));
               out[db] = encode(curve.eval_pixel(b, sx, sy));
            }
         }
      }
   });
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.
-END-
*********************************************************************************************************************/

static ERR REMAPFX_Draw(extRemapFX *Self, struct acDraw *Args)
{
   const auto profile = live_filter_curve(Self->ProfileCurve);
   if (profile or (Self->PreserveColour != PCM::NONE)) {
      if (not remap_extensions_allowed(Self)) return ERR::NoSupport;
      if (profile) return draw_remap_profile(Self, profile);
   }
   if ((not Self->Target) or (Self->Target->BytesPerPixel != 4)) return ERR::InvalidState;

   const objBitmap *bmp;
   if (auto error = get_source_bitmap(Self, &bmp, filter_input_role::INPUT); error != ERR::Okay) return error;

   int height = Self->Target->Clip.Bottom - Self->Target->Clip.Top;
   int width  = Self->Target->Clip.Right - Self->Target->Clip.Left;
   if (bmp->Clip.Right - bmp->Clip.Left < width) width = bmp->Clip.Right - bmp->Clip.Left;
   if (bmp->Clip.Bottom - bmp->Clip.Top < height) height = bmp->Clip.Bottom - bmp->Clip.Top;

   const uint8_t R = Self->Target->ColourFormat->RedPos>>3;
   const uint8_t G = Self->Target->ColourFormat->GreenPos>>3;
   const uint8_t B = Self->Target->ColourFormat->BluePos>>3;
   const uint8_t A = Self->Target->ColourFormat->AlphaPos>>3;

   const bool linear_rgb = effect_colour_space(Self) IS VCS::LINEAR_RGB;

   // The transfer functions apply to every pixel, including transparent ones, so that functions such as an inverted
   // alpha can raise empty areas to full opacity.  The colour of a transparent pixel is undefined, so it is treated
   // as black (consistent with ColourMatrixFX and premultiplied pipelines) and its output can be computed once.

   const uint8_t *r_lut = linear_rgb ? Self->Red.ILookup : Self->Red.Lookup;
   const uint8_t *g_lut = linear_rgb ? Self->Green.ILookup : Self->Green.Lookup;
   const uint8_t *b_lut = linear_rgb ? Self->Blue.ILookup : Self->Blue.Lookup;
   const uint8_t *a_lut = Self->Alpha.Lookup;

   uint8_t empty[4];
   empty[R] = r_lut[0];
   empty[G] = g_lut[0];
   empty[B] = b_lut[0];
   empty[A] = a_lut[0];
   const uint32_t empty_pixel = std::bit_cast<uint32_t>(empty);

   const uint8_t *in = bmp->Data + (bmp->Clip.Left * 4) + (bmp->Clip.Top * bmp->LineWidth);
   uint8_t *dest = Self->Target->Data + (Self->Target->Clip.Left * 4) + (Self->Target->Clip.Top * Self->Target->LineWidth);
   for (int y=0; y < height; y++) {
      auto dp = (uint32_t *)dest;
      auto sp = in;

      for (int x=0; x < width; x++) {
         if (auto a = sp[A]) {
            uint8_t out[4];
            out[R] = r_lut[sp[R]];
            out[G] = g_lut[sp[G]];
            out[B] = b_lut[sp[B]];
            out[A] = a_lut[a];
            dp[0] = std::bit_cast<uint32_t>(out);
         }
         else dp[0] = empty_pixel;
         dp++;
         sp += 4;
      }

      dest += Self->Target->LineWidth;
      in   += bmp->LineWidth;
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SelectDiscrete: Apply the discrete function to a pixel component.

This method will apply the table function to a selected RGBA pixel component.  A list of values is required with a
minimum size of 1.

-INPUT-
int(CMP) Component: The pixel component to which the discrete function must be applied.
vector(double) Values: A list of values for the discrete function.

-RESULT-
Okay:
InvalidValue: A coefficient or table value is not finite.
NullArgs:

-TAGS-
mutates-object, copies-input

*********************************************************************************************************************/

static ERR REMAPFX_SelectDiscrete(extRemapFX *Self, struct rf::SelectDiscrete *Args)
{
   if (not Args) return ERR::NullArgs;
   return select_remap_table(Self, Args->Component, RFT::DISCRETE, Args->Values);
}

/*********************************************************************************************************************

-METHOD-
SelectIdentity: Apply the identity function to a pixel component.

Selecting the identity function for a pixel component will render it as its original value.  By default, all pixels
will use this function if no other option is chosen.

-INPUT-
int(CMP) Component: The pixel component to which the identity function must be applied.

-RESULT-
Okay:
NullArgs:

-TAGS-
mutates-object

*********************************************************************************************************************/

static ERR REMAPFX_SelectIdentity(extRemapFX *Self, struct rf::SelectIdentity *Args)
{
   if (not Args) return ERR::NullArgs;
   return set_remap_transfer(Self, Self->getComponent(Args->Component), { .Type = RFT::IDENTITY });
}

/*********************************************************************************************************************

-METHOD-
SelectGamma: Apply the gamma function to a pixel component.

This method will apply the gamma function to a selected RGBA pixel component.  The gamma function is written as
`C' = Amplitude * pow(C, Exponent) + Offset`.

-INPUT-
int(CMP) Component: The pixel component to which the gamma function must be applied.
double Amplitude: The amplitude of the gamma function.
double Offset: The offset of the gamma function.
double Exponent: The exponent of the gamma function.

-RESULT-
Okay:
InvalidValue: A coefficient or table value is not finite.
NullArgs:

-TAGS-
mutates-object

*********************************************************************************************************************/

static ERR REMAPFX_SelectGamma(extRemapFX *Self, struct rf::SelectGamma *Args)
{
   if (not Args) return ERR::NullArgs;
   return set_remap_transfer(Self, Self->getComponent(Args->Component),
      { .Type = RFT::GAMMA, .Amplitude = Args->Amplitude, .Exponent = Args->Exponent, .Offset = Args->Offset });
}

/*********************************************************************************************************************

-METHOD-
SelectInvert: Apply the invert function to a pixel component.

This method will apply the invert function to a selected RGBA pixel component.  The function is written as
`C' = 1.0 - C`.

This feature is not compatible with SVG.

-INPUT-
int(CMP) Component: The pixel component to which the function must be applied.

-RESULT-
Okay:
Args:
NullArgs:

-TAGS-
mutates-object

*********************************************************************************************************************/

static ERR REMAPFX_SelectInvert(extRemapFX *Self, struct rf::SelectInvert *Args)
{
   if (not Args) return ERR::NullArgs;

   return set_remap_transfer(Self, Self->getComponent(Args->Component), { .Type = RFT::INVERT });
}

/*********************************************************************************************************************

-METHOD-
SelectLinear: Apply the linear function to a pixel component.

This method will apply the linear function to a selected RGBA pixel component.  The function is written as
`C' = (Slope * C) + Intercept`.  Any slope is permitted; for example a slope of `-1` with an intercept of `1` inverts
the component.  Results are clamped to the valid range of `0` to `1`.

-INPUT-
int(CMP) Component: The pixel component to which the function must be applied.
double Slope: The slope of the linear function.
double Intercept: The intercept of the linear function.

-RESULT-
Okay:
Args:
InvalidValue: A coefficient or table value is not finite.
NullArgs:

-TAGS-
mutates-object

*********************************************************************************************************************/

static ERR REMAPFX_SelectLinear(extRemapFX *Self, struct rf::SelectLinear *Args)
{
   if (not Args) return ERR::NullArgs;

   return set_remap_transfer(Self, Self->getComponent(Args->Component),
      { .Type = RFT::LINEAR, .Slope = Args->Slope, .Intercept = Args->Intercept });
}

/*********************************************************************************************************************

-METHOD-
SelectMask: Apply the mask function to a pixel component.

This method will apply the mask function to a selected RGBA pixel component.  The function is written as
`C' = C & Mask`.  This algorithm is particularly useful for lowering the bit depth of colours, e.g. a value of `0xf0`
will reduce 8 bit colours to 4 bit.

This feature is not compatible with SVG.

-INPUT-
int(CMP) Component: The pixel component to which the function must be applied.
int Mask: The bit mask to be AND'd with each value.

-RESULT-
Okay:
Args:
NullArgs:

-TAGS-
mutates-object

*********************************************************************************************************************/

static ERR REMAPFX_SelectMask(extRemapFX *Self, struct rf::SelectMask *Args)
{
   if (not Args) return ERR::NullArgs;

   return set_remap_transfer(Self, Self->getComponent(Args->Component),
      { .Type = RFT::MASK, .Mask = Args->Mask });
}

/*********************************************************************************************************************

-METHOD-
SelectTable: Apply the table function to a pixel component.

This method will apply the table function to a selected RGBA pixel component.  A list of values is required with a
minimum size of 1.

If a single table value is supplied then the component will be output as a constant with no interpolation applied.

-INPUT-
int(CMP) Component: The pixel component to which the table function must be applied.
vector(double) Values: A list of values for the table function.

-RESULT-
Okay:
Args:
InvalidValue: A coefficient or table value is not finite.
NullArgs:

-TAGS-
mutates-object, copies-input

*********************************************************************************************************************/

static ERR REMAPFX_SelectTable(extRemapFX *Self, struct rf::SelectTable *Args)
{
   if (not Args) return ERR::NullArgs;

   return select_remap_table(Self, Args->Component, RFT::TABLE, Args->Values);
}

/*********************************************************************************************************************

-FIELD-
RedTransfer: The red channel's transfer configuration.

Each channel of a RemapFX has a transfer function that maps the channel's input value to an output value.  The
RedTransfer, #GreenTransfer, #BlueTransfer and #AlphaTransfer fields read and write the complete configuration of
that function as a RemapTransfer structure.  The function of every channel is `IDENTITY` by default.

!RemapTransfer

The Type determines which of the other fields are used.  In the following, `C` is the input value and `C'` is the
output value, both in the range 0 - 1.

<list type="bullet">
<li>`IDENTITY`: `C' = C`.</li>
<li>`LINEAR`: `C' = Slope * C + Intercept`.</li>
<li>`GAMMA`: `C' = Amplitude * pow(C, Exponent) + Offset`.</li>
<li>`TABLE`: The Count entries of Values define a piecewise linear function over equal intervals, between which
`C` is interpolated.</li>
<li>`DISCRETE`: The Count entries of Values define a step function of equal intervals, and `C'` is the entry of the
interval containing `C`.</li>
<li>`INVERT`: `C' = 1 - C`.</li>
<li>`MASK`: The 8-bit channel value is combined with Mask using a bitwise AND.</li>
</list>

The result is limited to the range 0 - 1.  The function applies to non-premultiplied channel values.  When the
effect's colour space is linear RGB, the red, green and blue functions apply to linear values; the alpha function is
never converted.  Fully transparent pixels are treated as transparent black before the functions are applied, so an
alpha function can make them visible.

Writing this field validates the members used by the Type and discards the rest, so reading the field back returns
zero for unused members.  Each Values entry and each parameter must be finite, Count must be between 1 and 1024 for
`TABLE` and `DISCRETE`, and Mask must be between 0 and 255.  An invalid configuration leaves the channel unchanged.
Reading the field returns a copy of the configuration that is allocated as a resource.

The #SelectIdentity(), #SelectLinear() and other Select methods offer an alternative means of configuring a channel.

-ERRORS-
Okay:
NullArgs:
InvalidValue: The Type is unrecognised or a parameter used by the Type is invalid.

-TAGS-
caller-owns-result

-FIELD-
GreenTransfer: The green channel's transfer configuration. See #RedTransfer.

-ERRORS-
Okay:
NullArgs:
InvalidValue: The Type is unrecognised or a parameter used by the Type is invalid.

-TAGS-
caller-owns-result

-FIELD-
BlueTransfer: The blue channel's transfer configuration. See #RedTransfer.

-ERRORS-
Okay:
NullArgs:
InvalidValue: The Type is unrecognised or a parameter used by the Type is invalid.

-TAGS-
caller-owns-result

-FIELD-
AlphaTransfer: The alpha channel's transfer configuration. See #RedTransfer.

-ERRORS-
Okay:
NullArgs:
InvalidValue: The Type is unrecognised or a parameter used by the Type is invalid.

-TAGS-
caller-owns-result

-END-

*********************************************************************************************************************/

template<Component extRemapFX::*Channel>
static ERR REMAPFX_GET_Transfer(extRemapFX *Self, RemapTransfer **Value)
{
   APTR memory = nullptr;
   *Value = nullptr;

   if (auto error = AllocResource(sizeof(RemapTransfer), MEM::NIL, &memory, nullptr); error != ERR::Okay) return error;

   *Value = new (memory) RemapTransfer((Self->*Channel).Transfer);
   return ERR::Okay;
}

template<Component extRemapFX::*Channel>
static ERR REMAPFX_SET_Transfer(extRemapFX *Self, const RemapTransfer *Value)
{
   if (not Value) return ERR::NullArgs;
   return set_remap_transfer(Self, &(Self->*Channel), *Value);
}

/*********************************************************************************************************************

-FIELD-
Compliance: Selects the effect's SVG compliance mode.
Lookup: FXC

`INHERIT` uses the scene's compliance.  Profiles and #PreserveColour require `NONE` on both the effect and its scene.
Clear those fields before setting `SVG1` or `SVG2`.

*********************************************************************************************************************/

static ERR REMAPFX_GET_Compliance(extRemapFX *Self, FXC *Value)
{
   *Value = Self->Compliance;
   return ERR::Okay;
}

static ERR REMAPFX_SET_Compliance(extRemapFX *Self, FXC Value)
{
   if ((Value < FXC::INHERIT) or (Value > FXC::SVG2)) return ERR::OutOfRange;
   if ((Value >= FXC::SVG1) and
       (live_filter_curve(Self->ProfileCurve) or (Self->PreserveColour != PCM::NONE))) return ERR::InvalidState;
   if (filter_assign(Self->Compliance, Value)) effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
PreserveColour: Selects how #Profile adjusts colours.
Lookup: PCM

`NONE` (default) applies the curve independently to each channel.  `LUMINANCE` scales linear RGB by a common gain
to reach the mapped Rec. 709 luminance, limited by the brightest channel.  Black maps to grey if the curve lifts
zero.  `HSY` shifts encoded sRGB to the mapped Rec. 601 luma, reducing chroma only as needed to stay in gamut.
Alpha is preserved.  Scalar inputs ignore this field.

*********************************************************************************************************************/

static ERR REMAPFX_GET_PreserveColour(extRemapFX *Self, PCM *Value)
{
   *Value = Self->PreserveColour;
   return ERR::Okay;
}

static ERR REMAPFX_SET_PreserveColour(extRemapFX *Self, PCM Value)
{
   if ((Value < PCM::NONE) or (Value > PCM::HSY)) return ERR::OutOfRange;
   if ((Value != PCM::NONE) and (not remap_extensions_allowed(Self))) return ERR::NoSupport;
   if (filter_assign(Self->PreserveColour, Value)) effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Profile: Defines the curve used to remap RGB channels or a scalar field.

Assign an expression, preset, or `#name` reference to a @FilterCurve owned by this filter.  Reading returns the
canonical expression.  Clear this field with an empty string to use the component transfer fields again.  A profile
maps finite scalar samples and preserves non-finite samples.  A scene output still requires an RGBA8 final effect.

-FIELD-
ProfileCurve: Provides direct access to the @FilterCurve used by #Profile.

Assign a curve to share it with other effects.  Assign NULL to clear the profile.

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

ERR remap_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extRemapFX &)Base;
   Element.Name = "feComponentTransfer";
   Element.Complete = true;
   if (Effect.PreserveColour IS PCM::HSY) Element.attribute("xvg:preserveColour", "hsy");
   else if (Effect.PreserveColour IS PCM::LUMINANCE) Element.attribute("xvg:preserveColour", "true");
   const std::pair<std::string_view, const Component *> channels[] = {
      { "feFuncR", &Effect.Red }, { "feFuncG", &Effect.Green },
      { "feFuncB", &Effect.Blue }, { "feFuncA", &Effect.Alpha }
   };

   for (const auto &[name, component] : channels) {
      auto &child = Element.child(name);
      const auto &transfer = component->Transfer;
      switch (transfer.Type) {
         case RFT::IDENTITY:
            child.attribute("type", "identity");
            break;

         case RFT::DISCRETE:
         case RFT::TABLE:
            child.attribute("type", transfer.Type IS RFT::TABLE ? "table" : "discrete");
            child.list("tableValues", std::span(transfer.Values, size_t(transfer.Count)));
            break;

         case RFT::LINEAR:
            child.attribute("type", "linear");
            child.attribute("slope", transfer.Slope);
            child.attribute("intercept", transfer.Intercept);
            break;

         case RFT::GAMMA:
            child.attribute("type", "gamma");
            child.attribute("amplitude", transfer.Amplitude);
            child.attribute("exponent", transfer.Exponent);
            child.attribute("offset", transfer.Offset);
            break;

         case RFT::INVERT:
            child.attribute("type", "linear");
            child.attribute("slope", -1);
            child.attribute("intercept", 1);
            child.attribute("xvg:type", "invert");
            break;

         case RFT::MASK:
            child.attribute("xvg:type", "mask");
            child.attribute("xvg:mask", transfer.Mask);
            break;
      }
   }

   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_remap_def.c"

static const FieldArray clRemapFXFields[] = {
   { "RedTransfer",   FDF_VIRTUAL|FDF_STRUCT|FDF_RW|FDF_RESOURCE|FDF_STORE, REMAPFX_GET_Transfer<&extRemapFX::Red>, REMAPFX_SET_Transfer<&extRemapFX::Red>, "RemapTransfer" },
   { "GreenTransfer", FDF_VIRTUAL|FDF_STRUCT|FDF_RW|FDF_RESOURCE|FDF_STORE, REMAPFX_GET_Transfer<&extRemapFX::Green>, REMAPFX_SET_Transfer<&extRemapFX::Green>, "RemapTransfer" },
   { "BlueTransfer",  FDF_VIRTUAL|FDF_STRUCT|FDF_RW|FDF_RESOURCE|FDF_STORE, REMAPFX_GET_Transfer<&extRemapFX::Blue>, REMAPFX_SET_Transfer<&extRemapFX::Blue>, "RemapTransfer" },
   { "AlphaTransfer", FDF_VIRTUAL|FDF_STRUCT|FDF_RW|FDF_RESOURCE|FDF_STORE, REMAPFX_GET_Transfer<&extRemapFX::Alpha>, REMAPFX_SET_Transfer<&extRemapFX::Alpha>, "RemapTransfer" },
   { "Compliance",    FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW, REMAPFX_GET_Compliance, REMAPFX_SET_Compliance, &clRemapFXFXC },
   { "PreserveColour", FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW,
      REMAPFX_GET_PreserveColour, REMAPFX_SET_PreserveColour, &clRemapFXPCM },
   { "Profile",       FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, REMAPFX_Profile::get_expression, REMAPFX_Profile::set_expression },
   { "ProfileCurve",  FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, REMAPFX_Profile::get_curve, REMAPFX_Profile::set_curve, CLASSID::FILTERCURVE },
   { "XMLDef",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_remapfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::REMAPFX),
      fl::Name("RemapFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clRemapFXActions),
      fl::Methods(clRemapFXMethods),
      fl::Fields(clRemapFXFields),
      fl::Size(sizeof(extRemapFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_remapfx(const extFilterEffect *Effect)
{
   const bool profile = live_filter_curve(((const extRemapFX *)Effect)->ProfileCurve) != nullptr;
   return {
      .Inputs = filter_inputs::SINGLE,
      .Primary = profile ? filter_input_kind::SCALAR_MAP : filter_input_kind::IMAGE,
      .InputFormat = profile,
      .LocalCoordinates = true
   };
}
