// Pipeline-level DAG step cache implementation.

#include "filter_cache.h"

#include <algorithm>
#include <new>

//********************************************************************************************************************

filter_cache_key filter_cache_key::nonce(uint64_t Value) noexcept
{
   filter_cache_hasher hasher;
   hasher.mix_u64(0x6e6f6e63655f6b65ULL); // Domain separator for non-cacheable step nonces
   hasher.mix_u64(Value);
   return hasher.finish();
}

//********************************************************************************************************************

void filter_cache_hasher::mix_bytes(const void *Data, size_t Bytes) noexcept
{
   mix_u64(uint64_t(Bytes));
   if ((not Data) or (not Bytes)) return;

   const auto *ptr = (const uint8_t *)Data;
   uint64_t acc0 = Lo ^ 0xa0761d6478bd642fULL;
   uint64_t acc1 = Hi ^ 0xe7037ed1a0b428dbULL;

   size_t offset = 0;
   while (offset + 16 <= Bytes) {
      uint64_t w0, w1;
      std::memcpy(&w0, ptr + offset, sizeof(w0));
      std::memcpy(&w1, ptr + offset + 8, sizeof(w1));
      acc0 = (acc0 ^ w0) * 0x9e3779b185ebca87ULL;
      acc0 = std::rotl(acc0, 27) ^ acc1;
      acc1 = (acc1 ^ w1) * 0xc2b2ae3d27d4eb4fULL;
      acc1 = std::rotl(acc1, 31) ^ acc0;
      offset += 16;
   }

   if (offset + 8 <= Bytes) {
      uint64_t w0;
      std::memcpy(&w0, ptr + offset, sizeof(w0));
      acc0 = (acc0 ^ w0) * 0x9e3779b185ebca87ULL;
      acc0 = std::rotl(acc0, 27) ^ acc1;
      offset += 8;
   }

   if (offset < Bytes) {
      uint64_t tail = 0;
      std::memcpy(&tail, ptr + offset, Bytes - offset);
      acc1 = (acc1 ^ tail) * 0xc2b2ae3d27d4eb4fULL;
      acc1 = std::rotl(acc1, 31) ^ acc0;
   }

   mix_u64(acc0);
   mix_u64(acc1);
}

//********************************************************************************************************************

filter_cache_key hash_filter_surface_view(const filter_surface_view &View) noexcept
{
   filter_cache_hasher hasher;
   hasher.mix_u64(0x737572665f766965ULL); // Domain separator for surface view digests
   hasher.mix_enum(View.Format);
   hasher.mix_enum(View.Encoding);
   hasher.mix_enum(View.Alpha);
   hasher.mix_bool(View.NormalMap);
   hasher.mix_double(View.Scale);
   hasher.mix_i32(View.OriginX);
   hasher.mix_i32(View.OriginY);

   const int x0 = std::clamp(View.Valid.left, 0, std::max(0, View.Width));
   const int y0 = std::clamp(View.Valid.top, 0, std::max(0, View.Height));
   const int x1 = std::clamp(View.Valid.right, x0, std::max(0, View.Width));
   const int y1 = std::clamp(View.Valid.bottom, y0, std::max(0, View.Height));

   hasher.mix_i32(x0);
   hasher.mix_i32(y0);
   hasher.mix_i32(x1);
   hasher.mix_i32(y1);

   if ((not View.Data) or (x1 <= x0) or (y1 <= y0)) return hasher.finish();

   const int width = x1 - x0;
   if (View.Format IS filter_surface_format::RGBA8) {
      const size_t row_bytes = size_t(width) * 4;
      for (int y = y0; y < y1; ++y) {
         const uint8_t *row = View.row(y) + std::ptrdiff_t(x0) * 4;
         hasher.mix_bytes(row, row_bytes);
      }
   }
   else {
      const int components = filter_components(View.Format);
      const int floats_per_row = width * components;
      for (int y = y0; y < y1; ++y) {
         const auto *row = (const float *)View.row(y) + std::ptrdiff_t(x0) * components;
         uint64_t acc0 = 0x9e3779b97f4a7c15ULL ^ uint64_t(y);
         uint64_t acc1 = 0xbf58476d1ce4e5b9ULL ^ uint64_t(floats_per_row);
         for (int i = 0; i < floats_per_row; ++i) {
            uint32_t bits = std::bit_cast<uint32_t>(row[i]);
            if ((bits & 0x7fffffffU) IS 0U) bits = 0U; // Canonicalise -0.0f -> +0.0f
            else if (((bits & 0x7f800000U) IS 0x7f800000U) and ((bits & 0x007fffffU) != 0U)) {
               bits = 0x7fc00000U; // Canonicalise NaN payload
            }
            if (i & 1) {
               acc1 = (acc1 ^ bits) * 0xc2b2ae3d27d4eb4fULL;
               acc1 = std::rotl(acc1, 31) ^ acc0;
            }
            else {
               acc0 = (acc0 ^ bits) * 0x9e3779b185ebca87ULL;
               acc0 = std::rotl(acc0, 27) ^ acc1;
            }
         }
         hasher.mix_u64(acc0);
         hasher.mix_u64(acc1);
      }
   }

   return hasher.finish();
}

//********************************************************************************************************************

filter_cache_key compute_step_cache_key(const filter_render_context &Render, const filter_step &Step,
   VCS ColourSpace, std::span<const filter_cache_key> InputKeys) noexcept
{
   filter_cache_hasher hasher;
   hasher.mix_u64(0x737465705f6b6579ULL); // Domain separator for filter step keys

   // 1. Effect identity and edit revision
   if (Step.Effect) {
      hasher.mix_i32(Step.Effect->UID);
      hasher.mix_u64(Step.Effect->EditRevision);
      if (Step.Effect->Class and (Step.Effect->classID() IS CLASSID::FEEDBACKFX)) {
         hasher.mix_u64(feedbackfx_state_revision(Step.Effect));
      }
      // Scene lighting changes without an edit to the effect.  Upstream steps keep their keys.
      if (Step.Effect->Class and (Step.Effect->classID() IS CLASSID::LIGHTINGFX)) {
         mix_lightingfx_scene(Step.Effect, hasher);
      }
   }
   else {
      hasher.mix_i32(0);
      hasher.mix_u64(0);
   }

   if (Step.Effect and (Step.Effect IS Render.Plan.Terminal.get())) hasher.mix_enum(Render.Plan.MapMode);
   if (Step.ExternalKey.valid()) hasher.mix_key(Step.ExternalKey);
   if (Step.Pivot) {
      hasher.mix_double(Step.Pivot->x);
      hasher.mix_double(Step.Pivot->y);
   }
   if (Step.Operation.TimeKey) hasher.mix_double(Step.Operation.TimeKey(Step.Effect, Render.scene_time()));
   hasher.mix_enum(Step.Format);
   if (Step.Effect and Step.Effect->Filter and (Step.Effect->Filter->Precision IS VFP::HDR)) {
      hasher.mix_enum(VFP::HDR);
   }
   hasher.mix_double(Step.Scale);
   hasher.mix_enum(Step.ScaleFilter);
   hasher.mix_enum(ColourSpace);
   hasher.mix_bool(Step.Operation.NormalMap);
   if (Step.Operation.NormalMap) {
      const bool native = Render.Plan.CacheNativeFinal and (Render.Plan.Final IS &Step);
      hasher.mix_enum(native ? NMC::Y_DOWN : Step.Operation.NormalOutput);
   }
   hasher.mix_float(Step.Operation.NumericClipValue);
   // Scene snapshots have no bitmap adapter and are used only for composition.
   const bool snapshot = Render.ClientVector and (Render.Plan.Final IS &Step) and (not Render.Plan.CacheNativeFinal);
   hasher.mix_bool(snapshot);

   // 2. Render and geometry state
   hasher.mix_rect(Step.StepClip);
   if (snapshot and (Step.Scale != 1.0)) {
      hasher.mix_rect(Render.BaseFrame.VectorClip);
   }
   hasher.mix_rect(Step.Subregion);
   hasher.mix_rect(Render.FilterRegion);
   hasher.mix_affine(Render.ToScene);
   hasher.mix_enum(Render.PrimitiveUnits);
   hasher.mix_enum(Render.AspectRatio);
   hasher.mix_double(Render.BoundWidth);
   hasher.mix_double(Render.BoundHeight);
   hasher.mix_rect(Render.ClientBounds);
   hasher.mix_double(Render.ViewportWidth);
   hasher.mix_double(Render.ViewportHeight);
   hasher.mix_double(Render.ContainerWidth);
   hasher.mix_double(Render.ContainerHeight);
   hasher.mix_rect(Render.FilterClip);
   hasher.mix_rect(Render.ClientPathBounds);
   hasher.mix_enum(Render.FilterUnits);
   hasher.mix_enum(Render.ClientColourSpace);
   hasher.mix_bool(Render.Bounded);
   if (Step.Effect and Step.Effect->Class and
       ((Step.Effect->classID() IS CLASSID::RADIALBLURFX) or (Step.Effect->classID() IS CLASSID::SLOPEBLURFX))) {
      hasher.mix_rect(Step.RequiredOutput);
   }
   if (Render.LocalCoordinates and Step.Operation.ViewportOffsetKeyed) {
      hasher.mix_i32(Render.ViewportOffsetX);
      hasher.mix_i32(Render.ViewportOffsetY);
   }

   // 3. Ordered input bindings and their upstream keys
   const size_t input_count = Step.Inputs.size();
   hasher.mix_u64(uint64_t(input_count));
   for (size_t i = 0; i < input_count; ++i) {
      const auto &input = Step.Inputs[i];
      hasher.mix_enum(input.Role);
      hasher.mix_u64(uint64_t(input.Slot));
      hasher.mix_enum(input.Source);
      if (i < InputKeys.size()) hasher.mix_key(InputKeys[i]);
      else hasher.mix_key({});
   }

   // 4. Curves read through the effect's curve slots.  Their parameter maps are inputs and are covered by step 3.
   if (Step.Effect and Step.Effect->FilterExtension) {
      for (const auto &slot : Step.Effect->FilterExtension->Curves) {
         const auto curve = filter_effect_curve(Step.Effect, slot.CurveSlotID);
         hasher.mix_u64(slot.CurveSlotID);
         hasher.mix_i32(curve ? curve->UID : 0);
         hasher.mix_u64(curve ? curve->EditRevision : 0);
      }
   }

   return hasher.finish();
}

//********************************************************************************************************************

static inline bool clips_equal(const TClipRectangle<int> &A, const TClipRectangle<int> &B) noexcept
{
   return (A.left IS B.left) and (A.top IS B.top) and (A.right IS B.right) and (A.bottom IS B.bottom);
}

//********************************************************************************************************************

void filter_step_cache::link_front(filter_cache_entry *Entry) noexcept
{
   Entry->Prev = nullptr;
   Entry->Next = Head;
   if (Head) Head->Prev = Entry;
   else Tail = Entry;
   Head = Entry;
}

//********************************************************************************************************************

void filter_step_cache::unlink(filter_cache_entry *Entry) noexcept
{
   if (Entry->Prev) Entry->Prev->Next = Entry->Next;
   else Head = Entry->Next;

   if (Entry->Next) Entry->Next->Prev = Entry->Prev;
   else Tail = Entry->Prev;

   Entry->Prev = nullptr;
   Entry->Next = nullptr;
}

//********************************************************************************************************************

void filter_step_cache::move_to_front(filter_cache_entry *Entry) noexcept
{
   if (Entry IS Head) return;
   unlink(Entry);
   link_front(Entry);
}

//********************************************************************************************************************

size_t filter_step_cache::remove_entry(filter_cache_entry *Entry, filter_surface **FreeList) noexcept
{
   unlink(Entry);
   Entries.erase(Entry->Key);

   size_t bytes = 0;
   if (auto *surface = Entry->Surface; surface) {
      bytes = surface->Bytes;
      CachedBytes -= bytes;
      if (FreeList) {
         surface->Next = *FreeList;
         *FreeList = surface;
      }
      else delete surface;
   }

   delete Entry;
   Evictions++;
   return bytes;
}

//********************************************************************************************************************

filter_cache_entry * filter_step_cache::find(const filter_cache_key &Key, OBJECTID EffectUID,
   filter_surface_format Format, const TClipRectangle<int> &VectorClip) noexcept
{
   if (not Key.valid()) return nullptr;

   auto it = Entries.find(Key);
   if (it IS Entries.end()) return nullptr;

   auto *entry = it->second;
   if ((entry->EffectUID != EffectUID) or (entry->Format != Format) or
       (not clips_equal(entry->VectorClip, VectorClip))) {
      return nullptr;
   }

   move_to_front(entry);
   entry->PinCount++;
   return entry;
}

//********************************************************************************************************************

filter_cache_entry * filter_step_cache::insert(const filter_cache_key &Key, OBJECTID EffectUID,
   const TClipRectangle<int> &VectorClip, filter_surface *Surface, const filter_surface_view &View,
   size_t InitialPins, filter_surface **EvictedFreeList, VFM MapMode, const filter_step *Step, bool Final) noexcept
{
   if ((not Surface) or (not Key.valid()) or (Surface->Bytes > MAX_CACHED_STEP_BYTES)) return nullptr;

   // A chain link cannot displace another link or any more valuable result.  Reject it before touching the LRU.
   const bool root = Step and Step->cache_root();
   const uint16_t consumers = Step ? Step->CacheConsumers : 0;
   if ((not Final) and (not root) and (consumers <= 1) and
       (CachedBytes + Surface->Bytes > MAX_RETAINED_FILTER_BYTES)) return nullptr;

   if (auto it = Entries.find(Key); it != Entries.end()) {
      if (it->second->PinCount > 0) return nullptr;
      remove_entry(it->second, EvictedFreeList);
   }

   auto *entry = new (std::nothrow) filter_cache_entry {
      .Key = Key,
      .EffectUID = EffectUID,
      .Format = View.Format,
      .MapMode = MapMode,
      .VectorClip = VectorClip,
      .Surface = Surface,
      .View = View,
      .PinCount = InitialPins,
      .ElapsedUS = Step ? Step->ElapsedUS : 0,
      .ConsumerCount = consumers,
      .Root = root,
      .Final = Final
   };
   if (not entry) return nullptr;

   Entries.emplace(Key, entry);
   link_front(entry);
   CachedBytes += Surface->Bytes;
   return entry;
}

//********************************************************************************************************************

filter_cache_entry * filter_step_cache::eviction_candidate() const noexcept
{
   filter_cache_entry *candidate = nullptr;
   int lowest = 5;
   for (auto entry = Tail; entry; entry = entry->Prev) {
      if (entry->PinCount) continue;
      int priority = 0;
      if (entry->Final) priority = 4;
      else if (entry->Root) priority = 3;
      else if (entry->ConsumerCount > 1) priority = (entry->ElapsedUS >= 10000) ? 2 : 1;
      if (priority >= lowest) continue;
      candidate = entry;
      lowest = priority;
      if (not lowest) break;
   }
   return candidate;
}

//********************************************************************************************************************

size_t filter_step_cache::evict_to_free_list(size_t TargetBytes, filter_surface *&FreeList) noexcept
{
   size_t freed = 0;
   while (freed < TargetBytes) {
      const auto entry = eviction_candidate();
      if (not entry) break;
      freed += remove_entry(entry, &FreeList);
   }
   return freed;
}

//********************************************************************************************************************

size_t filter_step_cache::evict_superseded(const filter_cache_key &Key, OBJECTID EffectUID,
   filter_surface_format Format, const TClipRectangle<int> &VectorClip, filter_surface *&FreeList,
   VFM MapMode) noexcept
{
   size_t evicted = 0;
   auto *entry = Tail;
   while (entry) {
      auto *prev = entry->Prev;
      if ((entry->EffectUID IS EffectUID) and (entry->PinCount IS 0) and (entry->Format IS Format) and
          (entry->MapMode IS MapMode) and (not (entry->Key IS Key)) and clips_equal(entry->VectorClip, VectorClip)) {
         evicted += remove_entry(entry, &FreeList);
      }
      entry = prev;
   }
   return evicted;
}

//********************************************************************************************************************

size_t filter_step_cache::evict_effect(OBJECTID EffectUID, filter_surface **FreeList, size_t *DeletedBytes) noexcept
{
   size_t evicted = 0;
   auto *entry = Tail;
   while (entry) {
      auto *prev = entry->Prev;
      if ((entry->EffectUID IS EffectUID) and (entry->PinCount IS 0)) {
         const size_t bytes = remove_entry(entry, FreeList);
         evicted += bytes;
         if ((not FreeList) and DeletedBytes) *DeletedBytes += bytes;
      }
      entry = prev;
   }
   return evicted;
}

//********************************************************************************************************************

size_t filter_step_cache::trim_to(size_t MaxBytes) noexcept
{
   size_t deleted = 0;
   while (CachedBytes > MaxBytes) {
      const auto entry = eviction_candidate();
      if (not entry) break;
      deleted += remove_entry(entry, nullptr);
   }
   return deleted;
}

//********************************************************************************************************************

size_t filter_step_cache::clear() noexcept
{
   size_t deleted = 0;
   auto *entry = Head;
   while (entry) {
      auto *next = entry->Next;
      if (entry->Surface) {
         deleted += entry->Surface->Bytes;
         delete entry->Surface;
      }
      delete entry;
      entry = next;
   }
   Entries.clear();
   Head = Tail = nullptr;
   CachedBytes = 0;
   return deleted;
}
