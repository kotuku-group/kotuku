#include "filter_feedback.h"

//#define EXPORT_FILTER_BITMAP

//********************************************************************************************************************
// Runs the native unit tests through MODTest().

#ifdef UNIT_TESTS
void filter_unit_tests(std::string_view Options, int &Passed, int &Total)
{
   if (Options.empty() or (Options IS "filter:cellular")) filter_cellular_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:pptbf")) filter_pptbf_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:periodic_lattice")) filter_periodic_lattice_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:composite")) filter_composite_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:contour")) filter_contour_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:diffusion")) filter_diffusion_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:marching_squares")) filter_marching_squares_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:gradientmap")) filter_gradientmap_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:gabor")) filter_gabor_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:motionblur")) filter_motionblur_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:slopeblur")) filter_slopeblur_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:radialblur")) filter_radialblur_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:hdr")) filter_hdr_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:resample")) filter_resample_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:feedback")) filter_feedback_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:halftone")) filter_halftone_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:lighting_env")) filter_lighting_env_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:lighting_tiles")) filter_lighting_tile_unit_tests(Passed, Total);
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
   if (Options.empty() or (Options IS "filter:tonemap")) filter_tonemap_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:math")) filter_math_unit_tests(Passed, Total);
   if (Options.empty() or (Options IS "filter:merge")) filter_merge_unit_tests(Passed, Total);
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
// and the cache then share what feedback frames leave of MAX_RETAINED_FILTER_BYTES.  Idle slots go first, then
// cached results in retention order.  Feedback frames are live state and are never evicted.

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
         if ((input.Source IS VSF::ALPHA) and (source.Consumers IS 1) and (not source.View.Data)) {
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
   bool Cold = false;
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

static VFM step_cache_mode(const filter_render_context &Render, const filter_step &Step)
{
   return (Step.Effect IS Render.Plan.Terminal.get()) ? Render.Plan.MapMode : VFM::FINAL;
}

static const TClipRectangle<int> & filter_cache_clip(const filter_render_context &Render, const filter_step &Step)
{
   return (Render.ClientVector and (not Render.Plan.CacheNativeFinal) and (&Step IS Render.Plan.Final) and
      (Step.Scale != 1.0)) ?
      Render.BaseFrame.VectorClip : Step.StepClip;
}

//********************************************************************************************************************
// Budget results before the forward pass.  Otherwise a long chain can fill the cache before we reach the inputs
// of the final effect.  Keep roots and the inputs of independent sinks, then favour the latest joins and shared
// inputs.  Fusion can remove a planned surface, so this estimate is conservative.  It never prevents a lookup.

static void plan_cache_retention(filter_render_context &Render)
{
   auto &plan = Render.Plan;
   size_t remaining = MAX_RETAINED_FILTER_BYTES;
   auto reserve = [&](filter_step &Step) {
      if (Step.Retain or (not Step.Operation.Cacheable) or Step.Operation.ContentKeyed) return;

      const auto &clip = filter_cache_clip(Render, Step);
      const size_t bytes = size_t(clip.width()) * clip.height() * filter_pixel_bytes(Step.Format);
      if ((bytes > MAX_CACHED_STEP_BYTES) or (bytes > remaining)) return;
      Step.Retain = true;
      remaining -= bytes;
   };

   reserve(*plan.Final);
   if (Render.CacheFinalOnly) return;

   for (auto &step : plan.Steps) {
      step.CacheConsumers = uint16_t(std::min<size_t>(step.Consumers, UINT16_MAX));
      if (step.cache_root()) reserve(step);
   }

   // The frontier walk starts at every sink, even when the final result hits.
   for (const auto &step : plan.Steps | std::views::reverse) {
      if (step.Consumers and (&step != plan.Final)) continue;
      for (const auto &input : step.Inputs) {
         if (input.Producer) reserve(*input.Producer);
      }
   }

   for (const auto &step : plan.Steps | std::views::reverse) {
      if (not remaining) break;
      const bool join = step.Inputs.size() > 1;
      for (const auto &input : step.Inputs) {
         if (input.Producer and (join or (input.Producer->Consumers > 1))) reserve(*input.Producer);
      }
   }

   for (auto &step : plan.Steps | std::views::reverse) {
      if (not remaining) break;
      reserve(step);
   }
}

//********************************************************************************************************************
// A final-only pass retains just the last result.  Volatile and content-keyed steps always draw.

static bool step_cacheable(extVectorFilter *Self, const filter_step &Step, const filter_pass_cache &Caching)
{
   const auto &render = *Self->Render;
   return Caching.Cache and (not Step.Volatile) and (not Step.Operation.ContentKeyed) and
      ((not render.CacheFinalOnly) or (&Step IS render.Plan.Final));
}

//********************************************************************************************************************

static void refresh_step_external_key(filter_step &Step)
{
   if (Step.Effect->classID() IS CLASSID::SOURCEFX) {
      Step.ExternalKey = sourcefx_revision_key(Step.Effect);
      Step.Operation.ContentKeyed = not Step.ExternalKey.valid();
   }
}

//********************************************************************************************************************
// Publish a pinned result only after charging it against the draw's live budget.

static ERR pin_step_result(extVectorFilter *Self, filter_step &Step, filter_cache_entry *Entry)
{
   auto &render = *Self->Render;
   if (auto error = track_cached_result(render, Entry); error != ERR::Okay) {
      Self->StepCache->unpin(Entry);
      return error;
   }

   Step.CacheEntry = Entry;
   Step.Result = Entry->View;
   if ((Step.Format IS filter_surface_format::RGBA8) and ((&Step != render.Plan.Final) or (not render.ClientVector))) {
      Step.Effect->Target = (objBitmap *)Entry->View.Bitmap;
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Resolve keys in producer order, then pin hits before any forward miss can evict them.  Leave capture and
// callback ordering to the forward pass when arbitrary client code could run.

static ERR pin_cache_frontier(extVectorFilter *Self, filter_pass_cache &Caching, bool &Attempted,
   filter_step *&LastPin)
{
   auto &render = *Self->Render;
   auto &plan = render.Plan;
   const auto cache = Caching.Cache;
   if ((not cache) or cache->empty() or
       (Self->NotifyFlags.load(std::memory_order_relaxed) & (1ULL << int(AC::NewChild)))) return ERR::Okay;

   for (auto &step : plan.Steps) {
      refresh_step_external_key(step);
      const auto id = step.Effect->classID();
      if (has_filter_draw_subscribers(step.Effect) or (id IS CLASSID::CUSTOMFX) or
          ((id IS CLASSID::SOURCEFX) and step.Operation.ContentKeyed)) return ERR::Okay;
   }

   if (const auto client = render.ClientVector; client and (not render.ChainSource) and
       plan.standard_source(VSF::GRAPHIC).Consumers and
       (not trackable_capture_branch(client, (const extVectorScene *)client->Scene, Self))) return ERR::Okay;

   for (auto &step : plan.Steps) {
      step_render_frame frame(render, &step);
      if (frame.Error != ERR::Okay) return frame.Error;
      if (auto error = compute_subregion(render, step); error != ERR::Okay) return error;
      if (step.Operation.ContentKeyed or (not step.Operation.Cacheable) or
          (step.Effect->classID() IS CLASSID::FEEDBACKFX) or
          std::ranges::any_of(step.Inputs, [](const filter_input &Input) {
             return Input.Producer and (not Input.Producer->CacheKey.valid());
          })) continue;

      Attempted |= step.Subregion.valid() and std::ranges::any_of(step.Inputs, [](const filter_input &Input) {
         return (not Input.Producer) and (Input.Source != VSF::NONE);
      });
      if (auto error = compute_filter_step_key(Self, step, Caching, step.Subregion.valid()); error != ERR::Okay) {
         return error;
      }
   }

   // The final result, retained feedback frames and independent authored sinks are the roots of this pass.
   for (auto &step : plan.Steps) step.Required = (&step IS plan.Final) or (not step.Consumers);
   for (const auto &capture : plan.FeedbackCaptures) {
      capture.FeedbackStep->Required = capture.SourceStep->Required = true;
   }

   auto hits = size_t(0);
   for (auto &step : plan.Steps | std::views::reverse) {
      if (not step.Required) continue;
      if (step.Subregion.valid() and step_cacheable(Self, step, Caching)) {
         auto entry = cache->find(step.CacheKey, step.Effect->UID, step.Format, filter_cache_clip(render, step));
         if (entry) {
            Attempted = true;
            if (auto error = pin_step_result(Self, step, entry); error != ERR::Okay) return error;
            if (not LastPin) LastPin = &step;
            ++hits;
            continue;
         }
      }

      for (const auto &input : step.Inputs) {
         if (input.Producer) input.Producer->Required = true;
      }
   }

   // Retire the bindings of steps that will never read them.  A pin stays live until its last required consumer.
   render.CacheHits += hits;
   for (auto &step : plan.Steps) {
      if ((not step.Required) or step.CacheEntry) consume_filter_inputs(Self, step);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Propagate volatility through the inputs before computing the key.  A fresh nonce forces consumers of a volatile
// step to miss the cache.  Content-keyed steps complete their keys after drawing.

static ERR prepare_step_key(extVectorFilter *Self, filter_step &Step, filter_pass_cache &Caching, bool ReadsInputs)
{
   refresh_step_external_key(Step);
   Step.Volatile = (not Step.Operation.Cacheable) or has_filter_draw_subscribers(Step.Effect) or
      (ReadsInputs and std::ranges::any_of(Step.Inputs, [](const filter_input &Input) {
         return Input.Producer and Input.Producer->Volatile;
      }));

   if (not Caching.Cache) return ERR::Okay;

   if (Step.Volatile) Step.CacheKey = filter_cache_key::nonce(++Self->CacheNonce);
   else {
      const bool digests = step_cacheable(Self, Step, Caching) and Step.Subregion.valid();
      if (auto error = compute_filter_step_key(Self, Step, Caching, digests, ReadsInputs); error != ERR::Okay) {
         return error;
      }
   }

   // Capturing a standard source can change the graph or install a Draw subscription.

   if (filter_graph_changed(Self, *Self->Render)) return ERR::InvalidState;
   if (has_filter_draw_subscribers(Step.Effect)) Step.Volatile = true;

   return ERR::Okay;
}

//********************************************************************************************************************
// Pin a matching result for this draw.  On a miss, recycle any superseded version of the same output.

static ERR lookup_step(extVectorFilter *Self, filter_step &Step, filter_pass_cache &Caching)
{
   if ((not step_cacheable(Self, Step, Caching)) or (not Step.Subregion.valid())) return ERR::Okay;

   auto &render = *Self->Render;
   auto cache = Caching.Cache;
   const auto effect = Step.Effect;
   const auto &lookup_clip = filter_cache_clip(render, Step);

   if (auto entry = cache->find(Step.CacheKey, effect->UID, Step.Format, lookup_clip)) {
      if (auto error = pin_step_result(Self, Step, entry); error != ERR::Okay) return error;
      render.CacheHits++;
      return ERR::Okay;
   }

   render.CacheMisses++;
   // Each effect runs once per pass.  On a cold draw there are no older versions to search for.
   if (not Caching.Cold) {
      cache->evict_superseded(Step.CacheKey, effect->UID, Step.Format, lookup_clip, Self->FreeSurfaces,
         step_cache_mode(render, Step));
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Acquire storage on the active grid.  Only image results need a bitmap adapter.

static ERR acquire_step_target(extVectorFilter *Self, filter_step &Step, objBitmap *&Target)
{
   auto &render = *Self->Render;

   if (Step.Format IS filter_surface_format::RGBA8) {
      if (auto error = acquire_filter_surface(Self, render.BitmapBytes, Step.Surface); error != ERR::Okay) {
         return error;
      }
      if (filter_graph_changed(Self, render)) return ERR::InvalidState;

      if (auto error = bind_filter_bitmap(Self, *Step.Surface, Target, "dummy_fx_bitmap", nullptr, false);
          error != ERR::Okay) return error;
   }
   else if (auto error = acquire_float_target(Self, Step.Format, Step.Surface, Step.Result); error != ERR::Okay) {
      return error;
   }

   if (filter_graph_changed(Self, render)) return ERR::InvalidState;
   return ERR::Okay;
}

//********************************************************************************************************************
// The cache takes ownership of a completed result and keeps it pinned until its last consumer releases it.
// Scene composition needs a writable bitmap, so resolve_final_output() caches a snapshot instead.

static void save_step(extVectorFilter *Self, filter_step &Step, filter_pass_cache &Caching)
{
   auto &render = *Self->Render;
   auto cache = Caching.Cache;
   const auto effect = Step.Effect;
   const bool final = &Step IS render.Plan.Final;
   const bool needed = final or Step.Consumers;
   const bool scene_output = final and render.ClientVector and (not render.Plan.CacheNativeFinal);

   if (Step.Retain and step_cacheable(Self, Step, Caching) and Step.Subregion.valid()) {
      if (scene_output) Caching.SaveSceneOutput = true;
      else if (auto entry = cache->insert(Step.CacheKey, effect->UID, Step.StepClip, Step.Surface, Step.Result,
            needed ? 1 : 0, &Self->FreeSurfaces, step_cache_mode(render, Step), &Step, final)) {
         Step.Surface = nullptr;
         if (needed) Step.CacheEntry = entry;
         else {
            render.LiveBytes -= entry->Surface->Bytes;
            render.LiveSurfaces--;
         }

         // Recycle lower-priority results if earlier draws still occupy part of this pass's budget.
         if (cache->bytes() > MAX_RETAINED_FILTER_BYTES) {
            cache->evict_to_free_list(cache->bytes() - MAX_RETAINED_FILTER_BYTES, Self->FreeSurfaces);
         }
      }
   }
}

//********************************************************************************************************************
// Convert scalar or packed material maps in stored colour space, after any resolution adaptation.

static ERR draw_map_terminal(extFilterEffect *Effect)
{
   if (Effect->classID() IS CLASSID::LIGHTINGFX) return draw_lighting_terminal(Effect);

   filter_map_view map;
   const auto step = active_filter_step(Effect);
   if (not step) return ERR::InvalidState;
   const auto &input = step->Inputs.front();
   if (auto error = read_filter_input(Effect, input, map.Source, nullptr, true); error != ERR::Okay) return error;
   map.Contract = input.Contract;
   const auto &source = map.Source;
   auto sample = [&](const uint8_t *Row, int X) {
      if (source.Bitmap) return map.rgba_sample(Row + X * 4)[0];
      if (source.Format IS filter_surface_format::RGBA_F32) return map.hdr_sample((const float *)Row + X * 4)[0];
      return filter_height_sample<true>(Row, X, 0);
   };
   if (step->Format IS filter_surface_format::SCALAR_F32) {
      filter_surface_view layout;
      float *data;
      if (auto error = get_numeric_target(Effect, layout, data); error != ERR::Okay) return error;
      const auto &clip = source.Valid;
      filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
         for (int y = Start; y < End; ++y) {
            const auto row = source.row(y);
            auto dst = data + std::ptrdiff_t(y) * (layout.Stride / int(sizeof(float)));
            for (int x = clip.left; x < clip.right; ++x) dst[x] = sample(row, x);
         }
      });
      return ERR::Okay;
   }

   const auto target = Effect->Target;
   const auto &format = *target->ColourFormat;
   const int r = format.RedPos >> 3, g = format.GreenPos >> 3, b = format.BluePos >> 3, a = format.AlphaPos >> 3;
   const auto &clip = source.Valid;
   filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         const auto row = source.row(y);
         auto pixel = target->Data + std::ptrdiff_t(y) * target->LineWidth + clip.left * 4;
         for (int x = clip.left; x < clip.right; ++x, pixel += 4) {
            const float value = sample(row, x);
            pixel[r] = pixel[g] = pixel[b] = uint8_t(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
            pixel[a] = 255;
         }
      }
   });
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
   const auto started = (cache or Diagnostics) ? PreciseTime() : 0;
   const bool final = &Step IS render.Plan.Final;
   const bool needed = final or Step.Consumers;

   // A paused frame that covers the target is independent of its seed, even when that input is volatile.

   const bool reads_inputs = (not Step.Operation.Cacheable) or (effect->classID() != CLASSID::FEEDBACKFX) or
      feedbackfx_uses_seed(Step, render);

   if (cache) {
      if (auto error = compute_subregion(render, Step); error != ERR::Okay) return error;
   }

   if (auto error = prepare_step_key(Self, Step, Caching, reads_inputs); error != ERR::Okay) return error;
   if (auto error = lookup_step(Self, Step, Caching); error != ERR::Okay) return error;

   if (Step.CacheEntry) {
      if (not needed) release_filter_result(Self, Step);
      consume_filter_inputs(Self, Step);
      if (Diagnostics) Log.detail("Filter effect: %s #%u cached", effect->className(), effect->UID);
      return ERR::Okay;
   }

   objBitmap *target = nullptr;
   if (auto error = acquire_step_target(Self, Step, target); error != ERR::Okay) return error;

   // Earlier draw and bitmap allocation callbacks can edit this primitive's dimensions.  An edit also changes the
   // key, so it is computed again.

   if (auto error = compute_subregion(render, Step); error != ERR::Okay) return error;

   // An empty primitive still produces a cleared result.  Draw subscribers can also inspect a failed draw.
   const bool subscribers = has_filter_draw_subscribers(effect);
   if ((not Step.Operation.WritesFullTarget) or (not Step.Subregion.valid()) or subscribers) {
      const auto &surface = *Step.Surface;
      if (is_colour_format(Step.Format)) std::memset(surface.Data.get(), 0, surface.Bytes);
      else std::fill_n((float *)surface.Data.get(), surface.Bytes / sizeof(float), Step.Operation.NumericClipValue);
   }
   effect->Target = target;

   if (subscribers) Step.Volatile = true;
   refresh_step_external_key(Step);
   if (cache and (not Step.Volatile)) {
      if (auto error = compute_filter_step_key(Self, Step, Caching,
            step_cacheable(Self, Step, Caching) and Step.Subregion.valid(), reads_inputs);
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
      const auto error = (effect IS render.Plan.Terminal.get()) ? draw_map_terminal(effect) : acDraw(effect);
      if (error != ERR::Okay) return Log.warning(error);
   }

   if (filter_graph_changed(Self, render) or effect->collecting()) {
      Log.warning("Filter #%d changed while drawing.", Self->UID);
      return ERR::InvalidState;
   }

   effect->Target = target;
   // MergeFX clears its axis-aligned margins in parallel.  Subscribers may write outside them after Draw.
   const bool clipped = (effect->classID() IS CLASSID::MERGEFX) and (not subscribers) and
      (render.Inverse.shx IS 0) and (render.Inverse.shy IS 0);
   if (Step.Subregion.valid() and (not clipped)) clip_to_subregion(render, Step);

   if (target and ((target->ColourSpace != CS::SRGB) or ((target->Flags & BMF::PREMUL) != BMF::NIL))) {
      return Log.warning(ERR::InvalidState);
   }

   if (target) {
      Step.Result = filter_view(render, target);
      Step.Result.NormalMap = normal_map_result(Step);
   }

   if (Step.ExternalKey.valid() and (Step.ExternalKey != sourcefx_revision_key(effect))) {
      Step.Operation.ContentKeyed = true;
   }
   if (cache and Step.Operation.ContentKeyed and (not Step.Volatile) and Step.Consumers) {
      filter_cache_hasher hasher;
      hasher.mix_key(Step.CacheKey);
      hasher.mix_key(hash_filter_surface_view(Step.Result));
      Step.CacheKey = hasher.finish();
   }

   Step.ElapsedUS = started ? PreciseTime() - started : 0;
   save_step(Self, Step, Caching);
   if (not needed) release_filter_result(Self, Step);

   consume_filter_inputs(Self, Step);

   release_filter_surfaces(Self, render.WorkingSurfaces);
   if (Diagnostics) {
      Log.detail("Filter effect: %s #%u elapsed_us=%" PRId64, effect->className(), effect->UID,
         Step.ElapsedUS);
   }

   if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);
   return ERR::Okay;
}

//********************************************************************************************************************
// Try a contiguous run of pointwise operations.  The planner has already rejected forward references, so an
// input from this run is always an earlier result.  Keep linear HDR runs separate from numerical runs that
// can end in a byte image.

static ERR try_math_cluster(extVectorFilter *Self, std::span<filter_step> Steps, filter_pass_cache &Caching,
   bool Diagnostics, kt::Log &Log, size_t &Completed)
{
   auto &render = *Self->Render;
   auto &first = Steps.front();

   const bool hdr = first.Format IS filter_surface_format::RGBA_F32;
   if ((Steps.size() < 2) or (first.Format IS filter_surface_format::RGBA8) or
       (first.Effect->classID() != CLASSID::MATHFX)) return ERR::Okay;

   step_render_frame frame(render, &first);
   if (frame.Error != ERR::Okay) return frame.Error;

   const auto started = (Caching.Cache or Diagnostics) ? PreciseTime() : 0;
   const auto colour = effect_colour_space(first.Effect);
   std::vector<math_cluster_step> state;

   // Resolve in producer order, including after callbacks that can change a primitive's bounds.
   auto eligible = [&](filter_step &Step, bool &Strict) {
      return (compute_subregion(render, Step) IS ERR::Okay) and
         (Step.Subregion.as_array() IS first.Subregion.as_array()) and can_fuse_math(render, Step, Strict);
   };

   for (auto &step : Steps.first(std::min(Steps.size(), MAX_MATH_CLUSTER))) {
      if ((not step.Required) or step.CacheEntry or ((step.Format IS filter_surface_format::RGBA_F32) != hdr) or
          (step.Effect->classID() != CLASSID::MATHFX) or
          has_filter_draw_subscribers(step.Effect) or
          (step.Scale != first.Scale) or (step.StepClip.as_array() != first.StepClip.as_array()) or
          (effect_colour_space(step.Effect) != colour)) break;

      // Keep a caller-supplied bitmap's numerical conversion independently reusable across Evaluate edits.
      // A new standard source can run client code or need storage still held by an earlier step's inputs.
      // Only capture sources the first step already needs, even if the run later splits.

      if (std::ranges::any_of(step.Inputs, [&](const filter_input &Input) {
         if (Input.Producer or (Input.Source IS VSF::NONE)) return false;
         if (render.SourceBitmap and is_client_source(Input.Source) and
             is_numeric_format(step.Format)) return true;
         if (render.Plan.standard_source(Input.Source).View.Data) return false;
         return std::ranges::find(first.Inputs, Input.Source, &filter_input::Source) IS first.Inputs.end();
      })) break;

      bool strict;
      if (not eligible(step, strict)) break;

      state.push_back({ .Strict = strict });
      if (step.Format IS filter_surface_format::RGBA8) break;
   }

   size_t count = state.size();
   if (count < 2) return ERR::Okay;

   // Source capture can run client code.  Recheck eligibility afterwards, then build keys in producer order.

   bool recheck = false;
   for (const auto &input : first.Inputs) {
      if (input.Producer or (input.Source IS VSF::NONE)) continue;

      recheck = true;
      filter_cache_key digest;
      if (auto error = standard_source_digest(Self, input.Source, digest); error != ERR::Okay) return error;
      if (filter_graph_changed(Self, render)) return ERR::InvalidState;
   }

   for (size_t i = 0; i < count; i++) {
      auto &step = Steps[i];
      if (recheck and (has_filter_draw_subscribers(step.Effect) or (effect_colour_space(step.Effect) != colour) or
          (not eligible(step, state[i].Strict)))) {
         count = i;
         break;
      }

      if (auto error = prepare_step_key(Self, step, Caching, true); error != ERR::Okay) return error;
   }

   // A shorter run can expose new outputs.  Count internal bindings again on each attempt so that later
   // steps and feedback captures retain the surfaces they need.

   while (count >= 2) {
      auto run = Steps.first(count);
      const auto hits = render.CacheHits, misses = render.CacheMisses;

      for (auto &step : run) {
         for (const auto &input : step.Inputs) {
            if (input.Producer and (input.Producer >= &first)) state[input.Producer - &first].Internal++;
         }
      }

      // An export can end inside a fused run.  In FINAL, only keep outputs read by the retained plan.

      ERR error = ERR::Okay;
      size_t outputs = 0;

      for (size_t i = 0; i < count; i++) {
         auto &step = run[i];
         auto &node = state[i];
         const bool mapped = (render.Plan.MapMode != VFM::FINAL) and Self->SurfaceMaps.Explicit and
            (std::ranges::find(Self->SurfaceMaps.Maps, step.Effect, &filter_map_binding::Effect) !=
               Self->SurfaceMaps.Maps.end());
         node.Output = mapped or (&step IS render.Plan.Final) or (step.Consumers > node.Internal) or
            (step.Format IS filter_surface_format::RGBA8);
         if (not node.Output) continue;

         ++outputs;
         error = lookup_step(Self, step, Caching);
         if (error != ERR::Okay) break;

         node.Proven = step.CacheEntry != nullptr;
         node.Evaluate = not node.Proven;
      }

      // Walk back from misses, stopping at pinned hits.  A hit also proves its strict ancestors succeeded.
      // Unrelated ERROR branches must still run even when nobody consumes their pixels.

      size_t evaluated = 0;
      for (size_t i = count; i-- > 0;) {
         auto &node = state[i];
         node.Evaluate |= node.Strict and (not node.Proven);
         if (run[i].CacheEntry) node.Evaluate = false;
         if (node.Evaluate) ++evaluated;

         for (const auto &input : run[i].Inputs) {
            if (input.Producer and (input.Producer >= &first)) {
               auto &source = state[input.Producer - &first];
               source.Evaluate |= node.Evaluate;
               source.Proven |= node.Proven;
            }
         }
      }

      // Acquire all output surfaces before the workers start writing strips.

      for (size_t i = 0; (i < count) and (error IS ERR::Okay); i++) {
         if ((not state[i].Output) or (not state[i].Evaluate)) continue;

         auto &step = run[i];
         objBitmap *bitmap = nullptr;
         error = acquire_step_target(Self, step, bitmap);
         if (error != ERR::Okay) break;

         if (bitmap) {
            step.Effect->Target = bitmap;
            step.Result = filter_view(render, bitmap);
         }
      }

      const auto adapted_count = render.AdaptedInputs.size();
      if ((error IS ERR::Okay) and evaluated) error = draw_math_cluster(render, run, std::span(state).first(count));

      if (filter_graph_changed(Self, render)) return ERR::InvalidState;
      release_filter_surfaces(Self, render.WorkingSurfaces);

      // If the registers or surfaces do not fit, undo this attempt before retrying the first half.

      if ((error IS ERR::Continue) or (error IS ERR::AllocMemory)) {
         // Shared resamplings are appended by read_filter_input() and outlive the ordinary working surfaces.
         while (render.AdaptedInputs.size() > adapted_count) {
            release_filter_surface(Self, render.AdaptedInputs.back().Surface);
            render.AdaptedInputs.pop_back();
         }

         for (auto &step : run) release_filter_result(Self, step);

         render.CacheHits = hits;
         render.CacheMisses = misses;

         count /= 2;
         for (auto &node : state) node = { .Strict = node.Strict };
         continue;
      }

      if (error != ERR::Okay) return Log.warning(error);

      // Retire bindings in plan order, including those skipped because their consumer was cached.

      const auto elapsed = started ? PreciseTime() - started : 0;
      for (size_t i = 0; i < count; i++) {
         auto &step = run[i];
         if (state[i].Output and (not step.CacheEntry)) {
            step.ElapsedUS = elapsed / std::max(outputs, evaluated);
            save_step(Self, step, Caching);
         }
         if ((not step.Consumers) and (&step != render.Plan.Final)) release_filter_result(Self, step);
         consume_filter_inputs(Self, step);
      }

      if (Diagnostics) {
         Log.detail("Filter effect: MathFX (fused %zu steps, %zu live-outs, %zu evaluated) elapsed_us=%" PRId64,
            count, outputs, evaluated, PreciseTime() - started);
      }

      Completed = count;
      break;
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Retains the prepared frames, then releases the results that were held for them.  Called after the pass succeeds.

static void commit_filter_feedback(extVectorFilter *Self, std::span<filter_feedback_frame> Frames)
{
   auto &plan = Self->Render->Plan;
   commit_feedbackfx_captures(Self, Frames);
   release_filter_surfaces(Self, Self->Render->WorkingSurfaces);

   for (const auto &capture : std::exchange(plan.FeedbackCaptures, {})) {
      auto source = capture.SourceStep;
      if ((not --source->Consumers) and (source != plan.Final)) release_filter_result(Self, *source);
   }
}

//********************************************************************************************************************
// Bitmap composition needs a writable copy.  Float composition can read a pinned cache entry directly.

static ERR resolve_final_output(extVectorFilter *Self, const filter_offscene_request *OffScene,
   filter_render_result &Output, const filter_pass_cache &Caching, bool Diagnostics, kt::Log &Log)
{
   auto &render = *Self->Render;
   auto &plan = render.Plan;
   auto cache = Caching.Cache;
   release_adapted_inputs(Self);

   if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);
   auto &final = *plan.Final;
   // A bound image shares its producer's cache key and bitmap with FINAL.  Apply polarity only on delivery.
   if ((plan.MapMode IS VFM::NORMAL) and (not plan.Terminal)) {
      final.Operation.NormalOutput = plan.MapOutput;
      final.Result.NormalMap = true;
   }
   const bool colour = is_colour_format(final.Format);
   auto out = final.Effect->Target;
   if (final.Result.Scale != 1.0) {
      filter_surface *surface;
      filter_surface_view view;
      if (auto error = adapt_filter_surface(Self, final.Result, final.ScaleFilter, effect_colour_space(final.Effect),
            surface, view); error != ERR::Okay) return error;
      release_filter_result(Self, final);
      final.Surface = surface;
      final.Result = view;
      if (view.Bitmap) out = final.Effect->Target = (objBitmap *)view.Bitmap;
      if (filter_graph_changed(Self, render)) return Log.warning(ERR::InvalidState);
      clip_to_subregion(render, final);
   }
   else if ((final.Format IS filter_surface_format::RGBA8) and render.ClientVector and final.CacheEntry) {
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
               snapshot, view, 0, &Self->FreeSurfaces, step_cache_mode(render, final), &final, true)) {
            snapshot = nullptr;
            render.LiveBytes -= entry->Surface->Bytes;
            render.LiveSurfaces--;
         }
      }
   }

   // Allocate the display copy before preparing feedback so both count towards the live budget.  A capture
   // holds a consumer on the native result until commit, including when the result is pinned in the cache.
   filter_surface *display = nullptr;
   filter_surface_view display_view;
   auto release_display = kt::Defer([&]() { release_filter_surface(Self, display); });
   if ((final.Format IS filter_surface_format::RGBA_F32) and (not OffScene) and (not render.HDROutput)) {
      if (auto error = convert_filter_colour(Self, final.Result, display, display_view); error != ERR::Okay) {
         return error;
      }
      out = (objBitmap *)display_view.Bitmap;
      if (not final.Consumers) release_filter_result(Self, final);
   }

   auto &output_surface = display ? display : final.Surface;
   const size_t final_bytes = output_surface ? output_surface->Bytes : 0;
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

   // Feedback advances per draw even when the logical clock has not changed.
   Output.CapturesFeedback = captures_feedback;
   Output.UsesTime = std::ranges::any_of(plan.Steps, [](const filter_step &Step) {
      return Step.Operation.TimeKey != nullptr;
   });

   // Buffered ancestors must revisit clock and history consumers, external pivots and unresolved names.
   if (auto client = render.ClientVector; client and client->Scene and ((extVectorScene *)client->Scene)->BufferCount) {
      if (captures_feedback or Output.UsesTime or std::ranges::any_of(plan.Steps, [](const filter_step &Step) {
         const auto origin = Step.Operation.Origin;
         return origin and origin->configured() and (Step.Operation.ContentKeyed or (not Step.Pivot));
      })) mark_buffers_for_refresh(client);
   }

   #ifdef UNIT_TESTS
      if (cache) {
         cache->TestLastHits = render.CacheHits;
         cache->TestLastMisses = render.CacheMisses;
      }
   #endif
   if ((plan.MapMode IS VFM::FINAL) and render.FinalFrame.Valid) Self->LastFinalFrame = render.FinalFrame;

   if (OffScene) {
      for (auto effect : Self->Effects) effect->Target = nullptr;
      release_filter_surface(Self, plan.Final->Surface);
      unpin_cached_result(Self, plan.Final->CacheEntry);
      trim_retained_storage(Self, 0, retain);
      return ERR::Okay;
   }

   if (display and final.Result.Data) release_filter_result(Self, final);
   const auto &result = display ? display_view : final.Result;

   // Only the scene's writable copy changes polarity, after resampling, cache snapshots and feedback captures.
   if (colour and (final.Operation.NormalOutput IS NMC::Y_UP)) {
      const auto &valid = result.Valid;
      const int green = out->ColourFormat->GreenPos >> 3, alpha = out->ColourFormat->AlphaPos >> 3;
      filter_rows(valid.width(), valid.top, valid.bottom, [&](int StartY, int EndY) {
         for (int y = StartY; y < EndY; ++y) {
            auto pixel = out->Data + std::ptrdiff_t(y) * result.Stride + valid.left * 4;
            for (int x = valid.left; x < valid.right; ++x, pixel += 4) {
               pixel[green] = filter_output_green(NMC::Y_UP, pixel[green], pixel[alpha]);
            }
         }
      });
   }

   #ifdef EXPORT_FILTER_BITMAP
      if (out) save_bitmap(out, std::to_string(Self->UID) + "_" + std::to_string(render.ClientVector->UID) +
         "_output");
   #endif

   // The renderer composites the final result before finish_filter_composition() releases it.

   final.Effect->Target = out;
   Self->LastOutput = std::exchange(output_surface, nullptr);
   Self->Composing = true;
   Output.OriginX = result.OriginX + render.OutputOffsetX;
   Output.OriginY = result.OriginY + render.OutputOffsetY;
   Output.Opacity = Self->Opacity;
   if (out) Output.Bitmap = out;
   else {
      Self->ComposingCacheEntry = std::exchange(final.CacheEntry, nullptr);
      auto &data = colour ? Output.HDRData : Output.ScalarData;
      auto &stride = colour ? Output.HDRStride : Output.ScalarStride;
      auto &valid = colour ? Output.HDRValid : Output.ScalarValid;
      auto &rows = colour ? Output.HDRRows : Output.ScalarRows;
      data = (const float *)result.Data;
      stride = result.Stride / int(sizeof(float));

      // A numerical surface can include padding cleared to either zero or NaN.  Keep coverage separate
      // from the sample values so a cached surface can also be used for off-scene replacement.
      auto sub = final.Subregion;
      sub.shrinking(render.FilterRegion);
      if (sub.valid()) {
         const auto &inv = render.Inverse;
         if ((inv.shx IS 0) and (inv.shy IS 0)) {
            valid = intersect_subregion_box(inv, sub, result.Valid);
         }
         else {
            valid = result.Valid;
            rows.reserve(result.Valid.height());
            for (int y = result.Valid.top; y < result.Valid.bottom; ++y) {
               auto &span = rows.emplace_back(result.Valid.left, result.Valid.right);
               intersect_subregion_row(inv, sub, y, span.first, span.second);
            }
         }
      }
   }
   if (captures_feedback) trim_retained_storage(Self, final_bytes, retain);
   return ERR::Okay;
}

//********************************************************************************************************************
// A chain pass lends its validated plan to each probe, then transfers it to the draw.  Moving the vectors keeps
// producer pointers and input spans intact.  A callback can replace a filter or edit its effects between passes.

struct filter_chain_plan {
   OBJECTID FilterID;
   uint64_t Revision;
   uint64_t ShareVersion;
   filter_output_format Format;
   VSC Compliance;
   bool InternalNormalMap;
   filter_plan Plan;
};

static ERR prepare_pass_plan(extVectorFilter *Self, const filter_render_request *Request, filter_output_format Format,
   bool Probe)
{
   auto &render = *Self->Render;
   if ((not Request) or (not Request->ChainPlan)) return prepare_filter_plan(Self, render.Plan, Format);

   auto &saved = *Request->ChainPlan;
   auto scene = Self->Scene;
   auto host = (scene and scene->HostScene) ? (extVectorScene *)scene->HostScene : scene;
   const auto version = host ? host->ShareVersion.load() : 0;
   const auto compliance = scene ? scene->Compliance : VSC::NONE;
   const bool internal_normal = scene and scene->InternalNormalMap;
   if (saved and (saved->FilterID IS Self->UID) and (saved->Revision IS render.Revision) and
       (saved->ShareVersion IS version) and (saved->Format IS Format) and (saved->Compliance IS compliance) and
       (saved->InternalNormalMap IS internal_normal) and (saved->Plan.MapMode IS Self->OutputMode)) {
      render.Plan = std::move(saved->Plan);
      if (not Probe) saved.reset();
      return ERR::Okay;
   }

   saved.reset();
   auto error = prepare_filter_plan(Self, render.Plan, Format);
   if (Probe and (error IS ERR::Okay)) {
      saved = std::make_shared<filter_chain_plan>(Self->UID, render.Revision, version, Format, compliance,
         internal_normal);
   }
   return error;
}

//********************************************************************************************************************
// A single attempt at the draw. A local pass can retry with scene geometry. A bounded pass limits processing to the
// page, margin and source tiles.
//
// Exactly one of Request and OffScene is set.  A scene draw retains the final surface for composition and returns it
// in Output.  An off-scene draw passes the final step to OffScene->Deliver() and then releases its storage.

enum class filter_pass_mode { LOCAL, SCENE, BOUNDED, NONE };

static ERR execute_filter_pass(extVectorFilter *Self, const filter_render_request *Request,
   const filter_offscene_request *OffScene, filter_render_result &Output, filter_pass_mode Mode,
   filter_pass_mode &Retry, bool UseFrontier, bool &FrontierAttempted)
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
      render.ChainSource       = Request->ChainSource;
      render.DeferRootComposition = Request->ScalarOutput or Request->HDRBackdrop or
         (Request->HDROutput and (not Request->Intermediate));
      render.HDROutput         = Request->HDROutput;
      render.HDRBackdrop       = Request->HDRBackdrop;
      render.GreyBackdrop      = Request->GreyBackdrop;
      render.Services          = Request->Services;
      render.Time              = Request->Time;
      render.PageWidth         = Request->Viewport->Scene->PageWidth;
      render.PageHeight        = Request->Viewport->Scene->PageHeight;
      if (Request->OutputBounds) {
         render.OutputBounds = *Request->OutputBounds;
         render.HasOutputBounds = true;
      }
   }
   else {
      render.ClientColourSpace = VCS::SRGB;
      render.PageWidth         = OffScene->Width;
      render.PageHeight        = OffScene->Height;
      render.SourceBitmap      = OffScene->Source;
      render.Time              = OffScene->Time;
   }
   render.Revision = Self->GraphRevision;
   render.Bounded = (Mode IS filter_pass_mode::BOUNDED);
   render.PreferLocalCoordinates = (Mode IS filter_pass_mode::LOCAL);

   for (auto effect : Self->Effects) effect->Target = nullptr;

   release_filter_surface(Self, Self->LastOutput);

   Self->Render = &render;

   bool completed = false;

   auto cleanup = kt::Defer([&]() {
      // A draw subscriber or CustomFX can change the client's geometry before the next pass.
      if (render.InvokedCallback and Request and Request->ChainBounds) *Request->ChainBounds = {};

      if (not completed) {
         if (render.InvokedCallback) FrontierAttempted = false;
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

      for (auto &source : render.MagnifiedSources) source->release_surfaces();
      Self->Render = nullptr;
   });

   // SVG conditions can omit every primitive.  An empty scene pass contributes transparent pixels to the
   // chain or parent capture.  Off-scene callers still require a final effect to deliver.
   if (Self->Effects.empty()) return OffScene ? log.warning(ERR::FieldNotSet) : ERR::NothingDone;

   auto &plan = render.Plan;
   auto format = OffScene ? OffScene->Output : filter_output_format::RGBA8;
   if (Request and (not Request->Intermediate) and Request->ScalarOutput and is_scalar_map(Self->OutputMode)) {
      format = filter_output_format::SCALAR_F32;
   }
   if (auto error = prepare_pass_plan(Self, Request, format, false); error != ERR::Okay) return error;

   if (not plan.FeedbackCaptures.empty()) {
      render.FeedbackTime = std::isfinite(render.Time) ? render.Time : PreciseTime() * 1e-6;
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

   auto geometry = prepare_filter_geometry(Self, Request ? Request->ChainBounds : nullptr);
   if (geometry != ERR::Okay) return nothing_done(geometry);
   if (filter_graph_changed(Self, render)) return log.warning(ERR::InvalidState);
   if (auto error = set_clip_region(Self); error != ERR::Okay) return nothing_done(error);
   if (filter_graph_changed(Self, render)) return log.warning(ERR::InvalidState);

   if (Request and uses_backdrop and Request->NeedsBackdrop) {
      *Request->NeedsBackdrop = true;
      return ERR::NothingDone;
   }

   filter_pass_cache caching { step_cache(Self), {} };
   if (caching.Cache) {
      caching.Cold = caching.Cache->empty();
      caching.Cache->reset_evictions();
      plan_cache_retention(render);
   }
   filter_step *last_pin = nullptr;
   if (UseFrontier) {
      if (auto error = pin_cache_frontier(Self, caching, FrontierAttempted, last_pin); error != ERR::Okay) return error;
   }

   const auto any_capture = [&]() {
      return std::ranges::any_of(plan.StandardSources, [](const auto &Source) { return Source.View.Data; });
   };
   const bool early_capture = any_capture();
   for (size_t i = 0; i < plan.Steps.size();) {
      auto &step = plan.Steps[i];
      if ((not step.Required) or step.CacheEntry) {
         if (step.CacheEntry) {
            if (diagnostics) log.detail("Filter effect: %s #%u cached", step.Effect->className(), step.Effect->UID);
            if ((not step.Consumers) and (&step != plan.Final)) release_filter_result(Self, step);
         }
         ++i;
         continue;
      }

      FrontierAttempted = (last_pin and (last_pin > &step)) or (early_capture and any_capture());
      size_t count = 0;
      auto steps = std::span(plan.Steps).subspan(i);
      if (auto error = try_math_cluster(Self, steps, caching, diagnostics, log, count); error != ERR::Okay) {
         return error;
      }
      if (not count) {
         if (auto error = execute_filter_step(Self, step, caching, diagnostics, log); error != ERR::Okay) return error;
         count = 1;
      }
      i += count;
   }

   FrontierAttempted = false;
   const auto error = resolve_final_output(Self, OffScene, Output, caching, diagnostics, log);
   completed = error IS ERR::Okay;
   return error;
}

//********************************************************************************************************************
// Frontier pins and early captures can raise peak live storage.  Retry in the same geometry with forward lookup
// before requesting a bounded pass.

static ERR render_filter_pass(extVectorFilter *Self, const filter_render_request *Request,
   const filter_offscene_request *OffScene, filter_render_result &Output, filter_pass_mode Mode,
   filter_pass_mode &Retry)
{
   if (glRenderingImageSource) glRenderingImageSource->RenderedFilters.insert(Self->UID);

   bool attempted = false;
   const auto error = execute_filter_pass(Self, Request, OffScene, Output, Mode, Retry, true, attempted);
   if ((error IS ERR::AllocMemory) and attempted) {
      return execute_filter_pass(Self, Request, OffScene, Output, Mode, Retry, false, attempted);
   }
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
   if (Self->Composing) return ERR::Recursion;

   // A descendant can reuse this definition directly in its parent's SourceGraphic capture.  An intervening
   // filter or image starts another capture, even when the requesting vector belongs to the same branch.
   auto parent = Self->Render;
   extVectorScene *scene = nullptr;
   std::vector<objBitmap *> targets;
   if (parent) {
      auto capture = Self->SourceScene ? Self->SourceScene->FilterCapture : nullptr;
      if ((not capture) or (capture != Request.Capture) or (capture->Root != parent->ClientVector)) {
         return ERR::Recursion;
      }
      auto ancestor = Request.Vector->Parent;
      while (ancestor and (ancestor != capture->Root) and (ancestor->baseClassID() IS CLASSID::VECTOR)) {
         ancestor = ((extVector *)ancestor)->Parent;
      }
      if (ancestor != capture->Root) return ERR::Recursion;

      for (auto effect : Self->Effects) targets.push_back(effect->Target);
      scene = std::exchange(Self->SourceScene, nullptr);
      Self->Render = nullptr;
   }

   auto restore = kt::Defer([&]() {
      if (not parent) return;
      if (auto nested = std::exchange(Self->SourceScene, scene)) FreeResource(nested);
      Self->Render = parent;
      if (Self->GraphRevision IS parent->Revision) {
         for (size_t i = 0; i < targets.size(); ++i) Self->Effects[i]->Target = targets[i];
      }
   });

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
   // A nested draw has already restored the parent context and its effect targets.  Its output and cache
   // pin were never charged to the parent, and must be released before the parent produces its own output.
   if (auto parent = std::exchange(Self->Render, nullptr)) {
      unpin_cached_result(Self, Self->ComposingCacheEntry);
      release_filter_surface(Self, Self->LastOutput);
      Self->Render = parent;
      Self->Composing = false;
      return;
   }

   unpin_cached_result(Self, Self->ComposingCacheEntry);
   if (Self->LastOutput and (Self->LastOutput->Bytes > MAX_RETAINED_FILTER_BYTES - Self->FeedbackBytes)) {
      for (auto effect : Self->Effects) effect->Target = nullptr;
      auto slot = std::exchange(Self->LastOutput, nullptr);
      Self->SurfaceBytes -= slot->Bytes;
      delete slot;
   }
   Self->Composing = false;
}

//********************************************************************************************************************
// Computes the filter's device-pixel region and, when Demand is true, the SourceGraphic coverage required to produce
// Request.OutputBounds (or the page if null).  Used by multi-filter chains before drawing so intermediate passes keep
// every pixel read by downstream passes.

static ERR measure_filter_chain(extVectorFilter *Self, const filter_render_request &Request, bool Demand,
   filter_chain_metrics &Metrics)
{
   Metrics = {};
   if ((not Request.Vector) or (not Request.Viewport) or (not Request.Services)) return ERR::NullArgs;
   if (Self->collecting()) return ERR::MarkedForDeletion;
   if (Self->Composing) return ERR::Recursion;
   if (Self->Effects.empty()) return ERR::NothingDone;

   auto parent = Self->Render;
   if (parent) {
      auto capture = Self->SourceScene ? Self->SourceScene->FilterCapture : nullptr;
      if ((not capture) or (capture != Request.Capture) or (capture->Root != parent->ClientVector)) {
         return ERR::Recursion;
      }
      auto ancestor = Request.Vector->Parent;
      while (ancestor and (ancestor != capture->Root) and (ancestor->baseClassID() IS CLASSID::VECTOR)) {
         ancestor = ((extVector *)ancestor)->Parent;
      }
      if (ancestor != capture->Root) return ERR::Recursion;
      Self->Render = nullptr;
   }

   auto restore = kt::Defer([&]() { Self->Render = parent; });
   kt::SwitchContext context(Self);

   const uint64_t revision = Self->GraphRevision;
   auto format = filter_output_format::RGBA8;
   if ((not Request.Intermediate) and Request.ScalarOutput and is_scalar_map(Self->OutputMode)) {
      format = filter_output_format::SCALAR_F32;
   }

   auto run_probe = [&](filter_pass_mode Mode, bool &WasLocal, bool &WasExpanded) -> ERR {
      filter_render_context render = {};
      render.ClientVector           = Request.Vector;
      render.ClientViewport         = Request.Viewport;
      render.BkgdOriginX            = Request.BkgdOriginX;
      render.BkgdOriginY            = Request.BkgdOriginY;
      render.SceneToDevice          = Request.SceneToDevice;
      render.ClientColourSpace      = Request.ColourSpace;
      render.ChainSource            = Request.ChainSource;
      render.DeferRootComposition   = Request.ScalarOutput or Request.HDRBackdrop or
         (Request.HDROutput and (not Request.Intermediate));
      render.HDROutput              = Request.HDROutput;
      render.HDRBackdrop            = Request.HDRBackdrop;
      render.GreyBackdrop           = Request.GreyBackdrop;
      render.Services               = Request.Services;
      render.Time                   = Request.Time;
      render.PageWidth              = Request.Viewport->Scene->PageWidth;
      render.PageHeight             = Request.Viewport->Scene->PageHeight;
      if (Request.OutputBounds) {
         render.OutputBounds = *Request.OutputBounds;
         render.HasOutputBounds = true;
      }
      render.Revision               = revision;
      render.Bounded                = (Mode IS filter_pass_mode::BOUNDED);
      render.PreferLocalCoordinates = (Mode IS filter_pass_mode::LOCAL);

      Self->Render = &render;
      auto clear = kt::Defer([&]() { Self->Render = nullptr; });

      if (auto error = prepare_pass_plan(Self, &Request, format, true); error != ERR::Okay) return error;
      auto save_plan = kt::Defer([&]() {
         if (not Request.ChainPlan) return;

         // Only the demand probe writes clip state.  The actual source extent can differ at draw time.

         if (Demand) {
            for (auto &step : render.Plan.Steps) {
               step.StepClip = { 0 };
               step.Subregion = { 0.0 };
               step.RequiredOutput = { 0.0 };
               step.CaptureInputs = false;
            }
            render.Plan.SourceCapture.StepClip = { 0 };
         }
         (*Request.ChainPlan)->Plan = std::move(render.Plan);
      });
      Metrics.ReadsSource = render.Plan.standard_source(VSF::GRAPHIC).Consumers > 0;

      if (auto error = prepare_filter_geometry(Self, Request.ChainBounds); error != ERR::Okay) return error;
      if (filter_graph_changed(Self, render)) return ERR::InvalidState;

      if (not Demand) return resolve_device_filter_region(Self, Metrics.Region);

      auto error = set_clip_region(Self);
      WasLocal = render.LocalCoordinates;
      WasExpanded = render.Expanded;
      if (error != ERR::Okay) return error;
      if (filter_graph_changed(Self, render)) return ERR::InvalidState;

      Metrics.Region = {
         render.FilterClip.left + render.OutputOffsetX, render.FilterClip.top + render.OutputOffsetY,
         render.FilterClip.right + render.OutputOffsetX, render.FilterClip.bottom + render.OutputOffsetY
      };
      Metrics.SourceDemand = {
         double(render.VectorClip.left + render.OutputOffsetX), double(render.VectorClip.top + render.OutputOffsetY),
         double(render.VectorClip.right + render.OutputOffsetX), double(render.VectorClip.bottom + render.OutputOffsetY)
      };
      return ERR::Okay;
   };

   bool was_local = false, was_expanded = false;
   if (not Demand) return run_probe(filter_pass_mode::SCENE, was_local, was_expanded);

   auto same_graph = [&]() { return (Self->GraphRevision IS revision) and (not Self->collecting()); };
   auto error = run_probe(filter_pass_mode::LOCAL, was_local, was_expanded);
   if (was_local and same_graph() and
       ((error IS ERR::AllocMemory) or (error IS ERR::OutOfRange) or (error IS ERR::InvalidValue))) {
      was_local = was_expanded = false;
      error = run_probe(filter_pass_mode::SCENE, was_local, was_expanded);
   }
   if ((error IS ERR::AllocMemory) and was_expanded and same_graph()) {
      error = run_probe(filter_pass_mode::BOUNDED, was_local, was_expanded);
   }
   return error;
}

//********************************************************************************************************************
// A draw may execute independent branches for their side effects.  Playback only follows bindings that feed the
// selected output.  Producers precede their consumers in a validated plan, so a single reverse pass suffices.

static ERR query_filter_dependencies(extVectorFilter *Self, filter_dependencies &Result)
{
   filter_plan plan;
   if (auto error = prepare_filter_plan(Self, plan, filter_output_format::ANY); error != ERR::Okay) return error;

   for (auto &step : plan.Steps) step.Required = false;
   plan.Final->Required = true;
   for (auto &step : std::views::reverse(plan.Steps)) {
      if (not step.Required) continue;
      if (step.Operation.TimeKey) Result.Dynamic = true;
      if ((step.Effect != plan.Terminal.get()) and (step.Effect->classID() IS CLASSID::SOURCEFX)) {
         ScopedObjectAccess access(step.Effect);
         if (not access.granted()) return access.error;
         OBJECTPTR source = nullptr;
         if ((((objSourceFX *)step.Effect)->getSource(source) IS ERR::Okay) and source) {
            Result.Sources.push_back(source->UID);
         }
      }

      for (const auto &input : step.Inputs) {
         if (input.Producer) input.Producer->Required = true;
         else if (is_client_source(input.Source)) Result.ReadsSource = true;
      }
   }

   for (const auto &capture : plan.FeedbackCaptures) {
      if (capture.FeedbackStep->Required) Result.Dynamic = true;
   }
   return ERR::Okay;
}

//********************************************************************************************************************

const filter_interface glFilterInterface = {
   render_filter, finish_filter_composition, filter_has_hdr_output, measure_filter_chain, query_filter_dependencies,
   [](const extFilterEffect *Effect) { return describe_filter_operation(Effect).TimeKey != nullptr; }
};
