/*********************************************************************************************************************

-CLASS-
ChannelFX: Extracts, assembles or replaces colour channels and signed normal components.

ChannelFX separates a colour image into the channels of a colour model, builds a colour image from separate channels,
or replaces one channel of an image.  Channels are exchanged as floating-point scalar fields (`SCALAR_F32`) in the
native units of the model, so that they can be processed with @MathFX, @PercentileFX, @EdgeFX, @LookupFX,
@GradientMapFX and other effects that accept scalar fields.  Typical uses include rotating hue, adjusting lightness
without changing chroma, boosting saturation from a mask, and packing independent fields into the channels of an
image.

In HDR filters the RGB channels use linear light and retain signed values and highlights above 1.  Alpha remains
in the range 0 to 1.  The hue-based models use the unit sRGB gamut.

#Operation selects one of three modes:

<types type="Operation">
<type name="EXTRACT">Reads #Channel of @FilterEffect.Input and writes it to a `SCALAR_F32` field.  Fully transparent
pixels produce 0.  This is the default.</type>
<type name="ASSEMBLE">Builds a colour image from the three components #First, #Second and #Third and an alpha
channel from #Alpha.  An unbound component uses #FirstValue, #SecondValue or #ThirdValue, and an unbound alpha uses
#AlphaValue.  @FilterEffect.Input is not read, so the preceding effect is never an implicit dependency.</type>
<type name="REPLACE">Copies @FilterEffect.Input and replaces its #Channel with #First, or #FirstValue if #First is
unbound.  The other channels and the anti-aliased alpha of the input are retained, except that a bound #Alpha
replaces the output alpha when #Channel is not `ALPHA`.</type>
</types>

<header>Colour models</header>

#ColourModel selects the channels that #Channel, #First, #Second and #Third refer to:

<types type="ColourModel">
<type name="RGB">Red, green and blue in the range 0 to 1, in the effect's colour space.  With a
`color-interpolation-filters` of `linearRGB` the values are linear light, otherwise they are encoded sRGB.
When extracting RGB from a normal map, each value is the stored byte divided by 255 in every colour space.</type>
<type name="NORMAL">Signed X, Y and Z components in the range -1 to 1.  Each byte stores 128 plus 127 times
the component, with Y increasing downwards.  `ASSEMBLE` and `REPLACE` write normal map bytes directly, even in HDR
filters.  Supply unit normals for @LightingFX.  Components are quantised independently and alpha remains in the
range 0 to 1.</type>
<type name="HSL">Hue in degrees from 0 up to 360, then saturation and lightness from 0 to 1, computed from encoded
sRGB.</type>
<type name="HSV">Hue in degrees from 0 up to 360, then saturation and value from 0 to 1, computed from encoded
sRGB.</type>
<type name="HSY">Hue in degrees, relative saturation and Rec. 601 luma in encoded sRGB.  Saturation is the
fraction of the maximum chroma at this hue and luma.  Saturation and luma both range from 0 to 1.</type>
<type name="LAB">CIE 1976 L* from 0 to 100, then a* and b*, referenced to the D65 white of sRGB.  a* and b* are
signed and lie within about ±128 for sRGB colours.  White converts to exactly (100, 0, 0) and every neutral grey has
exactly zero a* and b*.</type>
</types>

The `HSL`, `HSV`, `HSY` and `LAB` models ignore the effect's colour space and always convert from and to encoded sRGB.
Hue values outside the range 0 to 360 wrap, so -30 and 330 are equivalent.  Achromatic pixels have a hue of 0 and a
saturation of 0, so raising the saturation of a grey pixel tints it red unless the hue is also replaced.  Channel
values written by `EXTRACT` and read back by `ASSEMBLE` or `REPLACE` reproduce every 8-bit colour exactly in all
five models.

<header>Component inputs</header>

#First, #Second, #Third and #Alpha each accept a `SCALAR_F32` producer, a colour producer, or a standard source
selected through #FirstType, #SecondType, #ThirdType or #AlphaType.  Scalar fields are read in the native units of
the model.  For a colour image, #FirstChannel, #SecondChannel, #ThirdChannel or #AlphaChannel selects the channel
that is read, always in the range 0 to 1.  Colour values are not rescaled to degrees or Lab units, so a mask that
drives a hue or Lab channel should be scaled with @MathFX first.  Floating-point vector fields are not supported.

Inputs are read only when the operation uses them: `EXTRACT` reads none, `ASSEMBLE` reads all four, and `REPLACE`
reads #First and, unless #Channel is `ALPHA`, #Alpha.  Bindings that are not read are ignored, even if they are
unresolved.  Samples beyond the region of an input read as 0.

<header>Gamut and output</header>

Components that fall outside the sRGB gamut, and non-finite samples, are handled by #GamutMode.  `CLIP` clamps each
channel to its displayable range and treats non-finite samples as 0.  `ERROR` fails drawing with `ERR::OutOfRange`.
Pixels whose output alpha is zero are never checked, so transparent margins around a shape do not trigger gamut
errors.

`EXTRACT` produces a floating-point field, which must be consumed by a later effect because the final effect of a
filter must produce a colour image.  `ASSEMBLE` and `REPLACE` produce colour images.  The effect is pointwise, and
only pixels within the primitive subregion are evaluated.

SVG documents can use the effect with the `xvg:feChannel` element.  Refer to the XVG Reference Manual for its
attributes.

-END-

Future work:

- OKLab / OKLCH colour model: adding `OKLAB` / `OKLCH` to `CHM` (reusing `src/vector/oklab.h`) for perceptually
  uniform hue manipulation without CIE Lab's blue-to-purple hue shift.

- Chroma-preserving gamut mapping (`CGM::DESATURATE` or `PRESERVE_LIGHTNESS`): soft chroma reduction at fixed
  lightness/hue (as in `filter_oklch.h`) as an alternative to hard RGB channel clipping for wide Lab edits.

- SIMD vectorisation: SSE2/AVX2 batch evaluation of the `LAB` and `HSL`/`HSV` inner loops if Release profiling
  shows `ChannelFX` dominating multi-step pipelines.

*********************************************************************************************************************/

#include "channel_colour.h"

//********************************************************************************************************************

enum channel_slot : size_t { CHANNEL_FIRST, CHANNEL_SECOND, CHANNEL_THIRD, CHANNEL_ALPHA, CHANNEL_SLOT_COUNT };

static constexpr filter_input_contract glChannelMapContract = {
   .Kind = filter_input_kind::SCALAR_MAP,
   .Optional = true,
   .ValidateProducerFormat = true
};

static bool channel_input_active(const extFilterEffect *Effect, size_t Slot);

class extChannelFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::CHANNELFX;
   static constexpr CSTRING CLASS_NAME = "ChannelFX";
   using create = kt::Create<extChannelFX>;

   // The concrete fields follow the field table, with eight-byte fields before four-byte fields.

   double FirstValue  = 0.0;
   double SecondValue = 0.0;
   double ThirdValue  = 0.0;
   double AlphaValue  = 1.0;

   CHO Operation     = CHO::EXTRACT;
   CHM ColourModel   = CHM::RGB;
   CHC Channel       = CHC::FIRST;
   CGM GamutMode     = CGM::CLIP;
   MCH FirstChannel  = MCH::LUMINANCE;
   MCH SecondChannel = MCH::LUMINANCE;
   MCH ThirdChannel  = MCH::LUMINANCE;
   MCH AlphaChannel  = MCH::ALPHA;

   std::array<filter_named_input, CHANNEL_SLOT_COUNT> MapInputs = {{
      { "First",   glChannelMapContract, "first" },
      { "Second",  glChannelMapContract, "second" },
      { "Third",   glChannelMapContract, "third" },
      { "Alpha",   glChannelMapContract, "alpha" }
   }};

   filter_effect_extension Extension = {
      .Inputs = MapInputs,
      .Format = filter_surface_format::SCALAR_F32,
      .Active = channel_input_active,
      .XMLActiveOnly = true
   };

   extChannelFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }
};

//********************************************************************************************************************

static filter_surface_format channel_output_format(CHO Operation)
{
   return (Operation IS CHO::EXTRACT) ? filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8;
}

static bool channel_input_active(const extFilterEffect *Effect, size_t Slot)
{
   const auto self = (const extChannelFX *)Effect;
   if (self->Operation IS CHO::ASSEMBLE) return true;
   if (self->Operation IS CHO::REPLACE) {
      return (Slot IS CHANNEL_FIRST) or ((Slot IS CHANNEL_ALPHA) and (self->Channel != CHC::ALPHA));
   }
   return false;
}

//********************************************************************************************************************
// A resolved input can share the straight sRGB view of an earlier binding to the same surface.

struct channel_source {
   filter_surface_view View;
   const uint8_t *Raw = nullptr;
   std::array<int, 4> Offsets = {};

   const uint8_t * sample(int X, int Y) const {
      const int x = X - View.OriginX, y = Y - View.OriginY;
      if ((x < View.Valid.left) or (x >= View.Valid.right) or (y < View.Valid.top) or (y >= View.Valid.bottom)) {
         return nullptr;
      }
      return View.row(y) + std::ptrdiff_t(x) * filter_pixel_bytes(View.Format);
   }

   std::array<uint8_t, 4> rgba(int X, int Y) const {
      if (auto pixel = sample(X, Y)) {
         return { pixel[Offsets[0]], pixel[Offsets[1]], pixel[Offsets[2]], pixel[Offsets[3]] };
      }
      return {};
   }

   double scalar(int X, int Y, MCH Channel, double Constant) const {
      if (not Raw) return Constant;
      if (View.Format IS filter_surface_format::SCALAR_F32) {
         if (auto pixel = sample(X, Y)) return *(const float *)pixel;
         return 0.0;
      }

      if (View.Format IS filter_surface_format::RGBA_F32) {
         const auto pixel = (const float *)sample(X, Y);
         if (not pixel) return 0.0;
         if (Channel IS MCH::LUMINANCE) return 0.2126 * pixel[0] + 0.7152 * pixel[1] + 0.0722 * pixel[2];
         return pixel[int(Channel)];
      }

      const auto [r, g, b, a] = rgba(X, Y);
      if (Channel IS MCH::ALPHA) return a / 255.0;
      if (not a) return 0.0;
      if (Channel IS MCH::LUMINANCE) {
         const auto &decode = channel_colour::glSRGBDecode;
         return (0.2126 * decode[r]) + (0.7152 * decode[g]) + (0.0722 * decode[b]);
      }
      if (Channel IS MCH::RED) return r / 255.0;
      if (Channel IS MCH::GREEN) return g / 255.0;
      return b / 255.0;
   }
};

static std::array<int, 4> channel_offsets(const objBitmap &Bitmap)
{
   const auto &format = *Bitmap.ColourFormat;
   return { format.RedPos >> 3, format.GreenPos >> 3, format.BluePos >> 3, format.AlphaPos >> 3 };
}

static ERR prepare_channel_source(extChannelFX *Self, const filter_surface_view &Raw, channel_source &Source,
   std::span<const channel_source> Earlier)
{
   if (not Raw.Data) return ERR::NoData;

   if (Raw.Format IS filter_surface_format::RGBA8) {
      if ((not Raw.Bitmap) or (Raw.Bitmap->BytesPerPixel != 4)) return ERR::NoSupport;
      for (const auto &earlier : Earlier) {
         if (Raw.Data IS earlier.Raw) {
            Source = earlier;
            return ERR::Okay;
         }
      }

      if (auto error = working_input(Self, Raw, CS::SRGB, filter_alpha::STRAIGHT, Source.View); error != ERR::Okay) {
         return error;
      }
      if (not active_filter_step(Self)) return ERR::InvalidState;
      Source.View.Valid = Raw.Valid;
      Source.Offsets = channel_offsets(*Source.View.Bitmap);
   }
   else if ((Raw.Format IS filter_surface_format::SCALAR_F32) or (Raw.Format IS filter_surface_format::RGBA_F32)) {
      Source.View = Raw;
   }
   else return ERR::NoSupport;

   Source.Raw = Raw.Data;
   return ERR::Okay;
}

//********************************************************************************************************************

static channel_colour::triplet channel_components(CHM Model, bool Linear, const std::array<uint8_t, 4> &RGBA)
{
   using namespace channel_colour;
   const auto r = RGBA[0], g = RGBA[1], b = RGBA[2];
   switch (Model) {
      case CHM::HSL: return from_hsl(r, g, b);
      case CHM::HSV: return from_hsv(r, g, b);
      case CHM::HSY: return from_hsy(r, g, b);
      case CHM::LAB: return from_lab(r, g, b);
      default:       return from_rgb(r, g, b, Linear);
   }
}

static channel_colour::triplet hdr_components(CHM Model, channel_colour::triplet RGB)
{
   using namespace channel_colour;
   if (Model IS CHM::RGB) return RGB;
   if (Model IS CHM::LAB) return linear_lab(RGB);

   for (auto &value : RGB) value = linear_to_srgb(std::clamp(value, 0.0, 1.0));
   if (Model IS CHM::HSL) return encoded_hsl(RGB);
   if (Model IS CHM::HSV) return encoded_hsv(RGB);
   return encoded_hsy(RGB);
}

static bool channel_rgb(CHM Model, bool Linear, CGM Mode, channel_colour::triplet Components,
   channel_colour::triplet &RGB)
{
   using namespace channel_colour;
   switch (Model) {
      case CHM::HSL: return to_hsl(Components, Mode, RGB);
      case CHM::HSV: return to_hsv(Components, Mode, RGB);
      case CHM::HSY: return to_hsy(Components, Mode, RGB);
      case CHM::LAB: return to_lab(Components, Mode, RGB);
      default:       return to_rgb(Components, Linear, Mode, RGB);
   }
}

static uint8_t channel_byte(double UnitValue)
{
   return uint8_t(std::lround(UnitValue * 255.0));
}

//********************************************************************************************************************

static ERR CHANNELFX_Draw(extChannelFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;

   const auto operation = Self->Operation;
   const bool extract   = operation IS CHO::EXTRACT;
   const bool replace   = operation IS CHO::REPLACE;
   const bool normal    = Self->ColourModel IS CHM::NORMAL;
   const auto bitmap    = Self->Target;
   const bool hdr       = step->Format IS filter_surface_format::RGBA_F32;
   if (replace and (Self->Channel IS CHC::LUMINANCE)) return ERR::InvalidValue;
   if ((not hdr) and (not extract) and ((not bitmap) or (bitmap->BytesPerPixel != 4))) return ERR::InvalidState;

   // Resolve Input and the active maps before starting workers.  Standard source capture can call back into the scene.

   std::array<channel_source, CHANNEL_SLOT_COUNT + 1> sources;
   const auto &base = sources[0];

   if (operation != CHO::ASSEMBLE) {
      filter_surface_view raw;
      if (auto error = get_source_view(Self, raw, filter_input_role::INPUT); error != ERR::Okay) return error;
      if (not active_filter_step(Self)) return ERR::InvalidState;
      if (auto error = prepare_channel_source(Self, raw, sources[0], {}); error != ERR::Okay) return error;
   }

   for (size_t slot = 0; slot < Self->MapInputs.size(); slot++) {
      if (not channel_input_active(Self, slot)) continue;
      const auto input = planned_named_input(Self, Self->MapInputs[slot].Name);
      if (not input) return ERR::InvalidState;
      if (input->Source IS VSF::NONE) continue;

      filter_surface_view raw;
      if (auto error = read_filter_input(Self, *input, raw, nullptr, normal); error != ERR::Okay) return error;
      if (not active_filter_step(Self)) return ERR::InvalidState;
      const auto earlier = std::span(sources).first(slot + 1);
      if (auto error = prepare_channel_source(Self, raw, sources[slot + 1], earlier); error != ERR::Okay) return error;
   }

   const auto &render = *Self->Filter->Render;
   const auto clip    = render.scratch_clip();
   if (not clip.valid()) return ERR::Okay;

   filter_surface_view target;
   float *samples = nullptr;
   if (extract or hdr) {
      if (auto error = get_filter_float_target(Self, step->Format, target, samples); error != ERR::Okay) return error;
   }

   // Match clip_to_subregion(): a rotated or skewed processing rectangle has corners outside the filter region, where
   // numerical inputs hold invalid samples.  Those pixels are cleared later and must not reach the gamut check.

   auto sub = filter_coverage_region(render, step->Subregion);
   if ((render.Transform.shx != 0) or (render.Transform.shy != 0)) sub.shrinking(render.FilterRegion);

   TClipRectangle<double> extent = { 0.0, 0.0, double(clip.right), double(clip.bottom) };
   if (not transform_filter_region(extent, render.Inverse)) return ERR::InvalidValue;
   const bool full = (sub.left <= extent.left) and (sub.top <= extent.top) and (sub.right >= extent.right) and
      (sub.bottom >= extent.bottom);

   const auto model         = Self->ColourModel;
   const auto channel       = size_t(Self->Channel);
   const auto gamut         = Self->GamutMode;
   const bool alpha_channel = Self->Channel IS CHC::ALPHA;
   const bool linear        = (model IS CHM::RGB) and (effect_colour_space(Self) IS VCS::LINEAR_RGB);
   const bool byte_replace  = replace and (alpha_channel or ((model IS CHM::RGB) and (not linear)));
   const bool alpha_bound   = sources[CHANNEL_ALPHA + 1].Raw != nullptr;
   const auto &decode       = (linear and (not base.View.NormalMap)) ?
      channel_colour::glSRGBDecode : channel_colour::glSRGBUnit;
   const auto offsets       = (extract or hdr) ? std::array<int, 4>{} : channel_offsets(*bitmap);
   const auto stride        = std::ptrdiff_t(target.Stride / sizeof(float));

   const std::array constants { Self->FirstValue, Self->SecondValue, Self->ThirdValue, Self->AlphaValue };
   const std::array channels { Self->FirstChannel, Self->SecondChannel, Self->ThirdChannel, Self->AlphaChannel };

   auto read = [&](size_t Slot, int X, int Y) {
      return sources[Slot + 1].scalar(X, Y, channels[Slot], constants[Slot]);
   };

   std::atomic<bool> failed = false;
   filter_rows(clip.width(), 0, clip.height(), [&](int StartY, int EndY) {
      for (int y = StartY; y < EndY; y++) {
         if ((gamut IS CGM::ERROR) and failed.load(std::memory_order_relaxed)) return;

         const int sy = render.VectorClip.top + y;
         auto frow = samples ? samples + std::ptrdiff_t(y) * stride : nullptr;
         auto brow = samples ? nullptr : bitmap->Data + std::ptrdiff_t(y) * bitmap->LineWidth;

         for (int x = clip.left; x < clip.right; x++) {
            if (not full) {
               double px, py;
               map_filter_pixel_centre(render.Inverse, x, y, px, py);
               if (not sub.hit_test(px, py)) continue;
            }

            const int sx = render.VectorClip.left + x;
            if (extract and (Self->Channel IS CHC::LUMINANCE)) {
               frow[x] = float(base.scalar(sx, sy, MCH::LUMINANCE, 0.0));
               continue;
            }

            if (hdr or (extract and (base.View.Format IS filter_surface_format::RGBA_F32))) {
               const auto p = base.Raw ? (const float *)base.sample(sx, sy) : nullptr;
               channel_colour::triplet rgb = {};
               if (p) rgb = { p[0], p[1], p[2] };
               if (extract) {
                  frow[x] = p ? (alpha_channel ? p[3] : float(hdr_components(model, rgb)[channel])) : 0.0f;
                  continue;
               }

               double alpha;
               if (replace and alpha_channel) alpha = read(CHANNEL_FIRST, sx, sy);
               else if (replace and (not alpha_bound)) alpha = p ? p[3] : 0.0;
               else alpha = read(CHANNEL_ALPHA, sx, sy);
               if (not channel_colour::unit_sample(alpha, gamut)) {
                  failed.store(true, std::memory_order_relaxed);
                  return;
               }

               if ((alpha > 0) and (not (replace and alpha_channel))) {
                  channel_colour::triplet components;
                  if (replace) {
                     components = hdr_components(model, rgb);
                     components[channel] = read(CHANNEL_FIRST, sx, sy);
                  }
                  else components = { read(CHANNEL_FIRST, sx, sy), read(CHANNEL_SECOND, sx, sy),
                     read(CHANNEL_THIRD, sx, sy) };

                  if (model IS CHM::RGB) {
                     rgb = components;
                     for (auto &value : rgb) {
                        if ((gamut IS CGM::ERROR) and (not std::isfinite(float(value)))) {
                           failed.store(true, std::memory_order_relaxed);
                           return;
                        }
                     }
                  }
                  else {
                     if (not channel_rgb(model, false, gamut, components, rgb)) {
                        failed.store(true, std::memory_order_relaxed);
                        return;
                     }
                     for (auto &value : rgb) value = channel_colour::srgb_to_linear(value);
                  }
               }
               write_hdr_pixel(frow + x * 4, float(rgb[0]), float(rgb[1]), float(rgb[2]), float(alpha));
               continue;
            }

            auto rgba = base.rgba(sx, sy);

            if (extract) {
               float sample = 0.0f;
               if (rgba[3]) {
                  if (alpha_channel) sample = float(rgba[3] / 255.0);
                  else if (normal) {
                     sample = std::max(-1.0f, float(rgba[channel] - NORMAL_MAP_CENTRE) / NORMAL_MAP_RANGE);
                  }
                  else if (model IS CHM::RGB) sample = float(decode[rgba[channel]]);
                  else sample = float(channel_components(model, false, rgba)[channel]);
               }
               frow[x] = (sample IS 0.0f) ? 0.0f : sample;
               continue;
            }

            // Resolve alpha first.  Invisible pixels never need a colour conversion or a gamut check.

            double alpha;
            if (replace and alpha_channel) alpha = read(CHANNEL_FIRST, sx, sy);
            else if (replace and (not alpha_bound)) alpha = rgba[3] / 255.0;
            else alpha = read(CHANNEL_ALPHA, sx, sy);

            if (not channel_colour::unit_sample(alpha, gamut)) {
               failed.store(true, std::memory_order_relaxed);
               return;
            }

            rgba[3] = channel_byte(alpha);
            if (not rgba[3]) rgba = {};
            else if (normal) {
               for (size_t i = 0; i < 3; i++) {
                  if (replace and (i != channel)) continue;
                  double value = read(replace ? size_t(CHANNEL_FIRST) : i, sx, sy);
                  if ((not channel_colour::finite_sample(value, gamut)) or
                      ((gamut IS CGM::ERROR) and (std::abs(value) > 1.0 + channel_colour::GAMUT_EPSILON))) {
                     failed.store(true, std::memory_order_relaxed);
                     return;
                  }
                  rgba[i] = encode_normal_channel(value);
               }
            }
            else if (byte_replace) {
               if (not alpha_channel) {
                  double value = read(CHANNEL_FIRST, sx, sy);
                  if (not channel_colour::unit_sample(value, gamut)) {
                     failed.store(true, std::memory_order_relaxed);
                     return;
                  }
                  rgba[channel] = channel_byte(value);
               }
            }
            else {
               channel_colour::triplet components, rgb;
               if (replace) {
                  components = channel_components(model, linear, rgba);
                  components[channel] = read(CHANNEL_FIRST, sx, sy);
               }
               else components = { read(CHANNEL_FIRST, sx, sy), read(CHANNEL_SECOND, sx, sy),
                  read(CHANNEL_THIRD, sx, sy) };

               if (not channel_rgb(model, linear, gamut, components, rgb)) {
                  failed.store(true, std::memory_order_relaxed);
                  return;
               }
               for (size_t i = 0; i < rgb.size(); i++) rgba[i] = channel_byte(rgb[i]);
            }

            const auto pixel = brow + std::ptrdiff_t(x) * 4;
            for (size_t i = 0; i < rgba.size(); i++) pixel[offsets[i]] = rgba[i];
         }
      }
   });

   if (failed.load(std::memory_order_relaxed)) {
      kt::Log log;
      log.warning("#%d: Channel sample is non-finite or outside the colour gamut.", Self->UID);
      return ERR::OutOfRange;
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Update the graph only when the operation changes the output format or set of active inputs.

template <class T>
static ERR update_channel(extChannelFX *Self, T &Field, T Value, bool GraphChanged = false)
{
   if (Field != Value) {
      Field = Value;
      if (GraphChanged and Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Alpha: Optional upstream effect supplying the output alpha.

Read when #Operation is `ASSEMBLE`, or `REPLACE` with a #Channel other than `ALPHA`, in which case it overrides the
alpha of @FilterEffect.Input.  A colour producer is read through #AlphaChannel.  Values are clamped to the range 0 to
1 or rejected according to #GamutMode.  Refer to #First for further details.

-FIELD-
AlphaChannel: Selects the channel that is read when #Alpha is a colour image.
Lookup: MCH

The default is `ALPHA`, so that the coverage of a shape can be used directly.  Refer to #FirstChannel for the other
values.

-FIELD-
AlphaType: Selects a standard source or `NONE` for #Alpha.
Lookup: VSF

Defaults to `NONE`.  `ALPHA` reads the coverage of the source graphic through #AlphaChannel.  Refer to #FirstType
for details.

-FIELD-
AlphaValue: The output alpha when #Operation is `ASSEMBLE` and #Alpha is unbound.

The value is in the range 0 to 1 and defaults to 1.  Non-finite values are rejected with `ERR::InvalidValue` and
values outside the range with `ERR::OutOfRange`.  `REPLACE` does not use this value: an unbound #Alpha retains the
alpha of @FilterEffect.Input.

-FIELD-
Channel: Selects the channel that is extracted or replaced.
Lookup: CHC

The channel is ordinal, so its meaning follows #ColourModel: `FIRST` is red, hue or L*, `SECOND` is green,
saturation or a*, and `THIRD` is blue, lightness, value or b*.  `ALPHA` is the straight alpha channel in the range 0
to 1 for every model.  The default is `FIRST`.  This field is ignored when #Operation is `ASSEMBLE`.

For `EXTRACT`, `LUMINANCE` returns linear Rec. 709 luminance regardless of #ColourModel.

When #Operation is `REPLACE` with `ALPHA`, the colour of @FilterEffect.Input is retained exactly and only its alpha
is replaced, and #Alpha is ignored.

*********************************************************************************************************************/

static ERR CHANNELFX_SET_Channel(extChannelFX *Self, CHC Value)
{
   if ((Value < CHC::FIRST) or (Value > CHC::LUMINANCE)) return ERR::OutOfRange;
   const bool graph_changed = (Self->Operation IS CHO::REPLACE) and
      ((Value IS CHC::ALPHA) != (Self->Channel IS CHC::ALPHA));
   return update_channel(Self, Self->Channel, Value, graph_changed);
}

/*********************************************************************************************************************

-FIELD-
ColourModel: Selects the colour model of the channels.
Lookup: CHM

The default is `RGB`.  Refer to the class description for the units of each model's channels.

*********************************************************************************************************************/

static ERR CHANNELFX_SET_ColourModel(extChannelFX *Self, CHM Value)
{
   if ((Value < CHM::RGB) or (Value > CHM::NORMAL)) return ERR::OutOfRange;
   const bool graph_changed = (Self->ColourModel IS CHM::NORMAL) != (Value IS CHM::NORMAL);
   return update_channel(Self, Self->ColourModel, Value, graph_changed);
}

/*********************************************************************************************************************

-FIELD-
First: Optional upstream effect supplying the first component, or the value of the replaced channel.

Setting a producer sets #FirstType to `REFERENCE`, and setting `NULL` sets it to `NONE` so that #FirstValue is used.
A `SCALAR_F32` producer is read in the native units of #ColourModel, and a colour producer through #FirstChannel.
Producers of floating-point vector fields are rejected with `ERR::NoSupport`.  Read when #Operation is `ASSEMBLE`
or `REPLACE`.

-FIELD-
FirstChannel: Selects the channel that is read when #First is a colour image.
Lookup: MCH

The default is `LUMINANCE`, the linear Rec. 709 luminance of the pixel.  `RED`, `GREEN`, `BLUE` and `ALPHA` read the
straight value of a channel.  All channels read in the range 0 to 1, and colour channels of transparent pixels read
as 0.

-FIELD-
FirstType: Selects a standard source or `NONE` for #First.
Lookup: VSF

Defaults to `NONE`, which uses #FirstValue.  `GRAPHIC`, `ALPHA`, `BKGD` and `BKGD_ALPHA` read a standard source
through #FirstChannel and clear #First.  `REFERENCE` requires #First to be bound before drawing if the operation
reads it.

-FIELD-
FirstValue: The value of the first component, or of the replaced channel, when #First is unbound.

The value is in the native units of #ColourModel and defaults to 0.  Any finite value is accepted, including hue
angles beyond 360 and values outside the gamut, which are handled by #GamutMode.  Non-finite values are rejected with
`ERR::InvalidValue`.  When #Operation is `REPLACE`, this value replaces #Channel for every pixel.

-FIELD-
GamutMode: Controls colours that lie outside the sRGB gamut.
Lookup: CGM

Applies when #Operation is `ASSEMBLE` or `REPLACE`.  The default is `CLIP`, which clamps out-of-range components to
the displayable sRGB gamut and replaces non-finite samples with 0.  `ERROR` fails drawing with `ERR::OutOfRange` at
the first visible pixel that is out of gamut or non-finite, which is useful for confirming that a pipeline stays
within range.  A tolerance of 1e-5 absorbs rounding, so values from `EXTRACT` are never rejected.

-FIELD-
Operation: Selects whether channels are extracted, assembled or replaced.
Lookup: CHO

The default is `EXTRACT`, which produces a `SCALAR_F32` field.  `ASSEMBLE` and `REPLACE` produce colour images.
Refer to the class description for the inputs that each operation reads.

*********************************************************************************************************************/

static ERR CHANNELFX_SET_Operation(extChannelFX *Self, CHO Value)
{
   if ((Value < CHO::EXTRACT) or (Value > CHO::REPLACE)) return ERR::OutOfRange;
   Self->Extension.Format = channel_output_format(Value);
   return update_channel(Self, Self->Operation, Value, true);
}

/*********************************************************************************************************************

-FIELD-
Second: Optional upstream effect supplying the second component.

Read only when #Operation is `ASSEMBLE`.  Refer to #First for details.

-FIELD-
SecondChannel: Selects the channel that is read when #Second is a colour image.
Lookup: MCH

The default is `LUMINANCE`.  Refer to #FirstChannel for details.

-FIELD-
SecondType: Selects a standard source or `NONE` for #Second.
Lookup: VSF

Defaults to `NONE`, which uses #SecondValue.  Refer to #FirstType for details.

-FIELD-
SecondValue: The value of the second component when #Second is unbound.

The value is in the native units of #ColourModel and defaults to 0.  Refer to #FirstValue for details.

-FIELD-
Third: Optional upstream effect supplying the third component.

Read only when #Operation is `ASSEMBLE`.  Refer to #First for details.

-FIELD-
ThirdChannel: Selects the channel that is read when #Third is a colour image.
Lookup: MCH

The default is `LUMINANCE`.  Refer to #FirstChannel for details.

-FIELD-
ThirdType: Selects a standard source or `NONE` for #Third.
Lookup: VSF

Defaults to `NONE`, which uses #ThirdValue.  Refer to #FirstType for details.

-FIELD-
ThirdValue: The value of the third component when #Third is unbound.

The value is in the native units of #ColourModel and defaults to 0.  Refer to #FirstValue for details.

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feChannel`, with unprefixed attributes named after the fields.  Fields at their default values
are omitted, and the channel is always written with its ordinal name (`first`, `second`, `third` or `alpha`).  Use
@VectorFilter.EffectXML to include the `in` reference and the bindings of the component inputs that the operation
reads.

-END-

*********************************************************************************************************************/

template <auto Field, auto Min, auto Max, class T>
static ERR CHANNELFX_SET_Lookup(extChannelFX *Self, T Value)
{
   if ((Value < Min) or (Value > Max)) return ERR::OutOfRange;
   return update_channel(Self, Self->*Field, Value);
}

//********************************************************************************************************************

template <channel_slot Slot>
static ERR CHANNELFX_GET_Reference(extChannelFX *Self, objFilterEffect **Value)
{
   *Value = Self->MapInputs[Slot].Reference;
   return ERR::Okay;
}

template <channel_slot Slot>
static ERR CHANNELFX_SET_Reference(extChannelFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, Self->MapInputs[Slot].Name, Value ? VSF::REFERENCE : VSF::NONE, Value);
}

//********************************************************************************************************************

template <channel_slot Slot>
static ERR CHANNELFX_GET_SourceType(extChannelFX *Self, VSF &Value)
{
   Value = Self->MapInputs[Slot].Source;
   return ERR::Okay;
}

template <channel_slot Slot>
static ERR CHANNELFX_SET_SourceType(extChannelFX *Self, VSF Value)
{
   auto &input = Self->MapInputs[Slot];
   if (Value IS VSF::REFERENCE) return update_channel(Self, input.Source, Value, true);
   if ((Value < VSF::NONE) or (Value > VSF::PREVIOUS)) return ERR::OutOfRange;
   return set_named_filter_input(Self, input.Name, Value);
}

//********************************************************************************************************************

template <double extChannelFX::*Field>
static ERR CHANNELFX_SET_Value(extChannelFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if constexpr (Field IS &extChannelFX::AlphaValue) {
      if ((Value < 0.0) or (Value > 1.0)) return ERR::OutOfRange;
   }
   return update_channel(Self, Self->*Field, Value);
}

//********************************************************************************************************************
// Describe the primitive.  The graph serialiser binds active inputs and assigns result names.

ERR channel_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extChannelFX &)Base;
   Element.Name = "xvg:feChannel";

   static constexpr std::string_view models[] = { "rgb", "hsl", "hsv", "lab", "hsy", "normal" };
   static constexpr std::string_view components[] = { "first", "second", "third", "alpha", "luminance" };

   if (Effect.Operation IS CHO::ASSEMBLE) Element.attribute("operation", "assemble");
   else if (Effect.Operation IS CHO::REPLACE) Element.attribute("operation", "replace");

   if (Effect.ColourModel != CHM::RGB) Element.attribute("colourModel", models[int(Effect.ColourModel)]);

   if ((Effect.Operation != CHO::ASSEMBLE) and (Effect.Channel != CHC::FIRST)) {
      Element.attribute("channel", components[int(Effect.Channel)]);
   }

   if (Effect.FirstValue != 0.0)  Element.attribute("firstValue", Effect.FirstValue);
   if (Effect.SecondValue != 0.0) Element.attribute("secondValue", Effect.SecondValue);
   if (Effect.ThirdValue != 0.0)  Element.attribute("thirdValue", Effect.ThirdValue);
   if (Effect.AlphaValue != 1.0)  Element.attribute("alphaValue", Effect.AlphaValue);
   write_filter_xml_channel(Element, "firstChannel", Effect.FirstChannel, MCH::LUMINANCE);
   write_filter_xml_channel(Element, "secondChannel", Effect.SecondChannel, MCH::LUMINANCE);
   write_filter_xml_channel(Element, "thirdChannel", Effect.ThirdChannel, MCH::LUMINANCE);
   write_filter_xml_channel(Element, "alphaChannel", Effect.AlphaChannel, MCH::ALPHA);
   if (Effect.GamutMode IS CGM::ERROR)         Element.attribute("gamutMode", "error");
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_channel_def.c"

static const FieldArray clChannelFXFields[] = {
   { "FirstValue",    FDF_DOUBLE|FDF_RW, nullptr, CHANNELFX_SET_Value<&extChannelFX::FirstValue> },
   { "SecondValue",   FDF_DOUBLE|FDF_RW, nullptr, CHANNELFX_SET_Value<&extChannelFX::SecondValue> },
   { "ThirdValue",    FDF_DOUBLE|FDF_RW, nullptr, CHANNELFX_SET_Value<&extChannelFX::ThirdValue> },
   { "AlphaValue",    FDF_DOUBLE|FDF_RW, nullptr, CHANNELFX_SET_Value<&extChannelFX::AlphaValue> },
   { "Operation",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CHANNELFX_SET_Operation, &clChannelFXCHO },
   { "ColourModel",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CHANNELFX_SET_ColourModel, &clChannelFXCHM },
   { "Channel",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CHANNELFX_SET_Channel, &clChannelFXCHC },
   { "GamutMode",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CHANNELFX_SET_Lookup<&extChannelFX::GamutMode, CGM::CLIP, CGM::ERROR, CGM>, &clChannelFXCGM },
   { "FirstChannel",  FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CHANNELFX_SET_Lookup<&extChannelFX::FirstChannel, MCH::RED, MCH::LUMINANCE, MCH>, &clChannelFXMCH },
   { "SecondChannel", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CHANNELFX_SET_Lookup<&extChannelFX::SecondChannel, MCH::RED, MCH::LUMINANCE, MCH>, &clChannelFXMCH },
   { "ThirdChannel",  FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CHANNELFX_SET_Lookup<&extChannelFX::ThirdChannel, MCH::RED, MCH::LUMINANCE, MCH>, &clChannelFXMCH },
   { "AlphaChannel",  FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CHANNELFX_SET_Lookup<&extChannelFX::AlphaChannel, MCH::RED, MCH::LUMINANCE, MCH>, &clChannelFXMCH },
   // Virtual fields
   { "First",         FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE,         CHANNELFX_GET_Reference<CHANNEL_FIRST>, CHANNELFX_SET_Reference<CHANNEL_FIRST>, CLASSID::FILTEREFFECT },
   { "FirstType",     FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, CHANNELFX_GET_SourceType<CHANNEL_FIRST>, CHANNELFX_SET_SourceType<CHANNEL_FIRST>, &clChannelFXVSF },
   { "Second",        FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE,         CHANNELFX_GET_Reference<CHANNEL_SECOND>, CHANNELFX_SET_Reference<CHANNEL_SECOND>, CLASSID::FILTEREFFECT },
   { "SecondType",    FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, CHANNELFX_GET_SourceType<CHANNEL_SECOND>, CHANNELFX_SET_SourceType<CHANNEL_SECOND>, &clChannelFXVSF },
   { "Third",         FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE,         CHANNELFX_GET_Reference<CHANNEL_THIRD>, CHANNELFX_SET_Reference<CHANNEL_THIRD>, CLASSID::FILTEREFFECT },
   { "ThirdType",     FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, CHANNELFX_GET_SourceType<CHANNEL_THIRD>, CHANNELFX_SET_SourceType<CHANNEL_THIRD>, &clChannelFXVSF },
   { "Alpha",         FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE,         CHANNELFX_GET_Reference<CHANNEL_ALPHA>, CHANNELFX_SET_Reference<CHANNEL_ALPHA>, CLASSID::FILTEREFFECT },
   { "AlphaType",     FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, CHANNELFX_GET_SourceType<CHANNEL_ALPHA>, CHANNELFX_SET_SourceType<CHANNEL_ALPHA>, &clChannelFXVSF },
   { "XMLDef",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_channelfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::CHANNELFX),
      fl::Name("ChannelFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clChannelFXActions),
      fl::Fields(clChannelFXFields),
      fl::Size(sizeof(extChannelFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_channelfx(const extFilterEffect *Effect)
{
   const auto channel = (const extChannelFX *)Effect;
   const bool normal = channel->ColourModel IS CHM::NORMAL;
   const bool pack = normal and (channel->Operation != CHO::EXTRACT);
   return {
      .Inputs = (channel->Operation IS CHO::ASSEMBLE) ? filter_inputs::GENERATOR : filter_inputs::SINGLE,
      .Format = channel_output_format(channel->Operation),
      .SupportsHDR = not normal,
      .ExplicitColourFormat = pack,
      .PrimaryNormalMap = normal and (channel->Operation != CHO::ASSEMBLE),
      .NormalMap = pack
   };
}

#ifdef UNIT_TESTS
#include "unit_filter_scene.h"
#include "../tests/unit_filter_channel.cpp"
#endif
