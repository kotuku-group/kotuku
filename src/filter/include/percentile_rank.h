// Copyright Paul Manias (c) 2026.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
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

} // namespace percentile_rank
