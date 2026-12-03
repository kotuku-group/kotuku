
#include <ranges>
#include "filter.h"

//#define EXPORT_FILTER_BITMAP

#include "filter_render_utils.cpp"
#include "filter_derivatives.h"
#include "filter_xml.cpp"

//********************************************************************************************************************

#include "classes/filter_effect.cpp"
#include "classes/filter_blur.cpp"
#include "classes/filter_cellular.cpp"
#include "classes/filter_channel.cpp"
#include "classes/filter_colourmatrix.cpp"
#include "classes/filter_composite.cpp"
#include "classes/filter_convolve.cpp"
#include "classes/filter_displacement.cpp"
#include "classes/filter_edge.cpp"
#include "classes/filter_flood.cpp"
#include "classes/filter_flow.cpp"
#include "classes/filter_gradientmap.cpp"
#include "classes/filter_image.cpp"
#include "classes/filter_lighting.cpp"
#include "classes/filter_lookup.cpp"
#include "classes/filter_math.cpp"
#include "classes/filter_merge.cpp"
#include "classes/filter_morphology.cpp"
#include "classes/filter_offset.cpp"
#include "classes/filter_paving.cpp"
#include "classes/filter_percentile.cpp"
#include "classes/filter_refraction.cpp"
#include "classes/filter_remap.cpp"
#include "classes/filter_scatter.cpp"
#include "classes/filter_source.cpp"
#include "classes/filter_symmetry.cpp"
#include "classes/filter_tile.cpp"
#include "classes/filter_turbulence.cpp"
#include "classes/filter_wavefunction.cpp"
#include "classes/filter_weave.cpp"

#include "filter_links.cpp"
#include "filter_operations.cpp"
#include "filter_params.cpp"
#include "filter_plan.cpp"
#include "filter_geometry.cpp"
#include "filter_surfaces.cpp"
#include "filter_inputs.cpp"
#include "filter_regions.cpp"

#ifdef UNIT_TESTS
#include "tests/unit_filter_sampling.cpp"
#include "tests/unit_filter_derivatives.cpp"
#include "tests/unit_filter_lookup.cpp"
#include "tests/unit_filter_refraction.cpp"
#include "tests/unit_filter_edge.cpp"
#include "tests/unit_filter_tile.cpp"
#include "tests/unit_filter_scatter.cpp"
#include "tests/unit_filter_flow.cpp"
#include "tests/unit_filter_weave.cpp"
#include "tests/unit_filter_percentile.cpp"
#include "tests/unit_filter_channel.cpp"
#include "tests/unit_filter_symmetry.cpp"

//********************************************************************************************************************
// Runs the native unit tests through MODTest().  Options names a single suite, e.g. "filter:sampling",
// "filter:derivatives", "filter:lookup", "filter:refraction", "filter:edge", "filter:tile", "filter:scatter",
// "filter:flow", "filter:weave", "filter:percentile", "filter:channel" or "filter:symmetry".
// An empty option runs every suite.

void filter_unit_tests(std::string_view Options, int &Passed, int &Total)
{
   if (Options.empty() or (Options IS "filter:sampling")) filter_sampling_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:derivatives")) filter_derivative_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:lookup")) filter_lookup_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:refraction")) filter_refraction_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:edge")) filter_edge_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:tile")) filter_tile_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:scatter")) filter_scatter_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:flow")) filter_flow_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:weave")) filter_weave_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:percentile")) filter_percentile_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:channel")) filter_channel_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:symmetry")) filter_symmetry_unit_tests(Passed, Total);
}
#endif

//********************************************************************************************************************
// Returns true if an RGBA8 result stores normal components as data.  Tiling carries over the flag from its producer.

static bool normal_map_result(const filter_step &Step)
{
   const auto effect = Step.Effect;
   if (effect->classID() IS CLASSID::LIGHTINGFX) return ((const extLightingFX *)effect)->Type IS LT::NORMAL;
   if (effect->classID() IS CLASSID::EDGEFX) return ((const extEdgeFX *)effect)->OutputMode IS EOM::NORMAL;
   if (((effect->classID() IS CLASSID::TILEFX) or (effect->classID() IS CLASSID::LOOKUPFX)) and
       (not Step.Inputs.empty())) {
      if (auto producer = Step.Inputs.front().Producer; producer) return producer->Result.NormalMap;
   }
   return false;
}

//********************************************************************************************************************
// A single attempt at the draw.  If Bounded is true, processing is limited to the page, margin and source tiles.

static ERR render_filter_pass(extVectorFilter *Self, const filter_render_request &Request,
   filter_render_result &Output, bool Bounded, bool &Expanded)
{
   kt::Log log(__FUNCTION__);
   Expanded = false;
   const bool diagnostics = GetResource(RES::LOG_LEVEL) >= 6;
   auto Vector = Request.Vector;

   filter_render_context render = {};
   render.ClientVector      = Vector;
   render.ClientViewport    = Request.Viewport;
   render.BkgdOriginX       = Request.BkgdOriginX;
   render.BkgdOriginY       = Request.BkgdOriginY;
   render.ClientColourSpace = Request.ColourSpace;
   render.Services          = Request.Services;
   render.Revision          = Self->GraphRevision;
   render.Bounded           = Bounded;

   for (auto effect : Self->Effects) effect->Target = nullptr;

   release_filter_surface(Self, Self->LastOutput);

   Self->Render = &render;
   auto graph_changed = [&]() { return (Self->GraphRevision != render.Revision) or Self->collecting(); };

   bool completed = false;

   auto cleanup = kt::Defer([&]() {
      if (not completed) {
         for (auto effect : Self->Effects) effect->Target = nullptr;
         for (auto &step : render.Plan.Steps) release_filter_surface(Self, step.Surface);
         release_filter_surfaces(Self, render.WorkingSurfaces);
         for (auto &source : render.Plan.StandardSources) release_filter_surface(Self, source.Surface);
         trim_filter_surfaces(Self, std::min(render.PeakLiveBytes, MAX_RETAINED_FILTER_BYTES));
      }

      Self->Render = nullptr;
   });

   if (Self->Effects.empty()) return log.warning(ERR::FieldNotSet);
   auto &plan = render.Plan;
   if (auto error = prepare_filter_plan(Self, plan); error != ERR::Okay) return error;

   CSTRING filter_name = Self->Name;
   if ((not filter_name) or (not filter_name[0])) filter_name = "Unnamed";

   CSTRING vector_name = Vector->Name;
   if ((not vector_name) or (not vector_name[0])) vector_name = "Unnamed";

   log.msg(VLF::BRANCH|VLF::DETAIL, "Rendering '%s' filter content for %s #%d '%s'.", filter_name,
      Vector->Class->ClassName.c_str(), Vector->UID, vector_name);

   const bool uses_backdrop = plan.standard_source(VSF::BKGD).Consumers or
      plan.standard_source(VSF::BKGD_ALPHA).Consumers;
   if (plan.standard_source(VSF::GRAPHIC).Consumers or uses_backdrop) render.BkgdBitmap = Request.BkgdBitmap;

   if (auto error = prepare_filter_geometry(Self); error != ERR::Okay) return error;
   if (graph_changed()) return log.warning(ERR::InvalidState);
   if (auto error = set_clip_region(Self); error != ERR::Okay) return error;
   if (graph_changed()) return log.warning(ERR::InvalidState);

   if (uses_backdrop and Request.NeedsBackdrop) {
      *Request.NeedsBackdrop = true;
      return ERR::NothingDone;
   }

   Expanded = render.Expanded;

   auto release_result = [&](filter_step &Step) {
      Step.Effect->Target = nullptr;
      Step.Result = {};
      release_filter_surface(Self, Step.Surface);
   };

   for (auto &step : plan.Steps) {
      const auto effect = step.Effect;
      const auto started = diagnostics ? PreciseTime() : 0;

      objBitmap *target = nullptr;
      if (step.Format IS filter_surface_format::RGBA8) {
         if (auto error = acquire_filter_surface(Self, render.BitmapBytes, step.Surface); error != ERR::Okay) {
            return error;
         }
         if (graph_changed()) return log.warning(ERR::InvalidState);
         if (auto error = bind_filter_bitmap(Self, *step.Surface, target); error != ERR::Okay) return error;
      }
      else if (auto error = acquire_numeric_target(Self, step); error != ERR::Okay) return error;
      if (graph_changed()) return log.warning(ERR::InvalidState);
      effect->Target = target;

      // Earlier draw and bitmap allocation callbacks can edit this primitive's dimensions.

      if (auto error = compute_subregion(render, step); error != ERR::Okay) return error;

      render.ActiveStep = &step;
      auto finish_step = kt::Defer([&]() { render.ActiveStep = nullptr; });

      if (step.Subregion.valid()) {
         if (auto error = acDraw(effect); error != ERR::Okay) return log.warning(error);
      }

      if (graph_changed() or effect->collecting()) {
         log.warning("Filter #%d changed while drawing.", Self->UID);
         return ERR::InvalidState;
      }

      effect->Target = target;
      if (step.Subregion.valid()) clip_to_subregion(render, step);

      if (target and ((target->ColourSpace != CS::SRGB) or ((target->Flags & BMF::PREMUL) != BMF::NIL))) {
         return log.warning(ERR::InvalidState);
      }

      if ((&step IS plan.Final) or step.Consumers) {
         if (target) {
            step.Result = filter_view(render, target);
            step.Result.NormalMap = normal_map_result(step);
         }
      }
      else release_result(step);

      // A reference is counted even if the current effect skips reading it.  Repeated inputs to the same
      // effect each consume a binding, and the last binding releases the result.

      for (const auto &input : step.Inputs) {
         if (auto producer = input.Producer; producer) {
            if (not --producer->Consumers) release_result(*producer);
         }
         else if (input.Source != VSF::NONE) {
            auto &source = plan.standard_source(input.Source);
            // The last alpha binding can complete without sampling (for example, an empty primitive).
            if ((input.Source IS VSF::ALPHA) and (source.Consumers IS 1) and (not source.View.Bitmap)) {
               consume_filter_source(Self, plan.standard_source(VSF::GRAPHIC));
            }
            consume_filter_source(Self, source);
         }
      }

      release_filter_surfaces(Self, render.WorkingSurfaces);
      if (diagnostics) {
         log.detail("Filter effect: %s #%u elapsed_us=%" PRId64, effect->className(), effect->UID,
            PreciseTime() - started);
      }

      if (graph_changed()) return log.warning(ERR::InvalidState);
   }

   const auto final_bytes = plan.Final->Surface->Bytes;
   const auto retain = std::min(render.PeakLiveBytes, MAX_RETAINED_FILTER_BYTES);
   trim_filter_surfaces(Self, std::max(final_bytes, retain));
   if (graph_changed()) return log.warning(ERR::InvalidState);

   const auto &result = plan.Final->Result;
   auto out = plan.Final->Effect->Target;

   #ifdef EXPORT_FILTER_BITMAP
      save_bitmap(out, std::to_string(Self->UID) + "_" + std::to_string(Vector->UID) + "_output");
   #endif

   if (diagnostics) {
      const auto retained = Self->SurfaceBytes - (final_bytes > retain ? final_bytes : 0);
      log.detail("Filter storage: allocations=%zu allocated_bytes=%zu reuses=%zu retained_bytes=%zu "
         "peak_live_bytes=%zu peak_live_surfaces=%zu", render.Allocations, render.AllocatedBytes, render.Reuses,
         retained, render.PeakLiveBytes, render.PeakLiveSurfaces);
   }

   if (graph_changed()) return log.warning(ERR::InvalidState);

   Self->LastOutput = std::exchange(plan.Final->Surface, nullptr);
   Self->Composing = true;
   Output = { out, result.OriginX, result.OriginY, Self->Opacity };
   completed = true;
   return ERR::Okay;
}

//********************************************************************************************************************
// Main rendering routine for filter effects.  Called by the scene graph renderer whenever a vector uses a filter.
// The caller holds the filter lock through rendering and composition, and must call finish_filter_composition()
// after a successful render.  ColourSpace is the client's resolved colour space in the renderer, which can be
// inherited from a vector that is not a physical ancestor, e.g. the viewport that consumes a live pattern.
//
// An expanded draw that runs out of storage is repeated with processing limited to the page, margin and source
// tiles.  Scratch storage can depend on the effect's inputs as well as the clip, so use the draw's live allocations.

static ERR render_filter(extVectorFilter *Self, const filter_render_request &Request, filter_render_result &Output)
{
   kt::Log log(__FUNCTION__);

   Output = {};
   if ((not Request.Vector) or (not Request.Viewport) or (not Request.Services)) return log.warning(ERR::NullArgs);

   if (Self->collecting()) return ERR::MarkedForDeletion;
   if (Self->Render or Self->Composing) return ERR::Recursion;

   kt::SwitchContext context(Self);

   const uint64_t revision = Self->GraphRevision;
   bool expanded;
   auto error = render_filter_pass(Self, Request, Output, false, expanded);
   if ((error != ERR::AllocMemory) or (not expanded) or (Self->GraphRevision != revision) or
       Self->collecting()) return error;

   log.detail("Filter #%d ran out of storage with an expanded clip; retrying with a bounded clip.", Self->UID);
   return render_filter_pass(Self, Request, Output, true, expanded);
}

//********************************************************************************************************************
// Ends the composition that follows a successful render_filter().  An oversized final surface is freed immediately
// rather than retained for the next draw.

static void finish_filter_composition(extVectorFilter *Self)
{
   if (Self->LastOutput->Bytes > MAX_RETAINED_FILTER_BYTES) {
      for (auto effect : Self->Effects) effect->Target = nullptr;
      auto slot = std::exchange(Self->LastOutput, nullptr);
      Self->SurfaceBytes -= slot->Bytes;
      delete slot;
   }
   Self->Composing = false;
}

static const filter_interface glFilterInterface = { render_filter, finish_filter_composition };

//********************************************************************************************************************

#include "classes/filter_class.cpp"
