// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <kotuku/modules/filter.h>

// Pure geometry for the four Euclidean reflection lattices.  Callers validate Shape, finite coordinates and W > 0.
// Folded coordinates are Euclidean offsets from the fundamental chamber's centroid, including its mirror edges.

namespace symmetry_detail {

inline constexpr double glRoot3 = std::numbers::sqrt3;

// The period-two triangle wave.  Remainder preserves tiny negative offsets that floor-based wrapping can round to 2.

inline double triangle_wave(double Value)
{
   return std::abs(std::remainder(Value, 2.0));
}

inline void descending(double &A, double &B, double &C)
{
   if (A < B) std::swap(A, B);
   if (B < C) std::swap(B, C);
   if (A < B) std::swap(A, B);
}

} // namespace symmetry_detail

struct symmetry_point {
   double X, Y;
};

struct symmetry_repeats {
   double T1x, T1y, T2x, T2y, TileWidth, TileHeight;
};

inline constexpr double symmetry_height_ratio(SYM Shape)
{
   return ((Shape IS SYM::TRIANGLE) or (Shape IS SYM::HEXAGON)) ? symmetry_detail::glRoot3 * 0.5 : 1.0;
}

inline constexpr symmetry_repeats symmetry_repeat_vectors(SYM Shape, double W)
{
   const double h = symmetry_detail::glRoot3 * 0.5 * W;
   switch (Shape) {
      case SYM::TRIANGLE: return { 1.5 * W, h, 0, 2 * h, 3 * W, 2 * h };
      case SYM::SQUARE:   return { W, 0, 0, W, W, W };
      case SYM::RHOMBUS:  return { W, W, W, -W, 2 * W, 2 * W };
      case SYM::HEXAGON:  return { W, 0, 0.5 * W, h, W, 2 * h };
      default:           return {};
   }
}

//********************************************************************************************************************

inline symmetry_point symmetry_fold(SYM Shape, double PX, double PY, double W)
{
   using namespace symmetry_detail;
   switch (Shape) {
      case SYM::SQUARE: {
         double u = std::abs(std::remainder(PX, W));
         double v = std::abs(std::remainder(PY, W));
         if (v > u) std::swap(u, v);
         return { u - W / 3, v - W / 6 };
      }
      case SYM::RHOMBUS: {
         const double u = triangle_wave(PX / W + PY / W);
         const double v = triangle_wave(PX / W - PY / W);
         return { W * 0.5 * (u + v - 1), W * 0.5 * (u - v) };
      }
      case SYM::TRIANGLE: {
         const double h = glRoot3 * 0.5 * W;
         const double d0 = PY / h;
         const double d1 = PX / W - 0.5 * d0;
         const double d2 = -d0 - d1;
         const double w0 = (d1 - d2) / 3;
         const double w1 = (d2 - d0) / 3;
         const double w2 = -w0 - w1;
         double q0 = w0 - std::floor(w0);
         double q1 = w1 - std::floor(w1);
         double q2 = w2 - std::floor(w2);

         // Fractional parts can round to 1 for tiny negative inputs, so the integer sum can also be 3.
         // Shift the largest components to reduce modulo the A2 root lattice, then reflect into its alcove.

         const int sum = std::clamp(int(std::round(q0 + q1 + q2)), 0, 3);
         descending(q0, q1, q2);
         if (sum > 0) q0 -= 1;
         if (sum > 1) q1 -= 1;
         if (sum > 2) q2 -= 1;
         descending(q0, q1, q2);
         const double a = std::clamp(q0 - q1, 0.0, 1.0);
         const double b = std::clamp(q1 - q2, 0.0, 1.0 - a);
         return { (b + 0.5 * a - 0.5) * W, (a - 1.0 / 3) * h };
      }
      case SYM::HEXAGON: {
         const double x = PX / W, y = PY / W;
         const double q = x - y / glRoot3, r = 2 * y / glRoot3, s = -q - r;
         double rq = std::round(q), rr = std::round(r), rs = std::round(s);
         const double dq = std::abs(rq - q), dr = std::abs(rr - r), ds = std::abs(rs - s);
         if ((dq > dr) and (dq > ds)) rq = -rr - rs;
         else if (dr > ds) rr = -rq - rs;

         double lx = std::abs(x - rq - 0.5 * rr);
         double ly = std::abs(y - glRoot3 * 0.5 * rr);
         if (ly > glRoot3 * lx) {
            const double reflected_x = -0.5 * lx + glRoot3 * 0.5 * ly;
            ly = glRoot3 * 0.5 * lx + 0.5 * ly;
            lx = reflected_x;
         }
         if (ly > lx / glRoot3) {
            const double reflected_x = 0.5 * lx + glRoot3 * 0.5 * ly;
            ly = glRoot3 * 0.5 * lx - 0.5 * ly;
            lx = reflected_x;
         }
         return { (lx - 1.0 / 3) * W, (ly - 1.0 / (6 * glRoot3)) * W };
      }
      default: return {};
   }
}

//********************************************************************************************************************
// Coefficients for source_offset = { Cos * X + Sin * Y, -Sin * X + Cos * Y } (inverse clockwise rotation).

struct symmetry_rotation_values {
   double Cos, Sin;
};

inline symmetry_rotation_values symmetry_rotation(double Angle)
{
   const double degrees = std::remainder(Angle, 360.0);
   if (degrees IS 0) return { 1, 0 };
   if (degrees IS 90) return { 0, 1 };
   if (degrees IS -90) return { 0, -1 };
   if (std::abs(degrees) IS 180) return { -1, 0 };
   const double radians = degrees * (std::numbers::pi / 180);
   return { std::cos(radians), std::sin(radians) };
}

// Spectral condition number of [ A B ; C D ].  Normalisation avoids overflow/underflow under uniform scaling.
// sigma_min = abs(det) / sigma_max avoids catastrophic cancellation for strongly anisotropic transforms.
// Singular or non-finite transforms return infinity, allowing the caller to cap its sample count.

inline double symmetry_condition_number(double A, double B, double C, double D)
{
   constexpr double infinity = std::numeric_limits<double>::infinity();
   if (not (std::isfinite(A) and std::isfinite(B) and std::isfinite(C) and std::isfinite(D))) return infinity;
   const double scale = std::max({ std::abs(A), std::abs(B), std::abs(C), std::abs(D) });
   if (scale IS 0) return infinity;
   const double a = A / scale, b = B / scale, c = C / scale, d = D / scale;
   const double bc = b * c;
   const double determinant = std::abs(std::fma(a, d, -bc) + std::fma(-b, c, bc));
   if (determinant IS 0) return infinity;
   const double first = a * a + c * c, second = b * b + d * d;
   const double largest = 0.5 * (first + second + std::hypot(first - second, 2 * (a * b + c * d)));
   return std::max(1.0, largest / determinant);
}
