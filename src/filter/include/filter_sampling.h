// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <kotuku/modules/vector.h>
#include "filter_kernel.h"
#include "../../link/simd.h"

// Continuous bitmap coordinates put the centre of pixel i at i + 0.5.  Interpolation below uses sample indices,
// where the centre of pixel i is i.

inline double filter_pixel_centre(int Index) { return double(Index) + 0.5; }

template<class T>
inline T filter_edge_index(int64_t Index, T Start, T End, FEM Mode)
{
   if ((Index >= Start) and (Index < End)) return T(Index);
   if ((Mode IS FEM::TRANSPARENT) or (Start >= End)) return -1;
   if (Mode IS FEM::CLAMP) return (Index < Start) ? Start : End - 1;

   const int64_t length = int64_t(End) - Start;
   const int64_t period = (Mode IS FEM::MIRROR) ? 2 * length : length;
   auto offset = ((Index % period) - Start) % period;
   if (offset < 0) offset += period;
   if (offset >= length) offset = period - 1 - offset;
   return T(Start + offset);
}

enum class filter_interpolation { NEAREST, BILINEAR };

//********************************************************************************************************************
// Wraps a normalised coordinate over a source region: REPEAT gives [0, 1) and MIRROR a triangle wave of period 2.
// Non-finite values remain non-finite.

inline double filter_wrap_normalised(double Value, FEM Mode)
{
   const double period = (Mode IS FEM::MIRROR) ? 2.0 : 1.0;
   double phase = std::fmod(Value, period);
   if (phase < 0) phase += period;
   if (phase >= period) phase = 0; // A tiny negative Value can round up to the period.  NaN is kept.
   if ((Mode IS FEM::MIRROR) and (phase > 1.0)) phase = 2.0 - phase;
   return phase + 0.0;
}

// A draw can share its remaining scanline budget between resolver calls and worker bands.

struct filter_tap_scan_budget {
   const size_t Limit;
   std::atomic_size_t Lines{0};

   bool take_line() { return Lines.fetch_add(1, std::memory_order_relaxed) < Limit; }
   bool exhausted() const { return Lines.load(std::memory_order_relaxed) > Limit; }
};

//********************************************************************************************************************
// Applies an edge mode to the taps of a rotated or skewed source region, whose pixels do not fill its device bounding
// box.  Addressing taps on that box would read its empty corners, so a tap whose pixel centre lies outside the region
// is instead clamped, wrapped or mirrored into the region in normalised coordinates.  CLAMP can prefer a whole
// pixel footprint for raster colour inputs.  Numerical fields use the nearest pixel centre inside the region.
//
// The region is described by the affine transform from normalised source coordinates, where the region spans 0 to 1
// on both axes, to sample indices, which have pixel centres at integers:
//
//    SampleX = (XX * NX) + (XY * NY) + X0
//    SampleY = (YX * NX) + (YY * NY) + Y0

struct filter_tap_resolver {
   double XX, XY, X0, YX, YY, Y0;       // Normalised source coordinates to sample indices
   double IXX, IXY, IX0, IYX, IYY, IY0; // Sample indices to normalised source coordinates
   double ClampInsetX = 0, ClampInsetY = 0;
   FEM Edge;
   filter_tap_scan_budget *ScanBudget = nullptr;

   filter_tap_resolver(double pXX, double pXY, double pX0, double pYX, double pYY, double pY0, FEM pEdge,
      bool InsetClamp = false) :
      XX(pXX), XY(pXY), X0(pX0), YX(pYX), YY(pYY), Y0(pY0), Edge(pEdge) {
      // A singular transform gives non-finite inverse terms, so that no tap is inside and taps are left as given.
      const double det = (XX * YY) - (XY * YX);
      IXX = YY / det;
      IXY = -XY / det;
      IYX = -YX / det;
      IYY = XX / det;
      IX0 = -((IXX * X0) + (IXY * Y0));
      IY0 = -((IYX * X0) + (IYY * Y0));

      // The projection of a half-pixel square onto each normalised axis bounds both the pixel footprint and
      // nearest-centre rounding.  Allow for both to avoid extending the antialiased pixels at a slanted edge.
      if (InsetClamp and (Edge IS FEM::CLAMP) and (((XX != 0) and (XY != 0)) or ((YX != 0) and (YY != 0)))) {
         ClampInsetX = std::abs(IXX) + std::abs(IXY);
         ClampInsetY = std::abs(IYX) + std::abs(IYY);
      }
   }

   void to_normalised(double X, double Y, double &NX, double &NY) const {
      NX = (IXX * X) + (IXY * Y) + IX0;
      NY = (IYX * X) + (IYY * Y) + IY0;
   }

   bool inside(int64_t X, int64_t Y) const {
      double nx, ny;
      to_normalised(double(X), double(Y), nx, ny);
      return (nx >= 0) and (nx < 1) and (ny >= 0) and (ny < 1);
   }

   // Intersects the candidate interval with the bounds of one normalised coordinate along a scanline.

   static bool intersect_axis(double Slope, double Offset, double &Low, double &High) {
      if (Slope IS 0) return (Offset >= 0) and (Offset < 1);
      const double a = -Offset / Slope, b = (1 - Offset) / Slope;
      Low = std::max(Low, std::min(a, b));
      High = std::min(High, std::max(a, b));
      return Low <= High;
   }

   // Replaces an outside tap with an in-region pixel selected by the edge mode.  Returns false if
   // there is no such tap in reach of the captured source or if the caller's scan budget runs out.
   // TRANSPARENT rejects outside taps.

   bool resolve(int64_t &X, int64_t &Y, int Left, int Top, int Right, int Bottom) const {
      if (inside(X, Y)) return true;
      if (Edge IS FEM::TRANSPARENT) return false;
      double nx, ny;
      to_normalised(double(X), double(Y), nx, ny);
      if (Edge IS FEM::CLAMP) {
         if ((ClampInsetX > 0) and (ClampInsetX <= 0.5) and (ClampInsetY <= 0.5)) {
            const double ix = std::clamp(nx, ClampInsetX, 1.0 - ClampInsetX);
            const double iy = std::clamp(ny, ClampInsetY, 1.0 - ClampInsetY);
            const double px = std::nearbyint((XX * ix) + (XY * iy) + X0);
            const double py = std::nearbyint((YX * ix) + (YY * iy) + Y0);
            if ((px >= Left) and (px < Right) and (py >= Top) and (py < Bottom) and inside(int64_t(px), int64_t(py))) {
               X = int64_t(px);
               Y = int64_t(py);
               return true;
            }
         }
         // A thin region or a partial capture may not offer the inset tap.
         nx = std::clamp(nx, 0.0, 1.0);
         ny = std::clamp(ny, 0.0, 1.0);
      }
      else {
         nx = filter_wrap_normalised(nx, Edge);
         ny = filter_wrap_normalised(ny, Edge);
      }
      const double sx = (XX * nx) + (XY * ny) + X0, sy = (YX * nx) + (YY * ny) + Y0;
      if ((Left >= Right) or (Top >= Bottom) or
          (not ((sx >= double(Left) - 1) and (sx <= Right) and (sy >= double(Top) - 1) and (sy <= Bottom)))) {
         return false;
      }

      const auto cx = int64_t(std::nearbyint(sx)), cy = int64_t(std::nearbyint(sy));
      double nearest = std::numeric_limits<double>::max();
      auto consider = [&](int64_t PX, int64_t PY) {
         const double dx = double(PX) - sx, dy = double(PY) - sy;
         const double distance = (dx * dx) + (dy * dy);
         if ((distance < nearest) and inside(PX, PY)) {
            nearest = distance;
            X = PX;
            Y = PY;
         }
      };
      for (int64_t py = cy - 1; py <= cy + 1; py++) {
         for (int64_t px = cx - 1; px <= cx + 1; px++) {
            consider(px, py);
         }
      }

      // A tap outside the 3x3 neighbourhood is at least 1.5 pixels away.  Thin regions can have
      // longer gaps between pixel centres.  Search along the shorter bitmap axis and intersect each
      // scanline with the region to find its nearest integer coordinate.

      if (nearest <= 2.25) return true;
      const bool scan_rows = (Bottom - Top) <= (Right - Left);
      const double fixed = scan_rows ? sy : sx, varying = scan_rows ? sx : sy;
      const int fixed_first = scan_rows ? Top : Left, fixed_last = (scan_rows ? Bottom : Right) - 1;
      const int varying_first = scan_rows ? Left : Top, varying_last = (scan_rows ? Right : Bottom) - 1;
      const double x_slope = scan_rows ? IXX : IXY, y_slope = scan_rows ? IYX : IYY;
      const double x_fixed = scan_rows ? IXY : IXX, y_fixed = scan_rows ? IYY : IYX;
      const int centre = int(std::nearbyint(std::clamp(fixed, double(fixed_first), double(fixed_last))));

      auto scan = [&](int Line) {
         const double delta = double(Line) - fixed;
         if (delta * delta >= nearest) return false;
         if (ScanBudget and (not ScanBudget->take_line())) return false;
         double low = varying_first, high = varying_last;
         if (intersect_axis(x_slope, (x_fixed * Line) + IX0, low, high) and
             intersect_axis(y_slope, (y_fixed * Line) + IY0, low, high)) {
            // Test neighbours of the closest coordinate to account for half-open edges and rounding.
            const auto index = int64_t(std::floor(std::clamp(varying, low, high)));
            for (auto candidate = std::max(int64_t(varying_first), index - 1);
                 candidate <= std::min(int64_t(varying_last), index + 2); candidate++) {
               if (scan_rows) consider(candidate, Line);
               else consider(Line, candidate);
            }
         }
         return true;
      };

      for (int line = centre; (line <= fixed_last) and scan(line); line++) { }
      for (int line = centre - 1; (line >= fixed_first) and scan(line); line--) { }
      return (nearest < std::numeric_limits<double>::max()) and ((not ScanBudget) or (not ScanBudget->exhausted()));
   }
};

// Sample positions beyond this limit are not addressed, so that the adjacent sample index remains representable.

constexpr double FILTER_SAMPLE_LIMIT = 0x1p52;

inline bool filter_addressable(double X, double Y)
{
   return (X > -FILTER_SAMPLE_LIMIT) and (X < FILTER_SAMPLE_LIMIT) and (Y > -FILTER_SAMPLE_LIMIT) and
      (Y < FILTER_SAMPLE_LIMIT);
}

struct filter_rgba_sampler {
   const uint8_t *Data;
   int Stride;
   // Half-open valid pixel indices, relative to Data.
   int Left, Top, Right, Bottom;

   template<class Channel>
   static Channel quantise(double Value) {
#ifdef KOTUKU_SSE2
      if constexpr (std::is_integral_v<Channel>) return Channel(_mm_cvtsd_si32(_mm_set_sd(Value)));
#else
      if constexpr (std::is_integral_v<Channel>) return Channel(std::lrint(Value));
#endif
      else return Channel(Value);
   }

   const uint8_t * pixel(int64_t X, int64_t Y, FEM Edge = FEM::TRANSPARENT) const {
      const int x = filter_edge_index(X, Left, Right, Edge);
      const int y = filter_edge_index(Y, Top, Bottom, Edge);
      if ((x < 0) or (y < 0)) return nullptr;
      return Data + std::ptrdiff_t(y) * Stride + std::ptrdiff_t(x) * 4;
   }

   // A straight-alpha channel index opts into alpha-weighted colour interpolation.
   template<filter_interpolation Interpolation, FEM Edge = FEM::TRANSPARENT, class Channel>
   void sample(Channel *Output, double X, double Y, FEM Mode = Edge, int StraightAlpha = -1) const {
      if (not filter_addressable(X, Y)) {
         std::fill_n(Output, 4, uint8_t(0));
         return;
      }

      if constexpr (Interpolation IS filter_interpolation::NEAREST) {
         auto p = pixel(int64_t(std::nearbyint(X)), int64_t(std::nearbyint(Y)), Mode);
         if (p) std::copy_n(p, 4, Output);
         else std::fill_n(Output, 4, uint8_t(0));
      }
      else {
         const int64_t x0 = int64_t(std::floor(X)), y0 = int64_t(std::floor(Y));
         const double tx = X - double(x0), ty = Y - double(y0);
         if ((x0 >= Left) and (x0 + 1 < Right) and (y0 >= Top) and (y0 + 1 < Bottom)) {
            const auto top = Data + std::ptrdiff_t(y0) * Stride + std::ptrdiff_t(x0) * 4;
            if ((StraightAlpha >= 0) and (tx IS 0.0) and (ty IS 0.0)) std::copy_n(top, 4, Output);
            else blend<true>(Output, top, top + 4, top + Stride, top + Stride + 4, tx, ty, StraightAlpha);
            return;
         }

         const int ix0 = filter_edge_index(x0, Left, Right, Mode), ix1 = filter_edge_index(x0 + 1, Left, Right, Mode);
         const int iy0 = filter_edge_index(y0, Top, Bottom, Mode), iy1 = filter_edge_index(y0 + 1, Top, Bottom, Mode);
         auto tap = [&](int PX, int PY) -> const uint8_t * {
            if ((PX < 0) or (PY < 0)) return nullptr;
            return Data + std::ptrdiff_t(PY) * Stride + std::ptrdiff_t(PX) * 4;
         };
         const auto p00 = tap(ix0, iy0);
         if ((StraightAlpha >= 0) and (tx IS 0.0) and (ty IS 0.0)) {
            if (p00) std::copy_n(p00, 4, Output);
            else std::fill_n(Output, 4, uint8_t(0));
            return;
         }
         blend(Output, p00, tap(ix1, iy0), tap(ix0, iy1), tap(ix1, iy1), tx, ty, StraightAlpha);
      }
   }

   // Samples a rotated or skewed source region, applying the resolver's edge mode to each tap.

   template<class Channel>
   void sample(Channel *Output, double X, double Y, const filter_tap_resolver &Resolver, bool Nearest,
      int StraightAlpha = -1) const {
      if (not filter_addressable(X, Y)) {
         std::fill_n(Output, 4, uint8_t(0));
         return;
      }

      auto read = [&](int64_t TX, int64_t TY) {
         return Resolver.resolve(TX, TY, Left, Top, Right, Bottom) ? pixel(TX, TY) : nullptr;
      };

      const int64_t x0 = Nearest ? int64_t(std::nearbyint(X)) : int64_t(std::floor(X));
      const int64_t y0 = Nearest ? int64_t(std::nearbyint(Y)) : int64_t(std::floor(Y));
      const double tx = Nearest ? 0.0 : X - double(x0), ty = Nearest ? 0.0 : Y - double(y0);
      if ((tx IS 0.0) and (ty IS 0.0)) {
         if (auto p = read(x0, y0)) std::copy_n(p, 4, Output);
         else std::fill_n(Output, 4, uint8_t(0));
         return;
      }
      blend(Output, read(x0, y0), read(x0 + 1, y0), read(x0, y0 + 1), read(x0 + 1, y0 + 1), tx, ty, StraightAlpha);
   }

   // Interpolates four taps at fractions TX and TY between them, where P10 is to the right of P00 and P01 below it.
   // A null tap is transparent.  A straight-alpha channel index opts into alpha-weighted colour interpolation.

   template<bool Interior = false, class Channel>
   static void blend(Channel *Output, const uint8_t *P00, const uint8_t *P10, const uint8_t *P01, const uint8_t *P11,
      double TX, double TY, int StraightAlpha = -1) {
      if (StraightAlpha >= 0) {
         const auto a00 = (Interior or P00) ? P00[StraightAlpha] : 0;
         const auto a10 = (Interior or P10) ? P10[StraightAlpha] : 0;
         const auto a01 = (Interior or P01) ? P01[StraightAlpha] : 0;
         const auto a11 = (Interior or P11) ? P11[StraightAlpha] : 0;
         if ((a00 != 255) or (a10 != 255) or (a01 != 255) or (a11 != 255)) {
            const double w00 = a00 * (1.0 - TX) * (1.0 - TY), w10 = a10 * TX * (1.0 - TY);
            const double w01 = a01 * (1.0 - TX) * TY, w11 = a11 * TX * TY;
            const double alpha = w00 + w10 + w01 + w11;
            const auto coverage = quantise<Channel>(alpha);
            if (not coverage) std::fill_n(Output, 4, uint8_t(0));
            else {
               for (int i = 0; i < 4; i++) {
                  const double sum = ((Interior or P00) ? P00[i] * w00 : 0) +
                     ((Interior or P10) ? P10[i] * w10 : 0) +
                     ((Interior or P01) ? P01[i] * w01 : 0) +
                     ((Interior or P11) ? P11[i] * w11 : 0);
                  Output[i] = (i IS StraightAlpha) ? coverage : quantise<Channel>(sum / alpha);
               }
            }
            return;
         }
      }

      for (int i=0; i < 4; i++) {
         const double top = (((Interior or P00) ? P00[i] : 0) * (1.0 - TX)) +
            (((Interior or P10) ? P10[i] : 0) * TX);
         const double bottom = (((Interior or P01) ? P01[i] : 0) * (1.0 - TX)) +
            (((Interior or P11) ? P11[i] : 0) * TX);
         Output[i] = quantise<Channel>((top * (1.0 - TY)) + (bottom * TY));
      }
   }
};

//********************************************************************************************************************
// Uncovered pixels have no hidden colour.  Keep finite RGB, including negative and above-white values.

inline float finite_hdr(float Value)
{
   return std::isfinite(Value) ? Value : 0.0f;
}

inline void write_hdr_pixel(float *Pixel, float Red, float Green, float Blue, float Alpha)
{
   const float alpha = std::clamp(finite_hdr(Alpha), 0.0f, 1.0f);
   Pixel[0] = alpha > 0 ? finite_hdr(Red) : 0.0f;
   Pixel[1] = alpha > 0 ? finite_hdr(Green) : 0.0f;
   Pixel[2] = alpha > 0 ? finite_hdr(Blue) : 0.0f;
   Pixel[3] = alpha;
}

// Filter straight linear colour in premultiplied form.  Missing taps contribute transparent black.
// Normalise coverage by the complete footprint and RGB by the covered weight.

struct filter_hdr_sum {
   double Red = 0, Green = 0, Blue = 0, Alpha = 0;

   void add(const float *Pixel, double Weight) {
      if (not Pixel) return;
      const double w = Weight * Pixel[3];
      Red += w * Pixel[0];
      Green += w * Pixel[1];
      Blue += w * Pixel[2];
      Alpha += w;
   }

   void store(float *Output, double Gain = 1) const {
      const double scale = (Alpha > 0) ? 1.0 / Alpha : 0.0;
      write_hdr_pixel(Output, float(Red * scale), float(Green * scale), float(Blue * scale), float(Alpha * Gain));
   }
};

//********************************************************************************************************************
// Samples float rows with FEM addressing.  For numerical fields a tap is invalid if it falls outside of the valid
// region after edge addressing, or if any of its components is not finite.  Bilinear sampling excludes invalid taps
// and renormalises the weights of the remaining taps.  Taps with zero weight are never read, so a sample at a pixel
// centre returns that pixel exactly whatever its neighbours hold.  Negative zero is returned as positive zero.

struct filter_float_sampler {
   const uint8_t *Data; // First byte of row zero
   int Stride;          // Row stride in bytes
   int Components;      // Floats per pixel: scalar (1), vector (2) or straight linear colour (4)
   // Half-open valid pixel indices, relative to Data.
   int Left, Top, Right, Bottom;

   // Returns the pixel at a sample index, or null if the tap is invalid.

   const float * pixel(int64_t X, int64_t Y, FEM Edge = FEM::TRANSPARENT) const {
      const int x = filter_edge_index(X, Left, Right, Edge);
      const int y = filter_edge_index(Y, Top, Bottom, Edge);
      if ((x < 0) or (y < 0)) return nullptr;
      const auto result = (const float *)(Data + std::ptrdiff_t(y) * Stride) + std::ptrdiff_t(x) * Components;
      for (int c = 0; c < Components; c++) {
         if (not std::isfinite(result[c])) return nullptr;
      }
      return result;
   }

   // The caller dispatches on the surface format once per draw.  Keep the weighted sum in tap order.

   template<FEM Edge, int Channels>
   bool bilinear(float *Output, double X, double Y) const {
      if constexpr (Channels IS 4) return sample<filter_interpolation::BILINEAR>(Output, X, Y, Edge);
      if (not filter_addressable(X, Y)) {
         std::fill_n(Output, Channels, std::numeric_limits<float>::quiet_NaN());
         return false;
      }

      const int64_t x = int64_t(std::floor(X)), y = int64_t(std::floor(Y));
      const double tx = X - double(x), ty = Y - double(y);
      const double weights[] = { (1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty };
      // A Y-only map often leaves X exactly on a pixel centre.  Ignore the zero-weight column, even if invalid.
      if ((tx IS 0) and (x >= Left) and (x < Right) and (y >= Top) and (y + 1 < Bottom) and (ty > 0)) {
         const auto top = (const float *)(Data + std::ptrdiff_t(y) * Stride) + std::ptrdiff_t(x) * Channels;
         const auto bottom = (const float *)(Data + std::ptrdiff_t(y + 1) * Stride) + std::ptrdiff_t(x) * Channels;
         bool finite = true;
         for (int c = 0; c < Channels; c++) {
            const double sum = (1 - ty) * top[c] + ty * bottom[c];
            finite = finite and std::isfinite(sum);
            Output[c] = float(sum) + 0.0f;
         }
         if (finite) return true;
      }
      if ((x >= Left) and (x + 1 < Right) and (y >= Top) and (y + 1 < Bottom) and (weights[3] > 0)) {
         const auto top = (const float *)(Data + std::ptrdiff_t(y) * Stride) + std::ptrdiff_t(x) * Channels;
         const auto bottom = (const float *)(Data + std::ptrdiff_t(y + 1) * Stride) + std::ptrdiff_t(x) * Channels;
         double sums[Channels];
         bool finite = true;
         for (int c = 0; c < Channels; c++) {
            sums[c] = weights[0] * top[c] + weights[1] * top[c + Channels] +
               weights[2] * bottom[c] + weights[3] * bottom[c + Channels];
            finite = finite and std::isfinite(sums[c]);
         }
         if (finite) {
            // Rounding the four weights can move their sum off unity.  Preserve the reference result at ties.
            const double total = weights[0] + weights[1] + weights[2] + weights[3];
            for (int c = 0; c < Channels; c++) {
               Output[c] = float((total IS 1) ? sums[c] : sums[c] / total) + 0.0f;
            }
            return true;
         }
      }

      const int ix[] = { filter_edge_index(x, Left, Right, Edge), filter_edge_index(x + 1, Left, Right, Edge) };
      const int iy[] = { filter_edge_index(y, Top, Bottom, Edge), filter_edge_index(y + 1, Top, Bottom, Edge) };
      const float *taps[4] = {};
      for (int i = 0; i < 4; i++) {
         const int px = ix[i & 1], py = iy[i >> 1];
         if ((weights[i] <= 0) or (px < 0) or (py < 0)) continue;
         auto p = (const float *)(Data + std::ptrdiff_t(py) * Stride) + std::ptrdiff_t(px) * Channels;
         taps[i] = p;
         for (int c = 0; c < Channels; c++) {
            if (not std::isfinite(p[c])) taps[i] = nullptr;
         }
      }
      return blend(Output, taps, weights);
   }

   // Writes Components floats to Output.  Returns false and writes NaN to every component if no valid tap contributes,
   // or if the sample position is not finite.  Nearest sampling rounds ties to even, as filter_rgba_sampler does.

   template<filter_interpolation Interpolation>
   bool sample(float *Output, double X, double Y, FEM Mode = FEM::TRANSPARENT) const {
      if (filter_addressable(X, Y)) {
         if constexpr (Interpolation IS filter_interpolation::NEAREST) {
            if (auto p = pixel(int64_t(std::nearbyint(X)), int64_t(std::nearbyint(Y)), Mode)) {
               for (int c = 0; c < Components; c++) Output[c] = p[c] + 0.0f;
               return true;
            }
         }
         else {
            const int64_t x0 = int64_t(std::floor(X)), y0 = int64_t(std::floor(Y));
            const double tx = X - double(x0), ty = Y - double(y0);
            const double weights[4] = { (1.0 - tx) * (1.0 - ty), tx * (1.0 - ty), (1.0 - tx) * ty, tx * ty };
            const float *taps[4] = { nullptr, nullptr, nullptr, nullptr };
            for (int i = 0; i < 4; i++) {
               if (weights[i] > 0) taps[i] = pixel(x0 + (i & 1), y0 + (i >> 1), Mode);
            }
            return blend(Output, taps, weights);
         }
      }

      std::fill_n(Output, Components, Components IS 4 ? 0.0f : std::numeric_limits<float>::quiet_NaN());
      return false;
   }

   // Samples a rotated or skewed source region, applying the resolver's edge mode to each tap with a nonzero weight.

   bool sample(float *Output, double X, double Y, const filter_tap_resolver &Resolver, bool Nearest) const {
      if (not filter_addressable(X, Y)) {
         std::fill_n(Output, Components, Components IS 4 ? 0.0f : std::numeric_limits<float>::quiet_NaN());
         return false;
      }

      const int64_t x0 = Nearest ? int64_t(std::nearbyint(X)) : int64_t(std::floor(X));
      const int64_t y0 = Nearest ? int64_t(std::nearbyint(Y)) : int64_t(std::floor(Y));
      const double tx = Nearest ? 0.0 : X - double(x0), ty = Nearest ? 0.0 : Y - double(y0);
      const double weights[4] = { (1.0 - tx) * (1.0 - ty), tx * (1.0 - ty), (1.0 - tx) * ty, tx * ty };
      const float *taps[4] = { nullptr, nullptr, nullptr, nullptr };
      for (int i = 0; i < 4; i++) {
         if (not (weights[i] > 0)) continue; // Zero-weight taps are never read
         int64_t px = x0 + (i & 1), py = y0 + (i >> 1);
         if (Resolver.resolve(px, py, Left, Top, Right, Bottom)) taps[i] = pixel(px, py);
      }
      return blend(Output, taps, weights);
   }

   // Combines up to four taps with their weights.  Null taps are invalid and excluded, and the weights of the
   // remaining taps are renormalised.  Returns false and writes NaN to every component if no valid tap contributes.

   bool blend(float *Output, const float *const Taps[4], const double Weights[4]) const {
      if (Components IS 4) {
         filter_hdr_sum sum;
         for (int i=0; i < 4; ++i) sum.add(Taps[i], Weights[i]);
         sum.store(Output);
         return true;
      }
      double total = 0, sum[2] = { 0, 0 };
      for (int i = 0; i < 4; i++) {
         if ((not Taps[i]) or (not (Weights[i] > 0))) continue;
         total += Weights[i];
         for (int c = 0; c < Components; c++) sum[c] += Weights[i] * Taps[i][c];
      }

      if (total > 0) {
         for (int c = 0; c < Components; c++) Output[c] = float(sum[c] / total) + 0.0f;
         return true;
      }

      std::fill_n(Output, Components, Components IS 4 ? 0.0f : std::numeric_limits<float>::quiet_NaN());
      return false;
   }
};
