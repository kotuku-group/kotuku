// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Pipeline-level DAG step cache: deterministic 128-bit step keys, content hashing and cost-aware retention.

#pragma once

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <unordered_map>

//********************************************************************************************************************
// Incremental 128-bit mixer with canonical floating-point handling (-0.0 -> +0.0, all NaNs -> canonical quiet NaN).

class filter_cache_hasher {
   public:
   void mix_u64(uint64_t Value) noexcept {
      const uint64_t lo = mix64(Lo ^ Value);
      const uint64_t hi = mix64(Hi ^ std::rotl(Value, 31) ^ lo);
      Lo = lo ^ (hi >> 17);
      Hi = hi ^ (lo << 13);
   }

   void mix_u32(uint32_t Value) noexcept { mix_u64(uint64_t(Value)); }
   void mix_i32(int32_t Value) noexcept { mix_u64(uint64_t(uint32_t(Value))); }
   void mix_bool(bool Value) noexcept { mix_u64(Value ? 1ULL : 0ULL); }

   template <class T> requires std::is_enum_v<T>
   void mix_enum(T Value) noexcept {
      mix_u64(uint64_t(std::underlying_type_t<T>(Value)));
   }

   void mix_double(double Value) noexcept {
      uint64_t bits = 0;
      if (std::isnan(Value)) bits = 0x7ff8000000000000ULL;
      else {
         if (Value IS 0.0) Value = 0.0;
         bits = std::bit_cast<uint64_t>(Value);
      }
      mix_u64(bits);
   }

   void mix_float(float Value) noexcept {
      uint32_t bits = 0;
      if (std::isnan(Value)) bits = 0x7fc00000U;
      else {
         if (Value IS 0.0f) Value = 0.0f;
         bits = std::bit_cast<uint32_t>(Value);
      }
      mix_u32(bits);
   }

   void mix_rect(const TClipRectangle<int> &Rect) noexcept {
      mix_i32(Rect.left);
      mix_i32(Rect.top);
      mix_i32(Rect.right);
      mix_i32(Rect.bottom);
   }

   void mix_rect(const TClipRectangle<double> &Rect) noexcept {
      mix_double(Rect.left);
      mix_double(Rect.top);
      mix_double(Rect.right);
      mix_double(Rect.bottom);
   }

   void mix_affine(const agg::trans_affine &Transform) noexcept {
      mix_double(Transform.sx);
      mix_double(Transform.shy);
      mix_double(Transform.shx);
      mix_double(Transform.sy);
      mix_double(Transform.tx);
      mix_double(Transform.ty);
   }

   void mix_key(const filter_cache_key &Key) noexcept {
      mix_u64(Key.Lo);
      mix_u64(Key.Hi);
   }

   void mix_bytes(const void *Data, size_t Bytes) noexcept;

   filter_cache_key finish() const noexcept {
      return { mix64(Lo ^ 0x517cc1b727220a95ULL), mix64(Hi ^ 0x2545f4914f6cdd1dULL) };
   }

   private:
   static inline uint64_t mix64(uint64_t Value) noexcept {
      Value += 0x9e3779b97f4a7c15ULL;
      Value = (Value ^ (Value >> 30)) * 0xbf58476d1ce4e5b9ULL;
      Value = (Value ^ (Value >> 27)) * 0x94d049bb133111ebULL;
      return Value ^ (Value >> 31);
   }

   uint64_t Lo = 0x9e3779b97f4a7c15ULL;
   uint64_t Hi = 0xbf58476d1ce4e5b9ULL;
};

//********************************************************************************************************************
// Computes a deterministic 128-bit content digest over the Valid rectangle of a filter_surface_view.  Row padding
// outside Valid is ignored so tightly packed and padded views with identical valid pixels hash identically.

filter_cache_key hash_filter_surface_view(const filter_surface_view &View) noexcept;

//********************************************************************************************************************
// Computes the deterministic cache key for a filter_step from its effect revision, render geometry, and upstream
// input keys (one key per entry in Step.Inputs).

filter_cache_key compute_step_cache_key(const filter_render_context &Render, const filter_step &Step,
   VCS ColourSpace, std::span<const filter_cache_key> InputKeys) noexcept;

//********************************************************************************************************************
// A cached intermediate filter result owned by filter_step_cache.

struct filter_cache_entry {
   filter_cache_key Key = {};
   OBJECTID EffectUID = 0;            // For targeted eviction on effect removal
   filter_surface_format Format = filter_surface_format::RGBA8;
   VFM MapMode = VFM::FINAL;          // Distinguishes private map terminals that share the filter's UID
   TClipRectangle<int> VectorClip = { 0 };
   filter_surface *Surface = nullptr; // Owned by the cache while resident
   filter_surface_view View = {};     // Valid, OriginX/Y, Format, NormalMap, Encoding, Alpha
   size_t PinCount = 0;               // > 0 while referenced by an active draw or LastOutput
   int64_t ElapsedUS = 0;             // Time to produce this result
   uint16_t ConsumerCount = 0;        // Planned reads, including bindings retired by a cache hit
   bool Root = false;                 // Generator or external input
   bool Final = false;                // A hit can skip the entire draw
   filter_cache_entry *Prev = nullptr, *Next = nullptr; // Intrusive LRU list (Head = MRU, Tail = LRU)
};

//********************************************************************************************************************
// Per-filter cache for filter_step surfaces.  Pinned entries are never evicted.

class filter_step_cache {
   public:
   filter_step_cache() = default;
   ~filter_step_cache() { clear(); }

   filter_step_cache(const filter_step_cache &) = delete;
   filter_step_cache & operator=(const filter_step_cache &) = delete;

   // Looks up a cached result matching Key, EffectUID, Format and VectorClip.  On hit, promotes the entry to MRU,
   // increments PinCount, and returns it; otherwise returns nullptr.
   filter_cache_entry * find(const filter_cache_key &Key, OBJECTID EffectUID, filter_surface_format Format,
      const TClipRectangle<int> &VectorClip) noexcept;

   // Transfers ownership of Surface into the cache and returns the new entry.  Returns nullptr (leaving Surface
   // untouched for the caller to manage) if Surface is null, Key is invalid, Surface->Bytes exceeds
   // MAX_CACHED_STEP_BYTES, a transient result would exceed the budget, allocation fails, or Key is pinned.
   filter_cache_entry * insert(const filter_cache_key &Key, OBJECTID EffectUID, const TClipRectangle<int> &VectorClip,
      filter_surface *Surface, const filter_surface_view &View, size_t InitialPins = 0,
      filter_surface **EvictedFreeList = nullptr, VFM MapMode = VFM::FINAL, const filter_step *Step = nullptr,
      bool Final = false) noexcept;

   void unpin(filter_cache_entry *Entry) noexcept {
      if (Entry and (Entry->PinCount > 0)) Entry->PinCount--;
   }

   // Recycles unpinned entries, preferring transient results and then the oldest in each tier.  Returns bytes moved.
   size_t evict_to_free_list(size_t TargetBytes, filter_surface *&FreeList) noexcept;

   // Recycles unpinned entries of EffectUID that share Format, MapMode and VectorClip but not Key onto FreeList.
   // Such entries hold superseded results, for instance an effect's output before its latest edit.  Returns bytes moved.
   size_t evict_superseded(const filter_cache_key &Key, OBJECTID EffectUID, filter_surface_format Format,
      const TClipRectangle<int> &VectorClip, filter_surface *&FreeList, VFM MapMode = VFM::FINAL) noexcept;

   // Evicts all unpinned entries belonging to EffectUID.  If FreeList is non-null, surfaces are recycled onto it;
   // otherwise they are deleted and their byte total is added to *DeletedBytes (if non-null).  Returns bytes evicted.
   size_t evict_effect(OBJECTID EffectUID, filter_surface **FreeList = nullptr,
      size_t *DeletedBytes = nullptr) noexcept;

   // Deletes unpinned entries until CachedBytes <= MaxBytes.  Returns total bytes deleted.
   size_t trim_to(size_t MaxBytes) noexcept;

   // Deletes all entries and their surfaces unconditionally.  Returns total bytes deleted.
   size_t clear() noexcept;

   size_t bytes() const noexcept { return CachedBytes; }
   size_t size() const noexcept { return Entries.size(); }
   size_t evictions() const noexcept { return Evictions; }
   bool empty() const noexcept { return Entries.empty(); }
   void reset_evictions() noexcept { Evictions = 0; }

   #ifdef UNIT_TESTS
      size_t TestLastHits = 0, TestLastMisses = 0;
   #endif

   private:
   void link_front(filter_cache_entry *Entry) noexcept;
   void unlink(filter_cache_entry *Entry) noexcept;
   void move_to_front(filter_cache_entry *Entry) noexcept;
   filter_cache_entry * eviction_candidate() const noexcept;
   size_t remove_entry(filter_cache_entry *Entry, filter_surface **FreeList) noexcept;

   std::unordered_map<filter_cache_key, filter_cache_entry *, filter_cache_key_hash> Entries;
   filter_cache_entry *Head = nullptr; // Most recently used
   filter_cache_entry *Tail = nullptr; // Least recently used
   size_t CachedBytes = 0;
   size_t Evictions = 0;
};
