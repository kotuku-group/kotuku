/*********************************************************************************************************************

-CLASS-
DiffusionFX: Reconstructs images from edges, fills gaps or smooths across weighted barriers.

DiffusionFX spreads colours or scalar values across @FilterEffect.Input by solving a diffusion equation over the whole
primitive region.  Unlike a blur, the result can fill an area of any size and can stop cleanly at a boundary.  The
#Mode selects which samples are kept and how the others are derived from them:

<list type="bullet">
<li>`EDGES`, the default, detects the edges of the input, samples the colour on both sides of each one and diffuses
those colours across the remaining area.  Detail weaker than #Threshold is replaced by smooth shading, which gives an
airbrushed appearance.  #EdgeMap can supply the edge strengths.</li>
<li>`INPAINT` keeps the samples selected by #MaskMap, or by the input's alpha if there is no mask, and fills the rest
from them.  Use it to repair holes, or to flood an area from a few strokes of colour.  #BarrierMap can stop the fill
from crossing a boundary.</li>
<li>`BARRIER` smooths the input over a distance of #Radius while preserving its edges.  Barriers are derived from
differences in the input unless #BarrierMap supplies them.  Subtract the result from the input to extract fine
detail.</li>
</list>

`GRADIENT` is reserved for future use and cannot be drawn.

In all modes, #Blur can soften the result after the solve.  If it is mapped, #BlurMode can diffuse the blur radius
from the edges, so that one outline is soft while another remains sharp.

#Blur, #Radius and #BarrierStrength accept parameter maps through @FilterEffect.SetKey() or `xvg:param` children.

The #Radius, #Blur, #EdgeScale and #SampleDistance lengths are measured in @VectorFilter.PrimitiveUnits.  In bounding
box units they are multiples of the normalised diagonal of the client's bounds, and the defaults, which are intended
for user space, are too large to be useful.  Percentages are relative to the normalised diagonal of the filter region.

Colours are diffused with premultiplied alpha, in the colour space chosen by #Interpolation.  #OutputMode selects a
colour or scalar result.  Floating-point vector inputs are not supported.  Non-finite scalar samples are filled in
`INPAINT` mode and are read as zero in the other modes.

SVG documents can use the effect with the `xvg:feDiffusion` element.

-END-

*********************************************************************************************************************/

#include "filter_diffusion.h"

enum diffusion_param : uint16_t { DIFFUSION_RADIUS, DIFFUSION_BLUR, DIFFUSION_STRENGTH };

static constexpr std::array glDiffusionParams {
   filter_param_desc { "Radius", "radius", DIFFUSION_RADIUS, filter_param_kind::UNIT,
      filter_param_cadence::PIXEL, 0.0, std::numeric_limits<double>::infinity(), FEM::CLAMP },
   filter_param_desc { "Blur", "blur", DIFFUSION_BLUR, filter_param_kind::UNIT,
      filter_param_cadence::PIXEL, 0.0, std::numeric_limits<double>::infinity(), FEM::CLAMP },
   filter_param_desc { "BarrierStrength", "barrierStrength", DIFFUSION_STRENGTH, filter_param_kind::DOUBLE,
      filter_param_cadence::PIXEL, 0.0, 1.0, FEM::CLAMP }
};

static constexpr filter_input_contract glDiffusionMap {
   .Kind = filter_input_kind::SCALAR_MAP, .ContributesRegion = false, .Optional = true,
   .XChannel = filter_map_channel::LUMINANCE, .Transfer = filter_map_transfer::LINEAR,
   .TransparentFallback = true, .ValidateProducerFormat = true, .WholeProducer = true
};

class extDiffusionFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::DIFFUSIONFX;
   static constexpr CSTRING CLASS_NAME = "DiffusionFX";
   using create = kt::Create<extDiffusionFX>;

   // Keep the stored fields in registration order, with the eight-byte fields first.
   Unit Radius = Unit(12.0);
   Unit Blur = Unit(0.0);
   Unit EdgeScale = Unit(1.0);
   Unit SampleDistance = Unit(1.5);
   double Threshold = 0.08;
   double LowThreshold = 0.4;
   double MaskThreshold = 0.5;
   double BarrierStrength = 1.0;
   double BarrierSharpness = 1.2;
   double GradientPower = 1.0;
   double GradientGain = 1.0;
   DFM Mode = DFM::EDGES;
   DFB BlurMode = DFB::EDGES;
   GCI Interpolation = GCI::DEFAULT;
   FEM EdgeMode = FEM::CLAMP;
   FOM OutputMode = FOM::IMAGE;
   MCH Channel = MCH::LUMINANCE;
   int BorderPin = 1;

   enum slot { EDGE, MASK, BARRIER };
   filter_named_input Maps[3] = {
      { "EdgeMap", glDiffusionMap, "edgeMap" },
      { "MaskMap", glDiffusionMap, "maskMap" },
      { "BarrierMap", glDiffusionMap, "barrierMap" }
   };

   static bool slot_active(const extFilterEffect *Base, size_t Slot) {
      const auto mode = ((const extDiffusionFX *)Base)->Mode;
      return Slot IS EDGE ? mode IS DFM::EDGES : (mode IS DFM::INPAINT) or (mode IS DFM::BARRIER);
   }

   static bool param_active(const extFilterEffect *Base, uint16_t ID) {
      const auto mode = ((const extDiffusionFX *)Base)->Mode;
      if (ID IS DIFFUSION_RADIUS) return mode IS DFM::BARRIER;
      if (ID IS DIFFUSION_STRENGTH) return (mode IS DFM::INPAINT) or (mode IS DFM::BARRIER);
      return true;
   }

   filter_effect_extension Extension = {
      .Inputs = Maps, .Active = slot_active, .Params = glDiffusionParams, .ParamActive = param_active
   };

   extDiffusionFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }
};

//********************************************************************************************************************

static std::array<int, 4> diffusion_channels(const objBitmap *Bitmap)
{
   if (not Bitmap) return { 0, 1, 2, 3 };
   const auto &f = *Bitmap->ColourFormat;
   return { f.RedPos >> 3, f.GreenPos >> 3, f.BluePos >> 3, f.AlphaPos >> 3 };
}

//********************************************************************************************************************

template<int Channels>
static ERR solve_diffusion(extDiffusionFX *Self, const filter_surface_view &Source, const TClipRectangle<int> &Area,
   filter_diffusion::constraints &Maps, const filter_map_view &EdgeMap, const filter_diffusion::blur_field &Blur,
   double Sigma, double Distance, float *Target, int Stride)
{
   using namespace filter_diffusion;
   const int width = Area.width(), height = Area.height();
   size_t count;
   if (not diffusion::diffusion_checked_texels(width, height, count, MAX_AXIS)) return ERR::AllocMemory;

   const bool edges = Self->Mode IS DFM::EDGES;
   const bool detect = edges or Blur.FromEdges;
   const bool strength = Maps.Strength.Bound or (Maps.Strength.Constant > 0);
   const bool weighted = (Self->Mode IS DFM::BARRIER) or (Maps.Barrier.Source.Data and strength);
   const bool bypass = (Self->Mode IS DFM::BARRIER) and (not Maps.Radius.Bound) and (Maps.Radius.Constant IS 0);
   const bool smooth = (Sigma > 0) and (detect or
      ((Self->Mode IS DFM::BARRIER) and not bypass and not Maps.Barrier.Source.Data and strength));

   if (smooth and (Sigma > MAX_AXIS)) return ERR::OutOfRange;

   auto pool = diffusion::parallel_grid(width, height) ? filter_thread_pool() : nullptr;
   const size_t sharp_bytes = count * Channels * sizeof(float);
   size_t bytes = bypass and not detect ? sharp_bytes : workspace_bytes<Channels>(width, height, weighted);

   if (detect) {
      const size_t detector = count * (sizeof(edge_sample) + sizeof(int));
      bytes = std::max(bytes, level_bytes<Channels>(width, height, weighted) + detector);
   }
   else if (smooth) bytes = std::max(bytes, level_bytes<Channels>(width, height, weighted) + sharp_bytes);

   if (Blur.active()) bytes = std::max(bytes, Blur.bytes<Channels>(width, height, pool));

   const size_t flags = detect ? mask_bytes(count) : 0;
   uint8_t *storage;
   if (auto error = get_filter_scratch(Self, flags + bytes, storage); error != ERR::Okay) return error;

   std::span<uint8_t> crests(storage, detect ? count : 0);
   storage += flags;
   std::pmr::monotonic_buffer_resource workspace(storage, bytes, std::pmr::null_memory_resource());
   std::vector<level<Channels>> pyramid;
   pyramid.reserve(std::bit_width(unsigned(MAX_AXIS)));
   auto &fine = pyramid.emplace_back(&workspace);

   if (bypass and not detect) fine.solution.resize(count * Channels);
   else if (not fine.resize(width, height, weighted, MAX_AXIS)) return ERR::AllocMemory;

   const bool hdr = not Self->Target and (Channels IS 4);
   const bool lab = Self->Interpolation IS GCI::OKLAB;
   const colour_space space { lab or hdr or (Source.Format IS filter_surface_format::RGBA_F32) or
      (effect_colour_space(Self) IS VCS::LINEAR_RGB), lab };

   if constexpr (Channels IS 1) {
      const bool linear = (Self->Channel IS MCH::LUMINANCE) or (effect_colour_space(Self) IS VCS::LINEAR_RGB);
      const filter_map_view scalar { Source, { .Kind = filter_input_kind::SCALAR_MAP,
         .XChannel = map_channel(Self->Channel),
         .Transfer = linear ? filter_map_transfer::LINEAR : filter_map_transfer::STORED,
         .Fallback = { INVALID_FILTER_SAMPLE, 0 } } };
      const map_reader read(scalar);

      diffusion::diffusion_parallel_rows(height, width, [&](int Start, int End) {
         for (int y = Start; y < End; y++) {
            for (int x = 0; x < width; x++) {
               const float value = read(Maps.OriginX + x, Maps.OriginY + y);
               fine.solution[y * width + x] = Maps.Inpaint ? value : finite_hdr(value);
            }
         }
      }, pool);
   }
   else {
      const auto [sr, sg, sb, sa] = diffusion_channels(Source.Bitmap);
      const auto &linear = filter_linear_lut();

      diffusion::diffusion_parallel_rows(height, width, [&](int Start, int End) {
         for (int y = Start; y < End; y++) {
            const int sy = Maps.OriginY + y - Source.OriginY;
            for (int x = 0; x < width; x++) {
               const int sx = Maps.OriginX + x - Source.OriginX;
               if (not Source.Valid.hit_test(sx, sy)) continue;
               auto out = fine.solution.data() + 4 * (y * width + x);

               if (Source.Format IS filter_surface_format::RGBA_F32) {
                  const auto src = (const float *)Source.row(sy) + 4 * sx;
                  space.prepare(out, src[0], src[1], src[2], src[3]);
               }
               else {
                  const auto src = Source.row(sy) + 4 * sx;
                  auto read = [&](int C) { return space.Linear ? linear[src[C]] : src[C] / 255.0f; };
                  space.prepare(out, read(sr), read(sg), read(sb), src[sa] / 255.0f);
               }
            }
         }
      }, pool);
   }

   // The detector releases its scratch before the solver uses the queue alongside the coarse levels.
   auto tail = storage + bytes - count * sizeof(int);
   std::span<int> queue((int *)tail, count);
   const double response = smooth ? smooth_guide(fine, (float *)(storage + bytes - sharp_bytes),
      Sigma, Self->EdgeMode, pool) : 1;
   bool seeded = not bypass;
   bool linked = false;
   float minimum = 0, maximum = 0;

   if constexpr (Channels IS 1) {
      // A curved crest can overshoot on the discrete grid. Preserve the input height range, including
      // negative heights and values above one. Transparent sampling also admits zero.

      if (edges) {
         const auto bounds = std::minmax_element(fine.solution.begin(), fine.solution.end());
         const bool clear = Self->EdgeMode IS FEM::TRANSPARENT;
         minimum = clear ? std::min(*bounds.first, 0.0f) : *bounds.first;
         maximum = clear ? std::max(*bounds.second, 0.0f) : *bounds.second;
      }
   }

   if (detect) {
      auto samples = (edge_sample *)(tail - count * sizeof(edge_sample));
      const edge_field field { width, height, Self->EdgeMode, { samples, count }, crests };
      field.detect<Channels>(smooth ? fine.rhs.data() : fine.solution.data(), response, EdgeMap,
         Maps.OriginX, Maps.OriginY, pool);

      linked = field.link(Self->Threshold, Self->LowThreshold, queue, pool);

      if (edges) seeded = field.deposit(fine, Distance, Self->BorderPin, { (float *)tail, count });
      else if (Maps.Inpaint and smooth) std::ranges::fill(fine.rhs, 0.0f);
   }

   if (not edges and not bypass) {
      Maps.build(fine, smooth, pool);
      if (Maps.Inpaint) seeded = std::ranges::find(fine.mask, 255) != fine.mask.end();
   }

   if (seeded) {
      diffusion::DiffusionTolerance tolerance;
      if ((Channels IS 4) and not hdr and (Self->OutputMode IS FOM::IMAGE)) {
         tolerance = diffusion::DiffusionTolerance::image();
      }
      if (diffusion::diffusion_solve_multigrid(pyramid, pool, queue, tolerance) < 0) return ERR::AllocMemory;
      if (std::ranges::any_of(pyramid.front().solution, [](float Value) { return not std::isfinite(Value); })) {
         return ERR::InvalidValue;
      }
   }

   // Solution is the first allocation. Destroy every other plane before reusing the tail for reblur.

   auto pixels = std::move(pyramid.front().solution);
   pyramid.clear();
   const auto [dr, dg, db, da] = diffusion_channels(Self->Target);
   auto write = [&](size_t I, const float *Pixel) {
      const int tx = Area.left + int(I % width), ty = Area.top + int(I / width);

      if constexpr (Channels IS 1) {
         Target[ty * Stride + tx] = edges ? std::clamp(Pixel[0], minimum, maximum) : Pixel[0];
      }
      else {
         const auto colour = space.straight(Pixel, hdr);

         if (hdr) write_hdr_pixel(Target + ty * Stride + 4 * tx, colour.r, colour.g, colour.b, colour.a);
         else {
            auto dst = Self->Target->Data + ty * Self->Target->LineWidth + 4 * tx;
            dst[da] = uint8_t(colour.a * 255 + 0.5);
            dst[dr] = dst[da] ? space.encode(colour.r) : 0;
            dst[dg] = dst[da] ? space.encode(colour.g) : 0;
            dst[db] = dst[da] ? space.encode(colour.b) : 0;
         }
      }
   };

   if (Blur.active()) {
      std::span<float> temp((float *)(storage + sharp_bytes), (bytes - sharp_bytes) / sizeof(float));
      if (not linked) crests = {};
      if (not Blur.apply<Channels>(width, height, pixels, temp, crests, write, pool)) return ERR::AllocMemory;
   }
   else {
      diffusion::diffusion_parallel_rows(height, width, [&](int Start, int End) {
         for (int i = Start * width; i < End * width; i++) write(i, pixels.data() + i * Channels);
      }, pool);
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR draw_diffusion(extDiffusionFX *Self, const filter_step &Step)
{
   filter_surface_view source;

   if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;

   if (not active_filter_step(Self)) return ERR::InvalidState;

   if ((source.Format IS filter_surface_format::VECTOR_F32) or (source.Alpha != filter_alpha::STRAIGHT)) {
      return ERR::NoSupport;
   }

   const auto &render = *Self->Filter->Render;
   filter_diffusion::constraints maps {};
   maps.Inpaint = Self->Mode IS DFM::INPAINT;
   maps.MaskThreshold = Self->MaskThreshold;
   maps.Threshold = Self->Threshold;
   maps.Sharpness = Self->BarrierSharpness;
   filter_map_view edge_map;

   auto read_map = [&](extDiffusionFX::slot Slot, filter_map_view &Map) {
      const auto &input = Self->Maps[Slot];
      if (auto error = get_filter_map(Self, input.Name, Map); error != ERR::Okay) return error;
      if (not active_filter_step(Self)) return ERR::InvalidState;
      if ((input.Source IS VSF::ALPHA) or (input.Source IS VSF::BKGD_ALPHA)) {
         Map.Contract.XChannel = filter_map_channel::ALPHA;
      }
      return ERR::Okay;
   };

   if (Self->Mode IS DFM::EDGES) {
      if (auto error = read_map(extDiffusionFX::EDGE, edge_map); error != ERR::Okay) return error;
   }
   else {
      if (auto error = read_map(extDiffusionFX::MASK, maps.Mask); error != ERR::Okay) return error;
      if (auto error = read_map(extDiffusionFX::BARRIER, maps.Barrier); error != ERR::Okay) return error;
   }

   if (maps.Inpaint and not maps.Mask.Source.Data and (Step.Format IS filter_surface_format::SCALAR_F32) and
       (source.Format != filter_surface_format::SCALAR_F32)) {
      maps.Mask.Source = source;
      maps.Mask.Contract.XChannel = filter_map_channel::ALPHA;
   }

   const auto [sx, sy] = render.primitive_scales(true);
   const double scale = filter_render_context::uniform_scale(render.Transform);
   const double unit = scale * filter_render_context::normalised_diagonal(sx, sy);
   const double percent = scale * filter_render_context::normalised_diagonal(render.FilterRegion.width(),
      render.FilterRegion.height());
   const auto length = [&](const Unit &Value) { return Value.Value * (Value.scaled() ? percent : unit); };

   if (auto error = prepare_param_sampler(Self, DIFFUSION_STRENGTH, Self->BarrierStrength, maps.Strength);
       error != ERR::Okay) return error;

   if (not active_filter_step(Self)) return ERR::InvalidState;

   if (Self->Mode IS DFM::BARRIER) {
      if (auto error = prepare_param_sampler(Self, DIFFUSION_RADIUS, length(Self->Radius), maps.Radius, percent, unit);
          error != ERR::Okay) return error;
      if (not active_filter_step(Self)) return ERR::InvalidState;
   }

   filter_diffusion::blur_field blur {};
   if (auto error = prepare_param_sampler(Self, DIFFUSION_BLUR, length(Self->Blur), blur.Sampler, percent, unit);
       error != ERR::Okay) return error;

   if (not active_filter_step(Self)) return ERR::InvalidState;

   blur.FromEdges = blur.Sampler.Bound and (Self->BlurMode IS DFB::EDGES);

   filter_surface_view layout;
   float *target = nullptr;
   if (Self->Target) {
      const auto &clip = Self->Target->Clip;
      layout.Valid = { clip.Left, clip.Top, clip.Right, clip.Bottom };
   }
   else if (auto error = get_filter_float_target(Self, Step.Format, layout, target); error != ERR::Okay) return error;

   auto region = Step.Subregion;
   region.shrinking(render.FilterRegion);
   const auto area = filter_producer_region(render.Transform, filter_coverage_region(render, region), layout.Valid);
   if (not area.valid()) return ERR::Okay;

   maps.OriginX = render.VectorClip.left + area.left;
   maps.OriginY = render.VectorClip.top + area.top;
   const int stride = layout.Stride / sizeof(float);
   blur.OriginX = maps.OriginX;
   blur.OriginY = maps.OriginY;
   const double sigma = length(Self->EdgeScale);
   const double distance = std::min(length(Self->SampleDistance), double(std::max(area.width(), area.height())));

   if (Step.Format IS filter_surface_format::SCALAR_F32) {
      return solve_diffusion<1>(Self, source, area, maps, edge_map, blur, sigma, distance, target, stride);
   }

   return solve_diffusion<4>(Self, source, area, maps, edge_map, blur, sigma, distance, target, stride);
}

/*********************************************************************************************************************
-ACTION-
Draw: Solve the diffusion equation over the filter region.

The equation is solved for the entire primitive region, as every sample can influence the whole result.  The region
is limited to 4096 device pixels on each axis, and large regions can also exceed the working storage that is available
to a filter.  Lower the @FilterEffect.ResolutionScale to reduce both the storage and the processing time.

-ERRORS-
Okay
AllocMemory: The region exceeds 4096 pixels on an axis, or the solver needs more storage than the filter allows.
InvalidState: The effect is not being rendered by its filter.
NoSupport: The #Mode is `GRADIENT`, or the input is a floating-point vector field.
OutOfRange: The #EdgeScale exceeds 4096 device pixels.
-END-
*********************************************************************************************************************/

static ERR DIFFUSIONFX_Draw(extDiffusionFX *Self, struct acDraw *)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   if (Self->Mode IS DFM::GRADIENT) return ERR::NoSupport;
   return draw_diffusion(Self, *step);
}

/*********************************************************************************************************************

-FIELD-
BarrierMap: Optional map of barriers that block diffusion.

Each value is the opacity of a barrier on all four sides of its pixel, from 0 (open) to 1 (sealed), and is multiplied
by #BarrierStrength.  Where two neighbours differ, the stronger barrier applies.  Values are limited to the range
0 - 1, and missing samples are open.  A sealed line of pixels isolates the areas on either side of it, including when
the line is diagonal.

In `BARRIER` mode the map replaces the barriers that are derived from the input, so #Threshold, #BarrierSharpness and
#EdgeScale no longer affect them.  In `INPAINT` mode there are no barriers without a map.  A sealed area that contains
no fixed samples keeps its input.  The `EDGES` mode ignores this field.

The effect must precede this one in the same @VectorFilter and produce a colour image or scalar field.  Colour images
are read as linear luminance.  Setting this field changes #BarrierMapType to `REFERENCE`, or to `NONE` if the value is
`NULL`.  The reference is cleared automatically if the referenced effect is freed.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_GET_BarrierMap(extDiffusionFX *Self, objFilterEffect **Value)
{
   *Value = Self->Maps[extDiffusionFX::BARRIER].Reference;
   return ERR::Okay;
}

static ERR DIFFUSIONFX_SET_BarrierMap(extDiffusionFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, "BarrierMap", Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
BarrierMapType: Selects the source of the #BarrierMap.
Lookup: VSF

The default is `NONE`.  The accepted sources are described in #EdgeMapType.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_GET_BarrierMapType(extDiffusionFX *Self, VSF &Value)
{
   Value = Self->Maps[extDiffusionFX::BARRIER].Source;
   return ERR::Okay;
}

static ERR DIFFUSIONFX_SET_BarrierMapType(extDiffusionFX *Self, VSF Value)
{
   if (Value IS VSF::PREVIOUS) {
      if (Self->Prev) return DIFFUSIONFX_SET_BarrierMap(Self, Self->Prev);
      Value = VSF::GRAPHIC;
   }
   if ((Value < VSF::NONE) or (Value > VSF::PREVIOUS)) return ERR::OutOfRange;
   return set_named_filter_input(Self, "BarrierMap", Value, Self->Maps[extDiffusionFX::BARRIER].Reference);
}

/*********************************************************************************************************************

-FIELD-
BarrierSharpness: Controls how abruptly automatic barriers respond to contrast.
Range: [0.25,4]

This is the exponent applied to the ratio between a difference in the input and the #Threshold.  High values give a
distinct cut-off, smoothing differences below the threshold freely and blocking those above it.  Low values give a
gradual transition.  The default is 1.2.

This field applies to `BARRIER` mode when #BarrierMap is not set.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_BarrierSharpness(extDiffusionFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0.25, 4); error != ERR::Okay) return error;
   return update_effect(Self, Self->BarrierSharpness, Value);
}

/*********************************************************************************************************************

-FIELD-
BarrierStrength: Opacity of the barriers.
Range: [0,1]

A value of 0 removes the barriers, allowing diffusion to cross any edge.  The default of 1 applies them in full.  This
field applies to both automatic barriers and #BarrierMap, and has no effect in `EDGES` mode.

The strength can be varied by pixel with a parameter map.  See @FilterEffect.SetKey().

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_BarrierStrength(extDiffusionFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0, 1); error != ERR::Okay) return error;
   return update_effect(Self, Self->BarrierStrength, Value);
}

/*********************************************************************************************************************

-FIELD-
Blur: Standard deviation of a Gaussian blur that is applied after the solve.
Range: [0,)

The default of 0 disables the blur.  Values are limited to the length of the region's longer axis.

The blur can be varied by pixel with a parameter map, which #BlurMode interprets.  See @FilterEffect.SetKey().

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_Blur(extDiffusionFX *Self, Unit &Value)
{
   if (auto error = filter_check_unit(Value, 0); error != ERR::Okay) return error;
   return update_effect(Self, Self->Blur, Value);
}

/*********************************************************************************************************************

-FIELD-
BlurMode: Selects how a mapped #Blur is interpreted.
Lookup: DFB

`EDGES`, the default, reads the map only at detected edges and diffuses those values across the area between them.
This softens each edge independently, without needing a map that covers its surroundings.  `FIELD` uses the map's
value at every pixel.

Edges are detected in the input with #Threshold, #LowThreshold and #EdgeScale in every #Mode.  If there are none, the
map is used as in `FIELD` mode.  This field has no effect on a constant blur.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_BlurMode(extDiffusionFX *Self, DFB Value)
{
   if ((Value < DFB::EDGES) or (Value > DFB::FIELD)) return ERR::OutOfRange;
   return update_effect(Self, Self->BlurMode, Value);
}

/*********************************************************************************************************************

-FIELD-
BorderPin: Fixes the border of the region to the input during edge reconstruction.
Range: [0,1]

When set to 1, the default, the outermost pixels keep their input colour and contribute to the fill, except where an
edge has already supplied a colour.  When set to 0, the border is filled from the edges alone.

This field also determines the result if no edges are detected.  A value of 1 fills the region from its border, while 0
fills it with the mean of the input.  It applies only to `EDGES` mode.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_BorderPin(extDiffusionFX *Self, int Value)
{
   if ((Value < 0) or (Value > 1)) return ERR::OutOfRange;
   return update_effect(Self, Self->BorderPin, Value);
}

/*********************************************************************************************************************

-FIELD-
Channel: Selects the component of a colour input that supplies a scalar result.
Lookup: MCH

The default is `LUMINANCE`, which is computed in linear light.  The red, green and blue channels are converted to
linear light only if the effect's @FilterEffect.ColourSpace is linear.

This field applies when a colour input is used with an #OutputMode of `SCALAR`.  It is ignored for scalar inputs.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_Channel(extDiffusionFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   return update_effect(Self, Self->Channel, Value);
}

/*********************************************************************************************************************

-FIELD-
EdgeMap: Optional map of edge strengths for `EDGES` mode.

The map replaces the contrast that is measured from the input, so that edges can be drawn, removed or emphasised
independently of the image.  Edges follow the ridges of the map and are compared with #Threshold.  Negative and
missing samples are read as zero.

The input still supplies the colours on both sides of each edge, and the direction that the edge faces.  Where the
input is flat, the direction is estimated from the map.

The effect must precede this one in the same @VectorFilter and produce a colour image or scalar field.  Colour images
are read as linear luminance.  Setting this field changes #EdgeMapType to `REFERENCE`, or to `NONE` if the value is
`NULL`.  The reference is cleared automatically if the referenced effect is freed.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_GET_EdgeMap(extDiffusionFX *Self, objFilterEffect **Value)
{
   *Value = Self->Maps[extDiffusionFX::EDGE].Reference;
   return ERR::Okay;
}

static ERR DIFFUSIONFX_SET_EdgeMap(extDiffusionFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, "EdgeMap", Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
EdgeMapType: Selects the source of the #EdgeMap.
Lookup: VSF

The default is `NONE`, which leaves the map unset.  Use `GRAPHIC`, `ALPHA`, `BKGD` or `BKGD_ALPHA` to read the map from
a standard source, replacing any existing reference.  The alpha sources supply their alpha channel and the others
supply linear luminance.  `PREVIOUS` selects the preceding effect or, for the first effect, `GRAPHIC`.  Paint sources
are not supported.

The type changes to `REFERENCE` when #EdgeMap is set.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_GET_EdgeMapType(extDiffusionFX *Self, VSF &Value)
{
   Value = Self->Maps[extDiffusionFX::EDGE].Source;
   return ERR::Okay;
}

static ERR DIFFUSIONFX_SET_EdgeMapType(extDiffusionFX *Self, VSF Value)
{
   if (Value IS VSF::PREVIOUS) {
      if (Self->Prev) return DIFFUSIONFX_SET_EdgeMap(Self, Self->Prev);
      Value = VSF::GRAPHIC;
   }
   if ((Value < VSF::NONE) or (Value > VSF::PREVIOUS)) return ERR::OutOfRange;
   return set_named_filter_input(Self, "EdgeMap", Value, Self->Maps[extDiffusionFX::EDGE].Reference);
}

/*********************************************************************************************************************

-FIELD-
EdgeMode: Controls samples beyond the region when detecting edges and automatic barriers.
Lookup: FEM

The default is `CLAMP`.  `TRANSPARENT` treats the surroundings as empty, so the border of an opaque input can be
detected as an edge.  Use `REPEAT` for an input that tiles.  This field does not connect opposite sides of the region
during the solve.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_EdgeMode(extDiffusionFX *Self, FEM Value)
{
   if ((Value < FEM::TRANSPARENT) or (Value > FEM::MIRROR)) return ERR::OutOfRange;
   return update_effect(Self, Self->EdgeMode, Value);
}

/*********************************************************************************************************************

-FIELD-
EdgeScale: Standard deviation of the smoothing used to detect edges and automatic barriers.
Range: [0,32]

Increase this value to ignore noise and fine texture.  Only the detection is smoothed, and the colours are always
taken from the original input.  A value of 0 disables smoothing and the default is 1.

The contrast of an edge is corrected for the smoothing, so #Threshold does not need to be lowered in `EDGES` mode.
Automatic barriers are not corrected, and weaken as the scale increases.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_EdgeScale(extDiffusionFX *Self, Unit &Value)
{
   if (auto error = filter_check_range(Value.Value, 0, 32); error != ERR::Okay) return error;
   return update_effect(Self, Self->EdgeScale, Value);
}

/*********************************************************************************************************************

-FIELD-
GradientGain: Reserved for the `GRADIENT` mode.
Range: [0,4]

This value is stored and serialised but has no effect on rendering.  The default is 1.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_GradientGain(extDiffusionFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0, 4); error != ERR::Okay) return error;
   return update_effect(Self, Self->GradientGain, Value);
}

/*********************************************************************************************************************

-FIELD-
GradientPower: Reserved for the `GRADIENT` mode.
Range: [0.1,3]

This value is stored and serialised but has no effect on rendering.  The default is 1.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_GradientPower(extDiffusionFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0.1, 3); error != ERR::Okay) return error;
   return update_effect(Self, Self->GradientPower, Value);
}

/*********************************************************************************************************************

-FIELD-
Interpolation: Selects the colour space in which colours are diffused.
Lookup: GCI

`DEFAULT` uses the effect's @FilterEffect.ColourSpace, or linear RGB if the result is a floating-point image.  `OKLAB`
gives perceptually even transitions between hues.  Other values are rejected with `ERR::InvalidValue`.

Contrast is measured in the same space, so #Threshold may need to be adjusted after changing this field.  Scalar
results are not affected.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_Interpolation(extDiffusionFX *Self, GCI Value)
{
   if ((Value != GCI::DEFAULT) and (Value != GCI::OKLAB)) return ERR::InvalidValue;
   return update_effect(Self, Self->Interpolation, Value);
}

/*********************************************************************************************************************

-FIELD-
LowThreshold: Sets the contrast at which an edge can continue, as a proportion of #Threshold.
Range: [0,1]

An edge must reach #Threshold at some point along its length, and is then followed for as long as its contrast is at
least `Threshold * LowThreshold`.  Lower values join broken outlines without admitting isolated weak edges.  A value of
1 disables this behaviour.  The default is 0.4.

This field has no effect on automatic barriers.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_LowThreshold(extDiffusionFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0, 1); error != ERR::Okay) return error;
   return update_effect(Self, Self->LowThreshold, Value);
}

/*********************************************************************************************************************

-FIELD-
MaskMap: Optional map of the input samples to preserve.

In `INPAINT` mode, samples with a mask value of at least #MaskThreshold are fixed and all others are filled.  Without
a map, colour inputs are masked by their alpha channel, and scalar inputs fix every value other than zero.  If no
samples are fixed, the input is unchanged.

In `BARRIER` mode, the mask controls how strongly each pixel is held to its original value.  A value of 1 has no
effect, lower values increase the smoothing, and 0 derives the pixel entirely from its neighbours.  Avoid a mask that
is 0 throughout, because nothing then anchors the result to the input.  The `EDGES` mode ignores this field.

Values are limited to the range 0 - 1, and missing samples are read as zero.

The effect must precede this one in the same @VectorFilter and produce a colour image or scalar field.  Colour images
are read as linear luminance.  Setting this field changes #MaskMapType to `REFERENCE`, or to `NONE` if the value is
`NULL`.  The reference is cleared automatically if the referenced effect is freed.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_GET_MaskMap(extDiffusionFX *Self, objFilterEffect **Value)
{
   *Value = Self->Maps[extDiffusionFX::MASK].Reference;
   return ERR::Okay;
}

static ERR DIFFUSIONFX_SET_MaskMap(extDiffusionFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, "MaskMap", Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
MaskMapType: Selects the source of the #MaskMap.
Lookup: VSF

The default is `NONE`.  The accepted sources are described in #EdgeMapType.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_GET_MaskMapType(extDiffusionFX *Self, VSF &Value)
{
   Value = Self->Maps[extDiffusionFX::MASK].Source;
   return ERR::Okay;
}

static ERR DIFFUSIONFX_SET_MaskMapType(extDiffusionFX *Self, VSF Value)
{
   if (Value IS VSF::PREVIOUS) {
      if (Self->Prev) return DIFFUSIONFX_SET_MaskMap(Self, Self->Prev);
      Value = VSF::GRAPHIC;
   }
   if ((Value < VSF::NONE) or (Value > VSF::PREVIOUS)) return ERR::OutOfRange;
   return set_named_filter_input(Self, "MaskMap", Value, Self->Maps[extDiffusionFX::MASK].Reference);
}

/*********************************************************************************************************************

-FIELD-
MaskThreshold: The mask or alpha value at which a sample is fixed in `INPAINT` mode.
Range: [0,1]

Samples at or above this value are kept and those below it are filled.  Use a value of 1 to replace anti-aliased
pixels around a hole, so that their partial transparency does not spread into the fill.  A value of 0 fixes every
sample.  The default is 0.5.

This field is not used for scalar inputs that have no #MaskMap.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_MaskThreshold(extDiffusionFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0, 1); error != ERR::Okay) return error;
   return update_effect(Self, Self->MaskThreshold, Value);
}

/*********************************************************************************************************************

-FIELD-
Mode: Selects the diffusion method.
Lookup: DFM

Refer to the class description for an overview of each mode.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_Mode(extDiffusionFX *Self, DFM Value)
{
   if ((Value < DFM::EDGES) or (Value > DFM::GRADIENT)) return ERR::OutOfRange;
   if ((Self->Mode != Value) and Self->Filter) Self->Filter->GraphRevision++;
   return update_effect(Self, Self->Mode, Value);
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects the format of the result.
Lookup: FOM

`IMAGE`, the default, produces a colour image at the filter's @VectorFilter.Precision.  `HDR` always produces linear
floating-point colour, retaining values outside the range 0 - 1.  Both require a colour input.

`SCALAR` produces a floating-point field from a scalar input or from one #Channel of a colour input.  In `EDGES` mode
the field is limited to the range of the input's values.

`NATIVE` uses the format of the input effect, or an 8-bit image for a standard source.  `VECTOR` is not supported.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_OutputMode(extDiffusionFX *Self, FOM Value)
{
   using enum filter_surface_format;
   if ((Value != FOM::IMAGE) and (Value != FOM::NATIVE) and (Value != FOM::SCALAR) and (Value != FOM::HDR)) {
      return ERR::OutOfRange;
   }
   if (Self->OutputMode != Value) {
      Self->Extension.Format = Value IS FOM::SCALAR ? SCALAR_F32 : Value IS FOM::HDR ? RGBA_F32 : RGBA8;
      if (Self->Filter) Self->Filter->GraphRevision++;
   }
   return update_effect(Self, Self->OutputMode, Value);
}

/*********************************************************************************************************************

-FIELD-
Radius: The distance over which `BARRIER` mode smooths the input.
Range: [0,)

Larger values remove broader features, subject to the barriers.  A value of 0 preserves the input.  The default is 12.

The radius can be varied by pixel with a parameter map.  Pixels with a radius of 0 keep their input value, while still
influencing their neighbours.  See @FilterEffect.SetKey().

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_Radius(extDiffusionFX *Self, Unit &Value)
{
   if (auto error = filter_check_unit(Value, 0); error != ERR::Okay) return error;
   return update_effect(Self, Self->Radius, Value);
}

/*********************************************************************************************************************

-FIELD-
SampleDistance: The distance from an edge at which the colours on either side are sampled.
Range: [0.5,16]

Increase this value for soft or anti-aliased edges, so that the samples are taken beyond the transition.  The distance
is shortened automatically where it would reach another edge.  The default is 1.5.

The range applies to the value as written, so percentages below 50% are rejected.  This field applies only to `EDGES`
mode.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_SampleDistance(extDiffusionFX *Self, Unit &Value)
{
   if (auto error = filter_check_range(Value.Value, 0.5, 16); error != ERR::Okay) return error;
   return update_effect(Self, Self->SampleDistance, Value);
}

/*********************************************************************************************************************

-FIELD-
Threshold: The contrast at which edges and automatic barriers are formed.
Range: [0,4]

In `EDGES` mode this is the smallest step that can start an edge.  Lower values retain more of the input's detail.  In
`BARRIER` mode it is the difference between adjacent pixels at which a barrier of full strength halves the diffusion.
Lower values preserve weaker transitions.

For colours, contrast is the combined difference of all premultiplied channels, including alpha, in the space chosen by
#Interpolation.  In RGB, a step from 0 to 1 in a single channel has a contrast of 1.  For scalar results, it is a
difference in the field's own values.  The default is 0.08.

*********************************************************************************************************************/

static ERR DIFFUSIONFX_SET_Threshold(extDiffusionFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0, 4); error != ERR::Okay) return error;
   return update_effect(Self, Self->Threshold, Value);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes this effect as an `xvg:feDiffusion` primitive.

The attributes are named after the fields and omitted at their default values.  Use @VectorFilter.EffectXML to include
input references and parameter maps.

-END-

*********************************************************************************************************************/

ERR diffusion_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &fx = (const extDiffusionFX &)Base;
   Element.Name = "xvg:feDiffusion";
   if (fx.Mode IS DFM::INPAINT) Element.attribute("mode", "inpaint");
   else if (fx.Mode IS DFM::BARRIER) Element.attribute("mode", "barrier");
   else if (fx.Mode IS DFM::GRADIENT) Element.attribute("mode", "gradient");
   if (fx.Radius.scaled() or (fx.Radius.Value != 12.0)) {
      write_filter_xml_unit(Element, "radius", fx.Radius);
   }
   if (fx.Blur.scaled() or (fx.Blur.Value != 0.0)) {
      write_filter_xml_unit(Element, "blur", fx.Blur);
   }
   if (fx.EdgeScale.scaled() or (fx.EdgeScale.Value != 1.0)) {
      write_filter_xml_unit(Element, "edgeScale", fx.EdgeScale);
   }
   if (fx.SampleDistance.scaled() or (fx.SampleDistance.Value != 1.5)) {
      write_filter_xml_unit(Element, "sampleDistance", fx.SampleDistance);
   }
   if (fx.Threshold != 0.08) Element.attribute("threshold", fx.Threshold);
   if (fx.LowThreshold != 0.4) Element.attribute("lowThreshold", fx.LowThreshold);
   if (fx.MaskThreshold != 0.5) Element.attribute("maskThreshold", fx.MaskThreshold);
   if (fx.BarrierStrength != 1.0) Element.attribute("barrierStrength", fx.BarrierStrength);
   if (fx.BarrierSharpness != 1.2) Element.attribute("barrierSharpness", fx.BarrierSharpness);
   if (fx.GradientPower != 1.0) Element.attribute("gradientPower", fx.GradientPower);
   if (fx.GradientGain != 1.0) Element.attribute("gradientGain", fx.GradientGain);
   if (fx.BlurMode IS DFB::FIELD) Element.attribute("blurMode", "field");
   if (fx.Interpolation IS GCI::OKLAB) Element.attribute("interpolation", "oklab");
   if (fx.EdgeMode != FEM::CLAMP) Element.attribute("edgeMode", filter_xml_edge_name(fx.EdgeMode));
   if (fx.OutputMode IS FOM::SCALAR) Element.attribute("outputMode", "scalar");
   else if (fx.OutputMode IS FOM::NATIVE) Element.attribute("outputMode", "native");
   else if (fx.OutputMode IS FOM::HDR) Element.attribute("outputMode", "hdr");
   write_filter_xml_channel(Element, "channel", fx.Channel, MCH::LUMINANCE);
   if (not fx.BorderPin) Element.attribute("borderPin", "false");
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_diffusion_def.c"

static const FieldArray clDiffusionFXFields[] = {
   { "Radius",           FDF_UNIT|FDF_RW, nullptr, DIFFUSIONFX_SET_Radius },
   { "Blur",             FDF_UNIT|FDF_RW, nullptr, DIFFUSIONFX_SET_Blur },
   { "EdgeScale",        FDF_UNIT|FDF_RW, nullptr, DIFFUSIONFX_SET_EdgeScale },
   { "SampleDistance",   FDF_UNIT|FDF_RW, nullptr, DIFFUSIONFX_SET_SampleDistance },
   { "Threshold",        FDF_DOUBLE|FDF_RW, nullptr, DIFFUSIONFX_SET_Threshold },
   { "LowThreshold",     FDF_DOUBLE|FDF_RW, nullptr, DIFFUSIONFX_SET_LowThreshold },
   { "MaskThreshold",    FDF_DOUBLE|FDF_RW, nullptr, DIFFUSIONFX_SET_MaskThreshold },
   { "BarrierStrength",  FDF_DOUBLE|FDF_RW, nullptr, DIFFUSIONFX_SET_BarrierStrength },
   { "BarrierSharpness", FDF_DOUBLE|FDF_RW, nullptr, DIFFUSIONFX_SET_BarrierSharpness },
   { "GradientPower",    FDF_DOUBLE|FDF_RW, nullptr, DIFFUSIONFX_SET_GradientPower },
   { "GradientGain",     FDF_DOUBLE|FDF_RW, nullptr, DIFFUSIONFX_SET_GradientGain },
   { "Mode",             FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, DIFFUSIONFX_SET_Mode, &clDiffusionFXDFM },
   { "BlurMode",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, DIFFUSIONFX_SET_BlurMode, &clDiffusionFXDFB },
   { "Interpolation",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, DIFFUSIONFX_SET_Interpolation, &clDiffusionFXGCI },
   { "EdgeMode",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, DIFFUSIONFX_SET_EdgeMode, &clDiffusionFXFEM },
   { "OutputMode",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, DIFFUSIONFX_SET_OutputMode, &clDiffusionFXFOM },
   { "Channel",          FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, DIFFUSIONFX_SET_Channel, &clDiffusionFXMCH },
   { "BorderPin",        FDF_INT|FDF_RW, nullptr, DIFFUSIONFX_SET_BorderPin },
   // Virtual fields
   { "EdgeMap",          FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, DIFFUSIONFX_GET_EdgeMap, DIFFUSIONFX_SET_EdgeMap, CLASSID::FILTEREFFECT },
   { "EdgeMapType",      FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, DIFFUSIONFX_GET_EdgeMapType, DIFFUSIONFX_SET_EdgeMapType, &clDiffusionFXVSF },
   { "MaskMap",          FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, DIFFUSIONFX_GET_MaskMap, DIFFUSIONFX_SET_MaskMap, CLASSID::FILTEREFFECT },
   { "MaskMapType",      FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, DIFFUSIONFX_GET_MaskMapType, DIFFUSIONFX_SET_MaskMapType, &clDiffusionFXVSF },
   { "BarrierMap",       FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, DIFFUSIONFX_GET_BarrierMap, DIFFUSIONFX_SET_BarrierMap, CLASSID::FILTEREFFECT },
   { "BarrierMapType",   FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, DIFFUSIONFX_GET_BarrierMapType, DIFFUSIONFX_SET_BarrierMapType, &clDiffusionFXVSF },
   { "XMLDef",           FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_diffusionfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::DIFFUSIONFX),
      fl::Name("DiffusionFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clDiffusionFXActions),
      fl::Fields(clDiffusionFXFields),
      fl::Size(sizeof(extDiffusionFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_diffusionfx(const extFilterEffect *Effect)
{
   const auto &fx = *(const extDiffusionFX *)Effect;
   const bool scalar = (fx.OutputMode IS FOM::SCALAR) or (fx.OutputMode IS FOM::NATIVE);
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &) -> filter_sampling {
         return { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED, filter_sampling::UNBOUNDED, true };
      },
      .Primary = scalar ? filter_input_kind::SCALAR_MAP : filter_input_kind::IMAGE,
      .Format = fx.Extension.Format,
      .SupportsHDR = true,
      .ExplicitColourFormat = fx.OutputMode != FOM::IMAGE,
      .InputFormat = fx.OutputMode IS FOM::NATIVE,
      .LocalCoordinates = true
   };
}
