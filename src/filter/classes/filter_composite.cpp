/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
CompositeFX: Composite two sources together with a mixing algorithm.

This filter combines the @FilterEffect.Input and @FilterEffect.Mix sources using either one of the Porter-Duff
compositing operations, or a colour blending algorithm.  The Input has priority and will be placed in the foreground
for ordered operations such as `ATOP` and `OVER`.

Colour blends and RGB interpolation use the effect's resolved @FilterEffect.ColourSpace.  In `LINEAR_RGB`, straight
input colours are decoded before compositing and the straight result is encoded for storage.  Alpha is coverage in
both colour spaces.  Non-separable blends use the W3C luma weights 0.30, 0.59 and 0.11 in the working colour space.

Set #OutputMode to `HEIGHT` to combine height maps in floating point, for enhanced @LightingFX.  Heights can then be
built in stages without the 8-bit quantisation of an image result, for example by blurring a shape into a smooth
height and adding fine relief from @TurbulenceFX to it afterwards, so that the relief is not blurred.

-END-

*********************************************************************************************************************/

#include "composite_simd.h"
#include "../../link/composite_modes.h"

namespace cb = composite_blend;

class extCompositeFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::COMPOSITEFX;
   static constexpr CSTRING CLASS_NAME = "CompositeFX";
   using create = kt::Create<extCompositeFX>;

   double K1 = 0, K2 = 0, K3 = 0, K4 = 0; // For the arithmetic operator
   double Amount = 1.0;
   OP Operator = OP::OVER;
   FOM OutputMode = FOM::IMAGE;
   filter_named_input AmountMask { "AmountMask", { .Kind = filter_input_kind::SCALAR_MAP,
      .ContributesRegion = false, .Optional = true }, "xvg:amountMask" };
   filter_effect_extension Extension { std::span(&AmountMask, 1) }; // Format follows OutputMode

   MCH MaskChannel = MCH::ALPHA;
   CAM AlphaMode = CAM::STANDARD;

   extCompositeFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }
};

//********************************************************************************************************************
// Select the typed kernel once per draw.

using composite_image_kernel = cb::rgba (*)(const cb::rgba &, const cb::rgba &,
   const cb::arithmetic_coefficients &) noexcept;
using composite_height_kernel = double (*)(double, double, const cb::arithmetic_coefficients &) noexcept;

struct composite_operator {
   OP Operator;
   std::array<composite_image_kernel, int(CAM::OPAQUE) + 1> Image = {};
   std::array<composite_image_kernel, int(CAM::OPAQUE) + 1> HDR = {};
   composite_height_kernel Height = nullptr;
};

// Artistic modes assume display-range inputs.  Clamp only the operands of those modes so that an unmasked
// backdrop can still pass through at its original radiance.

template<cb::OP Kernel, cb::CAM Mode = cb::CAM::STANDARD>
static cb::rgba composite_hdr(const cb::rgba &Src, const cb::rgba &Mix, const cb::arithmetic_coefficients &K) noexcept
{
   using enum cb::OP;
   if constexpr (cb::detail::porter_duff<Kernel> or (Kernel IS PLUS) or (Kernel IS MINUS) or
       (Kernel IS ARITHMETIC) or (Kernel IS MULTIPLY) or (Kernel IS LIGHTEN) or (Kernel IS DARKEN) or
       (Kernel IS SCREEN)) return cb::evaluate<Kernel, Mode, true>(Src, Mix, K);
   else {
      auto bounded = [](cb::rgba Colour) {
         Colour.r = std::clamp(Colour.r, 0.0f, 1.0f);
         Colour.g = std::clamp(Colour.g, 0.0f, 1.0f);
         Colour.b = std::clamp(Colour.b, 0.0f, 1.0f);
         return Colour;
      };
      return bounded(cb::evaluate<Kernel, Mode>(bounded(Src), bounded(Mix), K));
   }
}

template<cb::OP Kernel>
static constexpr composite_operator composite_entry(OP Operator)
{
   composite_operator entry { Operator };
   entry.Image[int(CAM::STANDARD)] = cb::evaluate<Kernel>;
   entry.HDR[int(CAM::STANDARD)] = composite_hdr<Kernel>;
   if constexpr (cb::alpha_mode_supported<Kernel>) {
      entry.Image[int(CAM::PRESERVE_MIX)] = cb::evaluate<Kernel, cb::CAM::PRESERVE_MIX>;
      entry.Image[int(CAM::PRESERVE_INPUT)] = cb::evaluate<Kernel, cb::CAM::PRESERVE_INPUT>;
      entry.Image[int(CAM::OPAQUE)] = cb::evaluate<Kernel, cb::CAM::OPAQUE>;
      entry.HDR[int(CAM::PRESERVE_MIX)] = composite_hdr<Kernel, cb::CAM::PRESERVE_MIX>;
      entry.HDR[int(CAM::PRESERVE_INPUT)] = composite_hdr<Kernel, cb::CAM::PRESERVE_INPUT>;
      entry.HDR[int(CAM::OPAQUE)] = composite_hdr<Kernel, cb::CAM::OPAQUE>;
   }
   if constexpr (cb::height_supported<Kernel>) entry.Height = cb::evaluate_height<Kernel>;
   return entry;
}

#define COMPOSITE_ENTRY(Operator) composite_entry<cb::OP::Operator>(OP::Operator)

static constexpr composite_operator glCompositeOperators[] = {
   COMPOSITE_ENTRY(OVER), COMPOSITE_ENTRY(IN), COMPOSITE_ENTRY(OUT),
   COMPOSITE_ENTRY(ATOP), COMPOSITE_ENTRY(XOR), COMPOSITE_ENTRY(ARITHMETIC),
   COMPOSITE_ENTRY(SCREEN), COMPOSITE_ENTRY(MULTIPLY), COMPOSITE_ENTRY(LIGHTEN),
   COMPOSITE_ENTRY(DARKEN), COMPOSITE_ENTRY(INVERT_RGB), COMPOSITE_ENTRY(INVERT),
   COMPOSITE_ENTRY(CONTRAST), COMPOSITE_ENTRY(DODGE), COMPOSITE_ENTRY(BURN),
   COMPOSITE_ENTRY(HARD_LIGHT), COMPOSITE_ENTRY(SOFT_LIGHT), COMPOSITE_ENTRY(DIFFERENCE),
   COMPOSITE_ENTRY(EXCLUSION), COMPOSITE_ENTRY(PLUS), COMPOSITE_ENTRY(MINUS),
   COMPOSITE_ENTRY(OVERLAY), COMPOSITE_ENTRY(LINEAR_BURN), COMPOSITE_ENTRY(LINEAR_DODGE),
   COMPOSITE_ENTRY(VIVID_LIGHT), COMPOSITE_ENTRY(LINEAR_LIGHT), COMPOSITE_ENTRY(PIN_LIGHT),
   COMPOSITE_ENTRY(HUE), COMPOSITE_ENTRY(SATURATION), COMPOSITE_ENTRY(COLOUR),
   COMPOSITE_ENTRY(LUMINOSITY), COMPOSITE_ENTRY(HARD_MIX), COMPOSITE_ENTRY(DIVIDE),
   COMPOSITE_ENTRY(DARKER_COLOUR), COMPOSITE_ENTRY(LIGHTER_COLOUR), COMPOSITE_ENTRY(CLEAR),
   COMPOSITE_ENTRY(COPY), COMPOSITE_ENTRY(DEST), COMPOSITE_ENTRY(DEST_OVER),
   COMPOSITE_ENTRY(DEST_IN), COMPOSITE_ENTRY(DEST_OUT), COMPOSITE_ENTRY(DEST_ATOP)
};

#undef COMPOSITE_ENTRY

static_assert(std::size(glCompositeOperators) IS size_t(OP::DEST_ATOP) + 1);
static_assert([] {
   for (size_t i=0; i < std::size(glCompositeOperators); ++i) {
      if (glCompositeOperators[i].Operator != OP(i)) return false;
   }
   return true;
}());

//********************************************************************************************************************
// Reads heights from an input in scene device pixels: the alpha of an image, or a native height.  Samples outside of
// the input's valid region, and samples that are not finite, read as zero.

struct composite_height_reader {
   const filter_surface_view &Source;
   int Alpha = 0;

   explicit composite_height_reader(const filter_surface_view &View) : Source(View) {
      if (View.Bitmap) Alpha = View.Bitmap->ColourFormat->AlphaPos >> 3;
   }

   float operator()(int SceneX, int SceneY) const {
      const int x = SceneX - Source.OriginX, y = SceneY - Source.OriginY;
      if ((x < Source.Valid.left) or (x >= Source.Valid.right) or (y < Source.Valid.top) or
          (y >= Source.Valid.bottom)) return 0.0f;
      if (Source.Format IS filter_surface_format::RGBA8) return filter_height_sample<false>(Source.row(y), x, Alpha);
      return filter_height_sample<true>(Source.row(y), x, 0);
   }
};

//********************************************************************************************************************
// HEIGHT mode: combines the heights a (Input) and b (Mix) into a scalar result.  Porter-Duff operators apply their
// alpha equations and blend modes their channel equations.  The amount blends from b to the result.

static ERR draw_height_composite(extCompositeFX *Self, const filter_surface_view &Input,
   const filter_surface_view &Mix, const filter_map_view &Mask, composite_height_kernel Kernel)
{
   filter_surface_view target;
   float *dest;
   if (auto error = get_numeric_target(Self, target, dest); error != ERR::Okay) return error;
   if ((Input.Format IS filter_surface_format::RGBA8) and ((not Input.Bitmap) or (Input.Bitmap->BytesPerPixel != 4))) {
      return ERR::NoSupport;
   }
   if ((Mix.Format IS filter_surface_format::RGBA8) and ((not Mix.Bitmap) or (Mix.Bitmap->BytesPerPixel != 4))) {
      return ERR::NoSupport;
   }

   const bool aligned = cb::aligned_mask(Mask, target.OriginX, target.OriginY, target.Valid);
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;
   const auto &inverse = render.Inverse;
   auto clip = target.Valid;
   if ((inverse.shx IS 0) and (inverse.shy IS 0)) {
      clip = intersect_subregion_box(inverse, filter_coverage_region(render, step->Subregion), clip);
      if (not clip.valid()) return ERR::Okay;
   }
   const int stride = target.Stride / sizeof(float);
   const composite_height_reader read_input(Input), read_mix(Mix);
   const cb::arithmetic_coefficients coefficients { Self->K1, Self->K2, Self->K3, Self->K4 };
   const double amount = Self->Amount;
   constexpr double MAX_HEIGHT = std::numeric_limits<float>::max();

   filter_rows(clip.width(), clip.top, clip.bottom, [&](int StartY, int EndY) {
      for (int y=StartY; y < EndY; ++y) {
         auto row = dest + std::ptrdiff_t(y) * stride;
         const auto mask = aligned ? (const float *)Mask.Source.row(y) : nullptr;
         const int sy = target.OriginY + y;
         for (int x=clip.left; x < clip.right; ++x) {
            const int sx = target.OriginX + x;
            double strength = amount;
            if (mask) strength *= cb::mask_value(mask[x]);
            else if (Mask.Source.Data) strength *= cb::mask_value(Mask.sample(sx + 0.5, sy + 0.5)[0]);
            const double b = read_mix(sx, sy);
            double result = b;
            if (strength != 0.0) {
               result = Kernel(read_input(sx, sy), b, coefficients);
               if ((strength != 1.0) and std::isfinite(result)) result = std::lerp(b, result, strength);
            }
            row[x] = (std::abs(result) <= MAX_HEIGHT) ? float(result) : INVALID_FILTER_SAMPLE;
         }
      }
   });
   return ERR::Okay;
}

//********************************************************************************************************************
// Image inputs and target share the filter bank's RGBA8 layout and processing rectangle.  Their producer subregions
// have already been clipped to transparent black.  Decode the straight colours before the kernel applies alpha.

template<bool Linear>
static void draw_image_composite(extCompositeFX *Self, const filter_step &Step, const filter_surface_view &Input,
   const filter_surface_view &Mix, const filter_map_view &Mask, composite_image_kernel Kernel)
{
   const auto &target = *Self->Target;
   const auto &render = *Self->Filter->Render;
   const auto &origin = render.VectorClip;
   const TClipRectangle<int> valid = { target.Clip.Left, target.Clip.Top, target.Clip.Right, target.Clip.Bottom };
   const bool aligned = cb::aligned_mask(Mask, origin.left, origin.top, valid);
   const auto clip = filter_image_clip(render, Step.Subregion, valid);
   if (not clip.valid()) return;

   const auto &format = *target.ColourFormat;
   const int r = format.RedPos >> 3, g = format.GreenPos >> 3, b = format.BluePos >> 3, a = format.AlphaPos >> 3;
   const auto read = [=](const uint8_t *Pixel) {
      return cb::rgba { cb::decode<Linear>(Pixel[r]), cb::decode<Linear>(Pixel[g]),
         cb::decode<Linear>(Pixel[b]), cb::decode<false>(Pixel[a]) };
   };

   const cb::arithmetic_coefficients coefficients { Self->K1, Self->K2, Self->K3, Self->K4 };
   const float amount = float(Self->Amount);
   const auto offset = std::ptrdiff_t(clip.left) * 4;

#ifdef KOTUKU_SSE42
   decltype(&cb::composite_row<cb::OP::OVER>) simd = nullptr;
   if ((not Linear) and (Self->AlphaMode IS CAM::STANDARD) and (a IS 3) and
       (aligned or (not Mask.Source.Data)) and filter_simd_lerp_available()) {
      switch (Self->Operator) {
         case OP::SCREEN:   simd = cb::composite_row<cb::OP::SCREEN>; break;
         case OP::LIGHTEN:  simd = cb::composite_row<cb::OP::LIGHTEN>; break;
         case OP::MULTIPLY: simd = cb::composite_row<cb::OP::MULTIPLY>; break;
         case OP::OVER:     simd = cb::composite_row<cb::OP::OVER>; break;
         case OP::COPY:     simd = cb::composite_row<cb::OP::COPY>; break;
         case OP::DARKEN:   simd = cb::composite_row<cb::OP::DARKEN>; break;
         case OP::PLUS:     simd = cb::composite_row<cb::OP::PLUS>; break;
         default: break;
      }
   }
#endif

   filter_rows(clip.width(), clip.top, clip.bottom, [&](int StartY, int EndY) {
      for (int y=StartY; y < EndY; ++y) {
         auto dest = target.Data + std::ptrdiff_t(y) * target.LineWidth + offset;
         auto src = Input.row(y) + offset;
         auto mix = Mix.row(y) + offset;
         const auto mask = aligned ? (const float *)Mask.Source.row(y) : nullptr;
         int x = clip.left;
#ifdef KOTUKU_SSE42
         if (simd) {
            simd(dest, src, mix, mask ? mask + x : nullptr, amount, clip.width());
            const int done = clip.width() & ~3;
            x += done;
            dest += done * 4;
            src += done * 4;
            mix += done * 4;
         }
#endif
         const double sy = filter_pixel_centre(origin.top + y);
         for (; x < clip.right; ++x, dest += 4, src += 4, mix += 4) {
            float strength = amount;
            if (mask) strength *= cb::mask_value(mask[x]);
            else if (Mask.Source.Data) {
               const double sx = filter_pixel_centre(origin.left + x);
               strength *= std::clamp(Mask.sample(sx, sy)[0], 0.0f, 1.0f);
            }
            if (strength IS 0.0f) {
               if (mix[a]) std::memcpy(dest, mix, 4);
               else std::memset(dest, 0, 4);
               continue;
            }

            const auto backdrop = read(mix);
            auto result = Kernel(read(src), backdrop, coefficients);
            if (strength != 1.0f) result = cb::apply_amount(backdrop, result, strength);
            const auto alpha = cb::encode<false>(result.a);
            if (not alpha) {
               std::memset(dest, 0, 4);
               continue;
            }
            dest[r] = cb::encode<Linear>(result.r);
            dest[g] = cb::encode<Linear>(result.g);
            dest[b] = cb::encode<Linear>(result.b);
            dest[a] = alpha;
         }
      }
   });
}

//********************************************************************************************************************

static ERR draw_hdr_composite(extCompositeFX *Self, const filter_surface_view &Input, const filter_surface_view &Mix,
   const filter_map_view &Mask)
{
   const auto kernel = glCompositeOperators[int(Self->Operator)].HDR[int(Self->AlphaMode)];
   if ((not kernel) or (Input.Format != filter_surface_format::RGBA_F32) or
       (Mix.Format != filter_surface_format::RGBA_F32)) return ERR::NoSupport;
   filter_surface_view target;
   float *dest;
   if (auto error = get_hdr_target(Self, target, dest); error != ERR::Okay) return error;
   const cb::arithmetic_coefficients coefficients { Self->K1, Self->K2, Self->K3, Self->K4 };
   const auto read = [](const filter_surface_view &View, int X, int Y) -> cb::rgba {
      X -= View.OriginX;
      Y -= View.OriginY;
      if (not View.Valid.hit_test(X, Y)) return {};
      const auto p = (const float *)View.row(Y) + 4 * X;
      return { p[0], p[1], p[2], p[3] };
   };
   const auto &clip = target.Valid;
   filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
      for (int y=Start; y < End; ++y) {
         auto out = dest + y * (target.Stride / sizeof(float)) + 4 * clip.left;
         const int sy = target.OriginY + y;
         for (int x=clip.left; x < clip.right; ++x, out += 4) {
            const int sx = target.OriginX + x;
            float amount = float(Self->Amount);
            if (Mask.Source.Data) amount *= cb::mask_value(Mask.sample(sx + 0.5, sy + 0.5)[0]);
            const auto mix = read(Mix, sx, sy);
            auto result = mix;
            if (amount > 0) result = cb::apply_amount(mix, kernel(read(Input, sx, sy), mix, coefficients), amount);
            write_hdr_pixel(out, result.r, result.g, result.b, result.a);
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

static ERR COMPOSITEFX_Draw(extCompositeFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const bool numeric = step->Format IS filter_surface_format::SCALAR_F32;
   const bool hdr = step->Format IS filter_surface_format::RGBA_F32;
   if ((not numeric) and (not hdr) and ((not Self->Target) or (Self->Target->BytesPerPixel != 4))) {
      return ERR::InvalidState;
   }

   filter_surface_view input, mixture;
   if (auto error = get_source_view(Self, input, filter_input_role::INPUT); error != ERR::Okay) return error;
   if (auto error = get_source_view(Self, mixture, filter_input_role::MIX); error != ERR::Okay) return error;

   filter_map_view mask;
   if ((Self->AmountMask.Source != VSF::NONE) and (Self->Amount > 0.0)) {
      if (auto error = get_filter_map(Self, Self->AmountMask.Name, mask); error != ERR::Okay) return error;
   }

   if (hdr) return draw_hdr_composite(Self, input, mixture, mask);
   if (numeric) {
      const auto kernel = glCompositeOperators[int(Self->Operator)].Height;
      if (not kernel) return ERR::NoSupport;
      return draw_height_composite(Self, input, mixture, mask, kernel);
   }
   if ((not input.Bitmap) or (input.Bitmap->BytesPerPixel != 4) or
       (not mixture.Bitmap) or (mixture.Bitmap->BytesPerPixel != 4)) return ERR::NoSupport;

   filter_surface_view straight_input, straight_mix;
   if (auto error = working_input(Self, input, CS::SRGB, filter_alpha::STRAIGHT, straight_input);
       error != ERR::Okay) return error;
   if (input.Bitmap IS mixture.Bitmap) straight_mix = straight_input;
   else if (auto error = working_input(Self, mixture, CS::SRGB, filter_alpha::STRAIGHT, straight_mix);
            error != ERR::Okay) return error;

   if (not active_filter_step(Self)) return ERR::InvalidState;
   const auto image_kernel = glCompositeOperators[int(Self->Operator)].Image[int(Self->AlphaMode)];
   if (not image_kernel) return ERR::NoSupport;
   if (effect_colour_space(Self) IS VCS::LINEAR_RGB) {
      draw_image_composite<true>(Self, *step, straight_input, straight_mix, mask, image_kernel);
   }
   else draw_image_composite<false>(Self, *step, straight_input, straight_mix, mask, image_kernel);
   return ERR::Okay;
}

//********************************************************************************************************************

static bool composite_alpha_supported(OP Operator, FOM OutputMode, CAM AlphaMode)
{
   return (AlphaMode IS CAM::STANDARD) or ((OutputMode IS FOM::IMAGE) and
      glCompositeOperators[int(Operator)].Image[int(AlphaMode)]);
}

static ERR COMPOSITEFX_Init(extCompositeFX *Self)
{
   if (not composite_alpha_supported(Self->Operator, Self->OutputMode, Self->AlphaMode)) return ERR::NoSupport;

   if (Self->MixType IS VSF::NIL) {
      kt::Log().warning("A MixType input is required.");
      return ERR::FieldNotSet;
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Amount: Strength of the compositing operation.
Range: [0,1]

The Amount interpolates between the @FilterEffect.Mix source and the fully composited result.  A value of 1, the
default, gives the unmodified result of the #Operator and a value of 0 passes the Mix source through unchanged.
Intermediate values blend the two with premultiplied components in the effect's colour space, so the alpha of the
result is also interpolated.  The Amount applies to every operator, including `ARITHMETIC`.

Use `COPY` to cross-fade from the Mix to the Input, including when both are translucent.  With `OVER`, an Amount
of 1 draws the Input over the Mix.

The value must be in the range 0 - 1.  Values outside of this range, or that are not finite, are rejected with
`ERR::InvalidValue`.  If an #AmountMask is bound then it scales the Amount for each pixel.  In `HEIGHT` mode the
Amount interpolates between the Mix height and the result.

*********************************************************************************************************************/

static ERR COMPOSITEFX_SET_Amount(extCompositeFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0) or (Value > 1)) return ERR::InvalidValue;
   return update_effect(Self, Self->Amount, Value);
}

/*********************************************************************************************************************

-FIELD-
AmountMask: Optional earlier effect whose output scales #Amount.

Bind an earlier effect in the same filter to vary the #Amount across the image.  The mask is aligned with the scene
and sampled at each output pixel, and the sampled value multiplies #Amount for that pixel.  Where the mask is 1 the
composited result is used at full #Amount, and where it is 0 the @FilterEffect.Mix source passes through unchanged.

#MaskChannel selects the channel of an image result.  A producer with a numerical result supplies the value
directly.  Values are limited to the range 0 - 1.  Pixels outside of the producer's result read as 0.  The mask does
not contribute to the default primitive subregion and is not read while #Amount is 0.

Attach both effects to the same filter before setting this field.  If the producer is removed, this field is cleared
and the mask no longer applies.  Set the field to `NULL` to remove the mask.

*********************************************************************************************************************/

static ERR COMPOSITEFX_GET_AmountMask(extCompositeFX *Self, objFilterEffect **Value)
{
   *Value = Self->AmountMask.Reference;
   return ERR::Okay;
}

static ERR COMPOSITEFX_SET_AmountMask(extCompositeFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, Self->AmountMask.Name, Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
MaskChannel: Selects the image channel that supplies #AmountMask values.
Lookup: MCH

The default is `ALPHA`.  Image channels are read without colour space conversion.  A numerical mask always supplies
its scalar value directly.  `LUMINANCE` weights the stored RGB channels with 0.2126, 0.7152 and 0.0722.

*********************************************************************************************************************/

static ERR COMPOSITEFX_GET_MaskChannel(extCompositeFX *Self, MCH &Value)
{
   Value = Self->MaskChannel;
   return ERR::Okay;
}

static ERR COMPOSITEFX_SET_MaskChannel(extCompositeFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   if (filter_assign(Self->MaskChannel, Value)) {
      Self->AmountMask.Contract.XChannel = map_channel(Value);
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
AlphaMode: Controls how a colour blend determines its output alpha.
Lookup: CAM

The default is `STANDARD`, which uses the operator's usual alpha behaviour.  Set `PRESERVE_MIX` or `PRESERVE_INPUT` to
clip the blend to an operand's silhouette.  `OPAQUE` blends the straight RGB values at full opacity.

Porter-Duff operators, `PLUS`, `ARITHMETIC` and `HEIGHT` output require `STANDARD`.  Unsupported combinations
return `ERR::NoSupport` at initialisation or when editing an initialised effect.

*********************************************************************************************************************/

static ERR COMPOSITEFX_GET_AlphaMode(extCompositeFX *Self, CAM &Value)
{
   Value = Self->AlphaMode;
   return ERR::Okay;
}

static ERR COMPOSITEFX_SET_AlphaMode(extCompositeFX *Self, CAM Value)
{
   if ((Value < CAM::STANDARD) or (Value > CAM::OPAQUE)) return ERR::OutOfRange;
   if (Self->initialised() and (not composite_alpha_supported(Self->Operator, Self->OutputMode, Value))) {
      return ERR::NoSupport;
   }
   return update_effect(Self, Self->AlphaMode, Value);
}

//********************************************************************************************************************

static ERR set_composite_coefficient(extCompositeFX *Self, double &Field, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_effect(Self, Field, Value);
}

/*********************************************************************************************************************

-FIELD-
K1: Input value for the arithmetic operation.

The `ARITHMETIC` operator computes `result = K1 * i1 * i2 + K2 * i1 + K3 * i2 + K4` for each premultiplied colour
component and for alpha.  Here `i1` is the @FilterEffect.Input and `i2` is the @FilterEffect.Mix.  A non-finite
coefficient returns `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR COMPOSITEFX_SET_K1(extCompositeFX *Self, double Value)
{
   return set_composite_coefficient(Self, Self->K1, Value);
}

/*********************************************************************************************************************

-FIELD-
K2: Input value for the arithmetic operation.

Refer to #K1 for the arithmetic formula.

*********************************************************************************************************************/

static ERR COMPOSITEFX_SET_K2(extCompositeFX *Self, double Value)
{
   return set_composite_coefficient(Self, Self->K2, Value);
}

/*********************************************************************************************************************

-FIELD-
K3: Input value for the arithmetic operation.

Refer to #K1 for the arithmetic formula.

*********************************************************************************************************************/

static ERR COMPOSITEFX_SET_K3(extCompositeFX *Self, double Value)
{
   return set_composite_coefficient(Self, Self->K3, Value);
}

/*********************************************************************************************************************

-FIELD-
K4: Input value for the arithmetic operation.

Refer to #K1 for the arithmetic formula.

*********************************************************************************************************************/

static ERR COMPOSITEFX_SET_K4(extCompositeFX *Self, double Value)
{
   return set_composite_coefficient(Self, Self->K4, Value);
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects image or floating-point height output.
Lookup: FOM

The default `IMAGE` mode composites colour images.  With @VectorFilter.Precision set to `HDR`, Porter-Duff operators,
`PLUS`, `MINUS`, `ARITHMETIC`, `MULTIPLY`, `LIGHTEN`, `DARKEN` and `SCREEN` preserve linear RGB outside zero to one.
Alpha stays in this range.  Other blend modes, including `OVERLAY`, `DODGE` and `BURN`, clamp their operands and
result to this range before #Amount interpolates from the original Mix.

In `HEIGHT` mode the effect combines two height maps and
produces a floating-point height, for enhanced @LightingFX and other effects that accept heights.  Each input
supplies a height: a native height from an effect such as @BlurFX or @TurbulenceFX in `HEIGHT` mode, or the alpha
channel of an image.  Pixels outside of an input read as zero.

Porter-Duff operators apply their alpha equations to the heights.  Separable blends apply their channel equations
with the Mix as backdrop.  For example, `PLUS` adds heights, `MINUS` subtracts the Input from the Mix, and
`LINEAR_BURN` adds heights and subtracts one.  Heights can exceed one or fall below zero.  `SOFT_LIGHT`, `DODGE`,
`BURN` and `VIVID_LIGHT` clamp inputs to their transfer domain.  Non-finite results are stored as missing samples.
#Amount and #AmountMask blend from the Mix height to the result.

The non-separable blends, `INVERT`, `INVERT_RGB` and `CONTRAST` return `ERR::NoSupport` on draw.  Height output
requires the standard #AlphaMode and is independent of colour space.

The effect's result cannot be the last in a filter, which must produce an image.  Changing the mode rebuilds the
filter's draw plan.

*********************************************************************************************************************/

static ERR COMPOSITEFX_GET_OutputMode(extCompositeFX *Self, FOM &Value)
{
   Value = Self->OutputMode;
   return ERR::Okay;
}

static ERR COMPOSITEFX_SET_OutputMode(extCompositeFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::HEIGHT)) return ERR::OutOfRange;
   if (Self->initialised() and (not composite_alpha_supported(Self->Operator, Value, Self->AlphaMode))) {
      return ERR::NoSupport;
   }
   if (filter_assign(Self->OutputMode, Value)) {
      Self->Extension.Format = (Value IS FOM::HEIGHT) ? filter_surface_format::SCALAR_F32 :
         filter_surface_format::RGBA8;
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Operator: The compositing algorithm to use for rendering.
Lookup: OP

Setting the Operator will determine the algorithm that is used for compositing.  The default is `OVER`.

Operators that mix colour components use @FilterEffect.ColourSpace.  They inherit the parent @VectorFilter's colour
space by default.  The `IN` and `OUT` operators only modify the alpha channel.

`LINEAR_DODGE` adds straight colour components in the overlap and uses normal source-over alpha.  `PLUS` adds
premultiplied components and alpha, clamping each to 1.  `DARKER_COLOUR` and `LIGHTER_COLOUR` compare the working
luma and select the entire colour.  `DARKEN` and `LIGHTEN` compare individual channels.

Unknown operators return `ERR::OutOfRange`.  The `ARITHMETIC` coefficients #K1, #K2, #K3 and #K4 must be finite.

*********************************************************************************************************************/

static ERR COMPOSITEFX_SET_Operator(extCompositeFX *Self, OP Value)
{
   if ((Value < OP::OVER) or (Value > OP::DEST_ATOP)) return ERR::OutOfRange;
   if (Self->initialised() and (not composite_alpha_supported(Value, Self->OutputMode, Self->AlphaMode))) {
      return ERR::NoSupport;
   }
   return update_effect(Self, Self->Operator, Value);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

ERR composite_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extCompositeFX &)Base;
   const auto &operation = composite_modes::glOperators[int(Effect.Operator)];
   const auto scene = Effect.Filter ? Effect.Filter->Scene : nullptr;
   const auto compliance = scene ? scene->Compliance : VSC::NONE;
   using enum composite_modes::kind;

   const bool standard_composite = operation.Kind IS COMPOSITE;
   const bool arithmetic = Effect.Operator IS OP::ARITHMETIC;
   const bool extended_operator = (operation.Kind IS EXTENDED_COMPOSITE) or (operation.Kind IS EXTENDED_BLEND);
   const bool has_strength = Effect.Amount != 1.0;
   const bool has_height = Effect.OutputMode IS FOM::HEIGHT;
   const bool has_channel = Effect.MaskChannel != MCH::ALPHA;
   const bool has_alpha_mode = Effect.AlphaMode != CAM::STANDARD;
   const std::pair<CSTRING, double> coefficients[] = {
      { "k1", Effect.K1 }, { "k2", Effect.K2 }, { "k3", Effect.K3 }, { "k4", Effect.K4 }
   };
   const bool extended_coefficients = (not standard_composite) and
      std::ranges::any_of(coefficients, [](const auto &Coefficient) { return Coefficient.second != 0.0; });

   if (compliance != VSC::NONE) {
      if ((compliance IS VSC::SVG1) and (operation.Kind IS BLEND_SVG2)) return ERR::NoSupport;
      if (extended_operator or has_strength or has_channel or has_alpha_mode or
          extended_coefficients or (Effect.AmountMask.Source != VSF::NONE)) return ERR::NoSupport;
   }

   if (has_strength) Element.attribute("xvg:amount", Effect.Amount);
   if (has_height) Element.attribute("xvg:outputMode", "height");
   if (has_channel) {
      constexpr std::string_view channels[] = { "red", "green", "blue", "alpha", "luminance" };
      Element.attribute("xvg:maskChannel", channels[int(Effect.MaskChannel)]);
   }
   if (has_alpha_mode) {
      constexpr std::string_view modes[] = { "standard", "preserveMix", "preserveInput", "opaque" };
      Element.attribute("xvg:alphaMode", modes[int(Effect.AlphaMode)]);
   }
   for (const auto &[name, value] : coefficients) {
      if (arithmetic or (value != 0.0)) {
         if (standard_composite) Element.attribute(name, value);
         else Element.attribute(std::string("xvg:") + name, value);
      }
   }

   if (standard_composite or (operation.Kind IS EXTENDED_COMPOSITE)) {
      Element.Name = "feComposite";
      Element.attribute(extended_operator ? "xvg:operator" : "operator", operation.Name);
   }
   else {
      Element.Name = "feBlend";
      Element.attribute(extended_operator ? "xvg:mode" : "mode", operation.Name);
   }
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_composite_def.c"

static const FieldArray clCompositeFXFields[] = {
   { "K1",          FDF_DOUBLE|FDF_RW, nullptr, COMPOSITEFX_SET_K1 },
   { "K2",          FDF_DOUBLE|FDF_RW, nullptr, COMPOSITEFX_SET_K2 },
   { "K3",          FDF_DOUBLE|FDF_RW, nullptr, COMPOSITEFX_SET_K3 },
   { "K4",          FDF_DOUBLE|FDF_RW, nullptr, COMPOSITEFX_SET_K4 },
   { "Amount",      FDF_DOUBLE|FDF_RW, nullptr, COMPOSITEFX_SET_Amount },
   { "AmountMask",  FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, COMPOSITEFX_GET_AmountMask, COMPOSITEFX_SET_AmountMask, CLASSID::FILTEREFFECT },
   { "Operator",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, COMPOSITEFX_SET_Operator, &clCompositeFXOP },
   { "OutputMode",  FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, COMPOSITEFX_GET_OutputMode, COMPOSITEFX_SET_OutputMode, &clCompositeFXFOM },
   { "MaskChannel", FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, COMPOSITEFX_GET_MaskChannel, COMPOSITEFX_SET_MaskChannel, &clCompositeFXMCH },
   { "AlphaMode",   FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, COMPOSITEFX_GET_AlphaMode, COMPOSITEFX_SET_AlphaMode, &clCompositeFXCAM },
   { "XMLDef",      FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_compositefx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::COMPOSITEFX),
      fl::Name("CompositeFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clCompositeFXActions),
      fl::Fields(clCompositeFXFields),
      fl::Size(sizeof(extCompositeFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_compositefx(const extFilterEffect *Effect)
{
   if (((const extCompositeFX *)Effect)->OutputMode IS FOM::HEIGHT) {
      return {
         .Inputs = filter_inputs::DUAL,
         .Primary = filter_input_kind::SCALAR_MAP,
         .Format = filter_surface_format::SCALAR_F32,
         .Secondary = filter_input_kind::SCALAR_MAP,
         .LocalCoordinates = true
      };
   }
   return { .Inputs = filter_inputs::DUAL, .SupportsHDR = true, .LocalCoordinates = true };
}
