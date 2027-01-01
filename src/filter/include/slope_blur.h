// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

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

// Share the integral coordinates and fractions between the source and the next field lookup.  Raw vector maps
// can move beyond the range of int, so even the checked path needs 64-bit indices.

struct position {
   int64_t X, Y;
   double TX, TY;

   position(double Px, double Py) {
      const double x = std::floor(Px), y = std::floor(Py);
      X = int64_t(x);
      Y = int64_t(y);
      TX = Px - x;
      TY = Py - y;
   }

   template<class Channel, size_t N>
   bool covered(const filter_blur::source<Channel, N> &Source) const {
      const auto &r = Source.Region;
      return (not Source.Resolver) and (X >= r.left) and (Y >= r.top) and (X + 1 < r.right) and (Y + 1 < r.bottom);
   }
};

// Only edge taps and invalid numerical samples need the general weighted sampler.

template<class Channel, size_t N>
inline auto checked_sample(const filter_blur::source<Channel, N> &Source, const position &P)
{
   return filter_blur::interpolate<false, false>(Source, P.X, P.Y, filter_blur::bilinear(P.TX, P.TY));
}

template<class Real, class Channel, size_t N>
inline std::array<Real, N> bilinear(const filter_blur::source<Channel, N> &Source, const position &P)
{
   const auto top = Source.pixel(P.X, P.Y);
   const auto bottom = top + Source.Stride;
   const Real tx = Real(P.TX), ty = Real(P.TY);
   std::array<Real, N> value;
   for (size_t c = 0; c < N; ++c) {
      const Real a = Real(top[c]) + tx * (Real(top[c + N]) - Real(top[c]));
      const Real b = Real(bottom[c]) + tx * (Real(bottom[c + N]) - Real(bottom[c]));
      value[c] = a + ty * (b - a);
   }
   return value;
}

// Field entries are finite.  Widen before subtraction so opposite FLT_MAX vectors cannot overflow.

template<bool Interior>
inline vector direction(const vector_field &Field, const position &P)
{
   if constexpr (not Interior) {
      if (not P.covered(Field)) return checked_sample(Field, P).Value;
   }
   return bilinear<double>(Field, P);
}

using colour = std::array<float, 4>;

template<bool Interior, bool Nearest, class Channel, size_t N>
inline auto sample_at(const filter_blur::source<Channel, N> &Source, const position &P)
{
   if constexpr (N IS 4) {
      if constexpr (Nearest) {
         const auto x = P.X + (P.TX >= 0.5), y = P.Y + (P.TY >= 0.5);
         const auto pixel = Interior ? Source.pixel(x, y) : Source.address(x, y);
         if (not pixel) return colour{};
         return colour{ float(pixel[0]), float(pixel[1]), float(pixel[2]), float(pixel[3]) };
      }
      else {
         if constexpr (not Interior) {
            if (not P.covered(Source)) return checked_sample(Source, P).result();
         }
         return bilinear<float>(Source, P);
      }
   }
   else {
      if constexpr (Nearest) return filter_blur::read<Interior>(Source, P.X + (P.TX >= 0.5), P.Y + (P.TY >= 0.5));
      else {
         if constexpr (not Interior) {
            if (not P.covered(Source)) return checked_sample(Source, P);
         }
         const auto value = bilinear<double>(Source, P);
         for (auto v : value) {
            if (not std::isfinite(v)) return checked_sample(Source, P);
         }
         return filter_blur::sample<N>{ value };
      }
   }
}

struct ranking {
   PRM Mode = PRM::COMPONENTS;
   std::array<int, 4> Channels = { 0, 1, 2, 3 };
   bool Linear = true;

   static double linearise(double Unit) {
      static const auto table = [] {
         std::array<double, 1025> values;
         for (size_t i = 0; i < values.size(); ++i) values[i] = filter_srgb_to_linear_unclamped(double(i) / 1024);
         return values;
      }();
      const double index = std::clamp(Unit, 0.0, 1.0) * 1024;
      const int i = std::min(int(index), 1023);
      return table[i] + (index - i) * (table[i + 1] - table[i]);
   }

   // On the power curve the interpolation error is bounded by max |f''| / (8 * 1024^2), below 3.7e-7.
   // The interval spanning the linear breakpoint peaks at 0.04045 with error below 4e-7.
   static constexpr double LOOKUP_ERROR = 5e-7;

   template<PRM Order, bool LinearRGB, bool Exact = false>
   double key(const colour &Pixel) const {
      const double alpha = Pixel[Channels[3]];
      if ((Order IS PRM::ALPHA) or (alpha IS 0)) return alpha;
      auto light = [&](int C) {
         const double value = Pixel[Channels[C]];
         if constexpr (LinearRGB) return value;
         else if constexpr (Exact) return alpha * filter_srgb_to_linear_unclamped(value / alpha);
         else return alpha * linearise(value / alpha);
      };
      return 0.2126 * light(0) + 0.7152 * light(1) + 0.0722 * light(2);
   }
};

// Trace the original input throughout.  A stopped path repeats its last sample for the remaining blur weight.

template<bool Interior, bool Nearest, bool Project, SBM Mode, PRM Order, bool LinearRGB, class Channel, size_t N>
inline std::array<float, N> trace(const filter_blur::source<Channel, N> &Source, const vector_field &Field,
   int X, int Y, const path &Path, const ranking &Rank)
{
   double x = X, y = Y;
   position p(x, y);
   auto current = sample_at<Interior, true>(Source, p);
   auto result = current;
   auto wins = [](auto A, auto B) { return (Mode IS SBM::MIN) ? A < B : A > B; };
   double best_key = 0;
   if constexpr (Order != PRM::COMPONENTS) best_key = Rank.key<Order, LinearRGB>(result);
   for (int i = 0; i < Path.Count; ++i) {
      auto v = direction<Interior>(Field, p);
      if constexpr (Project) v = (*Path.Project)(v);
      if ((v[0] IS 0) and (v[1] IS 0)) {
         if constexpr (Mode IS SBM::BLUR) {
            if constexpr (N IS 4) {
               for (size_t c = 0; c < N; ++c) result[c] += current[c] * (Path.Count - i);
            }
            else result.add(current, Path.Count - i);
         }
         break;
      }
      x += Path.Step * v[0];
      y += Path.Step * v[1];
      if constexpr (not Interior) {
         if (not filter_addressable(x, y)) {
            if constexpr ((N IS 4) and (Mode IS SBM::BLUR)) {
               for (auto &value : result) value /= i + 1;
               return result;
            }
            break;
         }
      }
      p = position(x, y);
      current = sample_at<Interior, Nearest>(Source, p);
      if constexpr (N IS 4) {
         if constexpr (Mode IS SBM::BLUR) {
            for (size_t c = 0; c < N; ++c) result[c] += current[c];
         }
         else if constexpr (Order != PRM::COMPONENTS) {
            const double key = Rank.key<Order, LinearRGB>(current);
            bool better = wins(key, best_key);
            if constexpr ((Order IS PRM::LUMINANCE) and (not LinearRGB)) {
               // Luminance weights sum to one.  Both lookup errors scale with premultiplied alpha.
               const int alpha = Rank.Channels[3];
               const double bound = ranking::LOOKUP_ERROR * (double(current[alpha]) + result[alpha]);
               if (std::abs(key - best_key) <= bound) {
                  if (current IS result) continue;
                  better = wins(Rank.key<Order, LinearRGB, true>(current), Rank.key<Order, LinearRGB, true>(result));
               }
            }
            if (better) {
               best_key = key;
               result = current;
            }
         }
         else {
            for (size_t c = 0; c < N; ++c) {
               if (wins(current[c], result[c])) result[c] = current[c];
            }
         }
      }
      else if (current.Weight) {
         if constexpr (Mode IS SBM::BLUR) result.add(current, 1);
         else if (not result.Weight) result = current;
         else {
            for (size_t c = 0; c < N; ++c) {
               if (wins(current.Value[c], result.Value[c])) result.Value[c] = current.Value[c];
            }
         }
      }
   }
   if constexpr (N IS 4) {
      if constexpr (Mode IS SBM::BLUR) {
         for (auto &value : result) value /= Path.Count + 1;
      }
      return result;
   }
   else return result.result();
}

// Select the two row kernels once per draw.  Only colour extrema need whole-pixel ranking.

template<bool Interior, class Channel, size_t N>
inline auto select_kernel(const filter_blur::source<Channel, N> &, const path &Path, const ranking &Rank)
{
   auto select = [&]<bool Nearest, bool Project, SBM Mode>() {
      if constexpr ((N IS 4) and (Mode != SBM::BLUR)) {
         if (Rank.Mode IS PRM::ALPHA) return &trace<Interior, Nearest, Project, Mode, PRM::ALPHA, true, Channel, N>;
         if (Rank.Mode IS PRM::LUMINANCE) {
            if (Rank.Linear) return &trace<Interior, Nearest, Project, Mode, PRM::LUMINANCE, true, Channel, N>;
            return &trace<Interior, Nearest, Project, Mode, PRM::LUMINANCE, false, Channel, N>;
         }
      }
      return &trace<Interior, Nearest, Project, Mode, PRM::COMPONENTS, true, Channel, N>;
   };
   auto mode = [&]<bool Nearest, bool Project>() {
      if (Path.Mode IS SBM::BLUR) return select.template operator()<Nearest, Project, SBM::BLUR>();
      if (Path.Mode IS SBM::MIN) return select.template operator()<Nearest, Project, SBM::MIN>();
      return select.template operator()<Nearest, Project, SBM::MAX>();
   };
   if (Path.Project) {
      return Path.Nearest ? mode.template operator()<true, true>() : mode.template operator()<false, true>();
   }
   return Path.Nearest ? mode.template operator()<true, false>() : mode.template operator()<false, false>();
}

} // namespace slope_blur
