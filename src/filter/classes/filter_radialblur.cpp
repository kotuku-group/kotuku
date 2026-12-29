/*********************************************************************************************************************

-CLASS-
RadialBlurFX: Blurs the input along rays from a centre or arcs around it, for zoom bursts and spinning motion.

RadialBlurFX averages each pixel of @FilterEffect.Input along a path that is defined relative to a centre point at
#CX, #CY.  The #Mode selects the path:

<list type="bullet">
<li>`ZOOM` streaks along rays from the centre, as if the camera zoomed during the exposure.  #Zoom sets the sweep
of scale factors.</li>
<li>`SPIN` streaks along arcs around the centre, as if the content rotated during the exposure.  #Angle sets the
sweep of rotation in degrees.</li>
</list>

In both modes the path grows with the distance from the centre, so content near the centre stays sharp while content
further away is blurred more strongly.  A pixel at the centre is not blurred.  The centre can lie outside the filter
region.  Every sample along the path has the same weight, so the streaks have hard ends.

The blur follows the client's transform.  The centre is defined in the client's coordinate system, and a `SPIN` blur
follows elliptical arcs when the client is scaled unevenly or skewed.  Use #OriginRef to track a moving centre.

The output has the same format as the input.  Colour images are blurred with premultiplied alpha in the filter's
colour space, so that transparent areas do not darken the edges of shapes.  An input that is a normal map is blurred
as ordinary colour, and the result is no longer treated as a normal map.  Floating-point scalar and vector inputs are
averaged per component at full precision.  Vector components are averaged in their existing basis and are not
rotated by a `SPIN` blur.  Non-finite samples are left out of the average, and a pixel whose samples are all invalid
is invalid in the output.

Samples beyond the input's region are addressed by #EdgeMode.  When the client is rotated or skewed, samples beyond
the input's transformed boundary are addressed against that boundary.

#Zoom and #Angle accept parameter maps via @FilterEffect.SetKey() or xvg:param children.  Only the map for the
active mode is sampled, once per output pixel.  The centre is shared across all pixels.

The longest path in the filter region determines the number of samples per draw, up to 257.  Widely spaced samples
can produce visible bands on high-contrast details when the path reaches this limit.
Drawing fails with `ERR::OutOfRange` if the blur exceeds its budget of 1 Gi sample reads, including candidate checks
to find pixels inside transformed input regions, or if the required input pixels cannot be processed.

-END-

*********************************************************************************************************************/

#include <memory>
#include <new>
#include <optional>
#include "filter_resample.h"
#include "radial_blur.h"

static constexpr size_t RADIAL_BLUR_MAX_WORK = 1024u * 1024u * 1024u;

enum radial_blur_param : uint16_t { RADIAL_BLUR_PARAM_ZOOM, RADIAL_BLUR_PARAM_ANGLE };

static constexpr std::array glRadialBlurParams {
   filter_param_desc { "Zoom", "zoom", RADIAL_BLUR_PARAM_ZOOM,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "Angle", "angle", RADIAL_BLUR_PARAM_ANGLE,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 360.0 }
};

class extRadialBlurFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::RADIALBLURFX;
   static constexpr CSTRING CLASS_NAME = "RadialBlurFX";
   using create = kt::Create<extRadialBlurFX>;

   // Exported fields follow the field table, with eight-byte fields before four-byte fields.
   Unit CX = Unit(0.5, FD_SCALED);
   Unit CY = Unit(0.5, FD_SCALED);
   double Zoom = 0;
   double Angle = 0;
   RBM Mode = RBM::ZOOM;
   FEM EdgeMode = FEM::TRANSPARENT;

   filter_origin_ref OriginRef { CX, CY };
   filter_effect_extension Extension {
      .Params = glRadialBlurParams,
      .ParamActive = [](const extFilterEffect *Effect, uint16_t ParamID) {
         return ParamID IS ((const extRadialBlurFX *)Effect)->sweep_param();
      }
   };

   extRadialBlurFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::PREVIOUS;
      FilterExtension = &Extension;
   }

   bool wraps() const { return (EdgeMode IS FEM::REPEAT) or (EdgeMode IS FEM::MIRROR); }

   radial_blur_param sweep_param() const {
      return (Mode IS RBM::SPIN) ? RADIAL_BLUR_PARAM_ANGLE : RADIAL_BLUR_PARAM_ZOOM;
   }

   double sweep() const { return (Mode IS RBM::SPIN) ? Angle : Zoom; }

   ERR kernel(const filter_step &, radial_blur::kernel &, const agg::trans_affine &, radial_blur::geometry &) const;
   filter_sampling sampling(const filter_step &) const;
};

//********************************************************************************************************************
// Builds the sample schedule from the logical filter region, so that every clip and worker band uses the same taps.
// Transform maps client user coordinates to the sample indices of the caller.  Returns ERR::NothingDone if there is
// nothing to draw.

ERR extRadialBlurFX::kernel(const filter_step &Step, radial_blur::kernel &Result, const agg::trans_affine &Transform,
   radial_blur::geometry &Geometry) const
{
   const auto &render = *Filter->Render;
   const auto centre = Step.pivot(render);
   if (not centre) return ERR::NothingDone;

   const auto mode = (Mode IS RBM::SPIN) ? radial_blur::mode::SPIN : radial_blur::mode::ZOOM;
   if (not active_filter_param(this, sweep_param())) {
      return radial_blur::build_kernel(Result, mode, sweep(), *centre, render.FilterRegion, Transform);
   }
   if (auto error = radial_blur::prepare(Geometry, mode, *centre, render.FilterRegion, Transform);
       error != ERR::Okay) return error;
   double min_sweep, max_sweep;
   param_range_bounds(this, sweep_param(), sweep(), min_sweep, max_sweep);
   return radial_blur::mapped_kernel(Result, Geometry, max_sweep);
}

//********************************************************************************************************************
// The reach covers the bilinear corners of every tap over the filter region.  The planner separately reserves any
// part of the input that must be captured off-page.

filter_sampling extRadialBlurFX::sampling(const filter_step &Step) const
{
   constexpr double invalid = std::numeric_limits<double>::quiet_NaN();
   if ((not Filter) or (not Filter->Render)) {
      return { filter_access::BOUNDED, invalid, invalid, false, ERR::InvalidState };
   }

   std::unique_ptr<radial_blur::kernel> taps(new (std::nothrow) radial_blur::kernel);
   if (not taps) return { filter_access::BOUNDED, invalid, invalid, false, ERR::AllocMemory };
   radial_blur::geometry geometry;
   const auto error = kernel(Step, *taps, Filter->Render->ToScene, geometry);
   if (error IS ERR::NothingDone) return {};
   if (error != ERR::Okay) return { filter_access::BOUNDED, invalid, invalid, false, error };

   if (taps->Count < 2) return {};
   return { filter_access::BOUNDED, std::ceil(taps->ReachX), std::ceil(taps->ReachY) };
}

//********************************************************************************************************************
// Every tap maps the requested output to an affine footprint.  Its extrema are at the output corners, and flooring
// and ceiling those extrema includes the bilinear neighbours with nonzero weights.

static TClipRectangle<double> radial_blur_footprint(const radial_blur::kernel &Kernel,
   const TClipRectangle<double> &Output)
{
   if (Kernel.Count IS 1) return Output;
   auto footprint = Output;
   for (int i = 0; i < Kernel.Count; ++i) {
      for (const double x : { Output.left, Output.right - 1.0 }) {
         for (const double y : { Output.top, Output.bottom - 1.0 }) {
            const auto delta = Kernel.Taps[i].at(x - Kernel.CentreX, y - Kernel.CentreY);
            footprint.left = std::min(footprint.left, std::floor(x + delta.x));
            footprint.top = std::min(footprint.top, std::floor(y + delta.y));
            footprint.right = std::max(footprint.right, std::ceil(x + delta.x) + 1.0);
            footprint.bottom = std::max(footprint.bottom, std::ceil(y + delta.y) + 1.0);
         }
      }
   }
   return footprint;
}

//********************************************************************************************************************
// Returns the source pixels needed by the blur's consumers, including reads beyond the processing rectangle.  The
// kernel schedule is still determined by the full logical filter region.

static TClipRectangle<double> radial_blur_read(const filter_render_context &Render, const filter_render_frame &Frame,
   const filter_step &Step, const radial_blur::kernel &Kernel, const TClipRectangle<double> &Output)
{
   const auto &effect = *(const extRadialBlurFX *)Step.Effect;
   const auto producer = Step.Inputs.front().Producer;
   auto domain = producer ? producer->Subregion : Render.FilterRegion;
   domain.shrinking(Render.FilterRegion);
   const auto source = filter_producer_region(Frame.ToScene, domain, Frame.FilterClip);
   if (not source.valid()) return { 0.0 };

   auto subregion = Step.Subregion;
   subregion.shrinking(Render.FilterRegion);
   auto area = Output;
   if (Kernel.Count > 1) {
      if (active_filter_param(&effect, effect.sweep_param())) {
         const double x = std::ceil(Kernel.ReachX), y = std::ceil(Kernel.ReachY);
         area = { Output.left - x, Output.top - y, Output.right + x, Output.bottom + y };
      }
      else area = radial_blur_footprint(Kernel, Output);
   }
   const auto contains = [](const TClipRectangle<double> &Domain, const TClipRectangle<double> &Rect) {
      return (Rect.left >= Domain.left) and (Rect.top >= Domain.top) and
         (Rect.right <= Domain.right) and (Rect.bottom <= Domain.bottom);
   };

   if ((effect.EdgeMode IS FEM::TRANSPARENT) or ((Kernel.Count IS 1) and contains(domain, subregion))) {
      area.shrinking(source);
      return area;
   }

   if (filter_resolves_taps(Frame.ToScene, effect.EdgeMode)) {
      if (not contains(source, area)) return source;
      const auto resolver = filter_region_resolver(Frame.ToScene, domain, 0, 0, effect.EdgeMode, Step.Format);
      for (const double x : { area.left, area.right - 1.0 }) {
         for (const double y : { area.top, area.bottom - 1.0 }) {
            if (not resolver.inside(int64_t(x), int64_t(y))) return source;
         }
      }
      return area;
   }

   if (effect.wraps()) return contains(source, area) ? area : source;
   return {
      std::clamp(area.left, source.left, source.right - 1.0),
      std::clamp(area.top, source.top, source.bottom - 1.0),
      std::clamp(area.right - 1.0, source.left, source.right - 1.0) + 1.0,
      std::clamp(area.bottom - 1.0, source.top, source.bottom - 1.0) + 1.0
   };
}

ERR radialblurfx_source_read(const filter_render_context &Render, const filter_step &Step,
   const TClipRectangle<double> &Output, TClipRectangle<double> &Read)
{
   Read = { 0.0 };
   std::unique_ptr<radial_blur::kernel> taps(new (std::nothrow) radial_blur::kernel);
   if (not taps) return ERR::AllocMemory;
   const auto &effect = *(const extRadialBlurFX *)Step.Effect;
   radial_blur::geometry geometry;
   filter_render_frame frame = Render;
   auto output = Output;
   if (Step.Scale != 1.0) {
      frame.ToScene.scale(Step.Scale);
      frame.FilterClip = filter_resample::scaled_grid_bounds(Render.FilterClip, Step.Scale);
      output = filter_resample::scaled_grid_bounds(output, Step.Scale);
   }
   if (auto error = effect.kernel(Step, *taps, frame.ToScene, geometry); error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
   }
   Read = radial_blur_read(Render, frame, Step, *taps, output);
   if (Step.Scale != 1.0) {
      Read = { Read.left / Step.Scale, Read.top / Step.Scale, Read.right / Step.Scale, Read.bottom / Step.Scale };
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Recheck the input footprint against the processing rectangle in case a callback changed the blur's geometry.

static ERR check_radial_blur_capture(const filter_render_context &Render, const filter_step &Step,
   const radial_blur::kernel &Kernel, const filter_blur::rect &Output)
{
   const auto &clip = Render.VectorClip;
   const auto required = radial_blur_read(Render, Render, Step, Kernel, {
      double(clip.left) + Output.left, double(clip.top) + Output.top,
      double(clip.left) + Output.right, double(clip.top) + Output.bottom
   });
   if ((not required.valid()) or ((required.left >= clip.left) and (required.top >= clip.top) and
       (required.right <= clip.right) and (required.bottom <= clip.bottom))) return ERR::Okay;

   kt::Log("RadialBlurFX").warning("The blur reads input pixels in (%g, %g, %g, %g) beyond the processed area.",
      required.left, required.top, required.right, required.bottom);
   return ERR::OutOfRange;
}

//********************************************************************************************************************
// The input's region and, for rotated or skewed clients, the resolver that addresses taps against the producer's
// transformed boundary.  All surfaces of a draw share the local coordinates of the filter bitmap.

struct radial_blur_input {
   filter_blur::rect Region;
   std::optional<filter_tap_resolver> Resolver;

   template<class Channel, size_t N>
   filter_blur::source<Channel, N> source(const filter_surface_view &View, FEM Edge) const {
      return { (const Channel *)View.Data, std::ptrdiff_t(View.Stride / int(sizeof(Channel))), 0, 0, Region, Edge,
         Resolver ? &*Resolver : nullptr };
   }

   bool scan_limit_reached() const {
      return Resolver and Resolver->ScanBudget and Resolver->ScanBudget->exhausted();
   }
};

//********************************************************************************************************************

static std::array<int, 4> radial_blur_channels(const objBitmap &Bitmap)
{
   const auto &format = *Bitmap.ColourFormat;
   return { format.RedPos >> 3, format.GreenPos >> 3, format.BluePos >> 3, format.AlphaPos >> 3 };
}

//********************************************************************************************************************
// Copies the input through the edge mode at zero strength.  Colour is copied as straight sRGB, so an input that is
// already in that form is reproduced exactly.

static ERR copy_radial_blur_colour(extRadialBlurFX *Self, const filter_surface_view &Raw,
   const radial_blur_input &Input, const filter_blur::rect &Output)
{
   filter_surface_view source;
   if (auto error = working_input(Self, Raw, CS::SRGB, filter_alpha::STRAIGHT, source); error != ERR::Okay) {
      return error;
   }
   if ((not source.Bitmap) or (not active_filter_step(Self))) return ERR::InvalidState;

   auto target = Self->Target;
   const auto input = radial_blur_channels(*source.Bitmap);
   const auto output = radial_blur_channels(*target);
   const auto src = Input.source<uint8_t, 4>(source, Self->EdgeMode);

   filter_rows(Output.width(), Output.top, Output.bottom, [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         if (Input.scan_limit_reached()) break;
         auto dest = target->Data + std::ptrdiff_t(y) * target->LineWidth + std::ptrdiff_t(Output.left) * 4;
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
// Each worker reuses the tap schedule when consecutive pixels have the same sweep.

struct radial_blur_map {
   radial_blur::geometry Geometry;
   filter_param_sampler Sweep;
   int OriginX, OriginY;
};

struct radial_blur_pixel_kernel {
   const radial_blur::kernel &Fixed;
   const radial_blur_map *Map;
   radial_blur::kernel Local;
   double Last = -1.0;

   const radial_blur::kernel &at(int X, int Y) {
      if (not Map) return Fixed;
      const double sweep = Map->Sweep.sample_pixel(int64_t(X) + Map->OriginX, int64_t(Y) + Map->OriginY);
      if (sweep != Last) {
         radial_blur::build_taps(Local, Map->Geometry, sweep);
         Last = sweep;
      }
      return Local;
   }
};

//********************************************************************************************************************
// Blurs premultiplied colour in the working colour space and writes straight alpha.  Linear results are converted to
// sRGB, as for BlurFX.

static ERR draw_radial_blur_colour(extRadialBlurFX *Self, const filter_surface_view &Raw,
   const radial_blur_input &Input, const radial_blur::kernel &Kernel, const filter_blur::rect &Output,
   const radial_blur_map *Map)
{
   const bool linear = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   filter_surface_view source;
   if (auto error = premultiplied_input(Self, Raw, linear ? CS::LINEAR_RGB : CS::SRGB, source); error != ERR::Okay) {
      return error;
   }
   if ((not source.Bitmap) or (not active_filter_step(Self))) return ERR::InvalidState;

   auto target = Self->Target;
   const auto input = radial_blur_channels(*source.Bitmap);
   const auto output = radial_blur_channels(*target);
   const auto src = Input.source<uint8_t, 4>(source, Self->EdgeMode);

   filter_surface_view straight_view;
   if (Map and (std::min({ Map->Sweep.Constant, Map->Sweep.Min, Map->Sweep.Max }) IS 0.0)) {
      if (auto error = working_input(Self, Raw, CS::SRGB, filter_alpha::STRAIGHT, straight_view);
          error != ERR::Okay) return error;
   }
   const auto straight = Input.source<uint8_t, 4>(straight_view, Self->EdgeMode);
   const auto straight_channels = straight_view.Bitmap ? radial_blur_channels(*straight_view.Bitmap) : input;

   filter_rows(Output.width(), Output.top, Output.bottom, [&](int Start, int End) {
      radial_blur_pixel_kernel taps { Kernel, Map, {} };
      for (int y = Start; y < End; ++y) {
         if (Input.scan_limit_reached()) break;
         auto dest = target->Data + std::ptrdiff_t(y) * target->LineWidth + std::ptrdiff_t(Output.left) * 4;
         for (int x = Output.left; x < Output.right; ++x, dest += 4) {
            const auto &local = taps.at(x, y);
            if (local.Count IS 1) {
               const auto pixel = straight.address(x, y);
               if (pixel and pixel[straight_channels[3]]) {
                  for (int c = 0; c < 4; ++c) dest[output[c]] = pixel[straight_channels[c]];
               }
               else std::memset(dest, 0, 4);
               continue;
            }
            const auto pixel = radial_blur::evaluate(local, src, x, y);
            const float alpha = pixel[input[3]];
            const auto a = uint8_t(std::clamp(alpha + 0.5f, 0.0f, 255.0f));
            if (not a) {
               std::memset(dest, 0, 4);
               continue;
            }
            const float scale = 255.0f / alpha;
            for (int c = 0; c < 3; ++c) {
               const auto value = uint8_t(std::clamp(pixel[input[c]] * scale + 0.5f, 0.0f, 255.0f));
               dest[output[c]] = linear ? glLinearRGB.invert(value) : value;
            }
            dest[output[3]] = a;
         }
      }
   }, size_t(Kernel.Count) * 4);
   return ERR::Okay;
}

//********************************************************************************************************************
// Numerical surfaces keep their format.  The identity reads the centre tap through the edge mode, which canonicalises
// negative zero and non-finite samples.

template<size_t N>
static ERR draw_radial_blur_numeric(extRadialBlurFX *Self, const filter_surface_view &Raw,
   const radial_blur_input &Input, const radial_blur::kernel &Kernel, const filter_blur::rect &Output,
   const filter_surface_view &Target, float *Dest, const radial_blur_map *Map)
{
   const auto stride = std::ptrdiff_t(Target.Stride / int(sizeof(float)));
   const auto source = Input.source<float, N>(Raw, Self->EdgeMode);
   filter_rows(Output.width(), Output.top, Output.bottom, [&](int Start, int End) {
      radial_blur_pixel_kernel taps { Kernel, Map, {} };
      for (int y = Start; y < End; ++y) {
         if (Input.scan_limit_reached()) break;
         auto dest = Dest + std::ptrdiff_t(y) * stride + std::ptrdiff_t(Output.left) * N;
         for (int x = Output.left; x < Output.right; ++x, dest += N) {
            const auto pixel = radial_blur::evaluate(taps.at(x, y), source, x, y);
            std::copy(pixel.begin(), pixel.end(), dest);
         }
      }
   }, size_t(Kernel.Count) * 4);
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR set_radial_blur_centre(extRadialBlurFX *Self, Unit &Field, const Unit &Value)
{
   if ((not Value.defined()) or (not std::isfinite(Value.Value))) return ERR::InvalidValue;
   return update_effect(Self, Field, Value);
}

/*********************************************************************************************************************
-ACTION-
Draw: Render the radial blur of the input to the effect's result.
-END-
*********************************************************************************************************************/

static ERR RADIALBLURFX_Draw(extRadialBlurFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   if (not step->RequiredOutput.valid()) return ERR::Okay;
   const auto &render = *Self->Filter->Render;

   std::unique_ptr<radial_blur::kernel> kernel(new (std::nothrow) radial_blur::kernel);
   if (not kernel) return ERR::AllocMemory;
   radial_blur::geometry geometry;
   if (auto error = Self->kernel(*step, *kernel, render.ToScene, geometry); error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
   }

   filter_surface_view raw;
   if (auto error = get_source_view(Self, raw, filter_input_role::INPUT); error != ERR::Okay) return error;
   if (raw.Format != step->Format) return ERR::InvalidState;
   if ((raw.OriginX != render.VectorClip.left) or (raw.OriginY != render.VectorClip.top)) return ERR::InvalidState;

   const bool colour = raw.Format IS filter_surface_format::RGBA8;
   filter_surface_view target;
   float *dest = nullptr;
   filter_blur::rect clip;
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

   const auto &scene_clip = render.VectorClip;
   auto required = step->RequiredOutput;
   if (step->Scale != 1.0) required = filter_resample::scaled_grid_bounds(required, step->Scale);
   required.shrinking({ double(scene_clip.left), double(scene_clip.top), double(scene_clip.right),
      double(scene_clip.bottom) });
   if (not required.valid()) return ERR::Okay;
   clip.shrinking({ int(required.left) - scene_clip.left, int(required.top) - scene_clip.top,
      int(required.right) - scene_clip.left, int(required.bottom) - scene_clip.top });
   auto subregion = step->Subregion;
   subregion.shrinking(render.FilterRegion);
   const auto output = filter_producer_region(render.Transform, filter_coverage_region(render, subregion), clip);
   if (not output.valid()) return ERR::Okay;

   if (auto error = check_radial_blur_capture(render, *step, *kernel, output); error != ERR::Okay) return error;
   kernel->CentreX -= render.VectorClip.left;
   kernel->CentreY -= render.VectorClip.top;

   const auto producer = step->Inputs.front().Producer;
   radial_blur_input input { filter_input_region(Self, raw, producer, FEM::CLAMP), {} };
   if (input.Region.valid() and filter_resolves_taps(render.Transform, FEM::CLAMP)) {
      auto domain = producer ? producer->Subregion : render.FilterRegion;
      domain.shrinking(render.FilterRegion);
      if (domain.valid()) {
         input.Resolver = filter_region_resolver(render.Transform, domain, render.VectorClip.left - raw.OriginX,
            render.VectorClip.top - raw.OriginY, Self->EdgeMode, raw.Format);
      }
      else input.Region = {};
   }

   // Reserve the bilinear reads before drawing.  A transformed extending edge can also search scanlines for a
   // valid tap, testing up to four candidate pixels per line.  Charge only the lines visited by that search.
   kt::Log log("RadialBlurFX");
   const size_t pixels = size_t(output.width()) * size_t(output.height());
   const size_t reads = (kernel->Count IS 1) ? 1 : size_t(kernel->Count) * 4;
   log.detail("Output %dx%d, %d shutter samples per pixel.", output.width(), output.height(), kernel->Count);
   if (pixels > RADIAL_BLUR_MAX_WORK / reads) {
      log.warning("The radial blur exceeds the work budget (%zu pixels, %zu reads per pixel).", pixels, reads);
      return ERR::OutOfRange;
   }

   filter_tap_scan_budget scan_budget{ (RADIAL_BLUR_MAX_WORK - pixels * reads) / 4 };
   if (input.Resolver and (Self->EdgeMode != FEM::TRANSPARENT)) input.Resolver->ScanBudget = &scan_budget;

   std::optional<radial_blur_map> map;
   if ((kernel->Count > 1) and active_filter_param(Self, Self->sweep_param())) {
      geometry.CentreX -= scene_clip.left;
      geometry.CentreY -= scene_clip.top;
      map.emplace(geometry, filter_param_sampler{}, scene_clip.left, scene_clip.top);
      if (auto error = prepare_param_sampler(Self, Self->sweep_param(), Self->sweep(), map->Sweep);
          error != ERR::Okay) return error;
   }
   const auto mapped = map ? &*map : nullptr;

   ERR error;
   if (colour) {
      if (kernel->Count IS 1) error = copy_radial_blur_colour(Self, raw, input, output);
      else error = draw_radial_blur_colour(Self, raw, input, *kernel, output, mapped);
   }
   else if (raw.Format IS filter_surface_format::SCALAR_F32) {
      error = draw_radial_blur_numeric<1>(Self, raw, input, *kernel, output, target, dest, mapped);
   }
   else if (raw.Format IS filter_surface_format::VECTOR_F32) {
      error = draw_radial_blur_numeric<2>(Self, raw, input, *kernel, output, target, dest, mapped);
   }
   else return ERR::NoSupport;

   if (scan_budget.exhausted()) {
      log.warning("The radial blur exceeded the work budget while resolving transformed edges.");
      return ERR::OutOfRange;
   }
   log.detail("Transformed edge scanlines: %zu.", scan_budget.Lines.load(std::memory_order_relaxed));
   return error;
}

/*********************************************************************************************************************

-FIELD-
Angle: The full angular sweep of a `SPIN` blur in degrees.
Range: [0,360]

The sweep is centred on each pixel's own position, so an angle of 90 samples from 45 degrees before to 45 degrees
after it.  Positive rotation is clockwise, with Y increasing downwards, although the symmetric sweep gives the same
result in both directions.  The default of 0 copies the input unchanged.  The value must lie between 0 and 360, where
360 averages a full revolution.  This field has no effect in `ZOOM` mode.

Non-finite values are rejected with `ERR::InvalidValue` and values outside the range with `ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR RADIALBLURFX_SET_Angle(extRadialBlurFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0.0, 360.0); error != ERR::Okay) return error;
   return update_effect(Self, Self->Angle, Value);
}

/*********************************************************************************************************************

-FIELD-
CX: The horizontal centre of the blur.

The value is expressed in @VectorFilter.PrimitiveUnits.  A percentage is measured from the left edge of the filter
region across its width.  In bounding box units, an unscaled value is a fraction of the width of the client's
bounding box, measured from its left edge.  The default is `50%`, the centre of the filter region.  The centre can lie
outside the filter region.  Non-finite or undefined values are rejected with `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR RADIALBLURFX_SET_CX(extRadialBlurFX *Self, Unit &Value)
{
   return set_radial_blur_centre(Self, Self->CX, Value);
}

/*********************************************************************************************************************

-FIELD-
CY: The vertical centre of the blur.

The value is expressed in @VectorFilter.PrimitiveUnits.  A percentage is measured from the top edge of the filter
region across its height.  In bounding box units, an unscaled value is a fraction of the height of the client's
bounding box, measured from its top edge.  The default is `50%`, the centre of the filter region.  The centre can lie
outside the filter region.  Non-finite or undefined values are rejected with `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR RADIALBLURFX_SET_CY(extRadialBlurFX *Self, Unit &Value)
{
   return set_radial_blur_centre(Self, Self->CY, Value);
}

/*********************************************************************************************************************

-FIELD-
EdgeMode: Controls samples that lie beyond the input's region.
Lookup: FEM

The region is the primitive subregion of @FilterEffect.Input, or the filter region for a standard source.  The
default is `TRANSPARENT`, which reads transparent black, or 0 for floating-point inputs, so that the input fades out
along paths that leave it.  `CLAMP` extends the edge of the input.  `REPEAT` and `MIRROR` tile the input, which
can require the whole input region when a path crosses its boundary.

Because the sampling paths can be long, `CLAMP` and the tiling modes can read input pixels far from the visible
output.  Those pixels are processed even when they lie beyond the page.

*********************************************************************************************************************/

static ERR RADIALBLURFX_SET_EdgeMode(extRadialBlurFX *Self, FEM Value)
{
   if ((Value < FEM::TRANSPARENT) or (Value > FEM::MIRROR)) return ERR::OutOfRange;
   return update_effect(Self, Self->EdgeMode, Value);
}

/*********************************************************************************************************************

-FIELD-
Mode: Selects the sampling path of the blur.
Lookup: RBM

The default is `ZOOM`, which streaks along rays from the centre with the strength set by #Zoom.  `SPIN` streaks
along arcs around the centre with the strength set by #Angle.  Unknown values are rejected with `ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR RADIALBLURFX_SET_Mode(extRadialBlurFX *Self, RBM Value)
{
   if ((Value < RBM::ZOOM) or (Value > RBM::SPIN)) return ERR::OutOfRange;
   return update_effect(Self, Self->Mode, Value);
}

/*********************************************************************************************************************

-FIELD-
OriginRef: Tracks a point on a @Vector in the client's scene.

With a live reference, #CX and #CY are local coordinates on the target.  Percentages select positions
within its local bounds.  A percentage resolves to zero on an empty group.  The default of
50% on both axes selects the centre of the target.

The reference is weak.  If the target is missing, freed or outside the scene, the ordinary field values apply
in the filter's coordinate system.  Assigning a vector or NULL clears #OriginRefName.

-FIELD-
OriginRefName: The scene definition name of the vector to track.

Set this field to an element ID without the leading hash.  The name is resolved at draw time, so the element
may appear later in the document.  An empty string clears #OriginRef.

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feRadialBlur`.  Attributes are named after the fields in lower case, except for `edgeMode` and
`originRef`.  The `mode` is written as `zoom` or `spin`.  Fields at their default values are omitted.  Use
@VectorFilter.EffectXML to include the `in` reference.

-END-

*********************************************************************************************************************/

ERR radialblur_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extRadialBlurFX &)Base;

   Element.Name = "xvg:feRadialBlur";
   if (auto error = Effect.OriginRef.write_xml(Base, Element); error != ERR::Okay) return error;
   if (Effect.Mode IS RBM::SPIN) Element.attribute("mode", "spin");
   for (auto [name, field] : { std::pair { "cx", &Effect.CX }, std::pair { "cy", &Effect.CY } }) {
      if ((not field->scaled()) or (field->Value != 0.5)) write_filter_xml_unit(Element, name, *field);
   }
   if (Effect.Zoom != 0) Element.attribute("zoom", Effect.Zoom);
   if (Effect.Angle != 0) Element.attribute("angle", Effect.Angle);
   if (Effect.EdgeMode != FEM::TRANSPARENT) Element.attribute("edgeMode", filter_xml_edge_name(Effect.EdgeMode));
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Zoom: The full scale sweep of a `ZOOM` blur.
Range: [0,1]

Each pixel averages the input over a range of scale factors about the centre, spanning #Zoom and centred on 1.  For
example, a value of 0.4 samples scale factors from 0.8 to 1.2, so a pixel 100 units from the centre averages the input
from 80 to 120 units along its ray.  The default of 0 copies the input unchanged.  The value must lie between 0 and 1.
This field has no effect in `SPIN` mode.

Non-finite values are rejected with `ERR::InvalidValue` and values outside the range with `ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR RADIALBLURFX_SET_Zoom(extRadialBlurFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0.0, 1.0); error != ERR::Okay) return error;
   return update_effect(Self, Self->Zoom, Value);
}

//********************************************************************************************************************

#include "filter_radialblur_def.c"

using RADIALBLURFX_Origin = filter_origin_fields<extRadialBlurFX>;

static const FieldArray clRadialBlurFXFields[] = {
   { "CX",            FDF_UNIT|FDF_RW, nullptr, RADIALBLURFX_SET_CX },
   { "CY",            FDF_UNIT|FDF_RW, nullptr, RADIALBLURFX_SET_CY },
   { "Zoom",          FDF_DOUBLE|FDF_RW, nullptr, RADIALBLURFX_SET_Zoom },
   { "Angle",         FDF_DOUBLE|FDF_RW, nullptr, RADIALBLURFX_SET_Angle },
   { "Mode",          FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, RADIALBLURFX_SET_Mode, &clRadialBlurFXRBM },
   { "EdgeMode",      FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, RADIALBLURFX_SET_EdgeMode, &clRadialBlurFXFEM },
   // Virtual fields
   { "OriginRef",     FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, RADIALBLURFX_Origin::get_target,
      RADIALBLURFX_Origin::set_target, CLASSID::VECTOR },
   { "OriginRefName", FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, RADIALBLURFX_Origin::get_name,
      RADIALBLURFX_Origin::set_name },
   { "XMLDef",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_radialblurfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::RADIALBLURFX),
      fl::Name("RadialBlurFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clRadialBlurFXActions),
      fl::Fields(clRadialBlurFXFields),
      fl::Size(sizeof(extRadialBlurFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_radialblurfx(const extFilterEffect *Effect)
{
   const auto self = (const extRadialBlurFX *)Effect;
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) { return ((const extRadialBlurFX *)Step.Effect)->sampling(Step); },
      .InputFormat = true,
      .Origin = &self->OriginRef,
      .LocalCoordinates = true
   };
}
