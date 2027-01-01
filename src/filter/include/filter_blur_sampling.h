// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <array>
#include "filter_sampling.h"

namespace filter_blur {

using rect = TClipRectangle<int>;

struct corner {
   int X, Y;
   double Weight;
};

struct stencil {
   std::array<corner, 4> Corners;
   int Count = 0;
};

// Precompute the nonzero bilinear corners in sample-index coordinates. Axis-aligned knots use one or two reads.

inline stencil bilinear(double X, double Y)
{
   stencil result{};
   const int x = int(std::floor(X)), y = int(std::floor(Y));
   const double tx = X - x, ty = Y - y;
   result.Corners[result.Count++] = { x, y, (1.0 - tx) * (1.0 - ty) };
   if (tx > 0) result.Corners[result.Count++] = { x + 1, y, tx * (1.0 - ty) };
   if (ty > 0) result.Corners[result.Count++] = { x, y + 1, (1.0 - tx) * ty };
   if ((tx > 0) and (ty > 0)) result.Corners[result.Count++] = { x + 1, y + 1, tx * ty };
   return result;
}

// Store the average and its weight separately so small weighted sums keep the precision of the original value.

template<size_t N>
struct weighted_pixel {
   std::array<float, N> Value;
   float Weight;
};

// Data points to the pixel at OriginX, OriginY. Stride counts Channel elements. Byte samples use the premultiplied
// bitmap's native channel order and 0..255 scale, which float4 scratch buffers preserve.

template<class Channel, size_t Components>
struct source {
   static constexpr bool HAS_WEIGHTS = std::is_same_v<Channel, weighted_pixel<Components>>;
   static constexpr size_t PIXEL_ELEMENTS = HAS_WEIGHTS ? 1 : Components;
   const Channel *Data;
   std::ptrdiff_t Stride;
   int OriginX, OriginY;
   rect Region;
   FEM Edge;
   const filter_tap_resolver *Resolver = nullptr;

   const Channel *pixel(int64_t X, int64_t Y) const {
      return Data + (Y - OriginY) * Stride + (X - OriginX) * std::ptrdiff_t(PIXEL_ELEMENTS);
   }

   const Channel *address(int64_t X, int64_t Y) const {
      const auto &r = Region;
      if (Resolver) {
         if (not Resolver->resolve(X, Y, r.left, r.top, r.right, r.bottom)) return nullptr;
         if ((X < r.left) or (X >= r.right) or (Y < r.top) or (Y >= r.bottom)) return nullptr;
      }
      else {
         // Address relative to the region so that negative scene indices cannot collide with the missing-tap sentinel.
         X = filter_edge_index(X - r.left, int64_t(0), int64_t(r.right) - r.left, Edge);
         Y = filter_edge_index(Y - r.top, int64_t(0), int64_t(r.bottom) - r.top, Edge);
         if ((X < 0) or (Y < 0)) return nullptr;
         X += r.left;
         Y += r.top;
      }
      return pixel(X, Y);
   }
};

template<size_t Components>
struct sample {
   std::array<double, Components> Value{};
   double Weight = 1.0;

   void add(const sample &Other, double Scale) {
      for (size_t c = 0; c < Components; ++c) Value[c] += Other.Value[c] * Scale;
      Weight += Other.Weight * Scale;
   }

   void normalise() {
      if (Weight > 0.0) {
         for (auto &value : Value) value /= Weight;
         Weight = 1.0;
      }
   }

   std::array<float, Components> result() const {
      std::array<float, Components> output;
      for (size_t c = 0; c < Components; ++c) {
         const double value = Weight > 0.0 ? Value[c] / Weight : std::numeric_limits<double>::quiet_NaN();
         constexpr double max_float = std::numeric_limits<float>::max();
         // A weighted average at FLT_MAX can round slightly above it in double precision.
         constexpr double round_limit = max_float * (1.0 + std::numeric_limits<float>::epsilon() * 0.25);
         output[c] = std::abs(value) < round_limit ? float(std::clamp(value, -max_float, max_float)) + 0.0f :
            INVALID_FILTER_SAMPLE;
      }
      return output;
   }

   template<bool PreserveWeight>
   auto output() const {
      if constexpr (PreserveWeight) {
         return weighted_pixel<Components>{ Weight > 0.0 ? result() : std::array<float, Components>{},
            float(Weight) };
      }
      else return result();
   }
};

template<class Channel, size_t N>
inline sample<N> read_pixel(const Channel *Pixel)
{
   sample<N> result;
   if constexpr (source<Channel, N>::HAS_WEIGHTS) {
      result.Weight = Pixel->Weight;
      for (size_t c = 0; c < N; ++c) result.Value[c] = Pixel->Value[c] * result.Weight;
   }
   else if constexpr (std::is_floating_point_v<Channel> and (N < 4)) {
      bool finite = true;
      for (size_t c = 0; c < N; ++c) finite &= std::isfinite(Pixel[c]);
      result.Weight = finite;
      for (size_t c = 0; c < N; ++c) result.Value[c] = finite ? Pixel[c] : 0.0;
   }
   else for (size_t c = 0; c < N; ++c) result.Value[c] = Pixel[c];
   return result;
}

template<bool Interior, class Channel, size_t N>
inline sample<N> read(const source<Channel, N> &Source, int64_t X, int64_t Y)
{
   if constexpr (Interior) return read_pixel<Channel, N>(Source.pixel(X, Y));
   else if (auto pixel = Source.address(X, Y)) return read_pixel<Channel, N>(pixel);
   else return {}; // Missing pixels are transparent zero with full weight.
}

template<bool Interior, bool PreserveWeight, class Channel, size_t N>
inline sample<N> interpolate(const source<Channel, N> &Source, int64_t X, int64_t Y, const stencil &Tap)
{
   if (Tap.Count IS 1) return read<Interior>(Source, X + Tap.Corners[0].X, Y + Tap.Corners[0].Y);

   sample<N> result{ {}, 0.0 };
   for (int i = 0; i < Tap.Count; ++i) {
      const auto &corner = Tap.Corners[i];
      result.add(read<Interior>(Source, X + corner.X, Y + corner.Y), corner.Weight);
   }
   if constexpr ((not PreserveWeight) and (not source<Channel, N>::HAS_WEIGHTS)) result.normalise();
   return result;
}

} // namespace filter_blur
