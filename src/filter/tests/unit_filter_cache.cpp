#include "filter_cache.h"
#include "unit_filter_check.h"
#include "unit_filter_effect.h"
#include "unit_filter_scene.h"

#include <array>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace {

filter_surface * make_test_surface(size_t Bytes, bool Numerical = false)
{
   auto *surface = new filter_surface;
   surface->Data.reset(new uint8_t[Bytes]());
   surface->Bytes = Bytes;
   surface->Storage = Numerical ? filter_surface_storage::NUMERICAL : filter_surface_storage::WORKING;
   return surface;
}

void delete_free_list(filter_surface *&List)
{
   while (List) {
      auto *next = List->Next;
      delete List;
      List = next;
   }
}

bool test_hasher_canonicalisation(kt::Log &Log)
{
   // Determinism across repeated runs
   filter_cache_hasher h1, h2;
   h1.mix_u64(0x123456789abcdef0ULL);
   h1.mix_double(3.141592653589793);
   h1.mix_float(-2.5f);
   h2.mix_u64(0x123456789abcdef0ULL);
   h2.mix_double(3.141592653589793);
   h2.mix_float(-2.5f);
   const auto k1 = h1.finish();
   const auto k2 = h2.finish();
   CHECK(k1.valid() and (k1 IS k2), "Identical inputs must produce identical 128-bit keys");

   // -0.0 vs +0.0 canonicalisation for double and float
   filter_cache_hasher pos_zero, neg_zero;
   pos_zero.mix_double(0.0);
   pos_zero.mix_float(0.0f);
   neg_zero.mix_double(-0.0);
   neg_zero.mix_float(-0.0f);
   CHECK(pos_zero.finish() IS neg_zero.finish(), "-0.0 and +0.0 must canonicalise to the same key");

   // NaN payload canonicalisation for double and float
   const double nan_a = std::bit_cast<double>(0x7ff8000000000001ULL);
   const double nan_b = std::bit_cast<double>(0xfff8000012345678ULL);
   const float fnan_a = std::bit_cast<float>(0x7fc00001U);
   const float fnan_b = std::bit_cast<float>(0xffc01234U);

   filter_cache_hasher h_nan_a, h_nan_b;
   h_nan_a.mix_double(nan_a);
   h_nan_a.mix_float(fnan_a);
   h_nan_b.mix_double(nan_b);
   h_nan_b.mix_float(fnan_b);
   CHECK(h_nan_a.finish() IS h_nan_b.finish(), "Distinct NaN bit patterns must canonicalise to the same key");

   // Nonce uniqueness
   const auto n1 = filter_cache_key::nonce(1);
   const auto n2 = filter_cache_key::nonce(2);
   CHECK(n1.valid() and n2.valid(), "Nonce keys must be valid");
   CHECK((n1.Lo != n2.Lo) and (n1.Hi != n2.Hi), "Nonce change must avalanche across both 64-bit lanes");

   return true;
}

bool test_step_key_sensitivity(kt::Log &Log)
{
   extFilterEffect effect(nullptr, 42);
   effect.EditRevision = 7;

   filter_render_context render = {};
   render.VectorClip = { 10, 20, 110, 120 };
   render.FilterRegion = { 0.0, 0.0, 100.0, 100.0 };
   render.ToScene = agg::trans_affine(1.0, 0.0, 0.0, 1.0, 5.0, -3.0);
   render.PrimitiveUnits = VUNIT::USERSPACE;
   render.AspectRatio = VFA::NONE;
   render.BoundWidth = 100.0;
   render.BoundHeight = 100.0;
   render.ClientBounds = { 0.0, 0.0, 100.0, 100.0 };
   render.ViewportWidth = 640.0;
   render.ViewportHeight = 480.0;
   render.ContainerWidth = 640.0;
   render.ContainerHeight = 480.0;

   std::array<filter_input, 1> inputs = {{
      { .Source = VSF::REFERENCE, .Role = filter_input_role::INPUT, .Slot = 0, .Producer = nullptr, .Contract = {} }
   }};
   std::array<filter_cache_key, 1> upstream = {{ filter_cache_key::nonce(99) }};

   filter_step step = {};
   step.Effect = &effect;
   step.Inputs = inputs;
   step.Format = filter_surface_format::RGBA8;
   step.StepClip = render.VectorClip;
   step.Subregion = { 0.0, 0.0, 100.0, 100.0 };
   step.Operation.NumericClipValue = std::bit_cast<float>(0x7fc00001U);

   const auto base = compute_step_cache_key(render, step, VCS::SRGB, upstream);
   CHECK(base.valid(), "Base step key must be valid");
   CHECK(base IS compute_step_cache_key(render, step, VCS::SRGB, upstream), "Step key must be deterministic");

   // Equivalent NaN payload in NumericClipValue and -0.0 in Subregion must produce the same key
   {
      auto step_equiv = step;
      step_equiv.Subregion.left = -0.0;
      step_equiv.Operation.NumericClipValue = std::bit_cast<float>(0xffc0abcdU);
      CHECK(compute_step_cache_key(render, step_equiv, VCS::SRGB, upstream) IS base,
         "Canonicalised -0.0 and NaN in step must match base key");
   }

   auto check_diff = [&](const filter_cache_key &Modified, const char *Label) -> bool {
      if ((Modified IS base) or (Modified.Lo IS base.Lo) or (Modified.Hi IS base.Hi)) {
         Log.error("Key did not avalanche across both lanes for %s", Label);
         return false;
      }
      return true;
   };

   // EditRevision sensitivity (including effect_modified() increment)
   {
      effect_modified(&effect);
      CHECK(effect.EditRevision IS 8, "effect_modified() must increment EditRevision unconditionally");
      if (not check_diff(compute_step_cache_key(render, step, VCS::SRGB, upstream), "EditRevision")) return false;
      effect.EditRevision = 7;
   }

   // Subregion single-bit sensitivity
   {
      auto step_mod = step;
      step_mod.Subregion.right = std::nextafter(step_mod.Subregion.right, 200.0);
      if (not check_diff(compute_step_cache_key(render, step_mod, VCS::SRGB, upstream), "Subregion")) return false;
   }

   // Step geometry and resampling choices independently identify native results.
   {
      auto step_mod = step;
      step_mod.StepClip.right += 1;
      if (not check_diff(compute_step_cache_key(render, step_mod, VCS::SRGB, upstream), "StepClip")) return false;
      step_mod = step;
      step_mod.Scale = 0.5;
      if (not check_diff(compute_step_cache_key(render, step_mod, VCS::SRGB, upstream), "Scale")) return false;
      step_mod = step;
      step_mod.ScaleFilter = VSM::NEIGHBOUR;
      if (not check_diff(compute_step_cache_key(render, step_mod, VCS::SRGB, upstream), "ScaleFilter")) return false;
   }

   // ToScene single-bit sensitivity
   {
      auto render_mod = render;
      render_mod.ToScene.tx = std::nextafter(render_mod.ToScene.tx, 10.0);
      if (not check_diff(compute_step_cache_key(render_mod, step, VCS::SRGB, upstream), "ToScene")) return false;
   }

   // ColourSpace sensitivity
   {
      if (not check_diff(compute_step_cache_key(render, step, VCS::LINEAR_RGB, upstream), "ColourSpace")) return false;
   }

   // Upstream key sensitivity
   {
      auto upstream_mod = upstream;
      upstream_mod[0].Lo ^= 1ULL;
      if (not check_diff(compute_step_cache_key(render, step, VCS::SRGB, upstream_mod), "UpstreamKey")) return false;
   }

   return true;
}

// The clock is sampled for each draw.  Advancing it must leave the keys of static steps unchanged.

bool test_scene_time(kt::Log &Log)
{
   auto test_class = lookup_tests::register_test_class();
   CHECK(test_class.ok(), "Register the clock probe");
   lookup_tests::lookup_scene scene;
   CHECK(scene.ready() and std::isnan(scene.Scene->Time), "A new scene has no clock");
   auto flood = objFloodFX::create::local(scene.owner());
   auto probe = lookup_tests::extLookupTestFX::create::local(scene.owner());
   auto composite = objCompositeFX::create::local(scene.owner(), kt::FieldValue("MixType", int(VSF::GRAPHIC)));
   CHECK(flood and probe and composite and (composite->setMix(flood) IS ERR::Okay),
      "Combine a static step with the clock probe");

   double sampled = 0;
   probe->DrawRoutine = [&](lookup_tests::extLookupTestFX *Self) {
      sampled = Self->Filter->Render->Time;
      return ERR::Okay;
   };
   CHECK((scene.draw() IS ERR::Okay) and std::isnan(sampled), "An unset clock reaches the effect as NaN");
   scene.Scene->Time = 1.25;
   CHECK((scene.draw() IS ERR::Okay) and (sampled IS 1.25), "Sample the clock during scene rendering");
   CHECK(((extFilterEffect *)flood)->TestDrawCount IS 1, "A clock change must reuse static results");

   scene.Scene->Time = 3.5;
   CHECK((scene.Filter->renderTo(scene.Bitmap.get(), nullptr) IS ERR::Okay) and (sampled IS 3.5),
      "RenderTo samples the owning scene");
   scene.Scene->Time = 0.5;
   std::array<float, 4> pixel;
   CHECK((scene.Filter->evaluate(1, 1, nullptr, pixel) IS ERR::Okay) and (sampled IS 0.5),
      "Evaluate follows a backwards seek");
   return true;
}

bool test_normal_output_key(kt::Log &Log)
{
   const auto saved = gfx::NormalConvention(NMC::Y_DOWN);
   auto restore = kt::Defer([&]() { gfx::NormalConvention(saved); });

   filter_render_context render = {};
   filter_step step = {};
   step.Operation.NormalMap = true;
   step.Operation.NormalOutput = NMC::Y_DOWN;
   const auto down = compute_step_cache_key(render, step, VCS::SRGB, {});
   gfx::NormalConvention(NMC::Y_UP);
   CHECK(compute_step_cache_key(render, step, VCS::SRGB, {}) IS down, "A planned draw keeps its convention");

   step.Operation.NormalOutput = gfx::NormalConvention(NMC::NIL);
   CHECK(compute_step_cache_key(render, step, VCS::SRGB, {}) != down, "Opposite green polarities must not share a key");
   return true;
}

bool test_lru_cache_operations(kt::Log &Log)
{
   filter_step_cache cache;
   const TClipRectangle<int> clip = { 0, 0, 16, 16 };
   const auto k_a = filter_cache_key::nonce(101);
   const auto k_b = filter_cache_key::nonce(102);
   const auto k_c = filter_cache_key::nonce(103);
   const auto k_big = filter_cache_key::nonce(104);

   filter_surface_view view = { .Width = 16, .Height = 16, .Stride = 64, .Format = filter_surface_format::RGBA8 };

   // Oversized surface (> MAX_CACHED_STEP_BYTES) must be rejected without taking ownership
   {
      auto *oversized = new filter_surface;
      oversized->Bytes = MAX_CACHED_STEP_BYTES + 1;
      CHECK(cache.insert(k_big, 1, clip, oversized, view) IS nullptr,
         "Surfaces exceeding MAX_CACHED_STEP_BYTES must be rejected");
      CHECK(cache.empty() and (cache.bytes() IS 0), "Rejected insert must leave cache empty");
      delete oversized;
   }

   // Insert A (1000), B (1000), C (1000). Order MRU -> LRU: C, B, A.
   auto *e_a = cache.insert(k_a, 10, clip, make_test_surface(1000), view, 0);
   auto *e_b = cache.insert(k_b, 20, clip, make_test_surface(1000), view, 0);
   auto *e_c = cache.insert(k_c, 10, clip, make_test_surface(1000), view, 0);
   CHECK(e_a and e_b and e_c, "Valid inserts must succeed");
   CHECK((cache.size() IS 3) and (cache.bytes() IS 3000), "Cache size and byte totals must match");

   // Exact metadata verification on lookup (mismatched UID, format, or clip must miss)
   CHECK(cache.find(k_a, 99, filter_surface_format::RGBA8, clip) IS nullptr, "Mismatched EffectUID must miss");
   CHECK(cache.find(k_a, 10, filter_surface_format::SCALAR_F32, clip) IS nullptr, "Mismatched Format must miss");
   CHECK(cache.find(k_a, 10, filter_surface_format::RGBA8, { 1, 0, 16, 16 }) IS nullptr, "Mismatched VectorClip must miss");

   // Hit on A promotes A to MRU (order: A, C, B) and increments PinCount
   auto *hit_a = cache.find(k_a, 10, filter_surface_format::RGBA8, clip);
   CHECK((hit_a IS e_a) and (hit_a->PinCount IS 1), "Hit must return entry and increment PinCount");
   cache.unpin(hit_a);
   CHECK(hit_a->PinCount IS 0, "Unpin must decrement PinCount");

   // Trim to 2000 bytes must evict B (oldest), keeping A and C
   const size_t trimmed = cache.trim_to(2000);
   CHECK((trimmed IS 1000) and (cache.size() IS 2) and (cache.bytes() IS 2000), "trim_to must evict LRU entry B");
   CHECK(cache.find(k_b, 20, filter_surface_format::RGBA8, clip) IS nullptr, "Evicted entry B must miss");

   // Pin C (currently LRU) and verify trim_to(0) skips pinned C and evicts unpinned A
   auto *hit_c = cache.find(k_c, 10, filter_surface_format::RGBA8, clip);
   CHECK(hit_c IS e_c, "Entry C must still be resident");
   // Re-promote A so C becomes LRU again (order: A, C)
   auto *hit_a2 = cache.find(k_a, 10, filter_surface_format::RGBA8, clip);
   cache.unpin(hit_a2);

   const size_t trimmed_pinned = cache.trim_to(0);
   CHECK((trimmed_pinned IS 1000) and (cache.size() IS 1) and (cache.bytes() IS 1000),
      "trim_to(0) must preserve pinned entry C and evict unpinned A");
   CHECK(cache.find(k_a, 10, filter_surface_format::RGBA8, clip) IS nullptr, "Unpinned entry A must be evicted");

   // evict_to_free_list skips pinned C, then recycles C once unpinned
   filter_surface *free_list = nullptr;
   CHECK(cache.evict_to_free_list(1000, free_list) IS 0, "Pinned entry must not be evicted to free list");
   CHECK(free_list IS nullptr, "Free list must remain empty when only pinned entries exist");

   cache.unpin(hit_c);
   CHECK(cache.evict_to_free_list(500, free_list) IS 1000, "Unpinned entry C must move to free list");
   CHECK(cache.empty() and (free_list != nullptr) and (free_list->Bytes IS 1000),
      "Moved surface must be present on free list");
   delete_free_list(free_list);

   // evict_superseded() distinguishes private map terminals that share the filter's UID
   const auto k_d = filter_cache_key::nonce(105);
   auto *m_bump = cache.insert(k_a, 70, clip, make_test_surface(400), view, 0, nullptr, VFM::BUMP);
   auto *m_norm = cache.insert(k_b, 70, clip, make_test_surface(400), view, 0, nullptr, VFM::NORMAL);
   CHECK(m_bump and m_norm, "Insert terminal map entries");
   CHECK(cache.evict_superseded(k_c, 70, filter_surface_format::RGBA8, clip, free_list, VFM::AO) IS 0,
      "A new terminal map mode must not evict other map modes");
   CHECK(cache.evict_superseded(k_d, 70, filter_surface_format::RGBA8, clip, free_list, VFM::NORMAL) IS 400,
      "An updated terminal map must recycle only the superseded entry of the same mode");
   delete_free_list(free_list);
   CHECK(cache.find(k_a, 70, filter_surface_format::RGBA8, clip) IS m_bump,
      "Unrelated map modes must remain resident");
   cache.unpin(m_bump);
   cache.clear();

   // evict_effect() evicts only unpinned entries matching EffectUID
   auto *e1 = cache.insert(k_a, 50, clip, make_test_surface(512), view, 0);
   auto *e2 = cache.insert(k_b, 50, clip, make_test_surface(768), view, 1); // Pinned
   auto *e3 = cache.insert(k_c, 60, clip, make_test_surface(256), view, 0);
   CHECK(e1 and e2 and e3, "Re-inserts for evict_effect test must succeed");

   size_t deleted_bytes = 0;
   const size_t evicted_uid = cache.evict_effect(50, nullptr, &deleted_bytes);
   CHECK((evicted_uid IS 512) and (deleted_bytes IS 512), "evict_effect must evict unpinned UID 50 only");
   CHECK((cache.size() IS 2) and (cache.bytes() IS 1024), "Pinned UID 50 and other UID 60 must remain");

   // clear() unconditionally frees all entries including pinned ones
   const size_t cleared = cache.clear();
   CHECK((cleared IS 1024) and cache.empty() and (cache.bytes() IS 0), "clear() must free all remaining bytes");

   return true;
}

// Fill the cache with descriptors only.  Even an expensive single-use result must yield to a cheap generator,
// a shared input or the final output.

bool test_cache_retention(kt::Log &Log)
{
   filter_step_cache cache;
   constexpr size_t bytes = MAX_RETAINED_FILTER_BYTES / 4;
   const TClipRectangle<int> clip = { 0, 0, 2048, 2048 };
   filter_step source = {};
   const filter_input input = { .Source = VSF::REFERENCE, .Producer = &source };
   auto insert = [&](int ID, uint16_t Consumers, bool Root = false, bool Final = false) {
      filter_step step = {};
      if (not Root) step.Inputs = std::span(&input, 1);
      step.CacheConsumers = Consumers;
      step.ElapsedUS = ((Consumers IS 1) and (not Root)) ? 35000 : 100;
      auto surface = std::make_unique<filter_surface>();
      surface->Bytes = bytes;
      auto entry = cache.insert(filter_cache_key::nonce(ID), ID, clip, surface.get(), {}, 0, nullptr,
         VFM::FINAL, &step, Final);
      if (entry) surface.release();
      return entry;
   };

   auto final = insert(1, 0, false, true);
   auto root = insert(2, 1, true);
   auto shared = insert(3, 2);
   auto transient = insert(4, 1);
   CHECK(final and final->Final and root and root->Root and shared and (shared->ConsumerCount IS 2) and transient,
      "Record the planned roles of all four results");
   CHECK(cache.bytes() IS MAX_RETAINED_FILTER_BYTES, "Admit the last result that fits exactly");

   for (int id = 5; id < 517; ++id) {
      CHECK(not insert(id, 1), "Refuse transient %d without transferring ownership", id);
   }
   CHECK((cache.evictions() IS 0) and (cache.size() IS 4), "Rejected results must not churn the cache");
   CHECK((cache.trim_to(3 * bytes) IS bytes) and (not cache.evict_effect(4)), "Reclaim the transient first");
   CHECK((cache.trim_to(bytes) IS 2 * bytes) and (cache.evict_effect(1) IS bytes), "Retain the final result last");
   return true;
}

// A long chain between a fork and a join needs only a few live surfaces.  An edit at the join must reuse both
// branches even when the full set of intermediates would exceed the retained storage limit.

bool test_deep_cache_chain(kt::Log &Log)
{
   constexpr int size = 512;
   constexpr size_t bytes = size * size * 4;
   lookup_tests::lookup_scene scene(nullptr, size);
   objBitmap::create target({ fl::Width(size), fl::Height(size), fl::BitsPerPixel(32), fl::Flags(BMF::ALPHA_CHANNEL) });
   CHECK(scene.ready() and target.ok(), "Create cache pressure fixture");
   const auto filter = scene.Filter;
   CHECK(filter->setHeight(Unit(size)) IS ERR::Okay, "Use full-sized intermediates");
   auto root = objFloodFX::create::local(scene.owner());
   auto shared = objTransformFX::create::local(scene.owner());
   CHECK(root and shared and (root->setColour({ 1, 0, 0 }) IS ERR::Okay), "Create a shared red input");
   for (size_t i = 0; i < 2 * MAX_RETAINED_FILTER_BYTES / bytes; ++i) {
      CHECK(objTransformFX::create::local(scene.owner()), "Create chain step %zu", i);
   }
   auto final = objCompositeFX::create::local(scene.owner(), kt::FieldValue("MixType", int(VSF::GRAPHIC)));
   CHECK(final and (final->setMix(shared) IS ERR::Okay), "Combine the chain with its original input");
   CHECK(filter->renderTo(target.get(), nullptr) IS ERR::Okay, "Render the chain");
   const auto cache = filter->StepCache.get();
   CHECK(cache and (cache->bytes() IS MAX_RETAINED_FILTER_BYTES) and (cache->evictions() IS 0),
      "Fill the budget without evicting results on the cold draw");
   CHECK((filter->renderTo(target.get(), nullptr) IS ERR::Okay) and (cache->TestLastHits IS 1) and
      (cache->TestLastMisses IS 0), "A warm draw should hit the final result");

   CHECK((final->setOperator(OP::OUT) IS ERR::Okay) and (filter->renderTo(target.get(), nullptr) IS ERR::Okay),
      "Edit only the final composite");
   CHECK((cache->TestLastHits IS 2) and (cache->TestLastMisses IS 1) and (cache->evictions() IS 1),
      "Reuse both inputs and evict only the superseded composite");
   CHECK((shared->setXOffset(1) IS ERR::Okay) and (filter->renderTo(target.get(), nullptr) IS ERR::Okay),
      "Rebuild the chain after a change to the shared input");
   CHECK(((extFilterEffect *)root)->TestDrawCount IS 1, "The generator must survive both edits");
   return true;
}

bool test_surface_view_hashing(kt::Log &Log)
{
   // 1. RGBA8: tightly packed vs padded stride + garbage outside Valid rectangle
   constexpr int width = 10, height = 6;
   constexpr int tight_stride = width * 4;
   constexpr int padded_stride = width * 4 + 28; // Arbitrary row padding

   std::vector<uint8_t> tight_buf(size_t(tight_stride) * height, 0xaa);
   std::vector<uint8_t> padded_buf(size_t(padded_stride) * height, 0x55);

   const TClipRectangle<int> valid = { 2, 1, 8, 5 }; // 6x4 sub-rectangle

   for (int y = valid.top; y < valid.bottom; ++y) {
      for (int x = valid.left; x < valid.right; ++x) {
         const uint8_t pixel[4] = {
            uint8_t((x * 17 + y * 31) & 0xff),
            uint8_t((x * 53 + y * 7) & 0xff),
            uint8_t((x * 11 + y * 61) & 0xff),
            uint8_t(200 + ((x + y) & 0x3f))
         };
         std::memcpy(tight_buf.data() + size_t(y) * tight_stride + size_t(x) * 4, pixel, 4);
         std::memcpy(padded_buf.data() + size_t(y) * padded_stride + size_t(x) * 4, pixel, 4);
      }
   }

   filter_surface_view tight_view = {
      .Data = tight_buf.data(), .Width = width, .Height = height, .Stride = tight_stride,
      .OriginX = 4, .OriginY = 8, .Encoding = CS::SRGB, .Alpha = filter_alpha::STRAIGHT,
      .Valid = valid, .Format = filter_surface_format::RGBA8
   };
   filter_surface_view padded_view = {
      .Data = padded_buf.data(), .Width = width, .Height = height, .Stride = padded_stride,
      .OriginX = 4, .OriginY = 8, .Encoding = CS::SRGB, .Alpha = filter_alpha::STRAIGHT,
      .Valid = valid, .Format = filter_surface_format::RGBA8
   };

   const auto h_tight = hash_filter_surface_view(tight_view);
   const auto h_padded = hash_filter_surface_view(padded_view);
   CHECK(h_tight.valid() and (h_tight IS h_padded),
      "Tightly packed and padded RGBA8 views with identical Valid pixels must hash identically");
   auto scaled_view = tight_view;
   scaled_view.Scale = 0.5;
   CHECK(hash_filter_surface_view(scaled_view) != h_tight, "Identical pixels on different grids must hash differently");

   // Modifying a pixel outside Valid must not change the hash
   tight_buf[0] ^= 0xff;
   CHECK(hash_filter_surface_view(tight_view) IS h_tight, "Pixels outside Valid must not affect hash");

   // Flipping a single bit inside Valid must change both 64-bit lanes
   tight_buf[size_t(valid.top) * tight_stride + size_t(valid.left) * 4] ^= 0x01;
   const auto h_flipped = hash_filter_surface_view(tight_view);
   CHECK((h_flipped.Lo != h_tight.Lo) and (h_flipped.Hi != h_tight.Hi),
      "Single-bit change inside Valid must avalanche across both lanes");

   // 2. SCALAR_F32: padded stride, -0.0f vs +0.0f, and NaN payload canonicalisation
   constexpr int f_tight_stride = width * int(sizeof(float));
   constexpr int f_padded_stride = width * int(sizeof(float)) + 16;
   std::vector<uint8_t> f_tight_buf(size_t(f_tight_stride) * height, 0xcd);
   std::vector<uint8_t> f_padded_buf(size_t(f_padded_stride) * height, 0x33);

   for (int y = valid.top; y < valid.bottom; ++y) {
      auto *row_t = (float *)(f_tight_buf.data() + size_t(y) * f_tight_stride);
      auto *row_p = (float *)(f_padded_buf.data() + size_t(y) * f_padded_stride);
      for (int x = valid.left; x < valid.right; ++x) {
         if ((x IS valid.left) and (y IS valid.top)) {
            row_t[x] = 0.0f;
            row_p[x] = -0.0f;
         }
         else if ((x IS valid.left + 1) and (y IS valid.top)) {
            row_t[x] = std::bit_cast<float>(0x7fc00001U);
            row_p[x] = std::bit_cast<float>(0xffc09876U);
         }
         else {
            const float v = float(x) * 0.25f - float(y) * 0.5f;
            row_t[x] = v;
            row_p[x] = v;
         }
      }
   }

   filter_surface_view f_tight_view = {
      .Data = f_tight_buf.data(), .Width = width, .Height = height, .Stride = f_tight_stride,
      .Valid = valid, .Format = filter_surface_format::SCALAR_F32
   };
   filter_surface_view f_padded_view = {
      .Data = f_padded_buf.data(), .Width = width, .Height = height, .Stride = f_padded_stride,
      .Valid = valid, .Format = filter_surface_format::SCALAR_F32
   };

   const auto hf_tight = hash_filter_surface_view(f_tight_view);
   const auto hf_padded = hash_filter_surface_view(f_padded_view);
   CHECK(hf_tight.valid() and (hf_tight IS hf_padded),
      "SCALAR_F32 views must ignore row padding and canonicalise -0.0f and NaN");

   // Modifying a valid float changes the hash
   ((float *)(f_tight_buf.data() + size_t(valid.bottom - 1) * f_tight_stride))[valid.right - 1] += 0.001f;
   CHECK(hash_filter_surface_view(f_tight_view) != hf_tight, "Changing a valid SCALAR_F32 sample must change hash");

   // 3. Empty / null view hashes safely
   filter_surface_view empty_view = { .Data = nullptr, .Width = 0, .Height = 0, .Valid = { 0, 0, 0, 0 } };
   CHECK(hash_filter_surface_view(empty_view).valid(), "Empty view must hash deterministically without crashing");

   return true;
}

RGB8 read_pixel(objBitmap *Bitmap, int X, int Y)
{
   RGB8 pixel;
   Bitmap->ReadUCRPixel(Bitmap, X, Y, &pixel);
   return pixel;
}

bool same_pixel(RGB8 A, RGB8 B)
{
   return (A.Red IS B.Red) and (A.Green IS B.Green) and (A.Blue IS B.Blue) and (A.Alpha IS B.Alpha);
}

//********************************************************************************************************************

bool test_colour_values_span(kt::Log &Log)
{
   lookup_tests::lookup_scene scene;
   CHECK(scene.ready(), "Create colour matrix fixture");
   auto source = objFloodFX::create::local(scene.owner());
   auto colour = objColourFX::create::local(scene.owner(), kt::FieldValue("Mode", int(CM::MATRIX)));
   CHECK(source and colour, "Create colour matrix graph");
   CHECK(source->setColour({ 1, 0, 0 }) IS ERR::Okay, "Use opaque red");
   auto render = [&] { return scene.Filter->renderTo(scene.Bitmap.get(), nullptr); };
   CHECK((render() IS ERR::Okay) and (read_pixel(scene.Bitmap.get(), 4, 4).Red IS 255), "Cache the identity matrix");

   std::span<double> values;
   CHECK((colour->getValues(values) IS ERR::Okay) and (values.size() IS 20), "Read the matrix span");
   values[0] = 0.5;
   CHECK(colour->setValues(values) IS ERR::Okay, "Write the edited span back");
   CHECK((render() IS ERR::Okay) and (read_pixel(scene.Bitmap.get(), 4, 4).Red IS 128),
      "An in-place edit must rebuild the matrix and invalidate the cached result");

   const auto draws = ((extFilterEffect *)colour)->TestDrawCount;
   CHECK((colour->setValues(values) IS ERR::Okay) and (render() IS ERR::Okay), "Resubmit the same span");
   CHECK(((extFilterEffect *)colour)->TestDrawCount IS draws, "An unchanged span must keep the cached result");
   values[0] = std::numeric_limits<double>::max();
   CHECK(colour->setValues(values) IS ERR::OutOfRange, "Reject an overflowing matrix edited in place");
   CHECK(values[0] IS 0.5, "A rejected edit must restore the compiled values");
   return true;
}

//********************************************************************************************************************
// Select a non-contiguous branch.  Its input must survive pruning, and the authored graph and its cache must
// remain intact across map requests, including a failed selection.

bool test_surface_map_plan(kt::Log &Log)
{
   lookup_tests::lookup_scene scene;
   CHECK(scene.ready(), "Create surface map fixture");
   auto filter = scene.Filter;
   auto source = objFloodFX::create::local(scene.owner());
   auto unused = objFloodFX::create::local(scene.owner());
   auto paint = objTransformFX::create::local(scene.owner());
   auto post = objTransformFX::create::local(scene.owner());
   CHECK(source and unused and paint and post, "Create two branches and a post effect");
   CHECK(source->setColour({ 1, 0, 0 }) IS ERR::Okay, "Use opaque red for the albedo");
   CHECK(paint->setInput(source) IS ERR::Okay, "Bypass the second branch");
   CHECK(post->setXOffset(8) IS ERR::Okay, "Leave the left half transparent in FINAL");
   CHECK(filter->bindMap(VFM::DIFFUSE, paint, MCH::RED) IS ERR::Okay, "Bind intermediate albedo");
   CHECK(filter->bindMap(VFM::BUMP, source, MCH::ALPHA) IS ERR::Okay, "Bind height");
   CHECK(filter->renderTo(scene.Bitmap.get(), nullptr) IS ERR::Okay, "Draw FINAL");
   CHECK((scene.alpha(4, 4) IS 0) and (scene.alpha(12, 4) IS 255), "FINAL must include the offset");
   const auto revision = filter->GraphRevision.load();
   const auto bytes = filter->StepCache->bytes();
   CHECK(bytes > 0, "The cold draw must cache results");

   CHECK(filter->setOutputMode(VFM::DIFFUSE) IS ERR::Okay, "Select diffuse");
   CHECK(filter->setOutputMode(VFM::DIFFUSE | VFM::BUMP) IS ERR::NoSupport, "Reject combined selections");
   CHECK((filter->OutputMode IS VFM::DIFFUSE) and (filter->StepCache->bytes() IS bytes),
      "A failed selection preserves the previous mode and cache");
   filter_plan plan;
   CHECK(prepare_filter_plan(filter, plan) IS ERR::Okay, "Plan diffuse");
   CHECK((plan.Steps.size() IS 2) and (plan.Final->Effect IS (objFilterEffect *)paint) and
      (plan.Final->Inputs.front().Producer IS &plan.Steps.front()) and (plan.Steps.front().Consumers IS 1),
      "Keep only the selected branch and remap its inputs");

   const auto saved = gfx::NormalConvention(NMC::Y_DOWN);
   auto restore = kt::Defer([&]() { gfx::NormalConvention(saved); });
   constexpr std::pair<VFM, RGB8> samples[] = {
      { VFM::DIFFUSE, { 255,   0,   0 } },
      { VFM::BUMP,    { 255, 255, 255 } },
      { VFM::NORMAL,  { 128, 128, 255 } },
      { VFM::FINAL,   {   0,   0,   0, 0 } }
   };
   for (auto [mode, expected] : samples) {
      CHECK(filter->setOutputMode(mode) IS ERR::Okay, "Select map %u", unsigned(mode));
      CHECK(filter->renderTo(scene.Bitmap.get(), nullptr) IS ERR::Okay, "Render map %u", unsigned(mode));
      const auto pixel = read_pixel(scene.Bitmap.get(), 4, 4);
      CHECK(same_pixel(pixel, expected), "Map %u returned RGBA %d,%d,%d,%d", unsigned(mode),
         pixel.Red, pixel.Green, pixel.Blue, pixel.Alpha);
      CHECK(filter->GraphRevision IS revision, "Export must preserve graph revision");
      for (auto effect : filter->Effects) CHECK(effect->TestDrawCount IS 1, "Effect #%d redrew", effect->UID);
      CHECK(filter->StepCache->evictions() IS 0, "Switching map modes must not evict sibling map terminals");
   }

   FreeResource(paint);
   CHECK(available_filter_maps(filter) IS (VFM::BUMP | VFM::NORMAL), "Unlinking removes explicit references");
   return true;
}

//********************************************************************************************************************
// A repeating high-high-low-low profile has the same rising slope on both sides of the seam.  Clamping either
// edge would flatten that slope.  Compare with the corresponding interior pixels along both axes.

bool test_surface_map_normals(kt::Log &Log)
{
   constexpr int size = lookup_tests::SIZE;
   lookup_tests::lookup_scene scene;
   objBitmap::create source({ fl::Width(size), fl::Height(size), fl::BitsPerPixel(32),
      fl::Flags(BMF::ALPHA_CHANNEL) });
   CHECK(scene.ready() and source.ok(), "Create periodic height fixture");
   for (int y = 0; y < size; y++) {
      for (int x = 0; x < size; x++) {
         RGB8 pixel(0, 0, 0, uint8_t(32 + ((x % 4 < 2) ? 128 : 0) + ((y % 4 < 2) ? 64 : 0)));
         source->DrawUCRPixel(source.get(), x, y, &pixel);
      }
   }

   const auto saved = gfx::NormalConvention(NMC::Y_DOWN);
   auto restore = kt::Defer([&]() { gfx::NormalConvention(saved); });
   auto filter = scene.Filter;
   auto height = objTransformFX::create::local(scene.owner());
   CHECK(height and (height->setSourceType(VSF::GRAPHIC) IS ERR::Okay), "Read the periodic source");
   CHECK(filter->bindMap(VFM::BUMP, height, MCH::ALPHA) IS ERR::Okay, "Bind the heightfield");
   CHECK(filter->setNormalEdge(FEM::REPEAT) IS ERR::Okay, "Wrap both axes");
   auto target = scene.Bitmap.get();
   CHECK(filter->setOutputMode(VFM::BUMP) IS ERR::Okay, "Select bump");
   CHECK(filter->renderTo(target, source.get()) IS ERR::Okay, "Cache the bump map");
   CHECK(filter->setOutputMode(VFM::NORMAL) IS ERR::Okay, "Select derived normals");
   CHECK(filter->renderTo(target, source.get()) IS ERR::Okay, "Draw Y-down normals");
   const auto down = read_pixel(target, 0, 0);
   CHECK((down.Red < down.Green) and (down.Green < 120) and (down.Blue > 128), "Expected two rising slopes");
   for (int i = 0; i < size; i++) {
      const auto horizontal = read_pixel(target, 4, i);
      const auto vertical = read_pixel(target, i, 4);
      for (int edge : { 0, size - 1 }) {
         CHECK(same_pixel(read_pixel(target, edge, i), horizontal), "Horizontal seam at %d,%d", edge, i);
         CHECK(same_pixel(read_pixel(target, i, edge), vertical), "Vertical seam at %d,%d", i, edge);
      }
   }

   const auto entries = filter->StepCache->size();
   gfx::NormalConvention(NMC::Y_UP);
   CHECK(filter->renderTo(target, source.get()) IS ERR::Okay, "Draw Y-up normals");
   const auto up = read_pixel(target, 0, 0);
   CHECK((up.Red IS down.Red) and (up.Green IS 255 - down.Green) and (up.Blue IS down.Blue) and
      (up.Alpha IS 255) and (down.Alpha IS 255), "Only green must invert");
   CHECK((filter->StepCache->evictions() IS 1) and (filter->StepCache->size() IS entries),
      "Replace only the cached normal terminal");
   CHECK(filter->renderTo(target, source.get()) IS ERR::Okay, "Repeat Y-up normals");
   CHECK((filter->StepCache->evictions() IS 0) and same_pixel(read_pixel(target, 0, 0), up), "Reuse the Y-up terminal");
   CHECK(filter->Effects.front()->TestDrawCount IS 1, "Map and convention changes must reuse the height");
   return true;
}

//********************************************************************************************************************

bool test_grey16_render(kt::Log &Log)
{
   for (int k = 0; k <= 255; ++k) CHECK(quantise_grey16(k / 255.0f) IS k * 257, "Expand grey %d", k);
   const auto inf = std::numeric_limits<float>::infinity();
   for (float v : { inf, -inf, INVALID_FILTER_SAMPLE, -0.1f }) CHECK(quantise_grey16(v) IS 0, "Clamp invalid grey");
   CHECK((quantise_grey16(0.5f) IS 32768) and (quantise_grey16(1.1f) IS 65535), "Round and saturate grey");

   constexpr int size = lookup_tests::SIZE;
   lookup_tests::lookup_scene scene;
   objBitmap::create grey({ fl::Width(size), fl::Height(size), fl::BitsPerPixel(16), fl::Flags(BMF::GREYSCALE) });
   CHECK(scene.ready() and grey.ok(), "Create greyscale fixture");
   auto filter = scene.Filter;
   auto position = objMathFX::create::local(scene.owner(), kt::FieldValue("Operator", int(MTH::POSITION)),
      kt::FieldValue("OutputMode", int(FOM::VECTOR)));
   CHECK(position and (filter->renderTo(grey.get(), nullptr) IS ERR::NoSupport), "Reject vector fields");
   auto x = objMathFX::create::local(scene.owner(), kt::FieldValue("Operator", int(MTH::VEC_X)));
   auto scale = objMathFX::create::local(scene.owner(), kt::FieldValue("Operator", int(MTH::MULTIPLY)));
   auto height = objMathFX::create::local(scene.owner());
   CHECK(x and scale and height, "Create scalar ramp");
   CHECK((scale->setValueB(std::array { 0.002 }) IS ERR::Okay) and
      (height->setValueB(std::array { 0.5 }) IS ERR::Okay), "Set ramp to 0.5 .. 0.502");
   auto row = (uint16_t *)grey->Data;
   for (double density : { 1.0, 2.0 }) {
      for (auto effect : filter->Effects) {
         CHECK(effect->setResolutionScale(density) IS ERR::Okay, "Set ramp resolution");
      }
      CHECK(filter->renderTo(grey.get(), nullptr) IS ERR::Okay, "Render a scalar FINAL");
      for (int i = 0; i < size; ++i) {
         const int expected = quantise_grey16(0.5f + 0.002f * (i + 0.5f) / size);
         CHECK(std::abs(int(row[i]) - expected) <= 1, "Ramp at %d expected %d got %d", i, expected, row[i]);
      }
   }

   for (auto effect : filter->Effects) CHECK(effect->setResolutionScale(1.0) IS ERR::Okay, "Reset density");
   auto colour = objFloodFX::create::local(scene.owner());
   CHECK(colour and (filter->renderTo(grey.get(), nullptr) IS ERR::NoSupport), "Reject colour FINAL");
   CHECK(filter->bindMap(VFM::DIFFUSE, colour, MCH::RED) IS ERR::Okay, "Bind diffuse");
   for (auto mode : { VFM::BUMP, VFM::AO, VFM::ROUGHNESS, VFM::METALLIC, VFM::REFLECTIVITY }) {
      CHECK(filter->bindMap(mode, height, MCH::RED) IS ERR::Okay, "Bind scalar map");
   }
   const auto count = ((extFilterEffect *)height)->TestDrawCount;
   CHECK(filter->renderTo(scene.Bitmap.get(), nullptr) IS ERR::Okay, "Render FINAL colour without its scalar maps");
   CHECK(((extFilterEffect *)height)->TestDrawCount IS count, "FINAL skips the unused height field");
   for (auto mode : { VFM::BUMP, VFM::AO, VFM::ROUGHNESS, VFM::METALLIC, VFM::REFLECTIVITY }) {
      CHECK(filter->setOutputMode(mode) IS ERR::Okay, "Select scalar map");
      const auto entries = filter->StepCache->size();
      CHECK(filter->renderTo(grey.get(), nullptr) IS ERR::Okay, "Reuse the scalar producer");
      CHECK((row[0] > 32767) and (row[size - 1] > row[0]), "Preserve shallow slopes");
      CHECK(filter->StepCache->size() IS entries, "Native scalar export needs no extra terminal");
      CHECK(filter->renderTo(scene.Bitmap.get(), nullptr) IS ERR::Okay, "Cache an 8-bit terminal");
      CHECK(filter->StepCache->size() IS entries + 1, "Keep the 8-bit terminal alongside the native scalar");
      CHECK(((extFilterEffect *)height)->TestDrawCount IS count + 1, "Compute the height once, on demand");
   }
   for (auto mode : { VFM::NORMAL, VFM::DIFFUSE }) {
      CHECK(filter->setOutputMode(mode) IS ERR::Okay, "Select a colour map");
      CHECK(filter->renderTo(grey.get(), nullptr) IS ERR::NoSupport, "Reject a colour map");
   }
   CHECK(filter->setOutputMode(VFM::BUMP) IS ERR::Okay, "Restore bump");
   CHECK(filter->setWidth(Unit(8)) IS ERR::Okay, "Shrink the filter region");
   CHECK(grey->setClipRegion(2, 0, 12, size) IS ERR::Okay, "Clip the target");
   std::fill_n(row, size, 1234);
   CHECK(filter->renderTo(grey.get(), nullptr) IS ERR::Okay, "Render the clipped target");
   CHECK((row[1] IS 1234) and (row[2] > 32767) and (row[8] IS 0) and (row[12] IS 1234),
      "Clear missing samples only inside the clip");
   return true;
}

//********************************************************************************************************************

bool test_grey16_occlusion(kt::Log &Log)
{
   constexpr int size = lookup_tests::SIZE;
   lookup_tests::lookup_scene scene;
   objBitmap::create grey({ fl::Width(size), fl::Height(size), fl::BitsPerPixel(16), fl::Flags(BMF::GREYSCALE) });
   CHECK(scene.ready() and grey.ok(), "Create occlusion fixture");
   auto filter = scene.Filter;
   auto bump = objTurbulenceFX::create::local(scene.owner());
   auto colour = objFloodFX::create::local(scene.owner());
   auto light = objLightingFX::create::local(scene.owner());
   CHECK(bump and colour and light, "Create lighting graph");
   CHECK((bump->setFX(0.13) IS ERR::Okay) and (bump->setFY(0.17) IS ERR::Okay) and
      (bump->setOutputMode(FOM::HEIGHT) IS ERR::Okay), "Create numerical relief");
   CHECK((light->setType(LT::COMBINED) IS ERR::Okay) and (light->setScale(12) IS ERR::Okay) and
      (light->setInput(bump) IS ERR::Okay) and (light->setMix(colour) IS ERR::Okay) and
      (light->setAmbient({ 1, 1, 1, 1 }) IS ERR::Okay), "Set height and indirect illumination");
   CHECK((light->setCavity(0.6) IS ERR::Okay) and (light->setFeatures(LFX::CAVITY) IS ERR::Okay),
      "Enable cavity shading");
   CHECK(scene.draw() IS ERR::Okay, "Cache FINAL in a scene");
   CHECK(filter->setOutputMode(VFM::BUMP) IS ERR::Okay, "Select a native scene map");
   CHECK(scene.Scene->setBitmap(grey.get()) IS ERR::Okay, "Use a greyscale scene target");
   const auto bytes = filter->StepCache->bytes();
   CHECK(scene.Scene->draw() IS ERR::Okay, "Compose the cached height");
   CHECK((filter->StepCache->bytes() IS bytes) and (((extFilterEffect *)bump)->TestDrawCount IS 1),
      "A scene export must reuse the original height");
   CHECK((not filter->LastOutput) and (not filter->ComposingCacheEntry) and (not filter->Composing),
      "Composition should release its cache pin without retaining a copy");
   CHECK(scene.Scene->setBitmap(scene.Bitmap.get()) IS ERR::Okay, "Restore the scene target");
   CHECK(filter->setOutputMode(VFM::AO) IS ERR::Okay, "Select derived AO");
   filter->SurfaceBytes -= filter->StepCache->clear();
   const auto before = ((extFilterEffect *)bump)->TestDrawCount;
   const auto reset = kt::Defer([] { glLightingTileWidth = glLightingTileHeight = 0; });
   for (bool tiled : { false, true }) {
      if (tiled) {
         glLightingTileWidth = glLightingTileHeight = 8;
         CHECK((light->setFeatures(LFX::NIL) IS ERR::Okay) and (light->setAORadius(3) IS ERR::Okay) and
            (light->setAOStrength(0.5) IS ERR::Okay), "Use heightfield AO");
      }
      CHECK(filter->renderTo(scene.Bitmap.get(), nullptr) IS ERR::Okay, "Render 8-bit AO");
      CHECK(filter->renderTo(grey.get(), nullptr) IS ERR::Okay, "Render 16-bit AO");
      CHECK(filter->StepCache->size() IS 3, "Retain the height and both occlusion terminal formats");
      CHECK(((extFilterEffect *)bump)->TestDrawCount IS before + 1, "Lighting changes must reuse the height");
      bool precise = false;
      for (int y = 0; y < size; ++y) {
         auto row = (uint16_t *)(grey->Data + y * grey->LineWidth);
         for (int x = 0; x < size; ++x) {
            const auto pixel = read_pixel(scene.Bitmap.get(), x, y);
            CHECK(std::abs(int(row[x]) - pixel.Red * 257) <= 129, "AO mismatch at %d,%d", x, y);
            if (row[x] % 257) precise = true;
         }
      }
      CHECK(precise, "AO must contain sub-byte detail");
   }
   return true;
}

} // namespace

void filter_cache_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterCacheTests");
   for (auto test : { test_hasher_canonicalisation, test_step_key_sensitivity, test_scene_time, test_normal_output_key,
         test_lru_cache_operations, test_cache_retention, test_deep_cache_chain, test_surface_view_hashing,
         test_colour_values_span, test_surface_map_plan, test_surface_map_normals, test_grey16_render,
         test_grey16_occlusion }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
