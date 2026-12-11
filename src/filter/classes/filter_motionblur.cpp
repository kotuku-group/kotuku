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
the blur would read more than 1 Gi samples.  Axis-aligned `BOX` blurs with constant parameters cost the same at any
length.

Use @FilterEffect.SetKey() to bind parameter maps to #Length, #Angle and #Spread.  The maps select the blur
kernel at each output pixel.  If a map has no valid sample, the corresponding field supplies the value.  With
#Spread above zero, both axes use the values at the same output pixel.  The cost of a mapped blur with spread grows
with the product of the tap counts along the two axes.

SVG documents can use the effect with the `xvg:feMotionBlur` element.

-END-

Future work:

- For `Length > 15%` at high resolution, evaluate an optional fast path (e.g. slanted-line running sums for large
  `BOX`, or 1D recursive Deriche / Young–van Vliet IIR Gaussian along arbitrary angles, or SIMD-vectorised inner
  bilinear loops) provided it preserves edge-mode fidelity and `Length -> 0` continuity.

*********************************************************************************************************************/

#include <atomic>
#include <memory>
#include <new>
#include <optional>
#include "../motion_blur.h"

static constexpr size_t MOTION_BLUR_MAX_WORK = 1024u * 1024u * 1024u;
static constexpr double MOTION_BLUR_DEFAULT_LENGTH = 0.05;

enum motion_blur_param : uint16_t { MOTION_BLUR_PARAM_LENGTH, MOTION_BLUR_PARAM_ANGLE, MOTION_BLUR_PARAM_SPREAD };

static constexpr std::array glMotionBlurParams {
   filter_param_desc { "Length", "length", MOTION_BLUR_PARAM_LENGTH, filter_param_kind::UNIT,
      filter_param_cadence::PIXEL, 0.0, std::numeric_limits<double>::infinity() },
   filter_param_desc { "Angle", "angle", MOTION_BLUR_PARAM_ANGLE, filter_param_kind::DOUBLE,
      filter_param_cadence::PIXEL, -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity() },
   filter_param_desc { "Spread", "spread", MOTION_BLUR_PARAM_SPREAD,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 }
};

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

   filter_effect_extension Extension { .Params = glMotionBlurParams };

   extMotionBlurFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::PREVIOUS;
      FilterExtension = &Extension;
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

struct motion_blur_lengths {
   double RegionDiagonal, UnitScale;

   explicit motion_blur_lengths(const filter_render_context &Render) :
      RegionDiagonal(filter_render_context::normalised_diagonal(Render.FilterRegion.width(),
         Render.FilterRegion.height())),
      UnitScale((Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) ?
         filter_render_context::normalised_diagonal(Render.ClientBounds.width(), Render.ClientBounds.height()) :
         1.0) { }

   double resolve(const Unit &Length) const {
      return Length.Value * (Length.scaled() ? RegionDiagonal : UnitScale);
   }
};

static motion_blur_axes motion_blur_support(double Length, double Angle, double Spread,
   const filter_render_context &Render)
{
   motion_blur_axes axes;
   const auto [c, s] = filter_direction(Angle);
   const double major = 0.5 * Length, minor = major * Spread;
   const double ux = major * c, uy = major * s, vx = -minor * s, vy = minor * c;

   const auto &m = Render.ToScene;
   axes.UX = m.sx * ux + m.shx * uy;
   axes.UY = m.shy * ux + m.sy * uy;
   axes.VX = m.sx * vx + m.shx * vy;
   axes.VY = m.shy * vx + m.sy * vy;
   axes.R1 = std::hypot(axes.UX, axes.UY);
   axes.R2 = std::hypot(axes.VX, axes.VY);

   return axes;
}

static bool valid_motion_blur_axes(const motion_blur_axes &Axes)
{
   return (Axes.R1 <= MOTION_BLUR_MAX_RADIUS) and (Axes.R2 <= MOTION_BLUR_MAX_RADIUS);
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

   const auto &render = *Filter->Render;
   const motion_blur_lengths lengths(render);
   const double length = lengths.resolve(Length);
   const auto length_binding = active_filter_param(this, MOTION_BLUR_PARAM_LENGTH);
   const auto angle_binding = active_filter_param(this, MOTION_BLUR_PARAM_ANGLE);
   const auto spread_binding = active_filter_param(this, MOTION_BLUR_PARAM_SPREAD);
   const bool mapped = length_binding or angle_binding or spread_binding;
   if ((not mapped) and (not Length.scaled()) and
       (render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) and (not render.ClientBounds.valid())) return {};
   if ((not length_binding) and (not std::isfinite(length))) {
      return { filter_access::BOUNDED, invalid, invalid, false, ERR::OutOfRange };
   }
   const auto axes = mapped ? motion_blur_axes{} : motion_blur_support(length, Angle, Spread, render);
   if (not valid_motion_blur_axes(axes)) return { filter_access::BOUNDED, invalid, invalid, false, ERR::OutOfRange };

   if ((EdgeMode IS FEM::REPEAT) or (EdgeMode IS FEM::MIRROR)) {
      return { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED, filter_sampling::UNBOUNDED, true };
   }

   if (mapped) {
      // An overflowing fallback cannot contribute taps. Reject it if the draw actually samples it.
      const double fallback = std::isfinite(length) ? length : 0.0;
      const double max_length = length_binding ?
         std::max({ fallback, lengths.resolve(length_binding->Min), lengths.resolve(length_binding->Max) }) :
         fallback;
      if (not std::isfinite(max_length)) {
         return { filter_access::BOUNDED, invalid, invalid, false, ERR::OutOfRange };
      }
      if (max_length IS 0.0) return {};
      double min_spread, max_spread;
      param_range_bounds(this, MOTION_BLUR_PARAM_SPREAD, Spread, min_spread, max_spread);

      // Bound the projection of any mapped angle onto each device axis.  A renderable tap can reach at most
      // 512 pixels per pass, and each pass has its own bilinear guard.
      const auto &m = render.ToScene;
      const auto bound = [&](double Major, double Minor) {
         constexpr double cap = MOTION_BLUR_MAX_RADIUS;
         return std::ceil(std::min(Major, cap)) + 1.0 +
            ((max_spread > 0) ? std::ceil(std::min(Minor, cap)) + 1.0 : 0.0);
      };
      if (angle_binding) {
         const double x = (0.5 * max_length) * std::hypot(m.sx, m.shx);
         const double y = (0.5 * max_length) * std::hypot(m.shy, m.sy);
         return { filter_access::BOUNDED, bound(x, x * max_spread), bound(y, y * max_spread) };
      }

      const auto support = motion_blur_support(1.0, Angle, max_spread, render);
      return { filter_access::BOUNDED,
         bound(max_length * std::abs(support.UX), max_length * std::abs(support.VX)),
         bound(max_length * std::abs(support.UY), max_length * std::abs(support.VY)) };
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
// Mapped values belong to the destination pixel.  With spread, evaluate the major pass at each minor tap's
// bilinear corners without reading the maps again.  Reuse kernels across runs of identical map values.

struct motion_blur_parameters {
   double Length, Angle, Spread;
   bool operator==(const motion_blur_parameters &) const = default;
};

struct motion_blur_maps {
   filter_param_sampler Length, Angle, Spread;

   motion_blur_parameters sample(int64_t X, int64_t Y) const {
      double angle = Angle.sample_pixel(X, Y);
      if (Angle.Bound) {
         // Opposite directions select the same kernel. Give both half-turn endpoints one representation.
         angle = std::remainder(angle, 180.0);
         if (angle IS 90.0) angle = -90.0;
      }
      return { Length.sample_pixel(X, Y), angle, Spread.sample_pixel(X, Y) };
   }
};

// A uniform map can share each major-pass result across the minor pass, just like a blur with fixed fields.

static std::optional<motion_blur_parameters> uniform_motion_blur_params(const motion_blur_maps &Maps,
   const motion_blur::rect &Output, const motion_blur::rect &Origin)
{
   const auto first = Maps.sample(int64_t(Origin.left) + Output.left, int64_t(Origin.top) + Output.top);
   for (int y = Output.top; y < Output.bottom; ++y) {
      const int64_t scene_y = int64_t(Origin.top) + y;
      for (int x = Output.left; x < Output.right; ++x) {
         if (Maps.sample(int64_t(Origin.left) + x, scene_y) != first) return std::nullopt;
      }
   }
   return first;
}

template<class Channel, size_t N, class Store, class Copy>
static ERR draw_mapped_motion_blur(const extMotionBlurFX &Effect, const motion_blur::source<Channel, N> &Source,
   const motion_blur_maps &Maps, const motion_blur::rect &Output, Store Write, Copy Identity)
{
   const auto &render = *Effect.Filter->Render;
   const auto &origin = render.VectorClip;
   std::atomic_size_t work = 0;
   std::atomic_bool failed = false;

   motion_blur_bands(Output, false, 64, [&](const motion_blur::rect &Band) {
      motion_blur::kernel first, second;
      motion_blur_parameters last { -1.0, 0.0, 0.0 };
      size_t taps = 0;
      bool identity = false;
      for (int y = Band.top; y < Band.bottom; ++y) {
         const int64_t scene_y = int64_t(origin.top) + y;
         for (int x = Band.left; x < Band.right; ++x) {
            if (failed.load(std::memory_order_relaxed)) return;
            const auto values = Maps.sample(int64_t(origin.left) + x, scene_y);
            if (values != last) {
               const auto [length, angle, spread] = values;
               const auto axes = motion_blur_support(length, angle, spread, render);
               const bool both = axes.major() and axes.minor();
               if ((not std::isfinite(length)) or (not valid_motion_blur_axes(axes)) or
                   (not motion_blur::build_kernel(first, Effect.Kernel, axes.major() ? axes.UX : axes.VX,
                      axes.major() ? axes.UY : axes.VY)) or
                   (not motion_blur::build_kernel(second, Effect.Kernel, both ? axes.VX : 0.0, both ? axes.VY : 0.0))) {
                  failed.store(true, std::memory_order_relaxed);
                  return;
               }
               identity = axes.identity();
               taps = motion_blur_taps(first, true) * motion_blur_taps(second, true);
               last = values;
            }

            if (work.fetch_add(taps, std::memory_order_relaxed) > MOTION_BLUR_MAX_WORK - taps) {
               failed.store(true, std::memory_order_relaxed);
               return;
            }
            if (identity) Identity(x, y);
            else Write(x, y, motion_blur::convolve_local(Source, first, second, x, y));
         }
      }
   });

   if (failed.load(std::memory_order_relaxed)) {
      kt::Log("MotionBlurFX").warning("The mapped directional blur exceeds the radius or work limit.");
      return ERR::OutOfRange;
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static std::array<int, 4> motion_blur_channels(const objBitmap &Bitmap)
{
   const auto &format = *Bitmap.ColourFormat;
   return { format.RedPos >> 3, format.GreenPos >> 3, format.BluePos >> 3, format.AlphaPos >> 3 };
}

static void copy_motion_blur_pixel(uint8_t *Dest, const uint8_t *Pixel, const std::array<int, 4> &Input,
   const std::array<int, 4> &Output)
{
   if (Pixel and Pixel[Input[3]]) {
      for (int c = 0; c < 4; ++c) Dest[Output[c]] = Pixel[Input[c]];
   }
   else std::memset(Dest, 0, 4);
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
   const auto input = motion_blur_channels(*source.Bitmap);
   const auto output = motion_blur_channels(*target);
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
            copy_motion_blur_pixel(dest, src.address(x, y), input, output);
         }
      }
   });
   return ERR::Okay;
}

//********************************************************************************************************************
// Blurs premultiplied colour in the working colour space and writes straight alpha.  Linear results are converted to
// sRGB, as for BlurFX.

static ERR draw_motion_blur_colour(extMotionBlurFX *Self, const filter_surface_view &Raw,
   const motion_blur_input &Input, const motion_blur::kernel *First, const motion_blur::kernel *Second,
   const motion_blur::rect &Output, const motion_blur_maps *Maps)
{
   const bool linear = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   filter_surface_view source;
   if (auto error = premultiplied_input(Self, Raw, linear ? CS::LINEAR_RGB : CS::SRGB, source); error != ERR::Okay) {
      return error;
   }
   if ((not source.Bitmap) or (not active_filter_step(Self))) return ERR::InvalidState;

   auto target = Self->Target;
   const auto input = motion_blur_channels(*source.Bitmap);
   const auto output = motion_blur_channels(*target);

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
         const auto value = uint8_t(std::clamp(Pixel[input[c]] * scale + 0.5f, 0.0f, 255.0f));
         dest[output[c]] = linear ? glLinearRGB.invert(value) : value;
      }
      dest[output[3]] = a;
   };

   const auto src = Input.source<uint8_t, 4>(source, Self->EdgeMode);
   if (First) {
      const auto error = draw_motion_blur(Self, src, *First, Second, Output, write);
      // A uniform map can still use the local kernel if the separable pass cannot allocate its apron.
      if ((not Maps) or (error != ERR::AllocMemory)) return error;
   }

   // The zero-length path needs straight sRGB, including when other pixels use a linear working space.
   filter_surface_view straight;
   if (auto error = working_input(Self, Raw, CS::SRGB, filter_alpha::STRAIGHT, straight); error != ERR::Okay) {
      return error;
   }
   if (not straight.Bitmap) return ERR::InvalidState;
   const auto channels = motion_blur_channels(*straight.Bitmap);
   const auto unblurred = Input.source<uint8_t, 4>(straight, Self->EdgeMode);
   return draw_mapped_motion_blur(*Self, src, *Maps, Output, write, [&](int X, int Y) {
      auto dest = target->Data + std::ptrdiff_t(Y) * target->LineWidth + std::ptrdiff_t(X) * 4;
      copy_motion_blur_pixel(dest, unblurred.address(X, Y), channels, output);
   });
}

//********************************************************************************************************************
// Numerical surfaces keep their format.  The identity is a pass with only a centre tap, which canonicalises negative
// zero and non-finite samples.

template<size_t N>
static ERR draw_motion_blur_numeric(extMotionBlurFX *Self, const filter_surface_view &Raw,
   const motion_blur_input &Input, const motion_blur::kernel *First, const motion_blur::kernel *Second,
   const motion_blur::rect &Output, const filter_surface_view &Target, float *Dest, const motion_blur_maps *Maps)
{
   const auto stride = std::ptrdiff_t(Target.Stride / int(sizeof(float)));
   auto write = [&](int X, int Y, const std::array<float, N> &Pixel) {
      std::copy(Pixel.begin(), Pixel.end(), Dest + std::ptrdiff_t(Y) * stride + std::ptrdiff_t(X) * N);
   };
   const auto source = Input.source<float, N>(Raw, Self->EdgeMode);
   if (First) {
      const auto error = draw_motion_blur(Self, source, *First, Second, Output, write);
      if ((not Maps) or (error != ERR::AllocMemory)) return error;
   }
   return draw_mapped_motion_blur(*Self, source, *Maps, Output, write, [&](int X, int Y) {
      write(X, Y, motion_blur::read<false>(source, X, Y).result());
   });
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

   const bool mapped = not planned_filter_params(Self).empty();
   if ((not mapped) and (not Self->Length.scaled()) and
       (render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) and (not render.ClientBounds.valid())) return ERR::Okay;
   const motion_blur_lengths lengths(render);
   const double length = lengths.resolve(Self->Length);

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

   const auto producer = step->Inputs.front().Producer;
   motion_blur_input input { filter_input_region(Self, raw, producer, FEM::CLAMP), {} };
   if (input.Region.valid() and filter_resolves_taps(render.Transform, FEM::CLAMP)) {
      auto domain = producer ? producer->Subregion : render.FilterRegion;
      domain.shrinking(render.FilterRegion);
      if (domain.valid()) {
         input.Resolver = filter_region_resolver(render.Transform, domain, render.VectorClip.left - raw.OriginX,
            render.VectorClip.top - raw.OriginY, Self->EdgeMode, raw.Format);
      }
      else input.Region = {};
   }

   std::optional<motion_blur_maps> maps;
   std::optional<motion_blur_parameters> constant = motion_blur_parameters { length, Self->Angle, Self->Spread };
   if (mapped) {
      maps.emplace();
      if (auto error = prepare_param_sampler(Self, MOTION_BLUR_PARAM_LENGTH, length, maps->Length,
            lengths.RegionDiagonal, lengths.UnitScale); error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, MOTION_BLUR_PARAM_ANGLE, Self->Angle, maps->Angle);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, MOTION_BLUR_PARAM_SPREAD, Self->Spread, maps->Spread);
          error != ERR::Okay) return error;
      constant = uniform_motion_blur_params(*maps, output, render.VectorClip);
   }

   std::unique_ptr<std::array<motion_blur::kernel, 2>> kernels;
   const motion_blur::kernel *first_pass = nullptr, *second_pass = nullptr;
   if (constant) {
      const auto [constant_length, angle, spread] = *constant;
      const auto axes = motion_blur_support(constant_length, angle, spread, render);
      if ((not std::isfinite(constant_length)) or (not valid_motion_blur_axes(axes))) return ERR::OutOfRange;
      if (colour and axes.identity()) return copy_motion_blur_colour(Self, raw, input, output);

      kernels.reset(new (std::nothrow) std::array<motion_blur::kernel, 2>);
      if (not kernels) return ERR::AllocMemory;
      auto &first = (*kernels)[0], &second = (*kernels)[1];
      if (not motion_blur::build_kernel(first, Self->Kernel, axes.major() ? axes.UX : axes.VX,
            axes.major() ? axes.UY : axes.VY)) return ERR::OutOfRange;
      first_pass = &first;
      if (axes.major() and axes.minor()) {
         if (not motion_blur::build_kernel(second, Self->Kernel, axes.VX, axes.VY)) return ERR::OutOfRange;
         second_pass = &second;
      }

      // The separable first pass covers the apron. A small output may be cheaper to evaluate locally.

      const bool resolved = input.Resolver.has_value();
      motion_blur::rect apron = output;
      if (second_pass and (not motion_blur::pass1_rect(output, *second_pass, apron))) return ERR::OutOfRange;
      const auto area = [](const motion_blur::rect &Rect) { return size_t(Rect.width()) * size_t(Rect.height()); };
      const double work = double(area(apron)) * double(motion_blur_taps(first, resolved)) +
         (second_pass ? double(area(output)) * double(motion_blur_taps(*second_pass, false)) : 0.0);
      if (work > double(MOTION_BLUR_MAX_WORK)) {
         if (not maps) {
            kt::Log("MotionBlurFX").warning("The directional blur exceeds the work budget.");
            return ERR::OutOfRange;
         }
         first_pass = second_pass = nullptr;
      }
   }

   const auto param_maps = maps ? &*maps : nullptr;
   if (colour) {
      return draw_motion_blur_colour(Self, raw, input, first_pass, second_pass, output, param_maps);
   }

   if (raw.Format IS filter_surface_format::SCALAR_F32) {
      return draw_motion_blur_numeric<1>(Self, raw, input, first_pass, second_pass, output, target, dest, param_maps);
   }
   if (raw.Format IS filter_surface_format::VECTOR_F32) {
      return draw_motion_blur_numeric<2>(Self, raw, input, first_pass, second_pass, output, target, dest, param_maps);
   }
   return ERR::NoSupport;
}

/*********************************************************************************************************************

-FIELD-
Angle: The direction of the blur in degrees.

The angle is measured clockwise from the positive X axis of the client's coordinate system, with Y increasing
downwards.  The default of 0 blurs horizontally and 90 blurs vertically.  As the blur is symmetric, `A` and `A + 180`
give the same result.  This field accepts per-pixel parameter maps with endpoints in degrees.  Non-finite values
are rejected with `ERR::InvalidValue`.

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
Range: [0,)

The length spans the whole support, so each pixel is spread over half the length either side of it.  The value is
expressed in @VectorFilter.PrimitiveUnits.  In bounding box units it is a fraction of the normalised diagonal of the
client's bounding box.  A percentage refers to the normalised diagonal of the filter region.  The default is `5%`.

A length of zero copies the input unchanged.  Negative values are rejected with `ERR::OutOfRange`, and non-finite
or undefined values with `ERR::InvalidValue`.  This field accepts per-pixel parameter maps.  Each map endpoint uses
the same unit rules as the field, so a range can mix an unscaled length and a percentage.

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
Range: [0,1]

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
are omitted.  Parameter map bindings are written as `xvg:param` children.  Use @VectorFilter.EffectXML to include
the `in` reference.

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

ERR init_motionblurfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::MOTIONBLURFX),
      fl::Name("MotionBlurFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clMotionBlurFXActions),
      fl::Fields(clMotionBlurFXFields),
      fl::Size(sizeof(extMotionBlurFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_motionblurfx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) { return ((const extMotionBlurFX *)Step.Effect)->sampling(); },
      .InputFormat = true,
      .ClampsInput = [](const extFilterEffect *Effect) {
         return ((const extMotionBlurFX *)Effect)->EdgeMode IS FEM::CLAMP;
      }
   };
}
