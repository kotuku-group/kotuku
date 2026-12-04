/*********************************************************************************************************************

-CLASS-
MotionBlurFX: Blurs the input along a direction, for streaks, brushed finishes and motion trails.

MotionBlurFX spreads each pixel of @FilterEffect.Input along a line of #Length at #Angle.  A #Spread above zero also
blurs across that line, from a narrow streak up to equal support lengths on both axes.  Typical uses include:

<list type="bullet">
<li>Brushed metal, fibres and grain, by stretching noise along one direction.</li>
<li>Rain, streaks and speed lines, by blurring dots or shapes at an angle.</li>
<li>Motion trails behind moving graphics.</li>
<li>Smoothing a floating-point height field along one direction before it is shaded by @LightingFX.</li>
</list>

#Kernel selects the weighting along each axis.  The default `GAUSSIAN` profile fades towards the ends of the support,
while `BOX` weights every sample equally and gives hard-ended streaks.  Both profiles are symmetric, so an #Angle of
`A` and one of `A + 180` give the same result.  With a #Spread of 1, `GAUSSIAN` softens equally in all directions,
while `BOX` averages an oriented square of side #Length.

The blur follows the client's transform.  #Length and #Angle are defined in the client's coordinate system, so the
blur rotates, scales and skews with the client.

The output has the same format as the input.  Colour images are blurred with premultiplied alpha in the filter's
colour space, so that transparent areas do not darken the edges of shapes.  An input that is a normal map is blurred
as ordinary colour, and the result is no longer treated as a normal map.  To blur surface relief, blur the height
field before normals are derived from it.

Floating-point scalar and vector inputs are blurred per component at full precision.  Non-finite samples are left out
of the average and the remaining weights are renormalised.  A vector sample with either component non-finite is left
out as a whole, and a pixel whose taps hold no valid samples is invalid in the output.

Samples beyond the input's region are addressed by #EdgeMode.  When the client is rotated or skewed, samples beyond
the input's transformed boundary are addressed against that boundary.

Drawing fails with `ERR::OutOfRange` if half of the support length exceeds 512 device pixels on either axis, or if
the blur would read more than 1 Gi samples.  Axis-aligned `BOX` blurs cost the same at any length.

SVG documents can use the effect with the `xvg:feMotionBlur` element.

-END-

*********************************************************************************************************************/

#include <memory>
#include <optional>
#include "../motion_blur.h"

static constexpr size_t MOTION_BLUR_MAX_WORK = 1024u * 1024u * 1024u;
static constexpr double MOTION_BLUR_DEFAULT_LENGTH = 0.05;

class extMotionBlurFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::MOTIONBLURFX;
   static constexpr CSTRING CLASS_NAME = "MotionBlurFX";
   using create = kt::Create<extMotionBlurFX>;

   // Exported fields follow the field table, with eight-byte fields before four-byte fields.
   Unit Length = Unit(MOTION_BLUR_DEFAULT_LENGTH, FD_SCALED);
   double Angle = 0;
   double Spread = 0;
   MBK Kernel = MBK::GAUSSIAN;
   FEM EdgeMode = FEM::TRANSPARENT;

   extMotionBlurFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::PREVIOUS;
   }

   filter_sampling sampling() const;
};

//********************************************************************************************************************
// The major (U) and minor (V) half-support vectors in device pixels.  A pass is active if its half-length is at
// least MOTION_BLUR_IDENTITY_RADIUS.

struct motion_blur_axes {
   double UX = 0, UY = 0, VX = 0, VY = 0;
   double R1 = 0, R2 = 0;

   bool major() const { return R1 >= MOTION_BLUR_IDENTITY_RADIUS; }
   bool minor() const { return R2 >= MOTION_BLUR_IDENTITY_RADIUS; }
   bool identity() const { return (not major()) and (not minor()); }
};

//********************************************************************************************************************
// Percentages refer to the normalised diagonal of the filter region.  Bounding box units refer to the normalised
// diagonal of the client bounds, so that the blur direction is not skewed by the client's aspect ratio.  The user
// space vectors are mapped through the linear part of the client transform.

static ERR resolve_motion_blur_axes(const extMotionBlurFX &Effect, const filter_render_context &Render,
   motion_blur_axes &Axes)
{
   Axes = {};
   double length;
   if (Effect.Length.scaled()) {
      length = Effect.Length.Value *
         filter_render_context::normalised_diagonal(Render.FilterRegion.width(), Render.FilterRegion.height());
   }
   else if (Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) {
      const double width = Render.ClientBounds.width(), height = Render.ClientBounds.height();
      if ((width <= 0) or (height <= 0)) return ERR::NothingDone;
      length = Effect.Length.Value * filter_render_context::normalised_diagonal(width, height);
   }
   else length = Effect.Length.Value;

   const auto [c, s] = filter_direction(Effect.Angle);
   const double major = 0.5 * length, minor = major * Effect.Spread;
   const double ux = major * c, uy = major * s, vx = -minor * s, vy = minor * c;

   const auto &m = Render.ToScene;
   Axes.UX = m.sx * ux + m.shx * uy;
   Axes.UY = m.shy * ux + m.sy * uy;
   Axes.VX = m.sx * vx + m.shx * vy;
   Axes.VY = m.shy * vx + m.sy * vy;
   Axes.R1 = std::hypot(Axes.UX, Axes.UY);
   Axes.R2 = std::hypot(Axes.VX, Axes.VY);

   if ((not std::isfinite(Axes.R1)) or (not std::isfinite(Axes.R2)) or
       (Axes.R1 > MOTION_BLUR_MAX_RADIUS) or (Axes.R2 > MOTION_BLUR_MAX_RADIUS)) return ERR::OutOfRange;
   return ERR::Okay;
}

//********************************************************************************************************************
// Wrapping requires the far edge of the producer, even when the primitive only reads its centre taps.  The reach
// covers the bilinear corners of the outermost taps of both passes.

filter_sampling extMotionBlurFX::sampling() const
{
   constexpr double invalid = std::numeric_limits<double>::quiet_NaN();
   if ((not Filter) or (not Filter->Render)) {
      return { filter_access::BOUNDED, invalid, invalid, false, ERR::InvalidState };
   }

   motion_blur_axes axes;
   if (auto error = resolve_motion_blur_axes(*this, *Filter->Render, axes); error != ERR::Okay) {
      if (error IS ERR::NothingDone) return {};
      return { filter_access::BOUNDED, invalid, invalid, false, error };
   }

   if ((EdgeMode IS FEM::REPEAT) or (EdgeMode IS FEM::MIRROR)) {
      return { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED, filter_sampling::UNBOUNDED, true };
   }
   if (axes.identity()) return {};

   double x = 0, y = 0;
   if (axes.major()) {
      x += std::ceil(std::abs(axes.UX)) + 1.0;
      y += std::ceil(std::abs(axes.UY)) + 1.0;
   }
   if (axes.minor()) {
      x += std::ceil(std::abs(axes.VX)) + 1.0;
      y += std::ceil(std::abs(axes.VY)) + 1.0;
   }
   return { filter_access::BOUNDED, x, y };
}

//********************************************************************************************************************
// The input's region and, for rotated or skewed clients, the resolver that addresses taps against the producer's
// transformed boundary.  All surfaces of a draw share the local coordinates of the filter bitmap.

struct motion_blur_input {
   motion_blur::rect Region;
   std::optional<filter_tap_resolver> Resolver;

   template<class Channel, size_t N>
   motion_blur::source<Channel, N> source(const filter_surface_view &View, FEM Edge) const {
      return { (const Channel *)View.Data, std::ptrdiff_t(View.Stride / int(sizeof(Channel))), 0, 0, Region, Edge,
         Resolver ? &*Resolver : nullptr };
   }

   bool covers(const motion_blur::rect &Output) const {
      return (not Resolver) and Region.hit_test(Output.left, Output.top) and
         Region.hit_test(Output.right - 1, Output.bottom - 1);
   }
};

//********************************************************************************************************************
// Returns the number of sample reads that a pass makes per output pixel.  Axis-aligned box passes use a running sum.

static size_t motion_blur_taps(const motion_blur::kernel &Kernel, bool Resolved)
{
   if ((Kernel.Profile IS MBK::BOX) and (Kernel.Radius >= 1.0) and (not Resolved) and
       (Kernel.Horizontal or Kernel.Vertical)) return 4;

   size_t taps = 1;
   for (int i = 0; i < Kernel.Count; ++i) taps += size_t(Kernel.Pairs[i].Plus.Count + Kernel.Pairs[i].Minus.Count);
   return taps;
}

//********************************************************************************************************************
// Runs Function over independent bands of Area.  Vertical running sums are split into column bands, so that each
// band primes its window once per column rather than once per row band.

template<class Draw>
static void motion_blur_bands(const motion_blur::rect &Area, bool Columns, size_t Cost, Draw Function)
{
   if ((Area.left >= Area.right) or (Area.top >= Area.bottom)) return;
   const int span = Columns ? Area.width() : Area.height();
   const int length = Columns ? Area.height() : Area.width();
   const int workers = filter_row_workers(length, span, std::max(Cost, size_t(1)));
   if (workers < 2) {
      Function(Area);
      return;
   }

   BS::thread_pool pool(workers);
   for (int i = 0; i < workers; ++i) {
      const int start = int(int64_t(span) * i / workers), end = int(int64_t(span) * (i + 1) / workers);
      motion_blur::rect band = Columns ?
         motion_blur::rect { Area.left + start, Area.top, Area.left + end, Area.bottom } :
         motion_blur::rect { Area.left, Area.top + start, Area.right, Area.top + end };
      pool.detach_task([&, band]() { Function(band); });
   }
   pool.wait();
}

//********************************************************************************************************************
// Evaluates one directional pass over Output, writing through Store in parallel bands.

template<bool PreserveWeight = false, class Channel, size_t N, class Store>
static void run_motion_blur_pass(const motion_blur::source<Channel, N> &Source, const motion_blur::kernel &Kernel,
   const motion_blur::rect &Output, Store Write)
{
   const bool columns = (Kernel.Profile IS MBK::BOX) and Kernel.Vertical and (Kernel.Radius >= 1.0) and
      (not Source.Resolver);
   motion_blur_bands(Output, columns, motion_blur_taps(Kernel, Source.Resolver),
      [&](const motion_blur::rect &Band) { motion_blur::pass<PreserveWeight>(Source, Kernel, Band, Write); });
}

//********************************************************************************************************************
// The intermediate buffer covers every pixel the second pass can read, so only the first pass applies the edge mode.
// Numerical intermediates also keep the weight of their valid samples for the second pass.

template<class Channel, size_t N, class Store>
static ERR draw_motion_blur(extMotionBlurFX *Self, const motion_blur::source<Channel, N> &Source,
   const motion_blur::kernel &First, const motion_blur::kernel *Second, const motion_blur::rect &Output, Store Write)
{
   if (not Second) {
      run_motion_blur_pass(Source, First, Output, Write);
      return ERR::Okay;
   }

   motion_blur::rect apron;
   if (not motion_blur::pass1_rect(Output, *Second, apron)) return ERR::OutOfRange;

   constexpr bool preserve_weight = std::is_floating_point_v<Channel>;
   using intermediate_channel = std::conditional_t<preserve_weight, motion_blur::weighted_pixel<N>, float>;
   using intermediate_source = motion_blur::source<intermediate_channel, N>;
   constexpr size_t elements_per_pixel = intermediate_source::PIXEL_ELEMENTS;
   intermediate_channel *buffer;
   const size_t width = size_t(apron.width());
   if (auto error = get_filter_scratch(Self, width * size_t(apron.height()) * elements_per_pixel, buffer);
       error != ERR::Okay) {
      return error;
   }

   run_motion_blur_pass<preserve_weight>(Source, First, apron, [&](int X, int Y, const auto &Pixel) {
      const size_t offset = size_t(Y - apron.top) * width + size_t(X - apron.left);
      if constexpr (preserve_weight) buffer[offset] = Pixel;
      else std::copy(Pixel.begin(), Pixel.end(), buffer + offset * elements_per_pixel);
   });

   const intermediate_source intermediate {
      buffer, std::ptrdiff_t(width * elements_per_pixel), apron.left, apron.top, apron, FEM::TRANSPARENT
   };
   run_motion_blur_pass(intermediate, *Second, Output, Write);
   return ERR::Okay;
}

//********************************************************************************************************************
// Copies the input through the edge mode at zero length.  Colour is copied as straight sRGB, so an input that is
// already in that form is reproduced exactly.

static ERR copy_motion_blur_colour(extMotionBlurFX *Self, const filter_surface_view &Raw,
   const motion_blur_input &Input, const motion_blur::rect &Output)
{
   filter_surface_view source;
   if (auto error = working_input(Self, Raw, CS::SRGB, filter_alpha::STRAIGHT, source); error != ERR::Okay) {
      return error;
   }
   if ((not source.Bitmap) or (not active_filter_step(Self))) return ERR::InvalidState;

   auto target = Self->Target;
   const auto &in = *source.Bitmap->ColourFormat, &out = *target->ColourFormat;
   const std::array<int, 4> input { in.RedPos >> 3, in.GreenPos >> 3, in.BluePos >> 3, in.AlphaPos >> 3 };
   const std::array<int, 4> output { out.RedPos >> 3, out.GreenPos >> 3, out.BluePos >> 3, out.AlphaPos >> 3 };
   const bool copy_rows = Input.covers(Output) and (input IS output);
   const auto src = Input.source<uint8_t, 4>(source, Self->EdgeMode);

   filter_rows(Output.width(), Output.top, Output.bottom, [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         auto dest = target->Data + std::ptrdiff_t(y) * target->LineWidth + std::ptrdiff_t(Output.left) * 4;
         if (copy_rows) {
            std::memcpy(dest, src.pixel(Output.left, y), size_t(Output.width()) * 4);
            for (int x = Output.left; x < Output.right; ++x, dest += 4) {
               if (not dest[output[3]]) std::memset(dest, 0, 4);
            }
            continue;
         }
         for (int x = Output.left; x < Output.right; ++x, dest += 4) {
            const auto pixel = src.address(x, y);
            if (pixel and pixel[input[3]]) {
               for (int c = 0; c < 4; ++c) dest[output[c]] = pixel[input[c]];
            }
            else std::memset(dest, 0, 4);
         }
      }
   });
   return ERR::Okay;
}

//********************************************************************************************************************
// Blurs premultiplied colour in the working colour space and writes straight alpha.  Linear results are converted to
// sRGB, as for BlurFX.

static ERR draw_motion_blur_colour(extMotionBlurFX *Self, const filter_surface_view &Raw,
   const motion_blur_input &Input, const motion_blur::kernel &First, const motion_blur::kernel *Second,
   const motion_blur::rect &Output)
{
   const bool linear = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   filter_surface_view source;
   if (auto error = premultiplied_input(Self, Raw, linear ? CS::LINEAR_RGB : CS::SRGB, source); error != ERR::Okay) {
      return error;
   }
   if ((not source.Bitmap) or (not active_filter_step(Self))) return ERR::InvalidState;

   auto target = Self->Target;
   const auto &in = *source.Bitmap->ColourFormat, &out = *target->ColourFormat;
   const std::array<int, 4> input { in.RedPos >> 3, in.GreenPos >> 3, in.BluePos >> 3, in.AlphaPos >> 3 };
   const std::array<int, 4> output { out.RedPos >> 3, out.GreenPos >> 3, out.BluePos >> 3, out.AlphaPos >> 3 };

   auto write = [&](int X, int Y, const std::array<float, 4> &Pixel) {
      auto dest = target->Data + std::ptrdiff_t(Y) * target->LineWidth + std::ptrdiff_t(X) * 4;
      const float alpha = Pixel[input[3]];
      const auto a = uint8_t(std::clamp(alpha + 0.5f, 0.0f, 255.0f));
      if (not a) {
         std::memset(dest, 0, 4);
         return;
      }
      const float scale = 255.0f / alpha;
      for (int c = 0; c < 3; ++c) {
         dest[output[c]] = uint8_t(std::clamp(Pixel[input[c]] * scale + 0.5f, 0.0f, 255.0f));
      }
      dest[output[3]] = a;
   };

   const auto src = Input.source<uint8_t, 4>(source, Self->EdgeMode);
   if (auto error = draw_motion_blur(Self, src, First, Second, Output, write); error != ERR::Okay) return error;

   if (linear) {
      target->ColourSpace = CS::LINEAR_RGB;
      return target->convertToRGB();
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Numerical surfaces keep their format.  The identity is a pass with only a centre tap, which canonicalises negative
// zero and non-finite samples.

template<size_t N>
static ERR draw_motion_blur_numeric(extMotionBlurFX *Self, const filter_surface_view &Raw,
   const motion_blur_input &Input, const motion_blur::kernel &First, const motion_blur::kernel *Second,
   const motion_blur::rect &Output, const filter_surface_view &Target, float *Dest)
{
   const auto stride = std::ptrdiff_t(Target.Stride / int(sizeof(float)));
   auto write = [&](int X, int Y, const std::array<float, N> &Pixel) {
      std::copy(Pixel.begin(), Pixel.end(), Dest + std::ptrdiff_t(Y) * stride + std::ptrdiff_t(X) * N);
   };
   return draw_motion_blur(Self, Input.source<float, N>(Raw, Self->EdgeMode), First, Second, Output, write);
}

/*********************************************************************************************************************
-ACTION-
Draw: Render the directional blur of the input to the effect's result.
-END-
*********************************************************************************************************************/

static ERR MOTIONBLURFX_Draw(extMotionBlurFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;

   motion_blur_axes axes;
   if (auto error = resolve_motion_blur_axes(*Self, render, axes); error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
   }

   filter_surface_view raw;
   if (auto error = get_source_view(Self, raw, filter_input_role::INPUT); error != ERR::Okay) return error;
   if (raw.Format != step->Format) return ERR::InvalidState;
   if ((raw.OriginX != render.VectorClip.left) or (raw.OriginY != render.VectorClip.top)) return ERR::InvalidState;

   const bool colour = raw.Format IS filter_surface_format::RGBA8;
   filter_surface_view target;
   float *dest = nullptr;
   motion_blur::rect clip;
   if (colour) {
      const auto bitmap = Self->Target;
      if ((not bitmap) or (bitmap->BytesPerPixel != 4)) return ERR::InvalidState;
      if ((not raw.Bitmap) or (raw.Bitmap->BytesPerPixel != 4)) return ERR::NoSupport;
      clip = { bitmap->Clip.Left, bitmap->Clip.Top, bitmap->Clip.Right, bitmap->Clip.Bottom };
   }
   else {
      if (auto error = get_numeric_target(Self, target, dest); error != ERR::Okay) return error;
      if ((target.OriginX != raw.OriginX) or (target.OriginY != raw.OriginY)) return ERR::InvalidState;
      clip = target.Valid;
   }

   const auto output = filter_producer_region(render.Transform, step->Subregion, clip);
   if (not output.valid()) return ERR::Okay;

   // Build the active passes.  The first is the major axis unless a singular transform collapses it.

   auto kernels = std::make_unique<std::array<motion_blur::kernel, 2>>();
   auto &first = (*kernels)[0], &second = (*kernels)[1];
   const motion_blur::kernel *second_pass = nullptr;
   if (axes.major()) {
      if (not motion_blur::build_kernel(first, Self->Kernel, axes.UX, axes.UY)) return ERR::OutOfRange;
      if (axes.minor()) {
         if (not motion_blur::build_kernel(second, Self->Kernel, axes.VX, axes.VY)) return ERR::OutOfRange;
         second_pass = &second;
      }
   }
   else if (not motion_blur::build_kernel(first, Self->Kernel, axes.VX, axes.VY)) return ERR::OutOfRange;

   const auto producer = step->Inputs.front().Producer;
   motion_blur_input input { filter_input_region(Self, raw, producer, FEM::CLAMP), {} };
   if (input.Region.valid() and filter_resolves_taps(render.Transform, FEM::CLAMP)) {
      auto domain = producer ? producer->Subregion : render.FilterRegion;
      domain.shrinking(render.FilterRegion);
      if (domain.valid()) {
         input.Resolver = filter_region_resolver(render.Transform, domain, render.VectorClip.left - raw.OriginX,
            render.VectorClip.top - raw.OriginY, Self->EdgeMode);
      }
      else input.Region = {};
   }

   // Bound the work before any storage is allocated.  The first pass of a two-pass blur covers the apron.

   const bool resolved = input.Resolver.has_value();
   motion_blur::rect apron = output;
   if (second_pass and (not motion_blur::pass1_rect(output, *second_pass, apron))) return ERR::OutOfRange;
   const auto area = [](const motion_blur::rect &Rect) { return size_t(Rect.width()) * size_t(Rect.height()); };
   const double work = double(area(apron)) * double(motion_blur_taps(first, resolved)) +
      (second_pass ? double(area(output)) * double(motion_blur_taps(*second_pass, false)) : 0.0);
   if (work > double(MOTION_BLUR_MAX_WORK)) {
      kt::Log("MotionBlurFX").warning("The directional blur exceeds the work budget.");
      return ERR::OutOfRange;
   }

   if (colour) {
      if (axes.identity()) return copy_motion_blur_colour(Self, raw, input, output);
      return draw_motion_blur_colour(Self, raw, input, first, second_pass, output);
   }

   if (raw.Format IS filter_surface_format::SCALAR_F32) {
      return draw_motion_blur_numeric<1>(Self, raw, input, first, second_pass, output, target, dest);
   }
   if (raw.Format IS filter_surface_format::VECTOR_F32) {
      return draw_motion_blur_numeric<2>(Self, raw, input, first, second_pass, output, target, dest);
   }
   return ERR::NoSupport;
}

/*********************************************************************************************************************

-FIELD-
Angle: The direction of the blur in degrees.

The angle is measured clockwise from the positive X axis of the client's coordinate system, with Y increasing
downwards.  The default of 0 blurs horizontally and 90 blurs vertically.  As the blur is symmetric, `A` and `A + 180`
give the same result.  Non-finite values are rejected with `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR MOTIONBLURFX_SET_Angle(extMotionBlurFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_effect(Self, Self->Angle, Value);
}

/*********************************************************************************************************************

-FIELD-
EdgeMode: Controls samples that lie beyond the input's region.
Lookup: FEM

The region is the primitive subregion of @FilterEffect.Input, or the filter region for a standard source.  The
default is `TRANSPARENT`, which reads transparent black, or 0 for floating-point inputs, so that the input fades out
across its boundary.  `CLAMP` extends the edge of the input, which keeps streaks at full strength up to the
boundary.  `REPEAT` and `MIRROR` tile the input, which requires the input's whole region to be processed.

*********************************************************************************************************************/

static ERR MOTIONBLURFX_SET_EdgeMode(extMotionBlurFX *Self, FEM Value)
{
   if ((Value < FEM::TRANSPARENT) or (Value > FEM::MIRROR)) return ERR::OutOfRange;
   return update_effect(Self, Self->EdgeMode, Value);
}

/*********************************************************************************************************************

-FIELD-
Kernel: Selects the weighting profile of the blur.
Lookup: MBK

The default is `GAUSSIAN`, a Gaussian profile with a standard deviation of one sixth of the support length, cut off
at the ends of the support.  Streaks fade smoothly towards their ends, and at a #Spread of 1 the blur is round.

`BOX` weights every sample over the support equally, giving streaks with hard ends.  At a #Spread of 1 it averages an
oriented square, not a disc.  Axis-aligned `BOX` blurs cost the same at any #Length.

*********************************************************************************************************************/

static ERR MOTIONBLURFX_SET_Kernel(extMotionBlurFX *Self, MBK Value)
{
   if ((Value < MBK::GAUSSIAN) or (Value > MBK::BOX)) return ERR::OutOfRange;
   return update_effect(Self, Self->Kernel, Value);
}

/*********************************************************************************************************************

-FIELD-
Length: The full length of the blur along its direction.

The length spans the whole support, so each pixel is spread over half the length either side of it.  The value is
expressed in @VectorFilter.PrimitiveUnits.  In bounding box units it is a fraction of the normalised diagonal of the
client's bounding box.  A percentage refers to the normalised diagonal of the filter region.  The default is `5%`.

A length of zero copies the input unchanged.  Negative values are rejected with `ERR::OutOfRange`, and non-finite
or undefined values with `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR MOTIONBLURFX_SET_Length(extMotionBlurFX *Self, Unit &Value)
{
   if ((not Value.defined()) or (not std::isfinite(Value.Value))) return ERR::InvalidValue;
   if (Value.Value < 0) return ERR::OutOfRange;

   auto &field = Self->Length;
   if ((field.Value != Value.Value) or (field.scaled() != Value.scaled())) {
      field = Unit(Value.Value, Value.scaled() ? FD_SCALED : 0);
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Spread: The length of the blur across its direction, relative to #Length.

The default of 0 blurs along a line.  Values up to 1 also blur across the line, with a support length of
`Spread * Length`.  A value of 1 gives equal support lengths in both directions.  Non-finite values are rejected
with `ERR::InvalidValue` and values outside the range 0 to 1 with `ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR MOTIONBLURFX_SET_Spread(extMotionBlurFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if ((Value < 0) or (Value > 1)) return ERR::OutOfRange;
   return update_effect(Self, Self->Spread, Value);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feMotionBlur`, with unprefixed attributes named after the fields.  Fields at their default values
are omitted.  Use @VectorFilter.EffectXML to include the `in` reference.

-END-

*********************************************************************************************************************/

ERR motionblur_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extMotionBlurFX &)Base;

   Element.Name = "xvg:feMotionBlur";
   if ((not Effect.Length.scaled()) or (Effect.Length.Value != MOTION_BLUR_DEFAULT_LENGTH)) {
      write_filter_xml_unit(Element, "length", Effect.Length);
   }
   if (Effect.Angle != 0) Element.attribute("angle", Effect.Angle);
   if (Effect.Spread != 0) Element.attribute("spread", Effect.Spread);
   if (Effect.Kernel IS MBK::BOX) Element.attribute("kernel", "box");
   if (Effect.EdgeMode != FEM::TRANSPARENT) Element.attribute("edgeMode", filter_xml_edge_name(Effect.EdgeMode));
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_motionblur_def.c"

static const FieldArray clMotionBlurFXFields[] = {
   { "Length",   FDF_UNIT|FDF_RW, nullptr, MOTIONBLURFX_SET_Length },
   { "Angle",    FDF_DOUBLE|FDF_RW, nullptr, MOTIONBLURFX_SET_Angle },
   { "Spread",   FDF_DOUBLE|FDF_RW, nullptr, MOTIONBLURFX_SET_Spread },
   { "Kernel",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, MOTIONBLURFX_SET_Kernel, &clMotionBlurFXMBK },
   { "EdgeMode", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, MOTIONBLURFX_SET_EdgeMode, &clMotionBlurFXFEM },
   { "XMLDef",   FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_motionblurfx(void)
{
   clMotionBlurFX = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::MOTIONBLURFX),
      fl::Name("MotionBlurFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clMotionBlurFXActions),
      fl::Fields(clMotionBlurFXFields),
      fl::Size(sizeof(extMotionBlurFX)),
      fl::Path(MOD_PATH));

   return clMotionBlurFX ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_motionblurfx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) { return ((const extMotionBlurFX *)Step.Effect)->sampling(); },
      .InputFormat = true
   };
}

bool motionblurfx_clamps_edge(const extFilterEffect *Effect)
{
   return ((const extMotionBlurFX *)Effect)->EdgeMode IS FEM::CLAMP;
}
