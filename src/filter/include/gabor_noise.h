// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Sparse Gabor convolution in primitive units. The caller owns the storage for the immutable draw cache.

#pragma once

#include "cell_hash.h"
#include <algorithm>
#include <cmath>
#include <array>
#include <type_traits>
#include <complex>
#include <numbers>
#include <limits>
#include <span>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace gabor {

constexpr double TAU = 2 * std::numbers::pi;
constexpr double LOG20 = 2.995732273553991;
constexpr size_t GABOR_MAX_CELLS = 1 << 20;
constexpr size_t GABOR_MAX_IMPULSES = 1 << 22;

// Expand the exponential around its nearest table entry. The cubic remainder is below 2e-13
// on [0, 1]. The final entry gives an exact zero at the edge of the shifted Gaussian.
inline const auto WINDOW_EXP = [] {
   std::array<double, 1025> table;
   for (size_t i = 0; i < table.size(); ++i) table[i] = std::exp(-LOG20 * i / 1024);
   table.back() = 0.05;
   return table;
}();

inline double window(double SquaredFraction)
{
   if (SquaredFraction >= 1) return 0;
   const int i = int(SquaredFraction * 1024 + 0.5);
   const double t = -LOG20 * (SquaredFraction - i / 1024.0);
   return (WINDOW_EXP[i] * (1 + t * (1 + t * (0.5 + t / 6))) - 0.05) / 0.95;
}

inline double sigma(double Density)
{
   // Integrate w*w in squared normalised radius (uniform in area), then average cos*cos over phase.
   constexpr double integral = ((1 - 0.05 * 0.05) / (2 * LOG20) - 0.1 * 0.95 / LOG20 + 0.0025) / (0.95 * 0.95);
   return std::sqrt(0.5 * Density * integral);
}

// Covariance of a Gaussian screen pixel (standard deviation 0.5 px) pulled back to primitive space.
// In its principal axes, convolution broadens the window, shortens the wave vector and attenuates it.
struct pixel_filter {
   bool Active = false;
   double Cos = 1, Sin = 0;        // Major axis direction in primitive coordinates
   double Major = 1, Minor = 1;    // Original / filtered window radius along each principal axis
   double BlurMajor = 0, BlurMinor = 0, Gain = 1, ReachX = 0, ReachY = 0;

   bool init(double Radius, double Sx, double Shy, double Shx, double Sy) {
      const double xx = Sx * Sx + Shx * Shx, yy = Shy * Shy + Sy * Sy;
      const double xy = Sx * Shy + Shx * Sy;
      const double angle = 0.5 * std::atan2(2 * xy, xx - yy);
      Cos = std::cos(angle);
      Sin = std::sin(angle);
      // Project the two screen basis vectors directly to avoid subtracting nearly equal eigenvalues.
      const double major = 0.5 * std::hypot(Cos * Sx + Sin * Shy, Cos * Shx + Sin * Sy);
      const double minor = 0.5 * std::hypot(Cos * Shy - Sin * Sx, Cos * Sy - Sin * Shx);
      const double factor = std::sqrt(2 * LOG20);
      const double width = std::hypot(Radius, factor * major), height = std::hypot(Radius, factor * minor);
      Major = Radius / width;
      Minor = Radius / height;
      Gain = Major * Minor;
      BlurMajor = major * Major;
      BlurMinor = minor * Minor;
      ReachX = std::hypot(Radius, 0.5 * factor * std::hypot(Sx, Shx));
      ReachY = std::hypot(Radius, 0.5 * factor * std::hypot(Shy, Sy));
      Active = true;
      return std::isfinite(ReachX) and std::isfinite(ReachY) and std::isfinite(Gain);
   }

   double filter_carrier(double &Kx, double &Ky) const {
      const double u = Cos * Kx + Sin * Ky, v = Cos * Ky - Sin * Kx;
      const double x = BlurMajor * u, y = BlurMinor * v;
      const double ku = Major * Major * u, kv = Minor * Minor * v;
      Kx = Cos * ku - Sin * kv;
      Ky = Sin * ku + Cos * kv;
      return Gain * std::exp(-0.5 * (x * x + y * y));
   }

   double squared_distance(double X, double Y) const {
      const double u = Major * (Cos * X + Sin * Y), v = Minor * (Cos * Y - Sin * X);
      return u * u + v * v;
   }
};

struct axis {
   double Side;
   int64_t Period, First, Rings;
   size_t Count;

   bool init(double Radius, double Length, double Low, double High, double Reach) {
      constexpr double limit = 0x1p50;
      const double cells = std::ceil(Length / Radius);
      if (not ((cells >= 0) and (cells < limit))) return false;
      Period = int64_t(cells);
      Side = Period ? Length / cells : Radius;
      const double rings = std::ceil(Reach / Side);
      const double first = std::floor(Low / Side) - rings, last = std::floor(High / Side) + rings;
      if (not ((std::abs(first) < limit) and (std::abs(last) < limit) and (last >= first) and
          (last - first < GABOR_MAX_CELLS))) return false;
      if (not std::isfinite(first * Side) or not std::isfinite((last + 1) * Side)) return false;
      First = int64_t(first);
      Count = size_t(last - first) + 1;
      Rings = int64_t(rings);
      return true;
   }
};

struct impulse {
   double X, Y, Kx, Ky, Phase, Re, Im;
};

struct carrier {
   double Angle, Wavelength, Jitter;
};

inline bool can_factor(double AngleJitter, double WavelengthJitter, bool Field, bool PointMaps)
{
   return (not AngleJitter) and (not WavelengthJitter) and not Field and not PointMaps;
}

struct lattice {
   axis X{}, Y{};
   uint64_t Seed;
   double Radius, Wavelength, Density, Angle, AngleJitter, WavelengthJitter;
   double Kx, Ky, EmptyProbability;
   pixel_filter Pixel{};
   double FilteredKx = 0, FilteredKy = 0, FilteredGain = 1;

   bool init(double Left, double Top, double Right, double Bottom, double PeriodX, double PeriodY) {
      const double omega = TAU / Wavelength;
      if (not (std::isfinite(Radius) and (Radius > 0) and (Wavelength > 0) and
          std::isfinite(omega * std::exp2(WavelengthJitter)))) return false;
      if (not X.init(Radius, PeriodX, Left, Right, Pixel.Active ? Pixel.ReachX : Radius) or
          not Y.init(Radius, PeriodY, Top, Bottom, Pixel.Active ? Pixel.ReachY : Radius)) return false;
      if (X.Count > GABOR_MAX_CELLS / Y.Count) return false;
      // Shortened periodic cells occupy less of the disc and must receive proportionally fewer impulses.
      EmptyProbability = std::exp(-Density / std::numbers::pi * (X.Side / Radius) * (Y.Side / Radius));
      Kx = -std::sin(Angle) * omega;
      Ky = std::cos(Angle) * omega;
      FilteredKx = Kx;
      FilteredKy = Ky;
      if (Pixel.Active) FilteredGain = Pixel.filter_carrier(FilteredKx, FilteredKy);
      return true;
   }

   uint64_t key(int64_t I, int64_t J) const {
      return cellular_cell_key(Seed, cellular_wrap(I, X.Period), cellular_wrap(J, Y.Period));
   }

   size_t count(uint64_t Key) const {
      // Knuth's product sampler. A separate stream seeds attributes, independently of the stopping point.
      double product = cellular_hash(Key, 0);
      int n = 0;
      while (product > EmptyProbability) product *= cellular_hash(Key, ++n);
      return size_t(n);
   }

   template<class Modulate = std::nullptr_t>
   impulse make(int64_t I, int64_t J, uint64_t Key, size_t N, bool Factored, Modulate At = nullptr) const {
      const uint64_t stream = cellular_mix(~Key + N * CELLULAR_GOLDEN);
      impulse p{};
      const double u = cellular_hash(stream, 0), v = cellular_hash(stream, 1);
      p.X = (I + u) * X.Side;
      p.Y = (J + v) * Y.Side;
      p.Phase = TAU * cellular_hash(stream, 2);
      p.Kx = Kx;
      p.Ky = Ky;
      constexpr bool mapped = not std::is_same_v<Modulate, std::nullptr_t>;
      if (mapped or AngleJitter or WavelengthJitter) {
         carrier wave{ Angle, Wavelength, WavelengthJitter };
         if constexpr (mapped) {
            // Copies of a periodic impulse share the attributes of its centre in the original tile.
            wave = At((cellular_wrap(I, X.Period) + u) * X.Side, (cellular_wrap(J, Y.Period) + v) * Y.Side);
         }
         const double angle = wave.Angle + AngleJitter * (2 * cellular_hash(stream, 3) - 1);
         const double octave = wave.Jitter * (2 * cellular_hash(stream, 4) - 1);
         const double omega = (TAU / wave.Wavelength) * std::exp2(octave);
         p.Kx = -std::sin(angle) * omega;
         p.Ky = std::cos(angle) * omega;
      }
      if (Factored) {
         const double phase = p.Phase - (FilteredKx * p.X + FilteredKy * p.Y);
         p.Re = FilteredGain * std::cos(phase);
         p.Im = FilteredGain * std::sin(phase);
      }
      else if (Pixel.Active) p.Re = Pixel.filter_carrier(p.Kx, p.Ky);
      return p;
   }

   size_t index(int64_t I, int64_t J) const { return size_t(J - Y.First) * X.Count + size_t(I - X.First); }

   template<class Visit> void cells(Visit Fn) const {
      for (size_t y = 0; y < Y.Count; ++y) {
         for (size_t x = 0; x < X.Count; ++x) Fn(X.First + int64_t(x), Y.First + int64_t(y));
      }
   }

   size_t offsets(std::span<uint32_t> Starts) const {
      size_t total = 0;
      cells([&](int64_t i, int64_t j) {
         Starts[index(i, j)] = uint32_t(total);
         total += count(key(i, j));
      });
      Starts.back() = uint32_t(total);
      return total;
   }

   template<class Modulate = std::nullptr_t>
   void populate(std::span<const uint32_t> Starts, std::span<impulse> Points, bool Factored,
      Modulate At = nullptr) const {
      cells([&](int64_t i, int64_t j) {
         const auto cell = index(i, j);
         const auto seed = key(i, j);
         for (auto n = Starts[cell]; n < Starts[cell + 1]; ++n) {
            Points[n] = make(i, j, seed, n - Starts[cell], Factored, At);
         }
      });
   }

#if defined(__SSE2__) || defined(_M_X64)
   // Accumulate two adjacent fixed-carrier impulses. Variable carriers and phase derivatives
   // use the scalar loop below. Clamping the squared radius gives zero for either outside lane.
   void sample_pair(const impulse *P, double Px, double Py, double InverseRadius,
      __m128d &Real, __m128d &Imag) const {
      const auto scale = _mm_set1_pd(InverseRadius);
      const auto nx = _mm_mul_pd(_mm_sub_pd(_mm_set1_pd(Px), _mm_set_pd(P[1].X, P[0].X)), scale);
      const auto ny = _mm_mul_pd(_mm_sub_pd(_mm_set1_pd(Py), _mm_set_pd(P[1].Y, P[0].Y)), scale);
      auto u = nx, v = ny;
      if (Pixel.Active) {
         const auto c = _mm_set1_pd(Pixel.Cos), s = _mm_set1_pd(Pixel.Sin);
         u = _mm_mul_pd(_mm_set1_pd(Pixel.Major), _mm_add_pd(_mm_mul_pd(c, nx), _mm_mul_pd(s, ny)));
         v = _mm_mul_pd(_mm_set1_pd(Pixel.Minor), _mm_sub_pd(_mm_mul_pd(c, ny), _mm_mul_pd(s, nx)));
      }
      const auto d2 = _mm_add_pd(_mm_mul_pd(u, u), _mm_mul_pd(v, v));
      if (not _mm_movemask_pd(_mm_cmplt_pd(d2, _mm_set1_pd(1)))) return;
      const auto d = _mm_min_pd(d2, _mm_set1_pd(1));
      const auto index = _mm_cvttpd_epi32(_mm_add_pd(_mm_mul_pd(d, _mm_set1_pd(1024)), _mm_set1_pd(0.5)));
      const auto nearest = _mm_mul_pd(_mm_cvtepi32_pd(index), _mm_set1_pd(1.0 / 1024));
      const auto t = _mm_mul_pd(_mm_set1_pd(-LOG20), _mm_sub_pd(d, nearest));
      const auto one = _mm_set1_pd(1);
      auto poly = _mm_add_pd(_mm_set1_pd(0.5), _mm_mul_pd(t, _mm_set1_pd(1.0 / 6)));
      poly = _mm_add_pd(one, _mm_mul_pd(t, poly));
      poly = _mm_add_pd(one, _mm_mul_pd(t, poly));
      const int first = _mm_cvtsi128_si32(index), second = _mm_cvtsi128_si32(_mm_srli_si128(index, 4));
      const auto base = _mm_set_pd(WINDOW_EXP[second], WINDOW_EXP[first]);
      const auto w = _mm_mul_pd(_mm_set1_pd(1 / 0.95), _mm_sub_pd(_mm_mul_pd(base, poly), _mm_set1_pd(0.05)));
      Real = _mm_add_pd(Real, _mm_mul_pd(w, _mm_set_pd(P[1].Re, P[0].Re)));
      Imag = _mm_add_pd(Imag, _mm_mul_pd(w, _mm_set_pd(P[1].Im, P[0].Im)));
   }
#endif

   template<bool Factored, bool Cached = true, class Gradient = std::nullptr_t>
   std::complex<double> sample(double Px, double Py, std::span<const uint32_t> Starts,
      std::span<const impulse> Points, Gradient PhaseGradient = nullptr) const {
      constexpr bool derivatives = not std::is_same_v<Gradient, std::nullptr_t>;
      std::complex<double> gx{}, gy{};
      double re = 0, im = 0;
      const int64_t cx = int64_t(std::floor(Px / X.Side)), cy = int64_t(std::floor(Py / Y.Side));
      const double inverse_radius = 1 / Radius;
      const auto left = Pixel.Active ? int64_t(std::floor((Px - Pixel.ReachX) / X.Side)) : cx - X.Rings;
      const auto right = Pixel.Active ? int64_t(std::floor((Px + Pixel.ReachX) / X.Side)) : cx + X.Rings;
      const auto top = Pixel.Active ? int64_t(std::floor((Py - Pixel.ReachY) / Y.Side)) : cy - Y.Rings;
      const auto bottom = Pixel.Active ? int64_t(std::floor((Py + Pixel.ReachY) / Y.Side)) : cy + Y.Rings;
#if defined(__SSE2__) || defined(_M_X64)
      auto real_pair = _mm_setzero_pd(), imag_pair = _mm_setzero_pd();
#endif
      for (int64_t j = top; j <= bottom; ++j) {
         for (int64_t i = left; i <= right; ++i) {
            const auto cell = index(i, j);
            const auto seed = Cached ? 0 : key(i, j);
            const size_t start = Cached ? Starts[cell] : 0, end = Cached ? Starts[cell + 1] : count(seed);
            size_t n = start;
#if defined(__SSE2__) || defined(_M_X64)
            if constexpr (Cached and Factored and not derivatives) {
               for (; n + 1 < end; n += 2) sample_pair(Points.data() + n, Px, Py, inverse_radius, real_pair, imag_pair);
            }
#endif
            for (; n < end; ++n) {
               const auto &p = Cached ? Points[n] : make(i, j, seed, n, Factored);
               const double dx = Px - p.X, dy = Py - p.Y;
               const double nx = dx * inverse_radius, ny = dy * inverse_radius;
               const double d2 = Pixel.Active ? Pixel.squared_distance(nx, ny) : nx * nx + ny * ny;
               if (d2 >= 1) continue;
               const double kernel = window(d2);
               double w = kernel;
               double c = p.Re, s = p.Im;
               if constexpr (not Factored) {
                  if (Pixel.Active) w *= p.Re;
                  const double theta = p.Kx * dx + p.Ky * dy + p.Phase;
                  c = std::cos(theta);
                  s = std::sin(theta);
               }
               re += w * c;
               im += w * s;
               if constexpr (derivatives) {
                  // Differentiate with respect to position in units of the kernel radius.
                  const auto slope = (-2 * LOG20 * (kernel + 0.05 / 0.95)) * std::complex<double>(c, s);
                  if (Pixel.Active) {
                     const double u = Pixel.Major * Pixel.Major * (Pixel.Cos * nx + Pixel.Sin * ny);
                     const double v = Pixel.Minor * Pixel.Minor * (Pixel.Cos * ny - Pixel.Sin * nx);
                     const double gain = Factored ? 1 : p.Re;
                     gx += gain * (Pixel.Cos * u - Pixel.Sin * v) * slope;
                     gy += gain * (Pixel.Sin * u + Pixel.Cos * v) * slope;
                  }
                  else {
                     gx += nx * slope;
                     gy += ny * slope;
                  }
                  if constexpr (not Factored) {
                     const auto carrier = w * std::complex<double>(-s, c);
                     gx += (p.Kx * Radius) * carrier;
                     gy += (p.Ky * Radius) * carrier;
                  }
               }
            }
         }
      }
#if defined(__SSE2__) || defined(_M_X64)
      if constexpr (Cached and Factored and not derivatives) {
         re += _mm_cvtsd_f64(_mm_add_sd(real_pair, _mm_unpackhi_pd(real_pair, real_pair)));
         im += _mm_cvtsd_f64(_mm_add_sd(imag_pair, _mm_unpackhi_pd(imag_pair, imag_pair)));
      }
#endif
      const std::complex<double> sum(re, im);
      if constexpr (derivatives) {
         // d arg(S) = Im(dS / S). The factored envelope excludes the common carrier.
         const bool defined = (re != 0) or (im != 0);
         const double dx = defined ? (gx / sum).imag() / Radius : std::numeric_limits<double>::infinity();
         const double dy = defined ? (gy / sum).imag() / Radius : 0;
         *PhaseGradient = std::array{ (dx + (Factored ? FilteredKx : 0)) / TAU, (dy + (Factored ? FilteredKy : 0)) / TAU };
      }
      if constexpr (Factored) return sum * std::polar(1.0, FilteredKx * Px + FilteredKy * Py);
      return sum;
   }
};

} // namespace gabor
