// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include "filter_blur_sampling.h"

constexpr int MOTION_BLUR_MAX_RADIUS = 512;
constexpr double MOTION_BLUR_IDENTITY_RADIUS = 1e-6;

namespace motion_blur {

using filter_blur::bilinear;
using filter_blur::interpolate;
using filter_blur::read;
using filter_blur::read_pixel;
using filter_blur::rect;
using filter_blur::sample;
using filter_blur::source;
using filter_blur::stencil;
using filter_blur::weighted_pixel;

struct knot_pair {
   double Distance, Weight;
   stencil Plus, Minus;
};

struct kernel {
   std::array<knot_pair, MOTION_BLUR_MAX_RADIUS + 1> Pairs;
   int Count = 0;
   int ReachX = 0, ReachY = 0;
   double Centre = 1.0;
   double Radius = 0.0;
   MBK Profile = MBK::GAUSSIAN;
   bool Horizontal = false, Vertical = false;
};

// DX and DY are the device-space half-support vector. Opposite directions use the same pair order.

inline bool build_kernel(kernel &Result, MBK Profile, double DX, double DY)
{
   const double radius = std::hypot(DX, DY);
   if ((not std::isfinite(radius)) or (radius > MOTION_BLUR_MAX_RADIUS)) return false;
   if ((Profile != MBK::BOX) and (Profile != MBK::GAUSSIAN)) return false;

   Result.Count = Result.ReachX = Result.ReachY = 0;
   Result.Centre = 1.0;
   Result.Radius = radius;
   Result.Profile = Profile;
   Result.Horizontal = (std::abs(DY) <= 1e-9 * std::abs(DX));
   Result.Vertical = (not Result.Horizontal) and (std::abs(DX) <= 1e-9 * std::abs(DY));
   if (radius < MOTION_BLUR_IDENTITY_RADIUS) return true;

   if ((DX < 0) or ((DX IS 0) and (DY < 0))) {
      DX = -DX;
      DY = -DY;
   }

   const bool gaussian = (Profile IS MBK::GAUSSIAN);
   const bool scaled = gaussian and (radius <= 3.0);
   const int whole = scaled ? 3 : int(radius);
   const double fraction = scaled ? 0.0 : radius - whole;
   const int count = whole + int(fraction > 0);
   const double centre = whole ? 1.0 : radius;
   double total = centre;
   for (int i = 1; i <= count; ++i) {
      const double distance = (i IS count) ? radius : (scaled ? i * (radius / 3.0) : double(i));
      const double segment = (i > whole) ? fraction * 0.5 : ((i IS whole) ? (1.0 + fraction) * 0.5 : 1.0);
      const double sigma_units = 3.0 * (distance / radius);
      const double weight = gaussian ? segment * std::exp(-0.5 * sigma_units * sigma_units) : segment;
      const double x = Result.Horizontal ? distance : (Result.Vertical ? 0.0 : distance * (DX / radius));
      const double y = Result.Vertical ? distance : (Result.Horizontal ? 0.0 : distance * (DY / radius));
      Result.Pairs[Result.Count++] = { distance, weight, bilinear(x, y), bilinear(-x, -y) };
      total += 2.0 * weight;
   }

   double paired_weight = 0.0;
   for (int i = 0; i < Result.Count; ++i) {
      auto &pair = Result.Pairs[i];
      pair.Weight /= total;
      paired_weight += 2.0 * pair.Weight;
      for (auto taps : { &pair.Plus, &pair.Minus }) {
         for (int j = 0; j < taps->Count; ++j) {
            Result.ReachX = std::max(Result.ReachX, std::abs(taps->Corners[j].X));
            Result.ReachY = std::max(Result.ReachY, std::abs(taps->Corners[j].Y));
         }
      }
   }
   Result.Centre = 1.0 - paired_weight;
   return true;
}

// Include the plan's one-pixel bilinear guard on top of the outermost corner of the second pass.

inline bool pass1_rect(const rect &Output, const kernel &Second, rect &Result)
{
   const int pad_x = Second.ReachX + 1, pad_y = Second.ReachY + 1;
   constexpr int low = std::numeric_limits<int>::min(), high = std::numeric_limits<int>::max();
   if ((Output.left < low + pad_x) or (Output.top < low + pad_y) or
       (Output.right > high - pad_x) or (Output.bottom > high - pad_y)) return false;

   Result = { Output.left - pad_x, Output.top - pad_y, Output.right + pad_x, Output.bottom + pad_y };
   return true;
}

template<size_t N, class Read, class Interpolate>
inline sample<N> accumulate(const kernel &Kernel, Read Centre, Interpolate Pair)
{
   sample<N> result{ {}, 0.0 };
   result.add(Centre(), Kernel.Centre);
   for (int i = 0; i < Kernel.Count; ++i) {
      const auto &pair = Kernel.Pairs[i];
      auto value = Pair(pair.Minus);
      value.add(Pair(pair.Plus), 1.0);
      result.add(value, pair.Weight);
   }
   return result;
}

template<bool Interior, bool PreserveWeight = false, class Channel, size_t N>
inline auto convolve(const source<Channel, N> &Source, const kernel &Kernel, int64_t X, int64_t Y)
{
   return accumulate<N>(Kernel, [&] { return read<Interior>(Source, X, Y); },
      [&](const stencil &Tap) { return interpolate<Interior, PreserveWeight>(Source, X, Y, Tap); })
      .template output<PreserveWeight>();
}

// Evaluate the major pass at the minor pass's bilinear corners with the same kernel throughout the footprint.

template<class Channel, size_t N>
inline auto convolve_local(const source<Channel, N> &Source, const kernel &First, const kernel &Second,
   int X, int Y)
{
   if (not Second.Count) return convolve<false>(Source, First, X, Y);

   auto read_major = [&](int64_t Column, int64_t Row) {
      constexpr bool preserve_weight = std::is_floating_point_v<Channel>;
      const auto pixel = convolve<false, preserve_weight>(Source, First, Column, Row);
      if constexpr (preserve_weight) return read_pixel<weighted_pixel<N>, N>(&pixel);
      else return read_pixel<float, N>(pixel.data());
   };

   return accumulate<N>(Second, [&] { return read_major(X, Y); }, [&](const stencil &Tap) {
      sample<N> result{ {}, 0.0 };
      for (int i = 0; i < Tap.Count; ++i) {
         const auto &corner = Tap.Corners[i];
         result.add(read_major(int64_t(X) + corner.X, int64_t(Y) + corner.Y), corner.Weight);
      }
      return result;
   }).result();
}

// Large axial Gaussian kernels have integral knots and at most one fractional pair. Small kernels keep
// the general stencil loop, with one-dimensional interpolation along the active axis.

template<bool Interior, bool Vertical, bool PreserveWeight, class Channel, size_t N>
inline auto gaussian_axis(const source<Channel, N> &Source, const kernel &Kernel, int X, int Y)
{
   sample<N> result{ {}, 0.0 };
   result.add(read<Interior>(Source, X, Y), Kernel.Centre);
   const int whole = int(Kernel.Radius);
   for (int i = 0; i < whole; ++i) {
      const int64_t step = i + 1;
      const int64_t dx = Vertical ? 0 : step, dy = Vertical ? step : 0;
      auto value = read<Interior>(Source, X - dx, Y - dy);
      value.add(read<Interior>(Source, X + dx, Y + dy), 1.0);
      result.add(value, Kernel.Pairs[i].Weight);
   }
   if (Kernel.Count > whole) {
      const auto &pair = Kernel.Pairs[whole];
      auto value = interpolate<Interior, PreserveWeight>(Source, X, Y, pair.Minus);
      value.add(interpolate<Interior, PreserveWeight>(Source, X, Y, pair.Plus), 1.0);
      result.add(value, pair.Weight);
   }
   return result.template output<PreserveWeight>();
}

template<int Axis = 0, bool PreserveWeight = false, class Channel, size_t N, class Store>
void direct_pass(const source<Channel, N> &Source, const kernel &Kernel, const rect &Output, Store Write)
{
   const auto &r = Source.Region;
   auto evaluate = [&]<bool Interior>(int X, int Y) {
      if constexpr (Axis IS 0) Write(X, Y, convolve<Interior, PreserveWeight>(Source, Kernel, X, Y));
      else Write(X, Y, gaussian_axis<Interior, Axis IS 2, PreserveWeight>(Source, Kernel, X, Y));
   };
   for (int y = Output.top; y < Output.bottom; ++y) {
      int first = Output.right, last = Output.right;
      if ((int64_t(y) - Kernel.ReachY >= r.top) and (int64_t(y) + Kernel.ReachY < r.bottom)) {
         first = int(std::clamp(int64_t(r.left) + Kernel.ReachX, int64_t(Output.left), int64_t(Output.right)));
         last = int(std::clamp(int64_t(r.right) - Kernel.ReachX, int64_t(first), int64_t(Output.right)));
         if (auto resolver = Source.Resolver; resolver and (first < last)) {
            // The transformed domain is convex. The tap rectangle is inside if its four corners are inside.
            auto inside = [&](int X) {
               const auto left = int64_t(X) - Kernel.ReachX, right = int64_t(X) + Kernel.ReachX;
               const auto top = int64_t(y) - Kernel.ReachY, bottom = int64_t(y) + Kernel.ReachY;
               return resolver->inside(left, top) and resolver->inside(left, bottom) and
                  resolver->inside(right, top) and resolver->inside(right, bottom);
            };

            // Find a candidate span by intersecting the four corner trajectories with each normalised axis.
            double low = first, high = last - 1;
            const double nx = resolver->IXY * y + resolver->IX0, ny = resolver->IYY * y + resolver->IY0;
            const double dx = std::abs(resolver->IXX) * Kernel.ReachX + std::abs(resolver->IXY) * Kernel.ReachY;
            const double dy = std::abs(resolver->IYX) * Kernel.ReachX + std::abs(resolver->IYY) * Kernel.ReachY;
            if (resolver->intersect_axis(resolver->IXX, nx - dx, low, high) and
                resolver->intersect_axis(resolver->IXX, nx + dx, low, high) and
                resolver->intersect_axis(resolver->IYX, ny - dy, low, high) and
                resolver->intersect_axis(resolver->IYX, ny + dy, low, high)) {
               first = int(std::ceil(low));
               last = int(std::floor(high)) + 1;
               if ((first < last) and (not inside(first))) ++first;
               if ((first < last) and (not inside(last - 1))) --last;
               if ((first >= last) or (not inside(first)) or (not inside(last - 1))) first = last = Output.right;
            }
            else first = last = Output.right;
         }
      }

      int x = Output.left;
      for (; x < first; ++x) evaluate.template operator()<false>(x, y);
      for (; x < last; ++x) evaluate.template operator()<true>(x, y);
      for (; x < Output.right; ++x) evaluate.template operator()<false>(x, y);
   }
}

// Two stacks keep cumulative sums in opposite directions. Expiring a large float drops its sum without subtraction.
// Only the oldest stack needs cumulative entries, while the newest keeps its samples and current sum.

template<size_t N>
class box_window {
   static constexpr int CAPACITY = 2 * MOTION_BLUR_MAX_RADIUS - 1;
   std::array<sample<N>, CAPACITY> Front, Back;
   int FrontCount = 0, BackCount = 0;
   sample<N> BackSum{ {}, 0.0 };

public:
   void reset() {
      FrontCount = BackCount = 0;
      BackSum = { {}, 0.0 };
   }

   void push(const sample<N> &Value) {
      Back[BackCount++] = Value;
      BackSum.add(Value, 1.0);
   }

   void pop() {
      if (not FrontCount) {
         sample<N> sum{ {}, 0.0 };
         while (BackCount) {
            sum.add(Back[--BackCount], 1.0);
            Front[FrontCount++] = sum;
         }
         BackSum = { {}, 0.0 };
      }
      --FrontCount;
   }

   sample<N> sum() const {
      auto result = BackSum;
      if (FrontCount) result.add(Front[FrontCount - 1], 1.0);
      return result;
   }
};

template<bool Vertical, bool PreserveWeight, class Channel, size_t N, class Store>
void box_pass(const source<Channel, N> &Source, const kernel &Kernel, const rect &Output, Store Write)
{
   const int whole = int(Kernel.Radius);
   const bool fractional = Kernel.Count > whole;
   const auto &inner = Kernel.Pairs[whole - 1];
   const auto &outer = Kernel.Pairs[Kernel.Count - 1];
   const int first = Vertical ? Output.top : Output.left, end = Vertical ? Output.bottom : Output.right;
   const int first_line = Vertical ? Output.left : Output.top, end_line = Vertical ? Output.right : Output.bottom;
   box_window<N> window;
   for (int line = first_line; line < end_line; ++line) {
      auto pixel = [&](int64_t Index) {
         return Vertical ? read<false>(Source, line, Index) : read<false>(Source, Index, line);
      };
      window.reset();
      for (int64_t i = int64_t(first) - whole + 1; i < int64_t(first) + whole; ++i) window.push(pixel(i));

      for (int i = first; i < end; ++i) {
         const int64_t index = i;
         const int x = Vertical ? line : i, y = Vertical ? i : line;
         const auto right = pixel(index + whole);
         sample<N> result{ {}, 0.0 };
         result.add(window.sum(), 0.5 / Kernel.Radius);
         result.add(pixel(index - whole), inner.Weight);
         result.add(right, inner.Weight);
         if (fractional) {
            result.add(interpolate<false, PreserveWeight>(Source, x, y, outer.Minus), outer.Weight);
            result.add(interpolate<false, PreserveWeight>(Source, x, y, outer.Plus), outer.Weight);
         }
         Write(x, y, result.template output<PreserveWeight>());
         if (i + 1 < end) {
            window.pop();
            window.push(right);
         }
      }
   }
}

// Write receives scene coordinates and the filtered pixel. Intermediate numerical passes also store its valid weight.

template<bool PreserveWeight = false, class Channel, size_t N, class Store>
void pass(const source<Channel, N> &Source, const kernel &Kernel, const rect &Output, Store Write)
{
   if ((Output.left >= Output.right) or (Output.top >= Output.bottom)) return;
   if ((Kernel.Profile IS MBK::BOX) and (Kernel.Radius >= 1.0) and (not Source.Resolver)) {
      if (Kernel.Horizontal) return box_pass<false, PreserveWeight>(Source, Kernel, Output, Write);
      if (Kernel.Vertical) return box_pass<true, PreserveWeight>(Source, Kernel, Output, Write);
   }
   if ((Kernel.Profile IS MBK::GAUSSIAN) and (Kernel.Radius >= 3.0) and (not Source.Resolver)) {
      if (Kernel.Horizontal) return direct_pass<1, PreserveWeight>(Source, Kernel, Output, Write);
      if (Kernel.Vertical) return direct_pass<2, PreserveWeight>(Source, Kernel, Output, Write);
   }
   direct_pass<0, PreserveWeight>(Source, Kernel, Output, Write);
}

} // namespace motion_blur
