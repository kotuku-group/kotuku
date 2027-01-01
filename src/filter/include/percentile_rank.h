// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <span>
#include <type_traits>

#ifdef FILTER_SSE2
#include <emmintrin.h>
#endif

#include "filter_kernel.h"

// Selection kernels operate on addressed samples.  The caller supplies edge handling and any scratch storage.

inline size_t percentile_rank_index(double Percentile, size_t Count)
{
   assert((Count > 0) and (not std::isnan(Percentile)));
   const double percentile = std::clamp(Percentile, 0.0, 100.0);
   return size_t((percentile / 100.0) * double(Count - 1) + 0.5);
}

namespace percentile_rank {

inline constexpr int MAX_RADIUS = 127;
static_assert((2 * MAX_RADIUS + 1) * (2 * MAX_RADIUS + 1) <= std::numeric_limits<uint16_t>::max());

class footprint {
   std::array<uint8_t, MAX_RADIUS + 1> Spans {};
   int RadiusY;
   size_t Samples = 0;

   template<class Span>
   footprint(int Radius, Span RowSpan) : RadiusY(Radius) {
      assert((Radius >= 0) and (Radius <= MAX_RADIUS));
      for (int dy=0; dy <= Radius; ++dy) {
         const int span = RowSpan(dy);
         assert((span >= 0) and (span <= MAX_RADIUS));
         Spans[dy] = uint8_t(span);
         Samples += size_t(2 * span + 1) * (dy ? 2 : 1);
      }
   }

public:
   static footprint rectangle(int RadiusX, int RadiusY) {
      return { RadiusY, [=](int) { return RadiusX; } };
   }

   static footprint ellipse(int RadiusX, int RadiusY) {
      return { RadiusY, [=](int Offset) { return filter_ellipse_span(RadiusX, RadiusY, Offset); } };
   }

   static footprint cross(int RadiusX, int RadiusY) {
      return { RadiusY, [=](int Offset) { return Offset ? 0 : RadiusX; } };
   }

   int radius_y() const { return RadiusY; }
   int span(int Offset) const { return Spans[std::abs(Offset)]; }
   size_t samples() const { return Samples; }

   // Canonical tie order is row-major, even when several taps address the same source pixel.

   template<class Tap>
   void for_each_tap(int X, int Y, Tap Visit) const {
      for (int dy=-RadiusY; dy <= RadiusY; ++dy) {
         const int half_width = span(dy);
         for (int dx=-half_width; dx <= half_width; ++dx) Visit(X + dx, Y + dy);
      }
   }
};

template<class T, class Compare>
inline T select_nine(std::span<T> Samples, size_t Rank, Compare Less)
{
   // A 25-comparator sorting network for all nine ranks in a 3 by 3 neighbourhood.
   const auto swap = [&](int A, int B) {
      if constexpr (std::is_arithmetic_v<T> and std::is_same_v<Compare, std::less<>>) {
         const auto low = std::min(Samples[A], Samples[B]);
         Samples[B] = std::max(Samples[A], Samples[B]);
         Samples[A] = low;
      }
      else if (Less(Samples[B], Samples[A])) std::swap(Samples[A], Samples[B]);
   };
   swap(0, 3); swap(1, 7); swap(2, 5); swap(4, 8);
   swap(0, 7); swap(2, 4); swap(3, 8); swap(5, 6);
   swap(0, 2); swap(1, 3); swap(4, 5); swap(7, 8);
   swap(1, 4); swap(3, 6); swap(5, 7);
   swap(0, 1); swap(2, 4); swap(3, 5); swap(6, 8);
   swap(2, 3); swap(4, 5); swap(6, 7);
   swap(1, 2); swap(3, 4); swap(5, 6);
   return Samples[Rank];
}

template<class T, class Compare = std::less<>>
inline T select(std::span<T> Samples, double Percentile, Compare Less = {})
{
   const size_t rank = percentile_rank_index(Percentile, Samples.size());
   if (Samples.size() <= 9) {
      if (Samples.size() >= 9) return select_nine(Samples, rank, Less);
      for (size_t i=1; i < Samples.size(); ++i) {
         const auto sample = Samples[i];
         size_t j = i;
         while (j and Less(sample, Samples[j - 1])) {
            Samples[j] = Samples[j - 1];
            --j;
         }
         Samples[j] = sample;
      }
   }
   else std::nth_element(Samples.begin(), Samples.begin() + rank, Samples.end(), Less);
   return Samples[rank];
}

// The gather paths need scratch for Kernel.samples() entries.  A byte reader returns an addressed channel value.

template<class Read>
inline uint8_t select_byte(const footprint &Kernel, int X, int Y, double Percentile, std::span<uint8_t> Scratch,
   Read ReadSample)
{
   assert(Scratch.size() >= Kernel.samples());
   size_t count = 0;
   Kernel.for_each_tap(X, Y, [&](int TX, int TY) { Scratch[count++] = ReadSample(TX, TY); });
   return select(Scratch.first(count), Percentile);
}

template<class T>
struct pixel_sample {
   T Key;
   uint32_t Index;
   uint32_t Pixel;
};

// The reader returns a pair of (finite key, packed pixel).  The gather assigns the row-major index.

template<class T, class Read>
inline uint32_t select_pixel(const footprint &Kernel, int X, int Y, double Percentile,
   std::span<pixel_sample<T>> Scratch, Read ReadSample)
{
   assert(Scratch.size() >= Kernel.samples());
   size_t count = 0;
   Kernel.for_each_tap(X, Y, [&](int TX, int TY) {
      const auto [key, pixel] = ReadSample(TX, TY);
      Scratch[count] = { key, uint32_t(count), pixel };
      ++count;
   });
   return select(Scratch.first(count), Percentile, [](const auto &A, const auto &B) {
      if (A.Key != B.Key) return A.Key < B.Key;
      return A.Index < B.Index;
   }).Pixel;
}

template<class Read>
inline float select_scalar(const footprint &Kernel, int X, int Y, double Percentile, std::span<float> Scratch,
   Read ReadSample)
{
   assert(Scratch.size() >= Kernel.samples());
   size_t count = 0;
   Kernel.for_each_tap(X, Y, [&](int TX, int TY) {
      const float value = ReadSample(TX, TY);
      if (std::isfinite(value)) Scratch[count++] = (value != 0.0f) ? value : 0.0f;
   });
   if (not count) return std::numeric_limits<float>::quiet_NaN();
   return select(Scratch.first(count), Percentile);
}

// Whole-image counts can exceed the capacity of the local sliding histogram.  Selection also returns the
// within-bin offset for resolving equal alpha keys in row-major order.

struct global_histogram {
   std::array<uint64_t, 16> Coarse {};
   std::array<uint64_t, 256> Fine {};

   void add(uint8_t Value) {
      ++Coarse[Value >> 4];
      ++Fine[Value];
   }

   void merge(const global_histogram &Other) {
      for (size_t i=0; i < Coarse.size(); ++i) Coarse[i] += Other.Coarse[i];
      for (size_t i=0; i < Fine.size(); ++i) Fine[i] += Other.Fine[i];
   }

   size_t total() const {
      size_t count = 0;
      for (auto n : Coarse) count += n;
      return count;
   }

   uint8_t select(size_t Rank, size_t *Offset = nullptr) const {
      size_t coarse = 0;
      while (Rank >= Coarse[coarse]) Rank -= Coarse[coarse++];
      size_t fine = coarse << 4;
      while (Rank >= Fine[fine]) Rank -= Fine[fine++];
      if (Offset) *Offset = Rank;
      return uint8_t(fine);
   }
};

inline uint32_t float_to_ordered_key(float Value)
{
   const auto bits = std::bit_cast<uint32_t>(Value ? Value : 0.0f);
   return (bits >> 31) ? ~bits : (bits ^ 0x80000000u);
}

inline float ordered_key_to_float(uint32_t Key)
{
   return std::bit_cast<float>((Key >> 31) ? (Key ^ 0x80000000u) : ~Key);
}

struct radix_histogram {
   std::array<uint64_t, 2048> Bins {};

   void merge(const radix_histogram &Other) {
      for (size_t i=0; i < Bins.size(); ++i) Bins[i] += Other.Bins[i];
   }
};

// Reduce fills one histogram per band and merges them before returning.  Count valid samples during the
// first pass, then narrow the prefix by 11, 11 and 10 bits.  Offset is the residual rank among equal keys.

template<class Reduction>
float select_global_scalar(double Percentile, Reduction Reduce, size_t &Offset)
{
   uint32_t prefix = 0, mask = 0;
   for (int shift : { 21, 10, 0 }) {
      radix_histogram histogram;
      Reduce(histogram, [&](radix_histogram &Local, float Value) {
         if (not std::isfinite(Value)) return;
         const auto key = float_to_ordered_key(Value);
         if ((key & mask) IS prefix) ++Local.Bins[(key ^ prefix) >> shift];
      });

      if (not mask) {
         size_t count = 0;
         for (auto n : histogram.Bins) count += n;
         if (not count) return std::numeric_limits<float>::quiet_NaN();
         Offset = percentile_rank_index(Percentile, count);
      }

      uint32_t bin = 0;
      while (Offset >= histogram.Bins[bin]) Offset -= histogram.Bins[bin++];
      prefix |= bin << shift;
      mask = 0xffffffffu << shift;
   }
   return ordered_key_to_float(prefix);
}

struct histogram {
   static constexpr int COARSE_BINS = 16;
   static constexpr int FINE_BINS = 256;
   std::array<uint16_t, COARSE_BINS + FINE_BINS> Bins;

   void add(uint8_t Value) {
      ++Bins[Value >> 4];
      ++Bins[COARSE_BINS + Value];
   }

   void remove(uint8_t Value) {
      --Bins[Value >> 4];
      --Bins[COARSE_BINS + Value];
   }

   void add(const histogram &Column) {
      for (size_t i=0; i < Bins.size(); ++i) Bins[i] += Column.Bins[i];
   }

   void slide(const histogram &Leaving, const histogram &Entering) {
#ifdef FILTER_SSE2
      for (size_t i=0; i < Bins.size(); i += 8) {
         auto out = (__m128i *)(Bins.data() + i);
         auto leaving = _mm_loadu_si128((const __m128i *)(Leaving.Bins.data() + i));
         auto entering = _mm_loadu_si128((const __m128i *)(Entering.Bins.data() + i));
         _mm_storeu_si128(out, _mm_add_epi16(_mm_sub_epi16(_mm_loadu_si128(out), leaving), entering));
      }
#else
      for (size_t i=0; i < Bins.size(); ++i) Bins[i] = uint16_t(Bins[i] - Leaving.Bins[i] + Entering.Bins[i]);
#endif
   }

   uint8_t select(size_t Rank) const {
      int coarse = 0;
      while (Rank >= Bins[coarse]) Rank -= Bins[coarse++];
      int fine = COARSE_BINS + (coarse << 4);
      while (Rank >= Bins[fine]) Rank -= Bins[fine++];
      return uint8_t(fine - COARSE_BINS);
   }
};

struct area {
   int Left, Top, Width, Height;
};

inline size_t rectangle_columns(int Width, int RadiusX) { return size_t(Width) + 2 * RadiusX; }

// Process one byte channel in an independent output band.  Columns include the addressed horizontal halo.
// Rank(X, Y) returns an index in [0, Kernel.samples()) for each output position.

template<class Read, class Rank, class Write>
void perreault(const area &Output, int RadiusX, int RadiusY, std::span<histogram> Columns,
   Read ReadSample, Rank RankAt, Write WriteSample)
{
   if ((Output.Width <= 0) or (Output.Height <= 0)) return;
   const size_t columns = rectangle_columns(Output.Width, RadiusX);
   assert(Columns.size() >= columns);
   assert((RadiusX >= 0) and (RadiusX <= MAX_RADIUS) and (RadiusY >= 0) and (RadiusY <= MAX_RADIUS));
   const size_t window = 2 * RadiusX + 1;
   const int column_left = Output.Left - RadiusX;
   histogram first {};

   for (size_t i=0; i < columns; ++i) {
      auto &column = Columns[i];
      column = {};
      for (int dy=-RadiusY; dy <= RadiusY; ++dy) column.add(ReadSample(column_left + int(i), Output.Top + dy));
      if (i < window) first.add(column);
   }

   for (int row=0; row < Output.Height; ++row) {
      const int y = Output.Top + row;
      if (row) {
         for (size_t i=0; i < columns; ++i) {
            const int x = column_left + int(i);
            const uint8_t leaving = ReadSample(x, y - RadiusY - 1), entering = ReadSample(x, y + RadiusY);
            Columns[i].remove(leaving);
            Columns[i].add(entering);
            if (i < window) {
               first.remove(leaving);
               first.add(entering);
            }
         }
      }

      auto kernel = first;
      for (int dx=0; dx < Output.Width; ++dx) {
         if (dx) kernel.slide(Columns[dx - 1], Columns[dx - 1 + window]);
         const int x = Output.Left + dx;
         WriteSample(x, y, kernel.select(RankAt(x, y)));
      }
   }
}

// A cross is a full centre row and one tap on every other row.  The same sliding update handles its arms.
// Huang also accepts rectangular footprints when column scratch is unavailable.

template<class Read, class Rank, class Write>
void huang(const area &Output, const footprint &Kernel, Read ReadSample, Rank RankAt, Write WriteSample)
{
   if ((Output.Width <= 0) or (Output.Height <= 0)) return;
   for (int row=0; row < Output.Height; ++row) {
      const int y = Output.Top + row;
      histogram bins {};
      Kernel.for_each_tap(Output.Left, y, [&](int TX, int TY) { bins.add(ReadSample(TX, TY)); });
      for (int dx=0; dx < Output.Width; ++dx) {
         const int x = Output.Left + dx;
         if (dx) {
            for (int dy=-Kernel.radius_y(); dy <= Kernel.radius_y(); ++dy) {
               const int span = Kernel.span(dy);
               bins.remove(ReadSample(x - 1 - span, y + dy));
               bins.add(ReadSample(x + span, y + dy));
            }
         }
         WriteSample(x, y, bins.select(RankAt(x, y)));
      }
   }
}

// Order-statistic B+Tree for exact sliding selection over 32-bit float keys and whole-pixel tie-breaking.
// Keys are strictly unique (ordered 32-bit key in the upper half, invariant row-major position in the lower half).

template<bool HasValue>
class order_tree {
public:
   static constexpr int LEAF_CAP = 64;
   static constexpr int MIN_LEAF = LEAF_CAP / 2;
   static constexpr int INTERNAL_CAP = 64;
   static constexpr int MIN_INTERNAL = INTERNAL_CAP / 2;
   static constexpr int MAX_HEIGHT = 6;
   static constexpr uint32_t INVALID_NODE = ~0u;

   struct empty_storage {};

   struct leaf_node {
      uint16_t Count = 0;
      uint64_t Keys[LEAF_CAP];
      [[no_unique_address]] std::conditional_t<HasValue, std::array<uint32_t, LEAF_CAP>, empty_storage> Values;
   };

   struct internal_node {
      uint16_t Count = 0;
      uint64_t Seps[INTERNAL_CAP - 1];
      uint32_t Sizes[INTERNAL_CAP];
      uint32_t Children[INTERNAL_CAP];
   };

   // Every non-root leaf holds at least MIN_LEAF items and every non-root internal node holds at least
   // MIN_INTERNAL children via sibling redistribution and merging, bounding active node counts strictly.

   static constexpr size_t leaf_capacity(size_t MaxSamples) {
      return (MaxSamples / MIN_LEAF) + 4;
   }

   static constexpr size_t internal_capacity(size_t MaxSamples) {
      return (leaf_capacity(MaxSamples) / MIN_INTERNAL) + 8;
   }

   static constexpr size_t scratch_words(size_t MaxSamples) {
      static_assert((sizeof(leaf_node) % sizeof(uint64_t)) IS 0);
      static_assert((sizeof(internal_node) % sizeof(uint64_t)) IS 0);
      static_assert(alignof(leaf_node) <= alignof(uint64_t));
      static_assert(alignof(internal_node) <= alignof(uint64_t));
      return (leaf_capacity(MaxSamples) * sizeof(leaf_node) +
         internal_capacity(MaxSamples) * sizeof(internal_node)) / sizeof(uint64_t);
   }

private:
   struct path_step {
      uint32_t Node;
      int Slot;
   };

   std::span<leaf_node> Leaves;
   std::span<internal_node> Internals;
   uint32_t LeafUsed = 0;
   uint32_t InternalUsed = 0;
   uint32_t FreeLeafHead = INVALID_NODE;
   uint32_t FreeInternalHead = INVALID_NODE;
   uint32_t Root = 0;
   int Height = 1;
   size_t Total = 0;

   static int lower_bound_key(const uint64_t *Keys, int Count, uint64_t Key) {
      int lo = 0, hi = Count;
      while (lo < hi) {
         const int mid = (lo + hi) >> 1;
         if (Keys[mid] < Key) lo = mid + 1;
         else hi = mid;
      }
      return lo;
   }

   static int find_child(const internal_node &Node, uint64_t Key) {
      return lower_bound_key(Node.Seps, Node.Count - 1, Key);
   }

   uint32_t alloc_leaf() {
      if (FreeLeafHead != INVALID_NODE) {
         const uint32_t id = FreeLeafHead;
         FreeLeafHead = uint32_t(Leaves.data()[id].Keys[0]);
         Leaves.data()[id].Count = 0;
         return id;
      }
      assert(LeafUsed < Leaves.size());
      const uint32_t id = LeafUsed++;
      Leaves.data()[id].Count = 0;
      return id;
   }

   void free_leaf(uint32_t ID) {
      Leaves.data()[ID].Keys[0] = FreeLeafHead;
      FreeLeafHead = ID;
   }

   uint32_t alloc_internal() {
      if (FreeInternalHead != INVALID_NODE) {
         const uint32_t id = FreeInternalHead;
         FreeInternalHead = uint32_t(Internals.data()[id].Seps[0]);
         Internals.data()[id].Count = 0;
         return id;
      }
      assert(InternalUsed < Internals.size());
      const uint32_t id = InternalUsed++;
      Internals.data()[id].Count = 0;
      return id;
   }

   void free_internal(uint32_t ID) {
      Internals.data()[ID].Seps[0] = FreeInternalHead;
      FreeInternalHead = ID;
   }

   void erase_from_internal(internal_node &Parent, int Slot) {
      if (Parent.Count > 1) {
         const int sep = (Slot > 0) ? (Slot - 1) : 0;
         const int sep_move = (Parent.Count - 2) - sep;
         if (sep_move > 0) {
            std::memmove(Parent.Seps + sep, Parent.Seps + sep + 1, size_t(sep_move) * sizeof(uint64_t));
         }
      }
      const int child_move = (Parent.Count - 1) - Slot;
      if (child_move > 0) {
         std::memmove(Parent.Sizes + Slot, Parent.Sizes + Slot + 1, size_t(child_move) * sizeof(uint32_t));
         std::memmove(Parent.Children + Slot, Parent.Children + Slot + 1, size_t(child_move) * sizeof(uint32_t));
      }
      --Parent.Count;
   }

public:
   order_tree(std::span<uint64_t> Scratch, size_t MaxSamples) {
      const size_t leaf_cap = leaf_capacity(MaxSamples);
      const size_t internal_cap = internal_capacity(MaxSamples);
      assert(Scratch.size() >= scratch_words(MaxSamples));
      Leaves = { (leaf_node *)Scratch.data(), leaf_cap };
      Internals = { (internal_node *)(Leaves.data() + leaf_cap), internal_cap };
      clear();
   }

   void clear() {
      LeafUsed = 1;
      InternalUsed = 0;
      FreeLeafHead = INVALID_NODE;
      FreeInternalHead = INVALID_NODE;
      Leaves.data()[0].Count = 0;
      Root = 0;
      Height = 1;
      Total = 0;
   }

   size_t size() const { return Total; }

   void insert(uint64_t Key, uint32_t Value = 0) {
      path_step path[MAX_HEIGHT];
      auto *internals = Internals.data();
      uint32_t node = Root;
      for (int level = Height - 1; level > 0; --level) {
         auto &in = internals[node];
         const int slot = find_child(in, Key);
         ++in.Sizes[slot];
         path[Height - 1 - level] = { node, slot };
         node = in.Children[slot];
      }

      auto &leaf = Leaves.data()[node];
      const int pos = lower_bound_key(leaf.Keys, leaf.Count, Key);
      assert((pos IS leaf.Count) or (leaf.Keys[pos] != Key));
      if (pos < leaf.Count) {
         std::memmove(leaf.Keys + pos + 1, leaf.Keys + pos, size_t(leaf.Count - pos) * sizeof(uint64_t));
         if constexpr (HasValue) {
            std::memmove(leaf.Values.data() + pos + 1, leaf.Values.data() + pos,
               size_t(leaf.Count - pos) * sizeof(uint32_t));
         }
      }
      leaf.Keys[pos] = Key;
      if constexpr (HasValue) leaf.Values.data()[pos] = Value;
      ++leaf.Count;
      ++Total;
      if (leaf.Count < LEAF_CAP) return;

      const uint32_t right_id = alloc_leaf();
      auto &left = Leaves.data()[node];
      auto &right = Leaves.data()[right_id];
      constexpr int half = LEAF_CAP / 2;
      const int right_count = left.Count - half;
      std::memcpy(right.Keys, left.Keys + half, size_t(right_count) * sizeof(uint64_t));
      if constexpr (HasValue) {
         std::memcpy(right.Values.data(), left.Values.data() + half, size_t(right_count) * sizeof(uint32_t));
      }
      left.Count = half;
      right.Count = uint16_t(right_count);

      uint64_t split_sep = left.Keys[half - 1];
      uint32_t left_size = half;
      uint32_t right_size = uint32_t(right_count);
      uint32_t right_child = right_id;

      for (int depth = Height - 2; depth >= 0; --depth) {
         const uint32_t parent_id = path[depth].Node;
         const int slot = path[depth].Slot;
         auto &parent = Internals.data()[parent_id];
         parent.Sizes[slot] = left_size;

         const int move_children = parent.Count - (slot + 1);
         if (move_children > 0) {
            std::memmove(parent.Seps + slot + 1, parent.Seps + slot, size_t(move_children) * sizeof(uint64_t));
            std::memmove(parent.Sizes + slot + 2, parent.Sizes + slot + 1, size_t(move_children) * sizeof(uint32_t));
            std::memmove(parent.Children + slot + 2, parent.Children + slot + 1,
               size_t(move_children) * sizeof(uint32_t));
         }
         parent.Seps[slot] = split_sep;
         parent.Sizes[slot + 1] = right_size;
         parent.Children[slot + 1] = right_child;
         ++parent.Count;
         if (parent.Count < INTERNAL_CAP) return;

         const uint32_t new_in_id = alloc_internal();
         auto &in_left = Internals.data()[parent_id];
         auto &in_right = Internals.data()[new_in_id];
         constexpr int ihalf = INTERNAL_CAP / 2;
         const int iright_count = in_left.Count - ihalf;
         split_sep = in_left.Seps[ihalf - 1];
         std::memcpy(in_right.Seps, in_left.Seps + ihalf, size_t(iright_count - 1) * sizeof(uint64_t));
         std::memcpy(in_right.Sizes, in_left.Sizes + ihalf, size_t(iright_count) * sizeof(uint32_t));
         std::memcpy(in_right.Children, in_left.Children + ihalf, size_t(iright_count) * sizeof(uint32_t));
         in_left.Count = ihalf;
         in_right.Count = uint16_t(iright_count);

         left_size = 0;
         for (int i=0; i < ihalf; ++i) left_size += in_left.Sizes[i];
         right_size = 0;
         for (int i=0; i < iright_count; ++i) right_size += in_right.Sizes[i];
         right_child = new_in_id;
      }

      assert(Height < MAX_HEIGHT);
      const uint32_t new_root = alloc_internal();
      auto &root = Internals.data()[new_root];
      root.Count = 2;
      root.Seps[0] = split_sep;
      root.Sizes[0] = left_size;
      root.Sizes[1] = right_size;
      root.Children[0] = Root;
      root.Children[1] = right_child;
      Root = new_root;
      ++Height;
   }

   void remove(uint64_t Key) {
      path_step path[MAX_HEIGHT];
      auto *internals = Internals.data();
      auto *leaves = Leaves.data();
      uint32_t node = Root;
      for (int level = Height - 1; level > 0; --level) {
         auto &in = internals[node];
         const int slot = find_child(in, Key);
         assert(in.Sizes[slot] > 0);
         --in.Sizes[slot];
         path[Height - 1 - level] = { node, slot };
         node = in.Children[slot];
      }

      auto &leaf = leaves[node];
      const int pos = lower_bound_key(leaf.Keys, leaf.Count, Key);
      assert((pos < leaf.Count) and (leaf.Keys[pos] IS Key));
      --leaf.Count;
      --Total;
      if (pos < leaf.Count) {
         std::memmove(leaf.Keys + pos, leaf.Keys + pos + 1, size_t(leaf.Count - pos) * sizeof(uint64_t));
         if constexpr (HasValue) {
            std::memmove(leaf.Values.data() + pos, leaf.Values.data() + pos + 1,
               size_t(leaf.Count - pos) * sizeof(uint32_t));
         }
      }
      if ((Height IS 1) or (leaf.Count >= MIN_LEAF)) return;

      int erase_slot = -1;
      {
         auto &parent = internals[path[Height - 2].Node];
         const int slot = path[Height - 2].Slot;
         if (slot + 1 < parent.Count) {
            const uint32_t right_id = parent.Children[slot + 1];
            auto &right = leaves[right_id];
            if (right.Count > MIN_LEAF) {
               const int move = (right.Count - leaf.Count) / 2;
               std::memcpy(leaf.Keys + leaf.Count, right.Keys, size_t(move) * sizeof(uint64_t));
               std::memmove(right.Keys, right.Keys + move, size_t(right.Count - move) * sizeof(uint64_t));
               if constexpr (HasValue) {
                  std::memcpy(leaf.Values.data() + leaf.Count, right.Values.data(), size_t(move) * sizeof(uint32_t));
                  std::memmove(right.Values.data(), right.Values.data() + move,
                     size_t(right.Count - move) * sizeof(uint32_t));
               }
               leaf.Count = uint16_t(leaf.Count + move);
               right.Count = uint16_t(right.Count - move);
               parent.Seps[slot] = leaf.Keys[leaf.Count - 1];
               parent.Sizes[slot] += uint32_t(move);
               parent.Sizes[slot + 1] -= uint32_t(move);
               return;
            }
            std::memcpy(leaf.Keys + leaf.Count, right.Keys, size_t(right.Count) * sizeof(uint64_t));
            if constexpr (HasValue) {
               std::memcpy(leaf.Values.data() + leaf.Count, right.Values.data(),
                  size_t(right.Count) * sizeof(uint32_t));
            }
            leaf.Count = uint16_t(leaf.Count + right.Count);
            parent.Sizes[slot] += parent.Sizes[slot + 1];
            free_leaf(right_id);
            erase_slot = slot + 1;
         }
         else {
            assert(slot > 0);
            const uint32_t left_id = parent.Children[slot - 1];
            auto &left = leaves[left_id];
            if (left.Count > MIN_LEAF) {
               const int move = (left.Count - leaf.Count) / 2;
               std::memmove(leaf.Keys + move, leaf.Keys, size_t(leaf.Count) * sizeof(uint64_t));
               std::memcpy(leaf.Keys, left.Keys + (left.Count - move), size_t(move) * sizeof(uint64_t));
               if constexpr (HasValue) {
                  std::memmove(leaf.Values.data() + move, leaf.Values.data(), size_t(leaf.Count) * sizeof(uint32_t));
                  std::memcpy(leaf.Values.data(), left.Values.data() + (left.Count - move),
                     size_t(move) * sizeof(uint32_t));
               }
               left.Count = uint16_t(left.Count - move);
               leaf.Count = uint16_t(leaf.Count + move);
               parent.Seps[slot - 1] = left.Keys[left.Count - 1];
               parent.Sizes[slot - 1] -= uint32_t(move);
               parent.Sizes[slot] += uint32_t(move);
               return;
            }
            std::memcpy(left.Keys + left.Count, leaf.Keys, size_t(leaf.Count) * sizeof(uint64_t));
            if constexpr (HasValue) {
               std::memcpy(left.Values.data() + left.Count, leaf.Values.data(),
                  size_t(leaf.Count) * sizeof(uint32_t));
            }
            left.Count = uint16_t(left.Count + leaf.Count);
            parent.Sizes[slot - 1] += parent.Sizes[slot];
            free_leaf(node);
            erase_slot = slot;
         }
      }

      for (int depth = Height - 2; (depth >= 0) and (erase_slot >= 0); --depth) {
         const uint32_t parent_id = path[depth].Node;
         auto &parent = internals[parent_id];
         erase_from_internal(parent, erase_slot);
         erase_slot = -1;

         if (depth IS 0) {
            if (parent.Count IS 1) {
               Root = parent.Children[0];
               free_internal(parent_id);
               --Height;
            }
            break;
         }

         if (parent.Count >= MIN_INTERNAL) break;

         const uint32_t gp_id = path[depth - 1].Node;
         const int gp_slot = path[depth - 1].Slot;
         auto &gp = internals[gp_id];
         if (gp_slot + 1 < gp.Count) {
            const uint32_t right_id = gp.Children[gp_slot + 1];
            auto &right = internals[right_id];
            if (right.Count > MIN_INTERNAL) {
               const int move = (right.Count - parent.Count) / 2;
               const uint64_t new_sep = right.Seps[move - 1];
               uint32_t moved_size = 0;
               for (int i=0; i < move; ++i) moved_size += right.Sizes[i];
               parent.Seps[parent.Count - 1] = gp.Seps[gp_slot];
               if (move > 1) {
                  std::memcpy(parent.Seps + parent.Count, right.Seps, size_t(move - 1) * sizeof(uint64_t));
               }
               std::memcpy(parent.Sizes + parent.Count, right.Sizes, size_t(move) * sizeof(uint32_t));
               std::memcpy(parent.Children + parent.Count, right.Children, size_t(move) * sizeof(uint32_t));
               if (right.Count - 1 - move > 0) {
                  std::memmove(right.Seps, right.Seps + move, size_t(right.Count - 1 - move) * sizeof(uint64_t));
               }
               std::memmove(right.Sizes, right.Sizes + move, size_t(right.Count - move) * sizeof(uint32_t));
               std::memmove(right.Children, right.Children + move, size_t(right.Count - move) * sizeof(uint32_t));
               parent.Count = uint16_t(parent.Count + move);
               right.Count = uint16_t(right.Count - move);
               gp.Seps[gp_slot] = new_sep;
               gp.Sizes[gp_slot] += moved_size;
               gp.Sizes[gp_slot + 1] -= moved_size;
               break;
            }
            parent.Seps[parent.Count - 1] = gp.Seps[gp_slot];
            if (right.Count > 1) {
               std::memcpy(parent.Seps + parent.Count, right.Seps, size_t(right.Count - 1) * sizeof(uint64_t));
            }
            std::memcpy(parent.Sizes + parent.Count, right.Sizes, size_t(right.Count) * sizeof(uint32_t));
            std::memcpy(parent.Children + parent.Count, right.Children, size_t(right.Count) * sizeof(uint32_t));
            parent.Count = uint16_t(parent.Count + right.Count);
            gp.Sizes[gp_slot] += gp.Sizes[gp_slot + 1];
            free_internal(right_id);
            erase_slot = gp_slot + 1;
         }
         else {
            assert(gp_slot > 0);
            const uint32_t left_id = gp.Children[gp_slot - 1];
            auto &left = internals[left_id];
            if (left.Count > MIN_INTERNAL) {
               const int move = (left.Count - parent.Count) / 2;
               const int left_keep = left.Count - move;
               const uint64_t new_sep = left.Seps[left_keep - 1];
               uint32_t moved_size = 0;
               for (int i=left_keep; i < left.Count; ++i) moved_size += left.Sizes[i];
               if (parent.Count > 1) {
                  std::memmove(parent.Seps + move, parent.Seps, size_t(parent.Count - 1) * sizeof(uint64_t));
               }
               parent.Seps[move - 1] = gp.Seps[gp_slot - 1];
               if (move > 1) {
                  std::memcpy(parent.Seps, left.Seps + left_keep, size_t(move - 1) * sizeof(uint64_t));
               }
               std::memmove(parent.Sizes + move, parent.Sizes, size_t(parent.Count) * sizeof(uint32_t));
               std::memmove(parent.Children + move, parent.Children, size_t(parent.Count) * sizeof(uint32_t));
               std::memcpy(parent.Sizes, left.Sizes + left_keep, size_t(move) * sizeof(uint32_t));
               std::memcpy(parent.Children, left.Children + left_keep, size_t(move) * sizeof(uint32_t));
               left.Count = uint16_t(left_keep);
               parent.Count = uint16_t(parent.Count + move);
               gp.Seps[gp_slot - 1] = new_sep;
               gp.Sizes[gp_slot - 1] -= moved_size;
               gp.Sizes[gp_slot] += moved_size;
               break;
            }
            left.Seps[left.Count - 1] = gp.Seps[gp_slot - 1];
            if (parent.Count > 1) {
               std::memcpy(left.Seps + left.Count, parent.Seps, size_t(parent.Count - 1) * sizeof(uint64_t));
            }
            std::memcpy(left.Sizes + left.Count, parent.Sizes, size_t(parent.Count) * sizeof(uint32_t));
            std::memcpy(left.Children + left.Count, parent.Children, size_t(parent.Count) * sizeof(uint32_t));
            left.Count = uint16_t(left.Count + parent.Count);
            gp.Sizes[gp_slot - 1] += gp.Sizes[gp_slot];
            free_internal(parent_id);
            erase_slot = gp_slot;
         }
      }
   }

   uint64_t select_key(size_t Rank) const {
      assert(Rank < Total);
      const auto *internals = Internals.data();
      uint32_t node = Root;
      for (int level = Height - 1; level > 0; --level) {
         const auto &in = internals[node];
         int i = 0;
         while (Rank >= in.Sizes[i]) Rank -= in.Sizes[i++];
         node = in.Children[i];
      }
      return Leaves.data()[node].Keys[Rank];
   }

   uint32_t select_value(size_t Rank) const requires HasValue {
      assert(Rank < Total);
      const auto *internals = Internals.data();
      uint32_t node = Root;
      for (int level = Height - 1; level > 0; --level) {
         const auto &in = internals[node];
         int i = 0;
         while (Rank >= in.Sizes[i]) Rank -= in.Sizes[i++];
         node = in.Children[i];
      }
      return Leaves.data()[node].Values.data()[Rank];
   }
};

// Exact sliding whole-pixel rank selection for LUMINANCE and ALPHA modes.
// ReadSample(TX, TY) returns { uint32_t ordered_key, uint32_t packed_pixel }.

template<class Read, class Rank, class Write>
void huang_pixels(const area &Output, const footprint &Kernel, std::span<uint64_t> Scratch, Read ReadSample,
   Rank RankAt, Write WriteSample)
{
   if ((Output.Width <= 0) or (Output.Height <= 0)) return;
   const int rx = Kernel.span(0), ry = Kernel.radius_y();
   const int min_x = Output.Left - rx;
   assert(size_t(Output.Width) + size_t(2 * rx) < (1u << 24));

   order_tree<true> tree(Scratch, Kernel.samples());

   const auto make_key = [min_x, ry](uint32_t Key, int TX, int DY) -> uint64_t {
      return (uint64_t(Key) << 32) | (uint32_t(DY + ry) << 24) | uint32_t(TX - min_x);
   };

   for (int row=0; row < Output.Height; ++row) {
      const int y = Output.Top + row;
      tree.clear();
      for (int dy=-ry; dy <= ry; ++dy) {
         const int span = Kernel.span(dy);
         for (int dx=-span; dx <= span; ++dx) {
            const int tx = Output.Left + dx;
            const auto [key, pixel] = ReadSample(tx, y + dy);
            tree.insert(make_key(key, tx, dy), pixel);
         }
      }

      for (int dx=0; dx < Output.Width; ++dx) {
         const int x = Output.Left + dx;
         if (dx) {
            for (int dy=-ry; dy <= ry; ++dy) {
               const int span = Kernel.span(dy);
               const int leave_x = x - 1 - span;
               const int enter_x = x + span;
               const auto [leave_key, leave_pixel] = ReadSample(leave_x, y + dy);
               (void)leave_pixel;
               tree.remove(make_key(leave_key, leave_x, dy));
               const auto [enter_key, enter_pixel] = ReadSample(enter_x, y + dy);
               tree.insert(make_key(enter_key, enter_x, dy), enter_pixel);
            }
         }
         WriteSample(x, y, tree.select_value(RankAt(x, y)));
      }
   }
}

// Exact sliding floating-point rank selection for SCALAR_F32 inputs.  Non-finite taps are excluded.

template<class Read, class PercentileAt, class Write>
void huang_scalar(const area &Output, const footprint &Kernel, std::span<uint64_t> Scratch, Read ReadSample,
   PercentileAt Percentile, Write WriteSample)
{
   if ((Output.Width <= 0) or (Output.Height <= 0)) return;
   const int rx = Kernel.span(0), ry = Kernel.radius_y();
   const int min_x = Output.Left - rx;
   assert(size_t(Output.Width) + size_t(2 * rx) < (1u << 24));

   order_tree<false> tree(Scratch, Kernel.samples());

   const auto make_key = [min_x, ry](float Value, int TX, int DY) -> uint64_t {
      return (uint64_t(float_to_ordered_key(Value)) << 32) | (uint32_t(DY + ry) << 24) | uint32_t(TX - min_x);
   };

   for (int row=0; row < Output.Height; ++row) {
      const int y = Output.Top + row;
      tree.clear();
      for (int dy=-ry; dy <= ry; ++dy) {
         const int span = Kernel.span(dy);
         for (int dx=-span; dx <= span; ++dx) {
            const int tx = Output.Left + dx;
            const float value = ReadSample(tx, y + dy);
            if (std::isfinite(value)) tree.insert(make_key(value, tx, dy));
         }
      }

      for (int dx=0; dx < Output.Width; ++dx) {
         const int x = Output.Left + dx;
         if (dx) {
            for (int dy=-ry; dy <= ry; ++dy) {
               const int span = Kernel.span(dy);
               const int leave_x = x - 1 - span;
               const int enter_x = x + span;
               const float leave_val = ReadSample(leave_x, y + dy);
               if (std::isfinite(leave_val)) tree.remove(make_key(leave_val, leave_x, dy));
               const float enter_val = ReadSample(enter_x, y + dy);
               if (std::isfinite(enter_val)) tree.insert(make_key(enter_val, enter_x, dy));
            }
         }
         const size_t count = tree.size();
         if (not count) WriteSample(x, y, std::numeric_limits<float>::quiet_NaN());
         else {
            const uint64_t selected = tree.select_key(percentile_rank_index(Percentile(x, y), count));
            WriteSample(x, y, ordered_key_to_float(uint32_t(selected >> 32)));
         }
      }
   }
}

} // namespace percentile_rank
