// Copyright Paul Manias (c) 2026.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include "filter_blur_sampling.h"

namespace slope_blur {

using vector_field = filter_blur::source<float, 2>;
using vector = std::array<double, 2>;

// Scale before multiplying so even a height times a gradient beyond DBL_MAX has a finite projection.

inline vector project_normal(double X, double Y, double Height)
{
   const double peak = std::max(std::abs(X), std::abs(Y));
   if ((Height IS 0) or (peak IS 0)) return {};
   double z = 1;
   if (peak > 1.0 / Height) {
      X /= peak;
      Y /= peak;
      z = (1.0 / Height) / peak;
   }
   else {
      X *= Height;
      Y *= Height;
   }
   // Reserve two rounding units so a saturated slope remains strictly shorter than one.
   const double scale = (1.0 - 2 * std::numeric_limits<double>::epsilon()) / std::sqrt(X * X + Y * Y + z * z);
   return { X * scale, Y * scale };
}

struct projection {
   double Height, XX, XY, YX, YY;
   bool Gradient;

   vector operator()(vector V) const {
      if (Gradient) V = project_normal(V[0], V[1], Height);
      return { XX * V[0] + XY * V[1], YX * V[0] + YY * V[1] };
   }
};

struct path {
   double Step;
   int Count;
   SBM Mode;
   bool Nearest;
   const projection *Project = nullptr;
};

// Split the integral offset out of the bilinear stencil.  Raw vector maps can move beyond the range of int.

template<class Channel, size_t N>
inline auto sample_at(const filter_blur::source<Channel, N> &Source, double X, double Y, bool Nearest)
{
   if (Nearest) return filter_blur::read<false>(Source, int64_t(std::floor(X + 0.5)), int64_t(std::floor(Y + 0.5)));
   const auto x = std::floor(X), y = std::floor(Y);
   return filter_blur::interpolate<false, false>(Source, int64_t(x), int64_t(y), filter_blur::bilinear(X - x, Y - y));
}

struct ranking {
   PRM Mode = PRM::COMPONENTS;
   std::array<int, 4> Channels = { 0, 1, 2, 3 };
   bool Linear = true;

   double key(const std::array<double, 4> &Pixel) const {
      const double alpha = Pixel[Channels[3]];
      if ((Mode IS PRM::ALPHA) or (alpha IS 0)) return alpha;
      auto light = [&](int C) {
         const double value = Pixel[Channels[C]];
         if (Linear) return value;
         const double unit = value / alpha;
         return alpha * ((unit <= 0.04045) ? unit / 12.92 : std::pow((unit + 0.055) / 1.055, 2.4));
      };
      return 0.2126 * light(0) + 0.7152 * light(1) + 0.0722 * light(2);
   }
};

// Trace the original input throughout.  A stopped path repeats its last sample for the remaining blur weight.

template<class Channel, size_t N>
inline auto evaluate(const filter_blur::source<Channel, N> &Source, const vector_field &Field,
   int X, int Y, const path &Path, const ranking &Rank = {})
{
   auto current = filter_blur::read<false>(Source, X, Y);
   auto result = current;
   double x = X, y = Y;
   auto wins = [&](double A, double B) { return (Path.Mode IS SBM::MIN) ? A < B : A > B; };
   for (int i = 0; i < Path.Count; ++i) {
      auto v = sample_at(Field, x, y, false).Value;
      if (Path.Project) v = (*Path.Project)(v);
      if ((v[0] IS 0) and (v[1] IS 0)) {
         if (Path.Mode IS SBM::BLUR) result.add(current, Path.Count - i);
         break;
      }
      x += Path.Step * v[0];
      y += Path.Step * v[1];
      if (not filter_addressable(x, y)) break;
      current = sample_at(Source, x, y, Path.Nearest);
      if (not current.Weight) continue;
      if (Path.Mode IS SBM::BLUR) result.add(current, 1);
      else if (not result.Weight) result = current;
      else {
         if constexpr (N IS 4) {
            if (Rank.Mode != PRM::COMPONENTS) {
               if (wins(Rank.key(current.Value), Rank.key(result.Value))) result = current;
               continue;
            }
         }
         for (size_t c = 0; c < N; ++c) {
            if (wins(current.Value[c], result.Value[c])) result.Value[c] = current.Value[c];
         }
      }
   }
   return result.result();
}

} // namespace slope_blur
