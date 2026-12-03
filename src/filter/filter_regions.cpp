// Sampling reach, clip regions and primitive subregions.  Part of the filter.cpp unity build.

//********************************************************************************************************************
// Sum the sampling margins across the pipeline.  Reference tiles are included separately using their geometry.

static std::pair<double, double> paving_map_reach(const extPavingFX &Effect, const filter_render_context &Render)
{
   const bool bounding_box = Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX;
   const double scale_x = bounding_box ? Render.ClientBounds.width() : 1.0;
   const double scale_y = bounding_box ? Render.ClientBounds.height() : 1.0;
   if ((scale_x <= 0) or (scale_y <= 0)) return {};

   double width = filter_length(Effect.ElementWidth, Render.FilterRegion.width() / scale_x, Effect.ElementWidth.Value);
   double height = filter_length(Effect.ElementHeight, Render.FilterRegion.height() / scale_y,
      Effect.ElementHeight.Value);
   if ((not std::isfinite(width)) or (not std::isfinite(height)) or (width <= 0) or (height <= 0)) return {};
   if ((Effect.Layout IS LAY::BASKET_WEAVE) or (Effect.Layout IS LAY::HERRINGBONE)) {
      width = height = std::max(width, height);
   }

   // A contributing element's centre lies within half its size plus the coverage radius.  Allow for the wider
   // Ashlar elements and the extra pixel read by bilinear interpolation.
   agg::trans_affine to_scene;
   to_scene.rotate(std::fmod(Effect.Angle, 360.0) * agg::pi / 180.0);
   to_scene.scale(scale_x, scale_y);
   to_scene *= Render.ToScene;
   return { 1.5 * (std::abs(to_scene.sx) * width + std::abs(to_scene.shx) * height) + 1,
      1.5 * (std::abs(to_scene.shy) * width + std::abs(to_scene.sy) * height) + 1 };
}

//********************************************************************************************************************
// A drawn particle's centre lies within its largest radius of the pixels that it covers, plus the anti-aliased fringe
// added to its bounds.  Allow one more pixel for the bilinear sampling of the map at that centre.

static std::pair<double, double> scatter_map_reach(const extScatterFX &Effect, const filter_render_context &Render)
{
   const bool bounding_box = Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX;
   const double scale_x = bounding_box ? Render.ClientBounds.width() : 1.0;
   const double scale_y = bounding_box ? Render.ClientBounds.height() : 1.0;
   if ((scale_x <= 0) or (scale_y <= 0)) return {};

   const double diagonal = filter_render_context::normalised_diagonal(Render.FilterRegion.width() / scale_x,
      Render.FilterRegion.height() / scale_y);
   double min_size, max_size;
   param_range_bounds(&Effect, SCATTER_PARAM_SIZE, filter_length(Effect.Size, diagonal, Effect.Size.Value),
      min_size, max_size, diagonal);
   const double radius = scatter_max_radius(max_size, Effect.SizeJitter);
   if ((not std::isfinite(radius)) or (radius <= 0)) return {};

   agg::trans_affine to_scene;
   to_scene.scale(scale_x, scale_y);
   to_scene *= Render.ToScene;
   return { radius * std::hypot(to_scene.sx, to_scene.shx) + 3, radius * std::hypot(to_scene.shy, to_scene.sy) + 3 };
}

//********************************************************************************************************************
// A contributing strand can read maps at its seed and the field at any point on its trace.  LIC reads maps at the
// output pixel and the external field along the kernel.  Include the pixel footprint and bilinear fringe.

static std::pair<double, double> flow_map_reach(const extFlowFX &Effect, const filter_render_context &Render,
   bool StandardField)
{
   const bool bounding_box = Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX;
   const double scale_x = bounding_box ? Render.ClientBounds.width() : 1.0;
   const double scale_y = bounding_box ? Render.ClientBounds.height() : 1.0;
   if ((scale_x <= 0.0) or (scale_y <= 0.0)) return {};

   const double diagonal = filter_render_context::normalised_diagonal(Render.FilterRegion.width() / scale_x,
      Render.FilterRegion.height() / scale_y);
   const double step_length = filter_length(Effect.StepLength, diagonal, Effect.StepLength.Value);
   double reach = flow_trace_reach(Effect, step_length);
   double fringe = 2.0;
   agg::trans_affine to_scene;
   to_scene.scale(scale_x, scale_y);
   to_scene *= Render.ToScene;

   if (Effect.Mode IS FLM::STREAMLINES) {
      double min_width, max_width;
      param_range_bounds(&Effect, FLOW_PARAM_STRAND_WIDTH,
         filter_length(Effect.StrandWidth, diagonal, Effect.StrandWidth.Value), min_width, max_width, diagonal);
      const double radius = 0.5 * (1.0 + Effect.WidthJitter) * max_width * flow_device_scale(to_scene);
      fringe += std::max(0.5, radius);
      if (StandardField) reach *= 2.0;
   }
   else if (not StandardField) return {};

   return { reach * std::hypot(to_scene.sx, to_scene.shx) + fringe,
      reach * std::hypot(to_scene.shy, to_scene.sy) + fringe };
}

//********************************************************************************************************************

static ERR filter_reach(const filter_render_context &Render, double &ReachX, double &ReachY,
   double &PointReachX, double &PointReachY, bool &EntireRegion)
{
   ReachX = ReachY = 0;
   PointReachX = PointReachY = 0;
   EntireRegion = false;
   for (const auto &step : Render.Plan.Steps) {
      const auto sampling = step.Operation.Sampling(step);
      const auto valid = [](const filter_sampling &Sampling) {
         const bool unbounded = Sampling.Access IS filter_access::FULL_INPUT;
         return (Sampling.X >= 0) and (Sampling.Y >= 0) and
            (unbounded or (std::isfinite(Sampling.X) and std::isfinite(Sampling.Y)));
      };

      if ((sampling.Error != ERR::Okay) or (not valid(sampling))) {
         kt::Log("FilterGeometry").warning("%s #%d has invalid sampling reach.", step.Effect->className(),
            step.Effect->UID);
         return (sampling.Error != ERR::Okay) ? sampling.Error : ERR::InvalidValue;
      }

      double reach_x = sampling.X, reach_y = sampling.Y;
      EntireRegion = EntireRegion or sampling.EntireRegion;
      bool point_sampled = false;
      bool standard_field = false;
      for (const auto &input : step.Inputs) {
         if ((input.Role != filter_input_role::NAMED) and (input.Role != filter_input_role::PARAMETER)) continue;
         const auto &reach = input.Contract.Sampling;
         if (not valid(reach)) {
            return filter_input_error(step.Effect, input.Role, input.Slot, ERR::InvalidValue,
               "invalid sampling reach");
         }

         if (input.Source IS VSF::NONE) continue;

         reach_x = std::max(reach_x, reach.X);
         reach_y = std::max(reach_y, reach.Y);
         EntireRegion = EntireRegion or reach.EntireRegion;
         point_sampled = point_sampled or ((input.Role IS filter_input_role::PARAMETER) and
            (input.Contract.Interpolation IS filter_interpolation::BILINEAR));
         standard_field = standard_field or ((input.Role IS filter_input_role::NAMED) and
            (input.Source != VSF::REFERENCE));
      }

      ReachX += reach_x;
      ReachY += reach_y;
      if (point_sampled and (step.Effect->classID() IS CLASSID::PAVINGFX)) {
         const auto [x, y] = paving_map_reach(*(const extPavingFX *)step.Effect, Render);
         PointReachX += x;
         PointReachY += y;
      }
      else if (point_sampled and (step.Effect->classID() IS CLASSID::SCATTERFX)) {
         const auto [x, y] = scatter_map_reach(*(const extScatterFX *)step.Effect, Render);
         PointReachX += x;
         PointReachY += y;
      }
      else if ((point_sampled or standard_field) and (step.Effect->classID() IS CLASSID::FLOWFX)) {
         const auto [x, y] = flow_map_reach(*(const extFlowFX *)step.Effect, Render, standard_field);
         PointReachX += x;
         PointReachY += y;
      }
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Replaces Region with the axis-aligned bounds of its transformed corners.  Returns false if any result is not
// finite.

static bool transform_filter_region(TClipRectangle<double> &Region, const agg::trans_affine &Transform)
{
   const auto rect = Region;
   Region = { std::numeric_limits<double>::max(), std::numeric_limits<double>::max(),
      std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest() };
   for (double x : { rect.left, rect.right }) {
      for (double y : { rect.top, rect.bottom }) {
         double px = x, py = y;
         Transform.transform(&px, &py);
         if ((not std::isfinite(px)) or (not std::isfinite(py))) return false;
         Region.left = std::min(Region.left, px);
         Region.top = std::min(Region.top, py);
         Region.right = std::max(Region.right, px);
         Region.bottom = std::max(Region.bottom, py);
      }
   }

   return finite_region(Region);
}

static TClipRectangle<double> resolve_subregion(const filter_render_context &, const filter_step &);

//********************************************************************************************************************
// Reserve the input areas that an effect can read in full, with the sampling margin they may need, even when they
// are off-page.  These are the source tiles of TileFX, which can be patches of standard sources, and the subregions
// of inputs declared with WholeProducer.  ScatterFX can also read standard sources over the filter region or a
// source rectangle.  Clamped rank filters can read an edge beyond the page margin.  Optional expansions are
// included only if Fits accepts the result.  Returns true if an optional expansion was included.

template<class FITS>
static bool include_whole_inputs(filter_render_context &Render, const TClipRectangle<double> &Region,
   double MarginX, double MarginY, TClipRectangle<double> &Clip, FITS Fits)
{
   auto is_tile = [](const filter_step &Step) {
      return (Step.Effect->classID() IS CLASSID::TILEFX) and (not Step.Inputs.empty());
   };
   auto is_scatter = [](const filter_step &Step) {
      return Step.Effect->classID() IS CLASSID::SCATTERFX;
   };
   auto clamps_input = [](const filter_step &Step) {
      return (Step.Effect->classID() IS CLASSID::PERCENTILEFX) and
         (((const extPercentileFX *)Step.Effect)->EdgeMode IS FEM::CLAMP);
   };
   auto whole_producer = [](const filter_input &Input) {
      return Input.Contract.WholeProducer and Input.Producer;
   };
   auto &steps = Render.Plan.Steps;
   if (std::ranges::none_of(steps, [&](const filter_step &Step) {
      return is_tile(Step) or is_scatter(Step) or clamps_input(Step) or
         std::ranges::any_of(Step.Inputs, whole_producer);
   })) return false;

   // Resolve in draw order so that a producer can inherit the subregion of an earlier effect.
   for (auto &step : steps) step.Subregion = resolve_subregion(Render, step);

   // Returns a user-space area in scene pixels with the margin, or an invalid rectangle.

   auto area_bounds = [&](TClipRectangle<double> bounds) -> TClipRectangle<double> {
      if ((not bounds.valid()) or (not finite_region(bounds))) return { 0.0 };
      if (not transform_filter_region(bounds, Render.ToScene)) return { 0.0 };
      bounds.shrinking(Region);
      if (not bounds.valid()) return { 0.0 };
      bounds = { std::floor(bounds.left) - MarginX, std::floor(bounds.top) - MarginY,
         std::ceil(bounds.right) + MarginX, std::ceil(bounds.bottom) + MarginY };
      bounds.shrinking(Region);
      return bounds;
   };

   // Reserve required tiles before checking whether optional inputs fit.  Only the part of the tile that holds
   // content is read: the producer's subregion, or the filter region for a standard source.
   for (const auto &step : steps) {
      if ((not step.Subregion.valid()) or (not is_tile(step))) continue;
      tile_geometry geometry;
      if (not resolve_tile_geometry(Render, step, geometry)) continue;

      // If the visible output lies inside the tile and copies start at the tile corner, this step only reads at the
      // current pixel.
      auto output = step.Subregion;
      output.shrinking(Render.FilterRegion);
      if (not output.valid()) continue;
      const auto &tile = geometry.Tile;
      if (geometry.aligned() and (output.left >= tile.left) and (output.top >= tile.top) and
          (output.right <= tile.right) and (output.bottom <= tile.bottom)) continue;

      auto read = tile;
      read.shrinking(geometry.Available);
      if (auto bounds = area_bounds(read); bounds.valid()) Clip.expanding(bounds);
   }

   bool included = false;
   auto include_if_fits = [&](const TClipRectangle<double> &Bounds) {
      if (not Bounds.valid()) return;
      auto expanded = Clip;
      expanded.expanding(Bounds);
      if (expanded.as_array() IS Clip.as_array()) return;
      if (not Fits(expanded)) return;
      Clip = expanded;
      included = true;
   };

   // Standard-source motifs can read beyond the page.  Referenced producers are reserved below as whole inputs.
   for (const auto &step : steps) {
      if ((not step.Subregion.valid()) or (not is_scatter(step))) continue;
      const auto &scatter = *(const extScatterFX *)step.Effect;

      double unit_ox = 0, unit_oy = 0, unit_width = 1, unit_height = 1;
      if (Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) {
         unit_ox = Render.ClientBounds.left;
         unit_oy = Render.ClientBounds.top;
         unit_width = Render.ClientBounds.width();
         unit_height = Render.ClientBounds.height();
         if ((unit_width <= 0) or (unit_height <= 0)) continue;
      }

      for (size_t i = 0; (i < scatter.Particles.size()) and (i < step.Inputs.size()); i++) {
         const auto &input = step.Inputs[i];
         if ((input.Role != filter_input_role::PARTICLE) or (input.Producer) or (input.Source IS VSF::NONE) or
             (input.Source IS VSF::REFERENCE)) continue;
         const auto &particle = scatter.Particles[i];
         auto read = Render.FilterRegion;
         if ((particle.Width > 0) and (particle.Height > 0)) {
            read = { unit_ox + particle.X * unit_width, unit_oy + particle.Y * unit_height,
               unit_ox + (particle.X + particle.Width) * unit_width,
               unit_oy + (particle.Y + particle.Height) * unit_height };
            read.shrinking(Render.FilterRegion);
         }
         include_if_fits(area_bounds(read));
      }
   }

   for (const auto &step : steps) {
      if (not step.Subregion.valid()) continue;
      for (const auto &input : step.Inputs) {
         if (whole_producer(input)) include_if_fits(area_bounds(input.Producer->Subregion));
      }
   }

   // Walk back towards the inputs so a later effect can pull an earlier clamp operation beyond the page.
   // An aligned source only needs the nearest row or column on an axis that misses the clip.  A rotated or
   // skewed source may need a different edge for each tap, and the resolver can search for a valid pixel along it.

   auto clamp_axis = [](double Start, double End, double Min, double Max) -> std::pair<double, double> {
      if (End <= Min) return { Min, std::min(Min + 1.0, Max) };
      if (Start >= Max) return { std::max(Max - 1.0, Min), Max };
      return { std::max(Start, Min), std::min(End, Max) };
   };

   const bool transformed = (Render.ToScene.shx != 0) or (Render.ToScene.shy != 0);
   for (const auto &step : steps | std::views::reverse) {
      if (not clamps_input(step)) continue;
      auto output = step.Subregion;
      output.shrinking(Render.FilterRegion);
      if ((not output.valid()) or (not transform_filter_region(output, Render.ToScene))) continue;
      output.shrinking(Clip);
      if (not output.valid()) continue;

      const auto producer = step.Inputs.front().Producer;
      auto source = producer ? producer->Subregion : Render.FilterRegion;
      source.shrinking(Render.FilterRegion);
      if ((not source.valid()) or (not transform_filter_region(source, Render.ToScene))) continue;
      source.shrinking(Region);
      if (not source.valid()) continue;

      auto needed = source;
      if (not transformed) {
         const auto [left, right] = clamp_axis(Clip.left, Clip.right, source.left, source.right);
         const auto [top, bottom] = clamp_axis(Clip.top, Clip.bottom, source.top, source.bottom);
         needed = { left, top, right, bottom };
      }
      if ((needed.left >= Clip.left) and (needed.top >= Clip.top) and
          (needed.right <= Clip.right) and (needed.bottom <= Clip.bottom)) continue;

      needed = { std::floor(needed.left) - MarginX, std::floor(needed.top) - MarginY,
         std::ceil(needed.right) + MarginX, std::ceil(needed.bottom) + MarginY };
      needed.shrinking(Region);
      include_if_fits(needed);
   }
   return included;
}

//********************************************************************************************************************
// Computes the processing rectangle in scene device pixels.  The filter region is extended by the pipeline's
// sampling reach.  Effects that need the whole filter region use it directly when its processing surface fits.
// Otherwise the processing rectangle is limited to the visible page plus a bounded margin, the source tiles and the
// subregions of whole inputs that fit.  Off-centre parameter reads can extend the page margin when space allows.

static ERR set_clip_region(extVectorFilter *Self)
{
   auto &render = *Self->Render;
   const auto viewport = render.ClientViewport;
   TClipRectangle<double> region;

   if (render.FilterUnits IS VUNIT::BOUNDING_BOX) {
      bool transform = render.AspectRatio IS VFA::NONE;
      auto bounds = transform ? render.ClientBounds : render.SceneBounds;

      if (not finite_region(bounds)) return ERR::InvalidValue;

      if (not bounds.valid()) {
         bounds = viewport->vpBounds;
         transform = false;
      }

      if (render.AspectRatio IS VFA::NONE) {
         const double left = std::round(bounds.left), top = std::round(bounds.top);
         bounds = { left, top, left + std::round(bounds.width()), top + std::round(bounds.height()) };
      }

      region = box_filter_region(Self, bounds);
      if (transform and region.valid()) {
         if (not transform_filter_region(region, render.ToScene)) return ERR::InvalidValue;
         region = { std::floor(region.left), std::floor(region.top),
            std::ceil(region.right), std::ceil(region.bottom) };
      }
   }
   else {
      const double x = std::round(filter_length(Self->X, render.ContainerWidth, 0));
      const double y = std::round(filter_length(Self->Y, render.ContainerHeight, 0));
      const double width = std::round(filter_length(Self->Width, render.ContainerWidth, render.ContainerWidth));
      const double height = std::round(filter_length(Self->Height, render.ContainerHeight, render.ContainerHeight));

      if ((width <= 0) or (height <= 0)) return ERR::NothingDone;
      region = { x, y, x + width, y + height };

      if ((not finite_region(region)) or (not transform_filter_region(region, render.ToScene))) {
         return ERR::InvalidValue;
      }

      region = { std::trunc(region.left), std::trunc(region.top),
         std::trunc(region.right), std::trunc(region.bottom) };
   }

   if (not finite_region(region)) return ERR::InvalidValue;
   if (not region.valid()) return ERR::NothingDone;

   const double page_width = viewport->Scene->PageWidth, page_height = viewport->Scene->PageHeight;
   if ((page_width <= 0) or (page_height <= 0)) return ERR::NothingDone;

   render.FilterClip = region;

   double reach_x, reach_y, point_reach_x, point_reach_y;
   bool entire_region;
   if (auto error = filter_reach(render, reach_x, reach_y, point_reach_x, point_reach_y, entire_region);
       error != ERR::Okay) return error;

   // True if Clip can be allocated as a processing surface.

   const auto allocatable = [](const TClipRectangle<double> &Clip) {
      if ((Clip.left < std::numeric_limits<int>::min()) or (Clip.top < std::numeric_limits<int>::min()) or
          (Clip.right > std::numeric_limits<int>::max()) or (Clip.bottom > std::numeric_limits<int>::max()) or
          (Clip.width() > 0xffff) or (Clip.height() > 0xffff)) return false;
      size_t bytes;
      int stride;
      return filter_surface_size(int(Clip.width()), int(Clip.height()), 4, bytes, stride) IS ERR::Okay;
   };

   auto clip = region;
   render.Expanded = entire_region and (not render.Bounded) and allocatable(region);
   if (not render.Expanded) {
      const double max_margin = std::max(page_width, page_height);
      const double margin_x = std::ceil(std::min(reach_x, max_margin));
      const double margin_y = std::ceil(std::min(reach_y, max_margin));
      clip.shrinking({ -margin_x, -margin_y, page_width + margin_x, page_height + margin_y });
      if (not clip.valid()) return ERR::NothingDone;
      const auto fits_expansion = [&](const TClipRectangle<double> &Clip) {
         return (not render.Bounded) and allocatable(Clip);
      };
      if (include_whole_inputs(render, region, margin_x, margin_y, clip, fits_expansion)) render.Expanded = true;
      if ((point_reach_x > 0) or (point_reach_y > 0)) {
         const double map_x = margin_x + std::ceil(point_reach_x), map_y = margin_y + std::ceil(point_reach_y);
         auto map_clip = region;
         map_clip.shrinking({ -map_x, -map_y, page_width + map_x, page_height + map_y });
         map_clip.expanding(clip);
         if ((map_clip.as_array() != clip.as_array()) and fits_expansion(map_clip)) {
            clip = map_clip;
            render.Expanded = true;
         }
      }
   }

   if ((clip.left < std::numeric_limits<int>::min()) or (clip.top < std::numeric_limits<int>::min()) or
       (clip.right > std::numeric_limits<int>::max()) or (clip.bottom > std::numeric_limits<int>::max()) or
       (clip.width() > 0xffff) or (clip.height() > 0xffff)) return ERR::OutOfRange;

   render.VectorClip = { int(clip.left), int(clip.top), int(clip.right), int(clip.bottom) };
   if (auto error = filter_surface_size(render.VectorClip.width(), render.VectorClip.height(), 4,
       render.BitmapBytes, render.BitmapStride); error != ERR::Okay) return error;

   render.Transform = render.ToScene;
   render.Transform.translate(-clip.left, -clip.top);
   render.Inverse = render.Transform;
   TClipRectangle<double> local = { 0, 0, clip.width(), clip.height() };
   if ((not invert_filter_transform(render.Inverse)) or (not transform_filter_region(local, render.Inverse))) {
      return ERR::InvalidValue;
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Resolve the primitive subregion in client user coordinates.  With only producer images it defaults to their
// union.  A qualifying standard source or the absence of qualifying inputs uses the filter region.

static TClipRectangle<double> resolve_subregion(const filter_render_context &Render, const filter_step &Step)
{
   TClipRectangle<double> inputs = { std::numeric_limits<double>::max(), std::numeric_limits<double>::max(),
      std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest() };
   bool referenced = false, standard = false;

   for (const auto &input : Step.Inputs) {
      if (not input.Contract.ContributesRegion) continue;
      if (input.Producer) {
         inputs.expanding(input.Producer->Subregion);
         referenced = true;
      }
      else if (input.Source != VSF::NONE) standard = true;
   }

   const auto &region = (referenced and (not standard)) ? inputs : Render.FilterRegion;
   const auto effect = Step.Effect;

   double x = region.left, y = region.top, width = region.width(), height = region.height();
   if (Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) {
      const auto &bounds = Render.ClientBounds;
      if (effect->X.defined()) x = bounds.left + (effect->X * bounds.width());
      if (effect->Y.defined()) y = bounds.top + (effect->Y * bounds.height());
      if (effect->Width.defined()) width = effect->Width * bounds.width();
      if (effect->Height.defined()) height = effect->Height * bounds.height();
   }
   else {
      x = filter_length(effect->X, Render.ViewportWidth, x);
      y = filter_length(effect->Y, Render.ViewportHeight, y);
      width = filter_length(effect->Width, Render.ViewportWidth, width);
      height = filter_length(effect->Height, Render.ViewportHeight, height);
   }

   return { x, y, x + width, y + height };
}

static ERR compute_subregion(const filter_render_context &Render, filter_step &Step)
{
   auto local = Step.Subregion = resolve_subregion(Render, Step);
   if ((not finite_region(local)) or (local.valid() and (not transform_filter_region(local, Render.Transform)))) {
      kt::Log("FilterGeometry").warning("%s #%d has an invalid subregion.", Step.Effect->className(), Step.Effect->UID);
      return ERR::InvalidValue;
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Clip each result before later primitives can sample it.  Use the same binary pixel-centre test for the
// transformed filter region and primitive subregion.

static void clip_to_subregion(const filter_render_context &Render, const filter_step &Step)
{
   auto sub = Step.Subregion;
   if ((Render.Transform.shx != 0) or (Render.Transform.shy != 0)) {
      // The processing rectangle includes corners outside the transformed filter region.
      sub.shrinking(Render.FilterRegion);
   }
   else {
      auto region = Render.FilterRegion;
      if (Step.Format != filter_surface_format::RGBA8) {
         // Numerical surfaces can include padding around the primitive.
         region = { 0, 0, double(Step.Result.Width), double(Step.Result.Height) };
         transform_filter_region(region, Render.Inverse);
      }

      if ((sub.left <= region.left) and (sub.top <= region.top) and
          (sub.right >= region.right) and (sub.bottom >= region.bottom)) return;
   }

   auto clip_pixels = [&](const TClipRectangle<int> &Valid, auto ClearRow) {
      for (int y = Valid.top; y < Valid.bottom; y++) {
         const auto clear = ClearRow(y);
         for (int x = Valid.left; x < Valid.right; x++) {
            double px, py;
            map_filter_pixel_centre(Render.Inverse, x, y, px, py);
            if (not sub.hit_test(px, py)) clear(x);
         }
      }
   };

   if (auto bmp = Step.Effect->Target; bmp) {
      if (bmp->BytesPerPixel != 4) return;
      clip_pixels({ bmp->Clip.Left, bmp->Clip.Top, bmp->Clip.Right, bmp->Clip.Bottom }, [&](int Y) {
         auto row = (uint32_t *)(bmp->Data + std::ptrdiff_t(Y) * bmp->LineWidth);
         return [=](int X) { row[X] = 0; };
      });
   }
   else {
      const auto &view = Step.Result;
      auto data = Step.Surface->Data.get();
      const int components = filter_components(Step.Format);
      const float fill = Step.Operation.NumericClipValue;
      clip_pixels(view.Valid, [&](int Y) {
         auto row = (float *)(data + std::ptrdiff_t(Y) * view.Stride);
         return [=](int X) { std::fill_n(row + std::ptrdiff_t(X) * components, components, fill); };
      });
   }
}
