// Sampling reach, clip regions and primitive subregions.

#include "filter_resample.h"

//********************************************************************************************************************
// Install the active grid and its local bitmap transform.

void step_render_frame::switch_frame(filter_render_context &Render, const filter_step *Step)
{
   auto frame = Render.BaseFrame;
   if (Step) {
      frame.Scale = Step->Scale;
      frame.VectorClip = Step->StepClip;
      frame.FilterClip = filter_resample::scaled_grid_bounds(Render.BaseFrame.FilterClip, frame.Scale);
      frame.ToScene.scale(frame.Scale);
      frame.Transform = frame.ToScene;
      frame.Transform.translate(-double(frame.VectorClip.left), -double(frame.VectorClip.top));
      frame.Inverse = frame.Transform;
      if ((not finite_region(frame.FilterClip)) or (not invert_filter_transform(frame.Inverse))) {
         Error = ERR::InvalidValue;
         return;
      }
      frame.BitmapStride = frame.VectorClip.width() * 4;
      frame.BitmapBytes = size_t(frame.BitmapStride) * frame.VectorClip.height();
   }

   Saved = Active;
   Active = frame;
}

//********************************************************************************************************************
// A transition adds the source kernel's reach and room for the target grid's rounded edges, in base device pixels.

static double resampling_reach(double SourceScale, double TargetScale, VSM Method)
{
   if (SourceScale IS TargetScale) return 0.0;
   const int halo = filter_resample::resample_halo(SourceScale, TargetScale, Method);
   return std::ceil(double(halo) / SourceScale + 1.0 / TargetScale);
}

static double input_scale(const filter_plan &Plan, const filter_input &Input)
{
   if (Input.Producer) return Input.Producer->Scale;
   if (is_client_source(Input.Source)) return Plan.SourceCapture.Scale;
   return 1.0;
}

static TClipRectangle<double> expand_filter_clip(const TClipRectangle<double> &Clip, double Reach)
{
   if ((Reach <= 0.0) or (not Clip.valid())) return Clip;
   return { Clip.left - Reach, Clip.top - Reach, Clip.right + Reach, Clip.bottom + Reach };
}

//********************************************************************************************************************
// The sampling margin of one step: its own reach, or that of a wider named or parameter input.

struct step_reach {
   double X = 0, Y = 0;
   bool EntireRegion = false;
   bool PointSampled = false;  // A bilinear parameter map is bound
   bool StandardField = false; // A named input reads a standard source
};

template<class Measure>
static auto measure_on_step_grid(const filter_step &Step, const Measure &MeasureReach)
{
   if (Step.Scale IS 1.0) return MeasureReach();

   auto &render = *Step.Effect->Filter->Render;
   const auto to_scene = render.ToScene;
   const auto filter_clip = render.FilterClip;
   auto restore = kt::Defer([&]() {
      render.ToScene = to_scene;
      render.FilterClip = filter_clip;
   });
   render.ToScene.scale(Step.Scale);
   render.FilterClip = filter_resample::scaled_grid_bounds(filter_clip, Step.Scale);
   return MeasureReach();
}

static ERR filter_step_reach(const filter_step &Step, step_reach &Reach)
{
   const auto sampling = measure_on_step_grid(Step, [&]() { return Step.Operation.Sampling(Step); });
   const auto valid = [](const filter_sampling &Sampling) {
      const bool unbounded = Sampling.Access IS filter_access::FULL_INPUT;
      return (Sampling.X >= 0) and (Sampling.Y >= 0) and
         (unbounded or (std::isfinite(Sampling.X) and std::isfinite(Sampling.Y)));
   };

   if ((sampling.Error != ERR::Okay) or (not valid(sampling))) {
      kt::Log("FilterGeometry").warning("%s #%d has invalid sampling reach.", Step.Effect->className(),
         Step.Effect->UID);
      return (sampling.Error != ERR::Okay) ? sampling.Error : ERR::InvalidValue;
   }

   Reach = { sampling.X, sampling.Y, sampling.EntireRegion };
   for (const auto &input : Step.Inputs) {
      if ((input.Role != filter_input_role::NAMED) and (input.Role != filter_input_role::PARAMETER) and
          (input.Role != filter_input_role::CURVE_PARAM)) continue;
      const auto &reach = input.Contract.Sampling;
      if (not valid(reach)) {
         return filter_input_error(Step.Effect, input.Role, input.Slot, ERR::InvalidValue,
            "invalid sampling reach");
      }

      if (input.Source IS VSF::NONE) continue;

      Reach.X = std::max(Reach.X, reach.X);
      Reach.Y = std::max(Reach.Y, reach.Y);
      Reach.EntireRegion = Reach.EntireRegion or reach.EntireRegion;
      Reach.PointSampled = Reach.PointSampled or (((input.Role IS filter_input_role::PARAMETER) or
         (input.Role IS filter_input_role::CURVE_PARAM)) and
         (input.Contract.Interpolation IS filter_interpolation::BILINEAR));
      Reach.StandardField = Reach.StandardField or ((input.Role IS filter_input_role::NAMED) and
         (input.Source != VSF::REFERENCE));
   }
   if (Step.Scale != 1.0) {
      Reach.X /= Step.Scale;
      Reach.Y /= Step.Scale;
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Point-sampled maps can be read away from the output pixel, such as at an element centre or along a trace.

static std::pair<double, double> filter_point_reach(const filter_render_context &Render, const filter_step &Step,
   const step_reach &Reach)
{
   const auto measure = Step.Operation.PointReach;
   if ((not measure) or ((not Reach.PointSampled) and (not Reach.StandardField))) return {};

   const auto [x, y] = measure_on_step_grid(Step, [&]() {
      return measure(Step.Effect, Render, Reach.PointSampled, Reach.StandardField);
   });
   return { x / Step.Scale, y / Step.Scale };
}

//********************************************************************************************************************
// Sum the sampling margins across the pipeline.  Reference tiles are included separately using their geometry.

static ERR filter_reach(const filter_render_context &Render, double &ReachX, double &ReachY,
   double &PointReachX, double &PointReachY, bool &EntireRegion)
{
   ReachX = ReachY = 0;
   PointReachX = PointReachY = 0;
   EntireRegion = false;
   for (const auto &step : Render.Plan.Steps) {
      step_reach reach;
      if (auto error = filter_step_reach(step, reach); error != ERR::Okay) return error;

      ReachX += reach.X;
      ReachY += reach.Y;
      if (Render.Plan.Scaled) {
         double transition = 0;
         for (const auto &input : step.Inputs) {
            if (input.Source IS VSF::NONE) continue;
            const auto method = filter_input_scale_method(Render.Plan, step, input);
            transition = std::max(transition, resampling_reach(input_scale(Render.Plan, input), step.Scale, method));
         }
         ReachX += transition;
         ReachY += transition;
      }
      EntireRegion = EntireRegion or reach.EntireRegion;
      if (step.Operation.PointReachIncludesSampling) {
         // Displaced dots can cover page pixels while sampling their original centres outside the page margin.
         PointReachX += reach.X;
         PointReachY += reach.Y;
      }
      else {
         const auto [x, y] = filter_point_reach(Render, step, reach);
         PointReachX += x;
         PointReachY += y;
      }
   }
   if (Render.Plan.Scaled) {
      const auto &final = *Render.Plan.Final;
      const double transition = resampling_reach(final.Scale, 1.0, final.ScaleFilter);
      ReachX += transition;
      ReachY += transition;
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Replaces Region with the axis-aligned bounds of its transformed corners.  Returns false if any result is not
// finite.

bool transform_filter_region(TClipRectangle<double> &Region, const agg::trans_affine &Transform)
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

static bool tile_reads_in_place(const filter_render_context &Render, const filter_step &Step,
   const tile_geometry &Geometry)
{
   auto output = Step.Subregion;
   output.shrinking(Render.FilterRegion);
   const auto &tile = Geometry.Tile;
   return Geometry.aligned() and (output.left >= tile.left) and (output.top >= tile.top) and
      (output.right <= tile.right) and (output.bottom <= tile.bottom);
}

static bool clamps_filter_input(const filter_step &Step)
{
   return Step.Operation.ClampsInput and Step.Operation.ClampsInput(Step.Effect);
}

// Extended transforms reserve their exact source footprint in the required-input pass.

static bool needs_transform_capture(const filter_step &Step)
{
   return (Step.Effect->classID() IS CLASSID::TRANSFORMFX) and
      ((Step.Format != filter_surface_format::RGBA8) or (not transformfx_svg_compatible(Step.Effect)));
}

static std::pair<double, double> clamp_filter_axis(double Start, double End, double Min, double Max)
{
   if (End <= Min) return { Min, std::min(Min + 1.0, Max) };
   if (Start >= Max) return { std::max(Max - 1.0, Min), Max };
   return { std::max(Start, Min), std::min(End, Max) };
}

//********************************************************************************************************************
// Reserve the input areas that an effect can read in full, with the sampling margin they may need, even when they
// are off-page.  These are the source tiles of TileFX, which can be patches of standard sources, and the subregions
// of inputs declared with WholeProducer.  ScatterFX can also read standard sources over the filter region or a
// source rectangle.  Clamped rank and motion blur filters can read an edge beyond the page margin.  Optional
// expansions are included only if Fits accepts the result.  Returns true if an optional expansion was included.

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
   auto whole_producer = [](const filter_input &Input) {
      return Input.Contract.WholeProducer and Input.Producer;
   };
   auto coarse_clamp = [](const filter_step &Step) {
      return (Step.Effect->classID() != CLASSID::TRANSFORMFX) and clamps_filter_input(Step);
   };
   auto &steps = Render.Plan.Steps;
   if (std::ranges::none_of(steps, [&](const filter_step &Step) {
      return is_tile(Step) or is_scatter(Step) or coarse_clamp(Step) or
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
      if (tile_reads_in_place(Render, step, geometry)) continue;

      auto read = geometry.Tile;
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
      const size_t particle_count = scatterfx_particle_count(step.Effect);

      primitive_frame frame;
      if (not frame.init(Render)) continue;

      for (size_t i = 0; (i < particle_count) and (i < step.Inputs.size()); i++) {
         const auto &input = step.Inputs[i];
         if ((input.Role != filter_input_role::PARTICLE) or (input.Producer) or (input.Source IS VSF::NONE) or
             (input.Source IS VSF::REFERENCE)) continue;
         TClipRectangle<double> read;
         scatterfx_particle_source_rect(step.Effect, i, Render, frame.X, frame.Y, frame.Width, frame.Height, read);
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

   const bool transformed = (Render.ToScene.shx != 0) or (Render.ToScene.shy != 0);
   for (const auto &step : steps | std::views::reverse) {
      if (not coarse_clamp(step)) continue;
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
         const auto [left, right] = clamp_filter_axis(Clip.left, Clip.right, source.left, source.right);
         const auto [top, bottom] = clamp_filter_axis(Clip.top, Clip.bottom, source.top, source.bottom);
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
// Follow the inputs of the visible result back through the graph.  Radial and slope blurs and transforms reserve
// their actual source reads, including the reads of output pixels that off-page consumers depend on.

template<class FITS>
static ERR include_required_inputs(filter_render_context &Render, TClipRectangle<double> &Clip, FITS Fits)
{
   auto &steps = Render.Plan.Steps;
   if (std::ranges::none_of(steps, [](const filter_step &Step) {
      const auto id = Step.Effect->classID();
      return (id IS CLASSID::RADIALBLURFX) or (id IS CLASSID::SLOPEBLURFX) or needs_transform_capture(Step);
   })) return ERR::Okay;

   for (auto &step : steps) step.Subregion = resolve_subregion(Render, step);
   auto &required = Render.Plan.Final->RequiredOutput;
   required = Render.FilterClip;
   if (not Render.LocalCoordinates) {
      const auto final = Render.Plan.Final;
      const double margin = resampling_reach(final->Scale, 1.0, final->ScaleFilter);
      required.shrinking(expand_filter_clip(Render.output_bounds(), margin));
   }

   auto require_output = [](filter_step &Step, const TClipRectangle<double> &Area) {
      if (Step.RequiredOutput.valid()) Step.RequiredOutput.expanding(Area);
      else Step.RequiredOutput = Area;
   };

   // Feedback reads the retained frame after drawing and can capture any step in the graph.
   for (const auto &feedback : Render.Plan.FeedbackCaptures) require_output(*feedback.SourceStep, Clip);

   auto capture = Clip;
   auto require = [&](const filter_step &Step, const filter_input &Input, TClipRectangle<double> Read, bool Capture) {
      if (not Read.valid()) return;
      const auto method = filter_input_scale_method(Render.Plan, Step, Input);
      Read = expand_filter_clip(Read, resampling_reach(input_scale(Render.Plan, Input), Step.Scale, method));
      Read = { std::floor(Read.left), std::floor(Read.top), std::ceil(Read.right), std::ceil(Read.bottom) };
      Read.shrinking(Render.FilterClip);
      if (not Read.valid()) return;
      if (Capture) capture.expanding(Read);
      if (auto producer = Input.Producer) {
         require_output(*producer, Read);
         producer->CaptureInputs = producer->CaptureInputs or Capture;
      }
   };

   const bool transformed = (Render.ToScene.shx != 0) or (Render.ToScene.shy != 0);
   for (auto &step : steps | std::views::reverse) {
      if (not step.RequiredOutput.valid()) continue;

      auto subregion = step.Subregion;
      subregion.shrinking(Render.FilterRegion);
      const auto output = filter_producer_region(Render.ToScene, subregion, step.RequiredOutput);
      if (not output.valid()) continue;

      const auto class_id = step.Effect->classID();
      if ((class_id IS CLASSID::RADIALBLURFX) or (class_id IS CLASSID::TRANSFORMFX)) {
         TClipRectangle<double> read;
         const bool radial = class_id IS CLASSID::RADIALBLURFX;
         if (radial) {
            if (auto error = radialblurfx_source_read(Render, step, output, read); error != ERR::Okay) return error;
         }
         else read = transformfx_source_read(Render, step, output);

         const bool capture_inputs = radial or step.CaptureInputs or needs_transform_capture(step);
         if (capture_inputs) capture.expanding(output);
         require(step, step.Inputs.front(), read, capture_inputs);
         for (const auto &input : step.Inputs.subspan(1)) {
            auto map_read = output;
            if (input.Producer) {
               auto domain = input.Producer->Subregion;
               domain.shrinking(Render.FilterRegion);
               const auto source = filter_producer_region(Render.ToScene, domain, Render.FilterClip);
               if (input.Contract.WholeProducer) map_read = source;
               else map_read.shrinking(source);
            }
            require(step, input, map_read, capture_inputs);
         }
         continue;
      }

      if (class_id IS CLASSID::SLOPEBLURFX) step.CaptureInputs = true;
      step_reach reach;
      if (auto error = filter_step_reach(step, reach); error != ERR::Okay) return error;
      const auto [map_x, map_y] = filter_point_reach(Render, step, reach);
      for (const auto &input : step.Inputs) {
         if (input.Source IS VSF::NONE) continue;
         // The whole-input pass already reserves standard scatter motifs using their explicit source rectangles.
         if ((not input.Producer) and ((not step.CaptureInputs) or (input.Role IS filter_input_role::PARTICLE))) {
            continue;
         }

         const bool map = (input.Role IS filter_input_role::NAMED) or (input.Role IS filter_input_role::PARAMETER) or
            (input.Role IS filter_input_role::CURVE_PARAM);
         const double reach_x = reach.X + (map ? map_x : 0);
         const double reach_y = reach.Y + (map ? map_y : 0);
         auto read = TClipRectangle<double>{
            output.left - reach_x, output.top - reach_y, output.right + reach_x, output.bottom + reach_y
         };
         auto domain = input.Producer ? input.Producer->Subregion : Render.FilterRegion;
         bool whole = input.Producer and (input.Contract.WholeProducer or reach.EntireRegion);
         if (class_id IS CLASSID::TILEFX) {
            tile_geometry geometry;
            if (not resolve_tile_geometry(Render, step, geometry)) continue;
            if (tile_reads_in_place(Render, step, geometry)) read = output;
            else {
               domain.shrinking(geometry.Tile);
               whole = true;
            }
         }
         domain.shrinking(Render.FilterRegion);
         const auto source = filter_producer_region(Render.ToScene, domain, Render.FilterClip);
         if (not source.valid()) continue;

         const bool clamp_slope = (class_id IS CLASSID::SLOPEBLURFX) and (input.Role IS filter_input_role::NAMED) and
            (input.Contract.Edge IS FEM::CLAMP);
         const bool clamp = clamp_slope or ((input.Role IS filter_input_role::INPUT) and clamps_filter_input(step));
         if (whole or (clamp and transformed)) read = source;
         else if (clamp) {
            // Clamp the path taps to the field before adding the stencil around those taps.
            double stencil_x = 0, stencil_y = 0;
            if (clamp_slope and (not reach.EntireRegion) and ((reach.X > 0) or (reach.Y > 0))) {
               const auto stencil = measure_on_step_grid(step, [&]() {
                  return slopeblurfx_stencil_reach(step.Effect, Render);
               });
               if (stencil.Error != ERR::Okay) return stencil.Error;
               stencil_x = stencil.X / step.Scale;
               stencil_y = stencil.Y / step.Scale;
            }
            const auto [left, right] = clamp_filter_axis(read.left + stencil_x, read.right - stencil_x,
               source.left, source.right);
            const auto [top, bottom] = clamp_filter_axis(read.top + stencil_y, read.bottom - stencil_y,
               source.top, source.bottom);
            read = { left - stencil_x, top - stencil_y, right + stencil_x, bottom + stencil_y };
            read.shrinking(source);
         }
         else read.shrinking(source);
         require(step, input, read, step.CaptureInputs);
      }
   }

   if (capture.as_array() != Clip.as_array()) {
      if (not Fits(capture)) {
         kt::Log("FilterGeometry").warning("Required filter input pixels do not fit the processing area.");
         return ERR::OutOfRange;
      }
      Clip = capture;
      Render.Expanded = true;
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// True if Clip has integer coordinates and the dimensions of a bitmap.

static bool surface_clip_in_range(const TClipRectangle<double> &Clip)
{
   return not ((Clip.left < std::numeric_limits<int>::min()) or (Clip.top < std::numeric_limits<int>::min()) or
      (Clip.right > std::numeric_limits<int>::max()) or (Clip.bottom > std::numeric_limits<int>::max()) or
      (Clip.width() > 0xffff) or (Clip.height() > 0xffff));
}

//********************************************************************************************************************
// All producers on the same grid share a clip, including the largest halo needed by a consumer of that grid.
// The base clip already includes the resampling reach and is also used for standard sources and composition.

static ERR prepare_step_clips(filter_render_context &Render)
{
   auto &plan = Render.Plan;
   if (not plan.Scaled) {
      for (auto &step : plan.Steps) step.StepClip = Render.VectorClip;
      return ERR::Okay;
   }

   std::unordered_map<double, int> halos;
   auto include = [&](double Source, double Target, VSM Method) {
      if ((Source IS 1.0) or (Source IS Target)) return;
      auto &halo = halos[Source];
      halo = std::max(halo, filter_resample::resample_halo(Source, Target, Method));
   };
   include(plan.Final->Scale, 1.0, plan.Final->ScaleFilter);
   for (const auto &step : plan.Steps) {
      for (const auto &input : step.Inputs) {
         include(input_scale(plan, input), step.Scale, filter_input_scale_method(plan, step, input));
      }
   }

   const auto &clip = Render.VectorClip;
   const TClipRectangle<double> base{ double(clip.left), double(clip.top), double(clip.right), double(clip.bottom) };
   const auto bounded = [](double Value) {
      return int(std::clamp(Value, double(std::numeric_limits<int>::min()), double(std::numeric_limits<int>::max())));
   };
   const auto &limits = Render.FilterClip;
   const TClipRectangle<int> limit{ bounded(limits.left), bounded(limits.top),
      bounded(limits.right), bounded(limits.bottom) };

   auto prepare = [&](filter_step &Step) {
      if (Step.Scale IS 1.0) {
         Step.StepClip = Render.VectorClip;
         return ERR::Okay;
      }

      const auto grid = filter_resample::scaled_grid_bounds(base, Step.Scale);
      if (surface_clip_in_range(grid)) {
         const auto scaled = filter_resample::scaled_step_clip(clip, limit, Step.Scale, halos[Step.Scale]);
         const auto width = int64_t(scaled.right) - scaled.left;
         const auto height = int64_t(scaled.bottom) - scaled.top;
         if (scaled.valid() and (width <= 0xffff) and (height <= 0xffff)) {
            size_t bytes;
            int stride;
            const size_t pixel_bytes = filter_pixel_bytes(Step.Format);
            if (filter_surface_size(int(width), int(height), pixel_bytes, bytes, stride) IS ERR::Okay) {
               Step.StepClip = scaled;
               return ERR::Okay;
            }
         }
      }

      return ERR::AllocMemory;
   };

   for (auto &step : plan.Steps) {
      if (prepare(step) IS ERR::Okay) continue;
      kt::Log("FilterGeometry").warning("%s #%d exceeds the surface limits at scale %g.",
         step.Effect->className(), step.Effect->UID, step.Scale);
      return ERR::AllocMemory;
   }
   return prepare(plan.SourceCapture);
}

//********************************************************************************************************************
// A scene filter can render its entire region once and composite it at any whole-pixel offset. The backdrop is
// stationary in the scene. SourceGraphic and SourceAlpha can move, with their captured pixels checked on each draw.

static bool can_render_filter_locally(filter_render_context &Render, const TClipRectangle<double> &Region)
{
   if ((not Render.ClientVector) or (not Render.PreferLocalCoordinates) or
       (not surface_clip_in_range(Region))) return false;

   auto visible = Region;
   visible.shrinking(Render.output_bounds());
   if (not visible.valid()) return false;

   const auto &plan = Render.Plan;
   if (Render.Plan.standard_source(VSF::BKGD).Consumers or Render.Plan.standard_source(VSF::BKGD_ALPHA).Consumers) {
      return false;
   }

   size_t total = 0;
   bool final_only = false;
   for (const auto &step : plan.Steps) {
      if ((not step.Operation.LocalCoordinates) or (not step.Operation.Cacheable) or step.Operation.ContentKeyed) {
         return false;
      }

      if (has_filter_draw_subscribers(step.Effect)) return false;

      size_t bytes;
      int stride;
      const size_t pixel_bytes = filter_pixel_bytes(step.Format);
      const TClipRectangle<double> local{ 0.0, 0.0, Region.width(), Region.height() };
      const auto clip = (step.Scale IS 1.0) ? local : filter_resample::scaled_grid_bounds(local, step.Scale);
      if ((not surface_clip_in_range(clip)) or
          (filter_surface_size(int(clip.width()), int(clip.height()), pixel_bytes, bytes, stride) != ERR::Okay)) {
         return false;
      }

      if ((&step IS plan.Final) and (bytes > MAX_CACHED_STEP_BYTES)) return false;
      if (bytes > MAX_FILTER_SURFACE_BYTES - total) return false;
      total += bytes;
      final_only = final_only or (bytes > MAX_CACHED_STEP_BYTES) or (total > MAX_RETAINED_FILTER_BYTES);
   }

   if (final_only and (Render.Plan.standard_source(VSF::GRAPHIC).Consumers or
       Render.Plan.standard_source(VSF::ALPHA).Consumers)) return false;

   if (plan.SourceCapture.Scale > 1.0) {
      const auto clip = filter_resample::scaled_grid_bounds({ 0, 0, Region.width(), Region.height() },
         plan.SourceCapture.Scale);

      size_t bytes;
      int stride;
      const auto pixel_bytes = filter_pixel_bytes(plan.SourceCapture.Format);
      if (filter_surface_size(int(clip.width()), int(clip.height()), pixel_bytes, bytes, stride) != ERR::Okay) {
         return false;
      }
      if (bytes > MAX_FILTER_SURFACE_BYTES - total) return false;
      total += bytes;

      if (Render.Plan.standard_source(VSF::ALPHA).Consumers) {
         if (bytes > MAX_FILTER_SURFACE_BYTES - total) return false;
         total += bytes;
      }
   }

   const bool hdr = plan.Final->Format IS filter_surface_format::RGBA_F32;
   const bool display = hdr and (not Render.HDROutput);
   if ((plan.Final->Scale != 1.0) or display) {
      // Only a bitmap destination needs a display copy in addition to the resampled float result.
      const size_t pixel_bytes = (display ? 4 : 0) +
         ((plan.Final->Scale != 1.0) ? filter_pixel_bytes(plan.Final->Format) : 0);
      size_t bytes;
      int stride;
      if (filter_surface_size(int(Region.width()), int(Region.height()), pixel_bytes, bytes, stride) != ERR::Okay) {
         return false;
      }
      if (bytes > MAX_FILTER_SURFACE_BYTES - total) return false;
   }

   Render.CacheFinalOnly = final_only;
   return true;
}

//********************************************************************************************************************
// Resolves the filter region in scene device pixels.

ERR resolve_device_filter_region(extVectorFilter *Self, TClipRectangle<double> &Region)
{
   auto &render = *Self->Render;
   const auto viewport = render.ClientViewport;
   auto region = render.FilterRegion;
   bool transform = true;

   if (render.FilterUnits IS VUNIT::BOUNDING_BOX) {
      transform = render.AspectRatio IS VFA::NONE;
      auto bounds = transform ? render.ClientBounds : render.SceneBounds;

      if (not finite_region(bounds)) return ERR::InvalidValue;

      if ((not bounds.valid()) and viewport) {
         bounds = render.device_bounds(viewport->vpBounds);
         transform = false;
      }

      if (render.AspectRatio IS VFA::NONE) {
         const double left = std::round(bounds.left), top = std::round(bounds.top);
         bounds = { left, top, left + std::round(bounds.width()), top + std::round(bounds.height()) };
      }

      if ((not transform) or (not render.Padded)) region = box_filter_region(Self, bounds);
      if (render.Padded and (not transform)) {
         // Scene bounds already include the client transform.  Map just the offsets, without translation.
         auto linear = render.ToScene;
         linear.tx = linear.ty = 0;
         TClipRectangle<double> offsets { -Self->PadLeft, -Self->PadTop, Self->PadRight, Self->PadBottom };
         if (not transform_filter_region(offsets, linear)) return ERR::InvalidValue;
         region.left   += offsets.left;
         region.top    += offsets.top;
         region.right  += offsets.right;
         region.bottom += offsets.bottom;

         // Device bounds and rounded local bounds can differ, particularly on rotated or reflected clients.
         auto local = render.FilterRegion;
         if (not transform_filter_region(local, render.ToScene)) return ERR::InvalidValue;
         region.expanding(local);
      }
   }

   if (render.Padded or (render.FilterUnits IS VUNIT::BOUNDING_BOX)) {
      if (transform and region.valid() and (not transform_filter_region(region, render.ToScene))) {
         return ERR::InvalidValue;
      }
      region = { std::floor(region.left), std::floor(region.top),
         std::ceil(region.right), std::ceil(region.bottom) };
   }
   else {
      const bool aligned = (render.ToScene.shx IS 0) and (render.ToScene.shy IS 0);
      if (not aligned) {
         region.right = region.left + std::round(region.width());
         region.bottom = region.top + std::round(region.height());
      }

      if ((not finite_region(region)) or (not transform_filter_region(region, render.ToScene))) {
         return ERR::InvalidValue;
      }

      if (aligned) {
         // Match numerical samples by rounding only after transforming the full fractional extent.  A reflection
         // swaps the inclusive and exclusive edges when a pixel centre lies exactly on the boundary.
         auto cut = [](double Edge, double Scale) {
            return Scale < 0 ? std::floor(Edge + 0.5) : std::ceil(Edge - 0.5);
         };
         region = { cut(region.left, render.ToScene.sx), cut(region.top, render.ToScene.sy),
            cut(region.right, render.ToScene.sx), cut(region.bottom, render.ToScene.sy) };
      }
      else region = { std::trunc(region.left), std::trunc(region.top),
         std::trunc(region.right), std::trunc(region.bottom) };
   }

   if (not finite_region(region)) return ERR::InvalidValue;
   if (not region.valid()) return ERR::NothingDone;

   Region = region;
   return ERR::Okay;
}

//********************************************************************************************************************
// Computes the processing rectangle in scene device pixels.  The filter region is extended by the pipeline's
// sampling reach.  Effects that need the whole filter region use it directly when its processing surface fits.
// Otherwise the processing rectangle is limited to the visible output plus a bounded margin, the source tiles and the
// subregions of whole inputs that fit.  Off-centre parameter reads can extend the margin when space allows.
// The output area of an off-scene draw stands in for the page.

ERR set_clip_region(extVectorFilter *Self)
{
   auto &render = *Self->Render;
   const auto viewport = render.ClientViewport;
   TClipRectangle<double> region;
   if (auto error = resolve_device_filter_region(Self, region); error != ERR::Okay) return error;

   const auto page = render.page_bounds();
   const auto output = render.output_bounds();
   if ((not page.valid()) or (not output.valid())) return ERR::NothingDone;

   auto &plan = render.Plan;
   if (render.ClientVector and plan.Scaled) {
      auto &scale = plan.SourceCapture.Scale;
      for (const auto &step : plan.Steps) {
         if ((step.Scale > scale) and std::ranges::any_of(step.Inputs, [](const filter_input &Input) {
            return is_client_source(Input.Source);
         })) {
            scale = step.Scale;
         }
      }
   }

   render.FilterClip = region;

   double reach_x, reach_y, point_reach_x, point_reach_y;
   bool entire_region;
   if (auto error = filter_reach(render, reach_x, reach_y, point_reach_x, point_reach_y, entire_region);
       error != ERR::Okay) return error;

   // True if Clip can be allocated as a processing surface.

   const auto allocatable = [](const TClipRectangle<double> &Clip) {
      if (not surface_clip_in_range(Clip)) return false;
      size_t bytes;
      int stride;
      return filter_surface_size(int(Clip.width()), int(Clip.height()), 4, bytes, stride) IS ERR::Okay;
   };

   const auto fits_expansion = [&](const TClipRectangle<double> &Clip) {
      return (not render.Bounded) and allocatable(Clip);
   };
   const auto base_to_scene = render.ToScene;
   const auto &cached_frame = Self->LastFinalFrame;
   const bool reuse_final = (plan.MapMode != VFM::FINAL) and (not render.Bounded) and cached_frame.Valid and
      Self->StepCache and (Self->StepCache->bytes() > 0) and
      (cached_frame.GraphRevision IS Self->GraphRevision) and
      (cached_frame.ClientVector IS (render.ClientVector != nullptr)) and
      (cached_frame.BaseToScene.sx IS base_to_scene.sx) and (cached_frame.BaseToScene.shy IS base_to_scene.shy) and
      (cached_frame.BaseToScene.shx IS base_to_scene.shx) and (cached_frame.BaseToScene.sy IS base_to_scene.sy) and
      (cached_frame.BaseToScene.tx IS base_to_scene.tx) and (cached_frame.BaseToScene.ty IS base_to_scene.ty) and
      (cached_frame.Region.as_array() IS region.as_array()) and
      (cached_frame.Page.as_array() IS output.as_array());

   render.LocalCoordinates = ((not reuse_final) or cached_frame.LocalCoordinates) and
      can_render_filter_locally(render, region);
   const bool whole_region = render.LocalCoordinates or (entire_region and fits_expansion(region));
   const double max_margin = std::max({ page.width(), page.height(), output.width(), output.height() });
   const double margin_x = std::ceil(std::min(reach_x, max_margin));
   const double margin_y = std::ceil(std::min(reach_y, max_margin));
   auto clip = region;
   render.Expanded = whole_region;

   if (not whole_region) {
      clip.shrinking({ std::floor(output.left - margin_x), std::floor(output.top - margin_y),
         std::ceil(output.right + margin_x), std::ceil(output.bottom + margin_y) });
      if (not clip.valid()) return ERR::NothingDone;
      if (include_whole_inputs(render, region, margin_x, margin_y, clip, fits_expansion)) render.Expanded = true;
   }

   if (reuse_final and (not render.LocalCoordinates)) {
      auto expanded = clip;
      expanded.expanding(cached_frame.Clip);
      if ((expanded.as_array() != clip.as_array()) and fits_expansion(expanded)) {
         clip = expanded;
         render.Expanded = true;
      }
   }

   if (render.LocalCoordinates) {
      // Keeping the original pixel phase in ToScene distinguishes fractional moves and changes of scale.
      render.OutputOffsetX = int(clip.left);
      render.OutputOffsetY = int(clip.top);
      const auto viewport_bounds = render.device_bounds(viewport->vpBounds);
      const double viewport_x = std::floor(viewport_bounds.left);
      const double viewport_y = std::floor(viewport_bounds.top);
      const TClipRectangle<double> relative = {
         clip.left - viewport_x, clip.top - viewport_y, clip.right - viewport_x, clip.bottom - viewport_y
      };
      if (finite_region(relative) and surface_clip_in_range(relative)) {
         render.ViewportOffsetX = int(relative.left);
         render.ViewportOffsetY = int(relative.top);
      }
      render.ToScene.translate(-clip.left, -clip.top);
      clip = render.FilterClip = { 0, 0, clip.width(), clip.height() };
   }

   if (auto error = include_required_inputs(render, clip, fits_expansion); error != ERR::Okay) return error;

   if ((not whole_region) and ((point_reach_x > 0) or (point_reach_y > 0))) {
      const double map_x = margin_x + std::ceil(point_reach_x), map_y = margin_y + std::ceil(point_reach_y);
      auto map_clip = region;
      map_clip.shrinking({ std::floor(output.left - map_x), std::floor(output.top - map_y),
         std::ceil(output.right + map_x), std::ceil(output.bottom + map_y) });
      map_clip.expanding(clip);

      if ((map_clip.as_array() != clip.as_array()) and fits_expansion(map_clip)) {
         clip = map_clip;
         render.Expanded = true;
      }
   }

   if (not surface_clip_in_range(clip)) return ERR::OutOfRange;

   if ((plan.MapMode IS VFM::FINAL) and (not render.Bounded)) {
      render.FinalFrame = { Self->GraphRevision.load(), render.ClientVector != nullptr, render.LocalCoordinates,
         base_to_scene, region, output, render.LocalCoordinates ? region : clip, true };
   }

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

   if (render.Plan.Scaled) render.BaseFrame = render;
   return prepare_step_clips(render);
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

ERR compute_subregion(const filter_render_context &Render, filter_step &Step)
{
   auto local = Step.Subregion = resolve_subregion(Render, Step);
   if ((not finite_region(local)) or (local.valid() and (not transform_filter_region(local, Render.Transform)))) {
      kt::Log("FilterGeometry").warning("%s #%d has an invalid subregion.", Step.Effect->className(), Step.Effect->UID);
      return ERR::InvalidValue;
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Intersect a scanline with one half-open user-space interval.  Verify the analytic cut using the exact order
// of operations in map_filter_pixel_centre.  Cancellation near an edge can shift the cut by one or more pixels.

void intersect_filter_axis(double Slope, double Row, double Offset, double Low, double High,
   int &Left, int &Right)
{
   if (Slope IS 0) {
      if ((Row + Offset < Low) or (Row + Offset >= High)) Right = Left;
      return;
   }

   auto cut = [&](double Edge) {
      const double x = ((Edge - Offset) - Row) / Slope - 0.5;
      int p = int(std::clamp(std::ceil(x), double(Left), double(Right)));
      auto before = [&](int X) {
         const double v = (double(X) + 0.5) * Slope + Row + Offset;
         return (Slope > 0) ? (v < Edge) : (v >= Edge);
      };
      while ((p > Left) and (not before(p - 1))) --p;
      while ((p < Right) and before(p)) ++p;
      return p;
   };

   Left = cut((Slope > 0) ? Low : High);
   Right = cut((Slope > 0) ? High : Low);
}

//********************************************************************************************************************
// The scalar compositor and primitive clipper must agree on the covered pixels, including under rotation.

void intersect_subregion_row(const agg::trans_affine &Inverse, const TClipRectangle<double> &Sub,
   int Y, int &Left, int &Right)
{
   const double sy = filter_pixel_centre(Y);
   intersect_filter_axis(Inverse.sx, Inverse.shx * sy, Inverse.tx, Sub.left, Sub.right, Left, Right);
   intersect_filter_axis(Inverse.shy, Inverse.sy * sy, Inverse.ty, Sub.top, Sub.bottom, Left, Right);
}

//********************************************************************************************************************
// On an axis-aligned grid the two cuts are independent, including under reflection.

TClipRectangle<int> intersect_subregion_box(const agg::trans_affine &Inverse, const TClipRectangle<double> &Sub,
   TClipRectangle<int> Box)
{
   intersect_filter_axis(Inverse.sx, 0, Inverse.tx, Sub.left, Sub.right, Box.left, Box.right);
   intersect_filter_axis(Inverse.sy, 0, Inverse.ty, Sub.top, Sub.bottom, Box.top, Box.bottom);
   return Box;
}

//********************************************************************************************************************

static bool covers_region(const TClipRectangle<double> &Sub, const TClipRectangle<double> &Region)
{
   return (Sub.left <= Region.left) and (Sub.top <= Region.top) and
      (Sub.right >= Region.right) and (Sub.bottom >= Region.bottom);
}

//********************************************************************************************************************
// The area that a primitive's results must cover on the active grid, in client user coordinates.  Compare pixel
// centres with this area, and use the step's Subregion for geometry.
//
// On a reduced grid the last cell can lie partly inside the filter region while its centre is outside.  Pixels of
// the base grid within the region still sample that cell, so clearing it fades the edge of the resampled result.
// Where the primitive reaches the edge of the filter region, extend the area to the rounded edge of the surface.

TClipRectangle<double> filter_coverage_region(const filter_render_context &Render, const TClipRectangle<double> &Sub)
{
   if ((Render.Scale >= 1.0) or (Render.Inverse.shx != 0) or (Render.Inverse.shy != 0) or (not Sub.valid())) return Sub;

   TClipRectangle<double> surface = { 0, 0, double(Render.VectorClip.width()), double(Render.VectorClip.height()) };
   if (not transform_filter_region(surface, Render.Inverse)) return Sub;

   const auto &region = Render.FilterRegion;
   auto area = Sub;
   if (Sub.left <= region.left) area.left = std::min(Sub.left, surface.left);
   if (Sub.top <= region.top) area.top = std::min(Sub.top, surface.top);
   if (Sub.right >= region.right) area.right = std::max(Sub.right, surface.right);
   if (Sub.bottom >= region.bottom) area.bottom = std::max(Sub.bottom, surface.bottom);
   return area;
}

//********************************************************************************************************************
// Full-region RGBA images retain the rounded border samples needed when resampling back to the base grid.
// Leave rotated and skewed images to the scanline clipping in clip_to_subregion().

TClipRectangle<int> filter_image_clip(const filter_render_context &Render, const TClipRectangle<double> &Sub,
   TClipRectangle<int> Clip)
{
   const auto &inv = Render.Inverse;
   if ((inv.shx != 0) or (inv.shy != 0) or covers_region(Sub, Render.FilterRegion)) return Clip;
   return intersect_subregion_box(inv, filter_coverage_region(Render, Sub), Clip);
}

//********************************************************************************************************************
// Only touch the valid pixels.  A bitmap can have a narrower clip than the backing surface.

struct filter_clip_target {
   uint8_t *Data;
   int Stride;
   TClipRectangle<int> Valid;
   int Components;
   float Fill;

   explicit filter_clip_target(const filter_step &Step) {
      if (auto bmp = Step.Effect->Target) {
         Data = bmp->Data;
         Stride = bmp->LineWidth;
         Valid = { bmp->Clip.Left, bmp->Clip.Top, bmp->Clip.Right, bmp->Clip.Bottom };
         Components = 1;
         Fill = 0;
      }
      else {
         Data = Step.Surface->Data.get();
         Stride = Step.Result.Stride;
         Valid = Step.Result.Valid;
         Components = filter_components(Step.Format);
         Fill = filter_clip_value(Step);
      }
   }

   void clear(int Y, int Left, int Right) const {
      const auto count = std::ptrdiff_t(Right - Left) * Components;
      auto dst = Data + std::ptrdiff_t(Y) * Stride + std::ptrdiff_t(Left) * Components * sizeof(float);
      if (std::bit_cast<uint32_t>(Fill) IS 0) std::memset(dst, 0, count * sizeof(float));
      else std::fill_n((float *)dst, count, Fill);
   }

   void margins(int Y, int Left, int Right) const {
      if (Left >= Right) clear(Y, Valid.left, Valid.right);
      else {
         if (Left > Valid.left) clear(Y, Valid.left, Left);
         if (Right < Valid.right) clear(Y, Right, Valid.right);
      }
   }

   void outside(TClipRectangle<int> Keep) const {
      Keep.shrinking(Valid);
      if (not Keep.valid()) {
         for (int y = Valid.top; y < Valid.bottom; y++) clear(y, Valid.left, Valid.right);
         return;
      }

      for (int y = Valid.top; y < Keep.top; y++) clear(y, Valid.left, Valid.right);
      if ((Keep.left != Valid.left) or (Keep.right != Valid.right)) {
         for (int y = Keep.top; y < Keep.bottom; y++) margins(y, Keep.left, Keep.right);
      }
      for (int y = Keep.bottom; y < Valid.bottom; y++) clear(y, Valid.left, Valid.right);
   }
};

//********************************************************************************************************************

void clear_filter_margins(const filter_step &Step, const TClipRectangle<int> &Keep)
{
   filter_clip_target(Step).outside(Keep);
}

//********************************************************************************************************************
// Clip each result before later primitives can sample it.  Use the same binary pixel-centre test for the
// transformed filter region and primitive subregion.

void clip_to_subregion(const filter_render_context &Render, const filter_step &Step)
{
   auto sub = Step.Subregion;
   if ((Render.Transform.shx != 0) or (Render.Transform.shy != 0)) {
      // The processing rectangle includes corners outside the transformed filter region.
      sub.shrinking(Render.FilterRegion);
   }
   else {
      sub = filter_coverage_region(Render, sub);
      auto region = Render.FilterRegion;
      if (is_float_format(Step.Format)) {
         // Float surfaces can include padding around the primitive.
         region = { 0, 0, double(Step.Result.Width), double(Step.Result.Height) };
         transform_filter_region(region, Render.Inverse);
      }

      if (covers_region(sub, region)) return;
   }

   if (Step.Effect->Target and (Step.Effect->Target->BytesPerPixel != 4)) return;

   const filter_clip_target target(Step);
   const auto &valid = target.Valid;
   if (not valid.valid()) return;

   const auto &inv = Render.Inverse;
   if ((inv.shx IS 0) and (inv.shy IS 0)) {
      target.outside(intersect_subregion_box(inv, sub, valid));
      return;
   }

   for (int y = valid.top; y < valid.bottom; y++) {
      int left = valid.left, right = valid.right;
      intersect_subregion_row(inv, sub, y, left, right);
      target.margins(y, left, right);
   }
}
