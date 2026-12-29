/*********************************************************************************************************************

-CLASS-
SlopeBlurFX: Blurs, erodes or expands an image or numerical field along curved paths.

Each pixel starts at its own position and takes #Samples equal steps through #SlopeMap.  Positive #Intensity
samples uphill, pulling bright features downhill.  Negative values reverse the path.  Zero copies the input.
#HeightScale controls how quickly the slope approaches unit speed.  Zero makes a height map flat.  A vector
map supplies directions and speeds directly in client coordinates and ignores #HeightScale and the stencil.
Use floating-point heights or wider stencil spacing to reduce stepping on gentle 8-bit gradients.  Increase
#Samples for longer paths to avoid gaps between taps.

#Intensity, #HeightScale and #Angle accept parameter maps through @FilterEffect.SetKey().  Each path uses the
values at its starting pixel.  Lengths use @VectorFilter.PrimitiveUnits.  In bounding box units the distance
and height scales use the normalised diagonal of the client bounds.

The result keeps the input format.  Colours use premultiplied alpha in the effect colour space.  Whole-pixel
ranking retains the earliest sample on ties.  Numerical inputs combine components independently and skip
non-finite samples, leaving the result invalid if none are finite.  Blur height fields before deriving normals.

-END-

*********************************************************************************************************************/

#include "filter_derivatives.h"
#include "filter_resample.h"
#include "slope_blur.h"

static constexpr size_t SLOPE_BLUR_MAX_WORK = 1024u * 1024u * 1024u;

static constexpr double SLOPE_UNBOUNDED = std::numeric_limits<double>::infinity();

enum slope_param : uint16_t { SLOPE_INTENSITY, SLOPE_HEIGHT, SLOPE_ANGLE };

static constexpr std::array glSlopeBlurParams {
   filter_param_desc { "Intensity", "intensity", SLOPE_INTENSITY, filter_param_kind::UNIT,
      filter_param_cadence::PIXEL, -SLOPE_UNBOUNDED, SLOPE_UNBOUNDED, FEM::CLAMP },
   filter_param_desc { "HeightScale", "heightScale", SLOPE_HEIGHT, filter_param_kind::UNIT,
      filter_param_cadence::PIXEL, 0.0, SLOPE_UNBOUNDED, FEM::CLAMP },
   filter_param_desc { "Angle", "angle", SLOPE_ANGLE, filter_param_kind::DOUBLE,
      filter_param_cadence::PIXEL, -SLOPE_UNBOUNDED, SLOPE_UNBOUNDED, FEM::CLAMP }
};

class extSlopeBlurFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::SLOPEBLURFX;
   static constexpr CSTRING CLASS_NAME = "SlopeBlurFX";
   using create = kt::Create<extSlopeBlurFX>;

   // Keep the stored fields in registration order, with the eight-byte fields first.
   Unit Intensity = Unit(0.03, FD_SCALED);
   Unit HeightScale = Unit(0.1, FD_SCALED);
   Unit UnitX;
   Unit UnitY;
   double Angle = 0;
   int Samples = 16;
   SBM Mode = SBM::BLUR;
   PRM RankMode = PRM::COMPONENTS;
   FDM Method = FDM::SOBEL;
   MCH SlopeChannel = MCH::LUMINANCE;
   FEM SlopeEdgeMode = FEM::CLAMP;
   FEM EdgeMode = FEM::CLAMP;
   VSM ResampleMethod = VSM::BILINEAR;

   filter_named_input SlopeInput = { "SlopeMap", {
      .Kind = filter_input_kind::ANY,
      .Edge = FEM::CLAMP
   }, "slopeMap" };

   filter_effect_extension Extension = { .Inputs = std::span(&SlopeInput, 1), .Params = glSlopeBlurParams };

   extSlopeBlurFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::PREVIOUS;
      FilterExtension = &Extension;
   }

   filter_sampling sampling(const filter_step &Step) const;
};

//********************************************************************************************************************
// Resolve the same lengths on the planner's step grid and in the draw's local coordinates.

struct slope_geometry {
   double Diagonal, Scale, Width, Height, ScaleX, ScaleY;

   explicit slope_geometry(const filter_render_context &Render)
   {
      const bool box = Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX;
      Width = Render.FilterRegion.width();
      Height = Render.FilterRegion.height();
      ScaleX = box ? Render.ClientBounds.width() : 1.0;
      ScaleY = box ? Render.ClientBounds.height() : 1.0;
      Diagonal = filter_render_context::normalised_diagonal(Width, Height);
      Scale = filter_render_context::normalised_diagonal(ScaleX, ScaleY);
   }

   double length(const Unit &Value) const {
      return Value.Value * (Value.scaled() ? Diagonal : Scale);
   }

   ERR prepare(filter_derivatives &Stencil, const extSlopeBlurFX &Effect, const agg::trans_affine &Matrix) const {
      return Stencil.prepare(Matrix, Effect.UnitX.Value * (Effect.UnitX.scaled() ? Width : ScaleX),
         Effect.UnitY.Value * (Effect.UnitY.scaled() ? Height : ScaleY));
   }
};

//********************************************************************************************************************
// Measure the derivative halo on the same grid as the path reach.

filter_sampling slopeblurfx_stencil_reach(const extFilterEffect *Effect, const filter_render_context &Render)
{
   const auto &effect = *(const extSlopeBlurFX *)Effect;
   const slope_geometry geometry(Render);
   filter_derivatives stencil;
   if (auto error = geometry.prepare(stencil, effect, Render.ToScene); error != ERR::Okay) {
      return { filter_access::BOUNDED, 0, 0, false, error };
   }
   const auto [x, y] = stencil.reach(effect.Method);
   return { filter_access::BOUNDED, x, y };
}

//********************************************************************************************************************
// A projected gradient has unit speed at most.  Raw vector maps have no such bound.

filter_sampling extSlopeBlurFX::sampling(const filter_step &Step) const
{
   const auto wraps = [](FEM Edge) { return (Edge IS FEM::REPEAT) or (Edge IS FEM::MIRROR); };
   constexpr filter_sampling full { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED,
      filter_sampling::UNBOUNDED, true };
   if (wraps(EdgeMode) or wraps(SlopeEdgeMode)) return full;
   if ((Intensity.Value IS 0) and (not active_filter_param(this, SLOPE_INTENSITY))) return {};
   for (const auto &input : Step.Inputs) {
      if ((input.Role IS filter_input_role::NAMED) and input.Producer and
          (input.Producer->Format IS filter_surface_format::VECTOR_F32)) return full;
   }
   if ((HeightScale.Value IS 0) and (not active_filter_param(this, SLOPE_HEIGHT))) return {};

   if ((not Filter) or (not Filter->Render)) return { filter_access::BOUNDED, 0, 0, false, ERR::InvalidState };
   const auto &render = *Filter->Render;
   const slope_geometry geometry(render);
   const auto &m = render.ToScene;
   double radius = std::abs(geometry.length(Intensity));
   if (auto binding = active_filter_param(this, SLOPE_INTENSITY)) {
      radius = std::max({ radius, std::abs(geometry.length(binding->Min)), std::abs(geometry.length(binding->Max)) });
   }

   auto reach = slopeblurfx_stencil_reach(this, render);
   if (reach.Error != ERR::Okay) return reach;
   reach.X += std::ceil(radius * std::hypot(m.sx, m.shx)) + 1;
   reach.Y += std::ceil(radius * std::hypot(m.shy, m.sy)) + 1;
   return reach;
}

//********************************************************************************************************************
// Transform a user-space direction after clockwise rotation.  With fixed parameters the field stores final steps.

static slope_blur::projection slope_projection(const agg::trans_affine &M, double Height, double Angle, bool Gradient)
{
   const auto [c, s] = filter_direction(Angle);
   return { Height, M.sx * c + M.shx * s, M.shx * c - M.sx * s,
      M.shy * c + M.sy * s, M.sy * c - M.shy * s, Gradient };
}

//********************************************************************************************************************

struct slope_maps {
   filter_param_sampler Distance, Height, Angle;
   bool Gradient = true;

   bool mapped() const { return Height.Bound or Angle.Bound; }

   double radius() const {
      return std::max({ std::abs(Distance.Constant), std::abs(Distance.Min), std::abs(Distance.Max) });
   }

   bool can_copy() const {
      auto includes_zero = [](const filter_param_sampler &Map) {
         return (Map.Constant IS 0) or (Map.Bound and (std::min(Map.Min, Map.Max) <= 0) and
            (std::max(Map.Min, Map.Max) >= 0));
      };
      return includes_zero(Distance) or (Gradient and includes_zero(Height));
   }

   bool identity() const {
      return ((not Distance.Bound) and (Distance.Constant IS 0)) or
         (Gradient and (not Height.Bound) and (Height.Constant IS 0));
   }

   ERR prepare(extSlopeBlurFX *Self, const slope_geometry &Geometry) {
      auto length = [&](slope_param ID, const Unit &Value, filter_param_sampler &Map) {
         const double constant = Geometry.length(Value);
         if (not std::isfinite(constant)) return ERR::OutOfRange;
         return prepare_param_sampler(Self, ID, constant, Map, Geometry.Diagonal, Geometry.Scale);
      };
      if (auto error = length(SLOPE_INTENSITY, Self->Intensity, Distance); error != ERR::Okay) return error;
      if (Gradient) {
         if (auto error = length(SLOPE_HEIGHT, Self->HeightScale, Height); error != ERR::Okay) return error;
      }
      return prepare_param_sampler(Self, SLOPE_ANGLE, Self->Angle, Angle);
   }
};

//********************************************************************************************************************
// The producer region already excludes pixels outside the processing clip.  Trim it to the reachable halo when
// extending an axis-aligned field.  Wrapped or transformed lookups may resolve against a distant edge.

static ERR prepare_slope_field(extSlopeBlurFX *Self, const filter_input &Binding, const slope_maps &Maps,
   const filter_blur::rect &Output, filter_tap_scan_budget &Budget, std::optional<filter_tap_resolver> &Resolver,
   slope_blur::vector_field &Field)
{
   filter_surface_view view;
   if (auto error = read_filter_input(Self, Binding, view); error != ERR::Okay) return error;
   const auto &render = *Self->Filter->Render;
   const auto &m = render.Transform;
   if ((view.OriginX != render.VectorClip.left) or (view.OriginY != render.VectorClip.top)) return ERR::InvalidState;
   auto area = filter_input_region(Self, view, Binding.Producer, FEM::CLAMP);
   if (not area.valid()) return ERR::Okay;
   const auto edge = Self->SlopeEdgeMode;
   if (filter_resolves_taps(m, FEM::CLAMP)) {
      auto region = Binding.Producer ? Binding.Producer->Subregion : render.FilterRegion;
      region.shrinking(render.FilterRegion);
      if (not region.valid()) return ERR::Okay;
      Resolver = filter_region_resolver(m, region, 0, 0, edge, view.Format);
      Resolver->ScanBudget = &Budget;
   }
   else if (Maps.Gradient and (edge != FEM::REPEAT) and (edge != FEM::MIRROR)) {
      const double r = Maps.radius();
      auto trim = [&](int &Start, int &End, int Left, int Right, double Radius) {
         const double guard = std::ceil(Radius) + 1;
         Start = int(std::clamp(Left - guard, double(Start), double(End - 1)));
         End = int(std::clamp(Right + guard, double(Start + 1), double(End)));
      };
      trim(area.left, area.right, Output.left, Output.right, r * std::hypot(m.sx, m.shx));
      trim(area.top, area.bottom, Output.top, Output.bottom, r * std::hypot(m.shy, m.sy));
   }

   filter_scalar_source heights;
   filter_derivatives stencil;
   if (Maps.Gradient) {
      if (auto error = slope_geometry(render).prepare(stencil, *Self, m); error != ERR::Okay) return error;
      if (auto error = heights.prepare(Self, view, Binding.Producer, Self->SlopeChannel, edge);
          error != ERR::Okay) return error;
      if (heights.Resolver) heights.Resolver->ScanBudget = &Budget;
   }

   float *data;
   if (auto error = get_filter_scratch(Self, size_t(area.width()) * area.height() * 2, data);
       error != ERR::Okay) return error;
   Field = { data, 2 * area.width(), area.left, area.top, area, edge, Resolver ? &*Resolver : nullptr };
   const auto project = slope_projection(m, Maps.Height.Constant, Maps.Angle.Constant, Maps.Gradient);
   filter_rows(area.width(), area.top, area.bottom, [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         if (Budget.exhausted()) break;
         auto dest = data + std::ptrdiff_t(y - area.top) * Field.Stride;
         for (int x = area.left; x < area.right; ++x, dest += 2) {
            slope_blur::vector v{};
            if (Maps.Gradient) {
               const auto slope = stencil.sample(heights, x, y, Self->Method);
               if (slope.Valid) v = { slope.DX, slope.DY };
            }
            else {
               const auto pair = (const float *)view.row(y) + 2 * x;
               v = { pair[0], pair[1] };
            }
            // Mapped paths interpolate raw gradients before normalising, even when only the angle varies.
            if (not Maps.mapped()) v = project(v);
            constexpr double limit = std::numeric_limits<float>::max();
            if ((std::abs(v[0]) <= limit) and (std::abs(v[1]) <= limit)) {
               dest[0] = float(v[0]);
               dest[1] = float(v[1]);
            }
            else dest[0] = dest[1] = 0;
         }
      }
   }, 9);
   return Budget.exhausted() ? ERR::OutOfRange : ERR::Okay;
}

//********************************************************************************************************************

struct slope_blur_input {
   filter_blur::rect Region;
   std::optional<filter_tap_resolver> Resolver;

   template<class Channel, size_t N>
   filter_blur::source<Channel, N> source(const filter_surface_view &View, FEM Edge) const {
      return { (const Channel *)View.Data, std::ptrdiff_t(View.Stride / int(sizeof(Channel))), 0, 0, Region, Edge,
         Resolver ? &*Resolver : nullptr };
   }
};

//********************************************************************************************************************

static std::array<int, 4> slope_blur_channels(const objBitmap &Bitmap)
{
   const auto &format = *Bitmap.ColourFormat;
   return { format.RedPos >> 3, format.GreenPos >> 3, format.BluePos >> 3, format.AlphaPos >> 3 };
}

//********************************************************************************************************************
// Both bilinear footprints must fit for the entire path.  Allow for rounding of the stored vectors and an
// extra neighbour at the furthest step.  Raw vector maps and transformed edge lookups always use checked taps.

static filter_blur::rect slope_interior(const slope_blur_input &Input, const slope_blur::vector_field &Field,
   const slope_maps &Maps, const agg::trans_affine &M, const filter_blur::rect &Output)
{
   if ((not Maps.Gradient) or Input.Resolver or Field.Resolver or (not Field.Data)) return { 0 };
   auto area = Input.Region;
   area.shrinking(Field.Region);
   if (not area.valid()) return { 0 };

   auto inset = [&](int &Start, int &End, double Scale) {
      if ((Scale < std::numeric_limits<float>::min()) or (Scale > std::numeric_limits<float>::max())) return false;
      const double guard = std::ceil(Maps.radius() * Scale * (1 + 4 * std::numeric_limits<float>::epsilon())) + 1;
      if (not (2 * guard < double(End) - Start)) return false;
      Start += int(guard);
      End -= int(guard);
      return true;
   };
   if ((not inset(area.left, area.right, std::hypot(M.sx, M.shx))) or
       (not inset(area.top, area.bottom, std::hypot(M.shy, M.sy)))) return { 0 };
   area.shrinking(Output);
   return area.valid() ? area : filter_blur::rect{ 0 };
}

/*********************************************************************************************************************
-ACTION-
Draw: Combine the input samples along each slope path.

A slope map is required.  Draw returns `ERR::OutOfRange` if the work exceeds 1 Gi sample reads.
-END-
*********************************************************************************************************************/

static ERR SLOPEBLURFX_Draw(extSlopeBlurFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   if (not step->RequiredOutput.valid()) return ERR::Okay;
   const auto &render = *Self->Filter->Render;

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

   const auto producer = step->Inputs.front().Producer;
   slope_blur_input input { filter_input_region(Self, raw, producer, FEM::CLAMP), {} };
   if (input.Region.valid() and filter_resolves_taps(render.Transform, FEM::CLAMP)) {
      auto domain = producer ? producer->Subregion : render.FilterRegion;
      domain.shrinking(render.FilterRegion);
      if (domain.valid()) {
         input.Resolver = filter_region_resolver(render.Transform, domain, render.VectorClip.left - raw.OriginX,
            render.VectorClip.top - raw.OriginY, Self->EdgeMode, raw.Format);
      }
      else input.Region = { 0 };
   }

   const auto binding = planned_named_input(Self, Self->SlopeInput.Name);
   if ((not binding) or (binding->Source IS VSF::NONE)) return ERR::FieldNotSet;
   slope_maps maps;
   maps.Gradient = (not binding->Producer) or (binding->Producer->Format != filter_surface_format::VECTOR_F32);
   if (auto error = maps.prepare(Self, slope_geometry(render)); error != ERR::Okay) return error;

   const bool identity = maps.identity();
   const bool nearest = Self->ResampleMethod IS VSM::NEIGHBOUR;
   const size_t count = identity ? 0 : Self->Samples;
   const size_t reads = count * 4 + (count + 1) * ((nearest or identity) ? 1 : 4);
   const size_t pixels = size_t(output.width()) * output.height();
   kt::Log log(__FUNCTION__);
   if (pixels > SLOPE_BLUR_MAX_WORK / reads) {
      log.warning("Slope blur exceeds the work budget (%zu pixels, %zu reads per pixel).", pixels, reads);
      return ERR::OutOfRange;
   }

   filter_tap_scan_budget budget{ (SLOPE_BLUR_MAX_WORK - pixels * reads) / 4 };
   if (input.Resolver) input.Resolver->ScanBudget = &budget;
   std::optional<filter_tap_resolver> resolver;
   slope_blur::vector_field field { nullptr, 0, 0, 0, { 0 }, Self->SlopeEdgeMode };
   if (not identity) {
      if (auto error = prepare_slope_field(Self, *binding, maps, output, budget, resolver, field);
          error != ERR::Okay) return log.warning(error);
   }

   // Sample maps at the output pixel once.  Keep the resulting projection fixed over the entire path.

   const auto interior = slope_interior(input, field, maps, render.Transform, output);
   const double fixed_step = maps.Distance.Constant / Self->Samples;
   auto draw = [&]<class Channel, size_t N>(const filter_blur::source<Channel, N> &Source,
      Channel *Dest, std::ptrdiff_t Stride, const slope_blur::ranking &Rank, auto Store)
   {
      const auto initial = slope_projection(render.Transform, maps.Height.Constant, maps.Angle.Constant, maps.Gradient);
      const slope_blur::path base { fixed_step, Self->Samples, Self->Mode, nearest,
         maps.mapped() ? &initial : nullptr };
      const auto border = slope_blur::select_kernel<false>(Source, base, Rank);
      const auto inner = slope_blur::select_kernel<true>(Source, base, Rank);
      filter_rows(output.width(), output.top, output.bottom, [&](int Start, int End) {
         auto project = initial;
         double angle = maps.Angle.Constant;
         for (int y = Start; y < End; ++y) {
            if (budget.exhausted()) break;
            const auto sy = int64_t(scene_clip.top) + y;
            auto dst = Dest + y * Stride + output.left * N;
            int x = output.left;
            auto span = [&](int Right, auto Kernel) {
               for (; x < Right; ++x, dst += N) {
                  const auto sx = int64_t(scene_clip.left) + x;
                  auto path = base;
                  const double distance = maps.Distance.sample_pixel(sx, sy);
                  const double height = maps.Height.sample_pixel(sx, sy);
                  if (identity or (distance IS 0) or (maps.Gradient and (height IS 0))) path.Count = 0;
                  else {
                     if (maps.Distance.Bound) path.Step = distance / Self->Samples;
                     if (maps.mapped()) {
                        const double rotation = maps.Angle.sample_pixel(sx, sy);
                        if ((project.Height != height) or (angle != rotation)) {
                           angle = rotation;
                           project = slope_projection(render.Transform, height, angle, maps.Gradient);
                        }
                        path.Project = &project;
                     }
                  }
                  Store(dst, x, y, path, Kernel);
               }
            };
            if ((y >= interior.top) and (y < interior.bottom)) {
               span(interior.left, border);
               span(interior.right, inner);
            }
            span(output.right, border);
         }
      }, reads);
   };

   if (colour) {
      const bool linear = effect_colour_space(Self) IS VCS::LINEAR_RGB;
      filter_surface_view source, original;
      if (maps.can_copy()) {
         if (auto error = working_input(Self, raw, CS::SRGB, filter_alpha::STRAIGHT, original);
             error != ERR::Okay) return error;
      }
      if (identity) source = original;
      else if (auto error = premultiplied_input(Self, raw, linear ? CS::LINEAR_RGB : CS::SRGB, source);
               error != ERR::Okay) return error;

      const auto src = input.source<uint8_t, 4>(source, Self->EdgeMode);
      const auto straight = input.source<uint8_t, 4>(original, Self->EdgeMode);
      const auto channels = slope_blur_channels(*source.Bitmap);
      const auto saved = original.Bitmap ? slope_blur_channels(*original.Bitmap) : channels;
      const auto out = slope_blur_channels(*Self->Target);
      const slope_blur::ranking rank { Self->RankMode, channels, linear };
      const auto bitmap = Self->Target;
      if (identity and (not input.Resolver) and (saved IS out) and (output.left >= input.Region.left) and
          (output.top >= input.Region.top) and (output.right <= input.Region.right) and
          (output.bottom <= input.Region.bottom)) {
         for (int y = output.top; y < output.bottom; ++y) {
            auto dst = bitmap->Data + std::ptrdiff_t(y) * bitmap->LineWidth + 4 * output.left;
            std::memmove(dst, straight.pixel(output.left, y), size_t(output.width()) * 4);
         }
         return ERR::Okay;
      }
      draw(src, bitmap->Data, bitmap->LineWidth, rank,
         [&](uint8_t *Dst, int X, int Y, const slope_blur::path &Path, auto Kernel) {
            if (not Path.Count) {
               const auto pixel = straight.address(X, Y);
               for (int c = 0; c < 4; ++c) Dst[out[c]] = pixel ? pixel[saved[c]] : 0;
               return;
            }
            const auto pixel = Kernel(src, field, X, Y, Path, rank);
            const float alpha = pixel[channels[3]];
            const auto byte = [](float Value) { return uint8_t(std::clamp(Value + 0.5f, 0.0f, 255.0f)); };
            if (not byte(alpha)) {
               std::memset(Dst, 0, 4);
               return;
            }
            Dst[out[3]] = byte(alpha);
            for (int c = 0; c < 3; ++c) {
               const auto value = byte(pixel[channels[c]] * (255.0f / alpha));
               Dst[out[c]] = linear ? glLinearRGB.invert(value) : value;
            }
         });
   }
   else {
      auto numeric = [&]<size_t N>() {
         const auto src = input.source<float, N>(raw, Self->EdgeMode);
         const auto stride = std::ptrdiff_t(target.Stride / int(sizeof(float)));
         draw(src, dest, stride, {}, [&](float *Dst, int X, int Y, const slope_blur::path &Path, auto Kernel) {
            const auto pixel = Kernel(src, field, X, Y, Path, {});
            std::copy_n(pixel.data(), N, Dst);
         });
      };
      if (raw.Format IS filter_surface_format::SCALAR_F32) numeric.operator()<1>();
      else numeric.operator()<2>();
   }
   if (budget.exhausted()) {
      log.warning("Slope blur exhausted the transformed edge scan budget.");
      return ERR::OutOfRange;
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Angle: Clockwise rotation in degrees.  Use 90 or -90 to follow contours.

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_Angle(extSlopeBlurFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_effect(Self, Self->Angle, Value);
}

/*********************************************************************************************************************

-FIELD-
EdgeMode: Addresses samples beyond the input.  The default is CLAMP.
Lookup: FEM

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_EdgeMode(extSlopeBlurFX *Self, FEM Value)
{
   if ((Value < FEM::TRANSPARENT) or (Value > FEM::MIRROR)) return ERR::OutOfRange;
   return update_effect(Self, Self->EdgeMode, Value);
}

/*********************************************************************************************************************

-FIELD-
HeightScale: Non-negative slope sensitivity.  The default is 10% of the normalised filter diagonal.

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_HeightScale(extSlopeBlurFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Value.Value < 0) return ERR::OutOfRange;
   return update_effect(Self, Self->HeightScale, Value);
}

/*********************************************************************************************************************

-FIELD-
Intensity: Signed path length at unit slope.  The default is 3% of the normalised filter diagonal.

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_Intensity(extSlopeBlurFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   return update_effect(Self, Self->Intensity, Value);
}

/*********************************************************************************************************************

-FIELD-
Method: Selects the derivative stencil.  The default is SOBEL.
Lookup: FDM

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_Method(extSlopeBlurFX *Self, FDM Value)
{
   if ((Value < FDM::SOBEL) or (Value > FDM::CENTRAL)) return ERR::OutOfRange;
   return update_effect(Self, Self->Method, Value);
}

/*********************************************************************************************************************

-FIELD-
Mode: Combines the visited samples.  The default is BLUR.
Lookup: SBM

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_Mode(extSlopeBlurFX *Self, SBM Value)
{
   if ((Value < SBM::BLUR) or (Value > SBM::MAX)) return ERR::OutOfRange;
   return update_effect(Self, Self->Mode, Value);
}

/*********************************************************************************************************************

-FIELD-
RankMode: Orders colour samples for MIN and MAX.  The default is COMPONENTS.
Lookup: PRM

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_RankMode(extSlopeBlurFX *Self, PRM Value)
{
   if ((Value < PRM::LUMINANCE) or (Value > PRM::COMPONENTS)) return ERR::OutOfRange;
   return update_effect(Self, Self->RankMode, Value);
}

/*********************************************************************************************************************

-FIELD-
ResampleMethod: Selects NEIGHBOUR or BILINEAR interpolation.  AUTO selects the default BILINEAR.
Lookup: VSM

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_ResampleMethod(extSlopeBlurFX *Self, VSM Value)
{
   if ((Value != VSM::AUTO) and (Value != VSM::NEIGHBOUR) and (Value != VSM::BILINEAR)) return ERR::NoSupport;
   return update_effect(Self, Self->ResampleMethod, Value);
}

/*********************************************************************************************************************

-FIELD-
Samples: Number of steps after the centre sample, from 1 to 64.  The default is 16.

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_Samples(extSlopeBlurFX *Self, int Value)
{
   if ((Value < 1) or (Value > 64)) return ERR::OutOfRange;
   return update_effect(Self, Self->Samples, Value);
}

/*********************************************************************************************************************

-FIELD-
SlopeChannel: Selects a colour height channel.  The default is linear luminance.
Lookup: MCH

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_SlopeChannel(extSlopeBlurFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   return update_effect(Self, Self->SlopeChannel, Value);
}

/*********************************************************************************************************************

-FIELD-
SlopeEdgeMode: Addresses slope samples beyond the map.  The default is CLAMP.
Lookup: FEM

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_SlopeEdgeMode(extSlopeBlurFX *Self, FEM Value)
{
   if ((Value < FEM::TRANSPARENT) or (Value > FEM::MIRROR)) return ERR::OutOfRange;
   Self->SlopeInput.Contract.Edge = Value;
   return update_effect(Self, Self->SlopeEdgeMode, Value);
}

/*********************************************************************************************************************

-FIELD-
SlopeMap: Selects an earlier effect in the same filter to supply the height field.

The effect must precede this one in the same @VectorFilter, and must produce a colour image, scalar field or
vector field.  Setting this field changes #SlopeMapType to `REFERENCE`, and setting it to `NULL`
changes #SlopeMapType to `NONE`.  The reference is cleared automatically if the referenced effect is freed.

Use #SlopeMapType instead to read the height from a standard source such as `SourceAlpha`.

*********************************************************************************************************************/

static ERR SLOPEBLURFX_GET_SlopeMap(extSlopeBlurFX *Self, objFilterEffect **Value)
{
   *Value = Self->SlopeInput.Reference;
   return ERR::Okay;
}

static ERR SLOPEBLURFX_SET_SlopeMap(extSlopeBlurFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, Self->SlopeInput.Name, Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
SlopeMapType: Selects the source of the height field.
Lookup: VSF

Set a standard source of `GRAPHIC`, `ALPHA`, `BKGD` or `BKGD_ALPHA` to read the height from it, or `NONE` to remove
the height field.  A standard source replaces any #SlopeMap reference.  The type changes to `REFERENCE` when
#SlopeMap is set.  `PREVIOUS` selects the preceding effect or, for the first effect, `GRAPHIC`.  The default is
`NONE`, and the filter cannot be drawn until a slope source is selected.  Paint sources are unsupported.

*********************************************************************************************************************/

static ERR SLOPEBLURFX_GET_SlopeMapType(extSlopeBlurFX *Self, VSF &Value)
{
   Value = Self->SlopeInput.Source;
   return ERR::Okay;
}

static ERR SLOPEBLURFX_SET_SlopeMapType(extSlopeBlurFX *Self, VSF Value)
{
   if (Value IS VSF::PREVIOUS) {
      if (Self->Prev) return SLOPEBLURFX_SET_SlopeMap(Self, Self->Prev);
      Value = VSF::GRAPHIC;
   }

   if (Value IS VSF::REFERENCE) {
      if (Self->SlopeInput.Source != Value) {
         Self->SlopeInput.Source = Value;
         if (Self->Filter) Self->Filter->GraphRevision++;
         effect_modified(Self);
      }
      return ERR::Okay;
   }

   if ((Value < VSF::NONE) or (Value > VSF::PREVIOUS)) return ERR::OutOfRange;
   return set_named_filter_input(Self, Self->SlopeInput.Name, Value);
}

/*********************************************************************************************************************

-FIELD-
UnitX: Positive horizontal stencil spacing.  Percentages refer to the filter width.

Undefined spacing on either axis selects one device pixel.  Write NaN to restore this default.

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_UnitX(extSlopeBlurFX *Self, Unit &Value)
{
   if (Value.defined() and ((not std::isfinite(Value.Value)) or (Value.Value <= 0))) return ERR::OutOfRange;
   return update_effect(Self, Self->UnitX, Value);
}

/*********************************************************************************************************************

-FIELD-
UnitY: Positive vertical stencil spacing.  Percentages refer to the filter height.

*********************************************************************************************************************/

static ERR SLOPEBLURFX_SET_UnitY(extSlopeBlurFX *Self, Unit &Value)
{
   if (Value.defined() and ((not std::isfinite(Value.Value)) or (Value.Value <= 0))) return ERR::OutOfRange;
   return update_effect(Self, Self->UnitY, Value);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes this effect as an `xvg:feSlopeBlur` primitive.

Use @VectorFilter.EffectXML to include input references and parameter maps.

-END-

*********************************************************************************************************************/

ERR slopeblur_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extSlopeBlurFX &)Base;
   Element.Name = "xvg:feSlopeBlur";
   write_filter_xml_channel(Element, "slopeChannel", Effect.SlopeChannel, MCH::LUMINANCE);
   if (Effect.SlopeEdgeMode != FEM::CLAMP) {
      Element.attribute("slopeEdgeMode", filter_xml_edge_name(Effect.SlopeEdgeMode));
   }
   if ((Effect.HeightScale.Value != 0.1) or (not Effect.HeightScale.scaled())) {
      write_filter_xml_unit(Element, "heightScale", Effect.HeightScale);
   }
   if ((Effect.Intensity.Value != 0.03) or (not Effect.Intensity.scaled())) {
      write_filter_xml_unit(Element, "intensity", Effect.Intensity);
   }
   if (Effect.Angle != 0) Element.attribute("angle", Effect.Angle);
   if (Effect.Samples != 16) Element.attribute("samples", Effect.Samples);
   if (Effect.Mode != SBM::BLUR) Element.attribute("mode", Effect.Mode IS SBM::MIN ? "min" : "max");
   if (Effect.RankMode != PRM::COMPONENTS) {
      Element.attribute("rankMode", Effect.RankMode IS PRM::ALPHA ? "alpha" : "luminance");
   }
   if (Effect.Method != FDM::SOBEL) {
      Element.attribute("method", Effect.Method IS FDM::SCHARR ? "scharr" : "central");
   }
   if (Effect.ResampleMethod != VSM::BILINEAR) {
      Element.attribute("resampleMethod", Effect.ResampleMethod IS VSM::AUTO ? "auto" : "neighbour");
   }

   if (Effect.UnitX.defined() and Effect.UnitY.defined()) {
      Element.attribute("kernelUnitLength", format_filter_xml_units(Element, Effect.UnitX, Effect.UnitY));
   }
   else {
      write_filter_xml_unit(Element, "unitX", Effect.UnitX);
      write_filter_xml_unit(Element, "unitY", Effect.UnitY);
   }

   if (Effect.EdgeMode != FEM::CLAMP) Element.attribute("edgeMode", filter_xml_edge_name(Effect.EdgeMode));
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_slopeblur_def.c"

static const FieldArray clSlopeBlurFXFields[] = {
   { "Intensity",      FDF_UNIT|FDF_RW, nullptr, SLOPEBLURFX_SET_Intensity },
   { "HeightScale",    FDF_UNIT|FDF_RW, nullptr, SLOPEBLURFX_SET_HeightScale },
   { "UnitX",          FDF_UNIT|FDF_RW, nullptr, SLOPEBLURFX_SET_UnitX },
   { "UnitY",          FDF_UNIT|FDF_RW, nullptr, SLOPEBLURFX_SET_UnitY },
   { "Angle",          FDF_DOUBLE|FDF_RW, nullptr, SLOPEBLURFX_SET_Angle },
   { "Samples",        FDF_INT|FDF_RW, nullptr, SLOPEBLURFX_SET_Samples },
   { "Mode",           FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SLOPEBLURFX_SET_Mode, &clSlopeBlurFXSBM },
   { "RankMode",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SLOPEBLURFX_SET_RankMode, &clSlopeBlurFXPRM },
   { "Method",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SLOPEBLURFX_SET_Method, &clSlopeBlurFXFDM },
   { "SlopeChannel",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SLOPEBLURFX_SET_SlopeChannel, &clSlopeBlurFXMCH },
   { "SlopeEdgeMode",  FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SLOPEBLURFX_SET_SlopeEdgeMode, &clSlopeBlurFXFEM },
   { "EdgeMode",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SLOPEBLURFX_SET_EdgeMode, &clSlopeBlurFXFEM },
   { "ResampleMethod", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SLOPEBLURFX_SET_ResampleMethod, &clSlopeBlurFXVSM },
   // Virtual fields
   { "SlopeMap",       FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, SLOPEBLURFX_GET_SlopeMap, SLOPEBLURFX_SET_SlopeMap, CLASSID::FILTEREFFECT },
   { "SlopeMapType",   FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, SLOPEBLURFX_GET_SlopeMapType, SLOPEBLURFX_SET_SlopeMapType, &clSlopeBlurFXVSF },
   { "XMLDef",         FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_slopeblurfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::SLOPEBLURFX),
      fl::Name("SlopeBlurFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clSlopeBlurFXActions),
      fl::Fields(clSlopeBlurFXFields),
      fl::Size(sizeof(extSlopeBlurFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_slopeblurfx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) { return ((const extSlopeBlurFX *)Step.Effect)->sampling(Step); },
      .Primary = filter_input_kind::ANY,
      .InputFormat = true,
      .LocalCoordinates = true,
      .ClampsInput = [](const extFilterEffect *Base) { return ((const extSlopeBlurFX *)Base)->EdgeMode IS FEM::CLAMP; }
   };
}
