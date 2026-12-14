#include "filter_feedback.h"

//#define EXPORT_FILTER_BITMAP

//********************************************************************************************************************
// Runs the native unit tests through MODTest().

#ifdef UNIT_TESTS
void filter_unit_tests(std::string_view Options, int &Passed, int &Total)
{
   if (Options.empty() or (Options IS "filter:cellular")) filter_cellular_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:periodic_lattice")) filter_periodic_lattice_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:composite")) filter_composite_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:contour")) filter_contour_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:marching_squares")) filter_marching_squares_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:gabor")) filter_gabor_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:motionblur")) filter_motionblur_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:slopeblur")) filter_slopeblur_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:radialblur")) filter_radialblur_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:resample")) filter_resample_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:feedback")) filter_feedback_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:halftone")) filter_halftone_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:lighting_env")) filter_lighting_env_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:lighting_ao")) filter_lighting_ao_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:convolve")) filter_convolve_unit_tests(Passed, Total);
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
   if (Options.empty() or (Options IS "filter:grade")) filter_grade_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:math")) filter_math_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:symmetry")) filter_symmetry_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:cache")) filter_cache_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:curve")) filter_curve_unit_tests(Passed, Total);
}
#endif

//********************************************************************************************************************
// Returns true if an RGBA8 result stores normal components as data.  Some effects inherit the flag from their input.

static bool normal_map_result(const filter_step &Step)
{
   if (Step.Operation.NormalMap) return true;
   if (Step.Effect->classID() IS CLASSID::FEEDBACKFX) {
      return Step.Subregion.valid() and feedbackfx_is_normal_map(Step.Effect);
   }
   if (Step.Operation.PropagatesNormalMap and (not Step.Inputs.empty())) {
      if (auto producer = Step.Inputs.front().Producer; producer) return producer->Result.NormalMap;
   }
   return false;
}

//********************************************************************************************************************
// Shared worker pool for row-parallel filter operations, shut down on module expunge.

static std::mutex glFilterPoolLock;
static std::unique_ptr<BS::thread_pool<>> glFilterPool;
static std::atomic<BS::thread_pool<> *> glFilterPoolPtr{ nullptr };

BS::thread_pool<> * filter_thread_pool()
{
   if (auto pool = glFilterPoolPtr.load(std::memory_order_acquire); pool) return pool;
   std::lock_guard lock(glFilterPoolLock);
   if (not glFilterPool) {
      const unsigned threads = std::max(1u, std::thread::hardware_concurrency());
      glFilterPool.reset(new (std::nothrow) BS::thread_pool<>(threads));
      glFilterPoolPtr.store(glFilterPool.get(), std::memory_order_release);
   }
   return glFilterPool.get();
}

void shutdown_filter_thread_pool()
{
   std::lock_guard lock(glFilterPoolLock);
   glFilterPoolPtr.store(nullptr, std::memory_order_release);
   glFilterPool.reset();
}

//********************************************************************************************************************
// Returns the filter's step cache, creating it on first use.  Returns null if it cannot be allocated, in which case
// the draw proceeds without caching.

static filter_step_cache * step_cache(extVectorFilter *Self)
{
   if (not Self->StepCache) Self->StepCache.reset(new (std::nothrow) filter_step_cache);
   return Self->StepCache.get();
}

//********************************************************************************************************************
// Counts a pinned cache entry as live storage of the active draw.  It is subject to MAX_FILTER_SURFACE_BYTES in the
// same way as a surface checked out by acquire_filter_surface().

static ERR track_cached_result(filter_render_context &Render, const filter_cache_entry *Entry)
{
   if (Entry->Surface->Bytes > MAX_FILTER_SURFACE_BYTES - Render.LiveBytes) return ERR::AllocMemory;
   Render.LiveBytes += Entry->Surface->Bytes;
   Render.PeakLiveBytes = std::max(Render.PeakLiveBytes, Render.LiveBytes);
   Render.LiveSurfaces++;
   Render.PeakLiveSurfaces = std::max(Render.PeakLiveSurfaces, Render.LiveSurfaces);
   return ERR::Okay;
}

//********************************************************************************************************************
// Releases a pin on a cached result and clears the caller's pointer.  The result stays resident in the cache.

static void unpin_cached_result(extVectorFilter *Self, filter_cache_entry *&Entry)
{
   if (not Entry) return;
   auto entry = std::exchange(Entry, nullptr);
   if (auto render = Self->Render; render) {
      render->LiveBytes -= entry->Surface->Bytes;
      render->LiveSurfaces--;
   }
   Self->StepCache->unpin(entry);
}

//********************************************************************************************************************
// Applies the retention policy at the end of a draw.  Idle slots are limited to the larger of Live (storage the
// caller still holds) and Retain, as cached results and feedback frames are retained in addition.  The idle slots
// and the cache then share what feedback frames leave of MAX_RETAINED_FILTER_BYTES, with the least recently used
// cache entries evicted after the idle slots.  Feedback frames are live state and are never evicted.

static void trim_retained_storage(extVectorFilter *Self, size_t Live, size_t Retain)
{
   const size_t cached = Self->StepCache ? Self->StepCache->bytes() : 0;
   trim_filter_surfaces(Self, std::max(Live, Retain) + cached + Self->FeedbackBytes);
   trim_filter_surfaces(Self, std::max(Live, MAX_RETAINED_FILTER_BYTES));
}

//********************************************************************************************************************

static bool filter_graph_changed(const extVectorFilter *Self, const filter_render_context &Render)
{
   return (Self->GraphRevision != Render.Revision) or Self->collecting();
}

//********************************************************************************************************************
// A result is released after its last use.  A cached result stays resident in the step cache.

static void release_filter_result(extVectorFilter *Self, filter_step &Step)
{
   if (Step.Result.Data) release_adapted_inputs(Self, Step.Result.Data);
   Step.Effect->Target = nullptr;
   Step.Result = {};
   if (Step.CacheEntry) unpin_cached_result(Self, Step.CacheEntry);
   else release_filter_surface(Self, Step.Surface);
}

//********************************************************************************************************************
// Count all bindings, including ones the current effect skips reading.  The last binding releases the result.

static void consume_filter_inputs(extVectorFilter *Self, const filter_step &Step)
{
   auto &plan = Self->Render->Plan;
   for (const auto &input : Step.Inputs) {
      if (auto producer = input.Producer; producer) {
         if (not --producer->Consumers) release_filter_result(Self, *producer);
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
}

//********************************************************************************************************************

struct filter_pass_cache {
   filter_step_cache *Cache;
   std::vector<filter_cache_key> InputKeys;
   bool SaveSceneOutput = false;
};

// Keys include geometry, the edit revision and the keys of bound inputs.  If Digests is set, standard sources
// are captured before lookup so their content can be included.

static ERR compute_filter_step_key(extVectorFilter *Self, filter_step &Step, filter_pass_cache &Caching, bool Digests,
   bool ReadsInputs = true)
{
   auto &keys = Caching.InputKeys;
   keys.clear();
   if (ReadsInputs) {
      for (const auto &input : Step.Inputs) {
         filter_cache_key key;
         if (auto producer = input.Producer; producer) key = producer->CacheKey;
         else if (Digests and (input.Source >= VSF::GRAPHIC) and (input.Source <= VSF::BKGD_ALPHA)) {
            if (auto error = standard_source_digest(Self, input.Source, key); error != ERR::Okay) return error;
         }
         keys.push_back(key);
      }
   }
   Step.CacheKey = compute_step_cache_key(*Self->Render, Step, effect_colour_space(Step.Effect), keys);
   return ERR::Okay;
}

static const TClipRectangle<int> & filter_cache_clip(const filter_render_context &Render, const filter_step &Step)
{
   return (Render.ClientVector and (&Step IS Render.Plan.Final) and (Step.Scale != 1.0)) ?
      Render.BaseFrame.VectorClip : Step.StepClip;
}

//********************************************************************************************************************
// For graphs without standard sources or content-keyed steps, resolve the final key without drawing intermediates.
// A hit leaves the final result pinned for delivery.

static ERR try_cached_final_step(extVectorFilter *Self, filter_pass_cache &Caching, bool Diagnostics, kt::Log &Log)
{
   auto &render = *Self->Render;
   auto cache = Caching.Cache;
   if ((not cache) or (not render.CacheFinalOnly) or (not cache->bytes()) or
       std::ranges::any_of(render.Plan.Steps, [](const filter_step &Step) {
          return has_filter_draw_subscribers(Step.Effect);
       })) return ERR::Okay;

   for (auto &step : render.Plan.Steps) {
      step_render_frame frame(render, &step);
      if (frame.Error != ERR::Okay) return frame.Error;
      if (auto error = compute_subregion(render, step); error != ERR::Okay) return error;
      if (auto error = compute_filter_step_key(Self, step, Caching, false); error != ERR::Okay) return error;
   }

   auto &final = *render.Plan.Final;
   if (not final.Subregion.valid()) return ERR::Okay;
   const auto entry = cache->find(final.CacheKey, final.Effect->UID, final.Format, filter_cache_clip(render, final));
   if (not entry) return ERR::Okay;
   if (auto error = track_cached_result(render, entry); error != ERR::Okay) {
      cache->unpin(entry);
      return Log.warning(error);
   }

   final.CacheEntry = entry;
   final.Result = entry->View;
   render.CacheHits++;
   if (Diagnostics) Log.detail("Filter effect: %s #%u cached", final.Effect->className(), final.Effect->UID);
   return ERR::Okay;
}

//********************************************************************************************************************
// Draw or restore a step on its own grid, then release the inputs whose last binding it consumed.

static ERR execute_filter_step(extVectorFilter *Self, filter_step &Step, filter_pass_cache &Caching,
   bool Diagnostics, kt::Log &Log)
{
   auto &render = *Self->Render;
   auto cache = Caching.Cache;
   step_render_frame frame(render, &Step);
   if (frame.Error != ERR::Okay) return frame.Error;
   const auto effect = Step.Effect;
   const auto started = Diagnostics ? PreciseTime() : 0;
   const bool final = &Step IS render.Plan.Final;
   const bool needed = final or Step.Consumers;
   const bool scene_output = final and render.ClientVector;

   // A step that is not cacheable, or that reads such a step, has a unique key so that its consumers always miss.
   // A content-keyed step is always drawn, and its key is completed from its output.

   // A paused frame that covers the target is independent of its seed, even when that input is volatile.
   const bool reads_inputs = (not Step.Operation.Cacheable) or (effect->classID() != CLASSID::FEEDBACKFX) or
      feedbackfx_uses_seed(Step, render);
   Step.Volatile = (not Step.Operation.Cacheable) or has_filter_draw_subscribers(effect) or
      (reads_inputs and std::ranges::any_of(Step.Inputs, [](const filter_input &Input) {
         return Input.Producer and Input.Producer->Volatile;
      }));
   auto cacheable = [&]() {
      return cache and (not Step.Volatile) and (not Step.Operation.ContentKeyed) and
         ((not render.CacheFinalOnly) or final);
   };

   if (cache) {
      if (auto error = compute_subregion(render, Step); error != ERR::Okay) return error;

      if (Step.Volatile) Step.CacheKey = filter_cache_key::nonce(++Self->CacheNonce);
      else if (auto error = compute_filter_step_key(Self, Step, Caching, cacheable() and Step.Subregion.valid(),
            reads_inputs);
          error != ERR::Okay) {
         return error;
      }
      if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);

      // Capturing source pixels can run client code, including installing a subscription on this effect.
      if (has_filter_draw_subscribers(effect)) Step.Volatile = true;
      if (cacheable() and Step.Subregion.valid()) {
         const auto &lookup_clip = filter_cache_clip(render, Step);
         if (auto entry = cache->find(Step.CacheKey, effect->UID, Step.Format, lookup_clip)) {
            if (auto error = track_cached_result(render, entry); error != ERR::Okay) {
               cache->unpin(entry);
               return Log.warning(error);
            }
            render.CacheHits++;
            Step.CacheEntry = entry;
            if (needed) {
               Step.Result = entry->View;
               effect->Target = ((Step.Format IS filter_surface_format::RGBA8) and (not scene_output)) ?
                  (objBitmap *)entry->View.Bitmap : nullptr;
            }
            else release_filter_result(Self, Step);

            consume_filter_inputs(Self, Step);
            if (Diagnostics) Log.detail("Filter effect: %s #%u cached", effect->className(), effect->UID);
            return ERR::Okay;
         }

         render.CacheMisses++;
         // Recycle the effect's superseded results, such as its output before the latest edit.
         cache->evict_superseded(Step.CacheKey, effect->UID, Step.Format, lookup_clip, Self->FreeSurfaces);
      }
   }

   objBitmap *target = nullptr;
   if (Step.Format IS filter_surface_format::RGBA8) {
      if (auto error = acquire_filter_surface(Self, render.BitmapBytes, Step.Surface); error != ERR::Okay) {
         return error;
      }
      if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);
      if (auto error = bind_filter_bitmap(Self, *Step.Surface, target, "dummy_fx_bitmap", nullptr, false);
          error != ERR::Okay) return error;
   }
   else if (auto error = acquire_numeric_target(Self, Step); error != ERR::Okay) return error;
   if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);

   // Earlier draw and bitmap allocation callbacks can edit this primitive's dimensions.  An edit also changes the
   // key, so it is computed again.

   if (auto error = compute_subregion(render, Step); error != ERR::Okay) return error;

   // An empty primitive still produces a cleared result.  Draw subscribers can also inspect a failed draw.
   const bool subscribers = has_filter_draw_subscribers(effect);
   if ((not Step.Operation.WritesFullTarget) or (not Step.Subregion.valid()) or subscribers) {
      const auto &surface = *Step.Surface;
      if (target) std::memset(surface.Data.get(), 0, surface.Bytes);
      else std::fill_n((float *)surface.Data.get(), surface.Bytes / sizeof(float), Step.Operation.NumericClipValue);
   }
   effect->Target = target;

   if (subscribers) Step.Volatile = true;
   if (cache and (not Step.Volatile)) {
      if (auto error = compute_filter_step_key(Self, Step, Caching, cacheable() and Step.Subregion.valid(),
            reads_inputs);
          error != ERR::Okay) return error;
      if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);
   }

   render.ActiveStep = &Step;
   auto finish_step = kt::Defer([&]() { render.ActiveStep = nullptr; });

   if (Step.Subregion.valid()) {
      if (has_filter_draw_subscribers(effect)) {
         Step.Volatile = true;
         render.InvokedCallback = true;
      }
      #ifdef UNIT_TESTS
         effect->TestDrawCount++;
      #endif
      if (auto error = acDraw(effect); error != ERR::Okay) return Log.warning(error);
   }

   if (filter_graph_changed(Self, render) or effect->collecting()) {
      Log.warning("Filter #%d changed while drawing.", Self->UID);
      return ERR::InvalidState;
   }

   effect->Target = target;
   if (Step.Subregion.valid()) clip_to_subregion(render, Step);

   if (target and ((target->ColourSpace != CS::SRGB) or ((target->Flags & BMF::PREMUL) != BMF::NIL))) {
      return Log.warning(ERR::InvalidState);
   }

   if (target) {
      Step.Result = filter_view(render, target);
      Step.Result.NormalMap = normal_map_result(Step);
   }

   if (cache and Step.Operation.ContentKeyed and (not Step.Volatile) and Step.Consumers) {
      filter_cache_hasher hasher;
      hasher.mix_key(Step.CacheKey);
      hasher.mix_key(hash_filter_surface_view(Step.Result));
      Step.CacheKey = hasher.finish();
   }

   // The cache takes ownership of a completed result.  It stays pinned while the draw needs it.

   if (cacheable() and Step.Subregion.valid()) {
      if (scene_output) Caching.SaveSceneOutput = true;
      else if (auto entry = cache->insert(Step.CacheKey, effect->UID, Step.StepClip, Step.Surface, Step.Result,
            needed ? 1 : 0, &Self->FreeSurfaces)) {
         Step.Surface = nullptr;
         if (needed) Step.CacheEntry = entry;
         else {
            render.LiveBytes -= entry->Surface->Bytes;
            render.LiveSurfaces--;
         }

         // Hold the cache to the retained budget during the draw, recycling the oldest results for later steps.
         if (cache->bytes() > MAX_RETAINED_FILTER_BYTES) {
            cache->evict_to_free_list(cache->bytes() - MAX_RETAINED_FILTER_BYTES, Self->FreeSurfaces);
         }
      }
   }

   if (not needed) release_filter_result(Self, Step);

   consume_filter_inputs(Self, Step);

   release_filter_surfaces(Self, render.WorkingSurfaces);
   if (Diagnostics) {
      Log.detail("Filter effect: %s #%u elapsed_us=%" PRId64, effect->className(), effect->UID,
         PreciseTime() - started);
   }

   if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);
   return ERR::Okay;
}

//********************************************************************************************************************
// Retains the prepared frames, then releases the results that were held for them.  Called after the pass succeeds.

static void commit_filter_feedback(extVectorFilter *Self, std::span<filter_feedback_frame> Frames)
{
   auto &plan = Self->Render->Plan;
   commit_feedbackfx_captures(Self, Frames);

   for (const auto &capture : std::exchange(plan.FeedbackCaptures, {})) {
      auto source = capture.SourceStep;
      if ((not --source->Consumers) and (source != plan.Final)) release_filter_result(Self, *source);
   }
}

//********************************************************************************************************************
// Scene composition needs a writable bitmap.  Cache storage is private, so restore or save a snapshot as needed.

static ERR resolve_final_output(extVectorFilter *Self, const filter_offscene_request *OffScene,
   filter_render_result &Output, const filter_pass_cache &Caching, bool Diagnostics, kt::Log &Log)
{
   auto &render = *Self->Render;
   auto &plan = render.Plan;
   auto cache = Caching.Cache;
   release_adapted_inputs(Self);

   if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);
   auto &final = *plan.Final;
   auto out = final.Effect->Target;
   if (final.Result.Scale != 1.0) {
      filter_surface *surface;
      filter_surface_view view;
      if (auto error = adapt_filter_surface(Self, final.Result, final.ScaleFilter, effect_colour_space(final.Effect),
            surface, view); error != ERR::Okay) return error;
      release_filter_result(Self, final);
      final.Surface = surface;
      final.Result = view;
      out = final.Effect->Target = (objBitmap *)view.Bitmap;
      if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);
      clip_to_subregion(render, final);
   }
   else if (render.ClientVector and final.CacheEntry) {
      if (auto error = acquire_filter_surface(Self, render.BitmapBytes, final.Surface); error != ERR::Okay) {
         return error;
      }
      if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);
      if (auto error = bind_filter_bitmap(Self, *final.Surface, out, "dummy_fx_bitmap", final.Result.Data);
          error != ERR::Okay) return error;
      const auto &valid = final.Result.Valid;
      out->Clip = { valid.left, valid.top, valid.right, valid.bottom };
      final.Result.Bitmap = out;
      final.Result.Data = out->Data;
      unpin_cached_result(Self, final.CacheEntry);
   }

   if (Caching.SaveSceneOutput and final.Surface and (final.Surface->Bytes <= MAX_CACHED_STEP_BYTES)) {
      filter_surface *snapshot = nullptr;
      auto release = kt::Defer([&]() { release_filter_surface(Self, snapshot); });
      if (auto error = acquire_filter_surface(Self, final.Surface->Bytes, snapshot,
            filter_surface_storage::SCENE_SNAPSHOT); error IS ERR::Okay) {
         if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);
         auto view = final.Result;
         view.Bitmap = nullptr;
         view.Data = snapshot->Data.get();
         std::memcpy(snapshot->Data.get(), final.Result.Data, snapshot->Bytes);
         if (auto entry = cache->insert(final.CacheKey, final.Effect->UID, filter_cache_clip(render, final),
               snapshot, view, 0, &Self->FreeSurfaces)) {
            snapshot = nullptr;
            render.LiveBytes -= entry->Surface->Bytes;
            render.LiveSurfaces--;
         }
      }
   }

   const size_t final_bytes = final.Surface ? final.Surface->Bytes : 0;
   const auto desired_retention = std::max(render.PeakLiveBytes, render.ScratchRetentionBytes);
   const auto retain = std::min(desired_retention, MAX_RETAINED_FILTER_BYTES);
   trim_retained_storage(Self, final_bytes, retain);
   if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);

   if (Diagnostics) {
      const auto retained = Self->SurfaceBytes - (final_bytes > retain ? final_bytes : 0);
      Log.detail("Filter storage: allocations=%zu allocated_bytes=%zu reuses=%zu retained_bytes=%zu "
         "peak_live_bytes=%zu peak_live_surfaces=%zu cache_hits=%zu cache_misses=%zu cache_evictions=%zu "
         "cached_bytes=%zu", render.Allocations, render.AllocatedBytes, render.Reuses, retained,
         render.PeakLiveBytes, render.PeakLiveSurfaces, render.CacheHits, render.CacheMisses,
         cache ? cache->evictions() : 0, cache ? cache->bytes() : 0);
   }

   if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);

   // Prepare captures before delivery.  A bounded retry may need to read the destination as its source bitmap.
   std::vector<filter_feedback_frame> feedback_frames;
   const bool captures_feedback = not plan.FeedbackCaptures.empty();
   if (captures_feedback) {
      if (auto error = prepare_feedbackfx_captures(Self, feedback_frames); error != ERR::Okay) return error;
      if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);
   }

   if (OffScene) {
      if (auto error = OffScene->Deliver(*plan.Final); error != ERR::Okay) return error;
      if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);
   }

   if (captures_feedback) commit_filter_feedback(Self, feedback_frames);

   if (OffScene) {
      for (auto effect : Self->Effects) effect->Target = nullptr;
      release_filter_surface(Self, plan.Final->Surface);
      unpin_cached_result(Self, plan.Final->CacheEntry);
      trim_retained_storage(Self, 0, retain);
      return ERR::Okay;
   }

   const auto &result = final.Result;

   #ifdef EXPORT_FILTER_BITMAP
      save_bitmap(out, std::to_string(Self->UID) + "_" + std::to_string(render.ClientVector->UID) + "_output");
   #endif

   // The renderer composites the final result before finish_filter_composition() releases it.

   final.Effect->Target = out;
   Self->LastOutput = std::exchange(final.Surface, nullptr);
   Self->Composing = true;
   Output = { out, result.OriginX + render.OutputOffsetX, result.OriginY + render.OutputOffsetY, Self->Opacity };
   if (captures_feedback) trim_retained_storage(Self, final_bytes, retain);
   return ERR::Okay;
}

//********************************************************************************************************************
// A single attempt at the draw. A local pass can retry with scene geometry. A bounded pass limits processing to the
// page, margin and source tiles.
//
// Exactly one of Request and OffScene is set.  A scene draw retains the final surface for composition and returns it
// in Output.  An off-scene draw passes the final step to OffScene->Deliver() and then releases its storage.

enum class filter_pass_mode { LOCAL, SCENE, BOUNDED, NONE };

static ERR render_filter_pass(extVectorFilter *Self, const filter_render_request *Request,
   const filter_offscene_request *OffScene, filter_render_result &Output, filter_pass_mode Mode,
   filter_pass_mode &Retry)
{
   kt::Log log(__FUNCTION__);
   Retry = filter_pass_mode::NONE;
   const bool diagnostics = GetResource(RES::LOG_LEVEL) >= 6;

   filter_render_context render = {};
   if (Request) {
      render.ClientVector      = Request->Vector;
      render.ClientViewport    = Request->Viewport;
      render.BkgdOriginX       = Request->BkgdOriginX;
      render.BkgdOriginY       = Request->BkgdOriginY;
      render.SceneToDevice     = Request->SceneToDevice;
      render.ClientColourSpace = Request->ColourSpace;
      render.Services          = Request->Services;
      render.PageWidth         = Request->Viewport->Scene->PageWidth;
      render.PageHeight        = Request->Viewport->Scene->PageHeight;
   }
   else {
      render.ClientColourSpace = VCS::SRGB;
      render.PageWidth         = OffScene->Width;
      render.PageHeight        = OffScene->Height;
      render.SourceBitmap      = OffScene->Source;
   }
   render.Revision = Self->GraphRevision;
   render.Bounded = (Mode IS filter_pass_mode::BOUNDED);
   render.PreferLocalCoordinates = (Mode IS filter_pass_mode::LOCAL);

   for (auto effect : Self->Effects) effect->Target = nullptr;

   release_filter_surface(Self, Self->LastOutput);

   Self->Render = &render;

   bool completed = false;

   auto cleanup = kt::Defer([&]() {
      if (not completed) {
         if (not render.InvokedCallback) {
            if (render.LocalCoordinates) Retry = filter_pass_mode::SCENE;
            else if (render.Expanded and (not render.Bounded)) Retry = filter_pass_mode::BOUNDED;
         }
         if (render.InvokedCallback and (not Self->collecting())) filter_modified(Self);
         for (auto effect : Self->Effects) effect->Target = nullptr;
         for (auto &step : render.Plan.Steps) {
            unpin_cached_result(Self, step.CacheEntry);
            release_filter_surface(Self, step.Surface);
         }
         release_adapted_inputs(Self);
         release_filter_surfaces(Self, render.WorkingSurfaces);
         for (auto &source : render.Plan.StandardSources) release_filter_surface(Self, source.Surface);
         trim_retained_storage(Self, 0, std::min(render.PeakLiveBytes, MAX_RETAINED_FILTER_BYTES));
      }

      Self->Render = nullptr;
   });

   if (Self->Effects.empty()) return log.warning(ERR::FieldNotSet);
   auto &plan = render.Plan;
   if (auto error = prepare_filter_plan(Self, plan, not (OffScene and OffScene->AnyFormat)); error != ERR::Okay) {
      return error;
   }

   CSTRING filter_name = Self->Name;
   if ((not filter_name) or (not filter_name[0])) filter_name = "Unnamed";

   if (auto vector = render.ClientVector) {
      CSTRING vector_name = vector->Name;
      if ((not vector_name) or (not vector_name[0])) vector_name = "Unnamed";

      log.msg(VLF::BRANCH|VLF::DETAIL, "Rendering '%s' filter content for %s #%d '%s'.", filter_name,
         vector->Class->ClassName.c_str(), vector->UID, vector_name);
   }
   else {
      log.msg(VLF::BRANCH|VLF::DETAIL, "Rendering '%s' filter off-scene at %dx%d.", filter_name,
         render.PageWidth, render.PageHeight);
   }

   const bool uses_backdrop = plan.standard_source(VSF::BKGD).Consumers or
      plan.standard_source(VSF::BKGD_ALPHA).Consumers;
   if (Request and (plan.standard_source(VSF::GRAPHIC).Consumers or uses_backdrop)) {
      render.BkgdBitmap = Request->BkgdBitmap;
   }

   // An off-scene draw with nothing to process, such as a filter region that misses the output, still owes the
   // caller an empty result: transparent pixels, or the final step's numerical clip value.

   auto nothing_done = [&](ERR Error) -> ERR {
      if ((not OffScene) or (Error != ERR::NothingDone)) return Error;
      plan.Final->Result = {};
      plan.Final->Result.Format = plan.Final->Format;
      return OffScene->Deliver(*plan.Final);
   };

   if (auto error = prepare_filter_geometry(Self); error != ERR::Okay) return nothing_done(error);
   if (filter_graph_changed(Self, render)) return log.warning(ERR::InvalidState);
   if (auto error = set_clip_region(Self); error != ERR::Okay) return nothing_done(error);
   if (filter_graph_changed(Self, render)) return log.warning(ERR::InvalidState);

   if (Request and uses_backdrop and Request->NeedsBackdrop) {
      *Request->NeedsBackdrop = true;
      return ERR::NothingDone;
   }

   filter_pass_cache caching { step_cache(Self), {} };
   if (caching.Cache) caching.Cache->reset_evictions();
   if (auto error = try_cached_final_step(Self, caching, diagnostics, log); error != ERR::Okay) return error;

   if (not plan.Final->CacheEntry) {
      for (auto &step : plan.Steps) {
         if (auto error = execute_filter_step(Self, step, caching, diagnostics, log); error != ERR::Okay) return error;
      }
   }

   const auto error = resolve_final_output(Self, OffScene, Output, caching, diagnostics, log);
   completed = error IS ERR::Okay;
   return error;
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
   auto same_graph = [&]() { return (Self->GraphRevision IS revision) and (not Self->collecting()); };
   filter_pass_mode retry;
   auto error = render_filter_pass(Self, &Request, nullptr, Output, filter_pass_mode::LOCAL, retry);
   if ((retry IS filter_pass_mode::SCENE) and same_graph() and
       ((error IS ERR::AllocMemory) or (error IS ERR::OutOfRange) or (error IS ERR::InvalidValue))) {
      log.detail("Filter #%d exceeded a rendering limit in local coordinates; retrying with scene geometry.",
         Self->UID);
      error = render_filter_pass(Self, &Request, nullptr, Output, filter_pass_mode::SCENE, retry);
   }
   if ((error != ERR::AllocMemory) or (retry != filter_pass_mode::BOUNDED) or (not same_graph())) return error;

   log.detail("Filter #%d ran out of storage with an expanded clip; retrying with a bounded clip.", Self->UID);
   return render_filter_pass(Self, &Request, nullptr, Output, filter_pass_mode::BOUNDED, retry);
}

//********************************************************************************************************************
// Draws the pipeline without a VectorScene client.  User space maps one-to-one to the pixels of a Width x Height
// output area at (0,0), which is also the bounding box for VUNIT::BOUNDING_BOX lengths.  SourceGraphic and
// SourceAlpha read Request.Source, or are transparent if it is null, and the background sources are transparent.
// The final step is passed to Request.Deliver() before its storage is released.  The caller must hold the filter
// lock.

ERR render_filter_offscene(extVectorFilter *Self, const filter_offscene_request &Request)
{
   kt::Log log(__FUNCTION__);

   if (not Request.Deliver) return log.warning(ERR::NullArgs);
   if ((Request.Width < 1) or (Request.Height < 1) or (Request.Width > 0xffff) or (Request.Height > 0xffff)) {
      return log.warning(ERR::OutOfRange);
   }

   if (Self->collecting()) return ERR::MarkedForDeletion;
   if (Self->Render or Self->Composing) return log.warning(ERR::Recursion);

   kt::SwitchContext context(Self);

   filter_render_result output;
   const uint64_t revision = Self->GraphRevision;
   filter_pass_mode retry;
   auto error = render_filter_pass(Self, nullptr, &Request, output, filter_pass_mode::SCENE, retry);
   if ((error != ERR::AllocMemory) or (retry != filter_pass_mode::BOUNDED) or (Self->GraphRevision != revision) or
       Self->collecting()) return error;

   log.detail("Filter #%d ran out of storage with an expanded clip; retrying with a bounded clip.", Self->UID);
   return render_filter_pass(Self, nullptr, &Request, output, filter_pass_mode::BOUNDED, retry);
}

//********************************************************************************************************************
// Ends the composition that follows a successful render_filter().  Keep the final surface only when it fits in
// the retained budget alongside the feedback frames.

static void finish_filter_composition(extVectorFilter *Self)
{
   if (Self->LastOutput and (Self->LastOutput->Bytes > MAX_RETAINED_FILTER_BYTES - Self->FeedbackBytes)) {
      for (auto effect : Self->Effects) effect->Target = nullptr;
      auto slot = std::exchange(Self->LastOutput, nullptr);
      Self->SurfaceBytes -= slot->Bytes;
      delete slot;
   }
   Self->Composing = false;
}

const filter_interface glFilterInterface = { render_filter, finish_filter_composition };
