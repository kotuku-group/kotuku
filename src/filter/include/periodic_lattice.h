// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <tuple>
#include <utility>
#include <kotuku/system/errors.h>

#ifndef IS
#define IS ==
#endif

namespace periodic_lattice_detail {

constexpr int64_t floor_mod(int64_t Index, int64_t Period)
{
   const int64_t remainder = Index % Period;
   return (remainder < 0) ? remainder + Period : remainder;
}

constexpr int64_t floor_div(int64_t Index, int64_t Period)
{
   return Index / Period - (Index % Period < 0);
}

// Operands are reduced and the signed modulus is positive, so their unsigned sum fits.

inline int64_t mul_mod(int64_t A, int64_t B, int64_t Modulus)
{
   constexpr int64_t fast_limit = int64_t(1) << 30;
   if (Modulus <= fast_limit) return (A * B) % Modulus;

   uint64_t a = A, b = B, result = 0, modulus = Modulus;
   while (b) {
      if (b & 1) result = (result + a) % modulus;
      b >>= 1;
      a = (a + a) % modulus;
   }
   return int64_t(result);
}

} // namespace periodic_lattice_detail

// The tilted basis is in Hermite normal form: (H11, 0), (H12, H22).

struct periodic_lattice {
   enum class kind : uint8_t { NONE, AXIS, STRIP_X, STRIP_Y, TILTED };

   kind Kind = kind::NONE;
   int64_t H11 = 0, H12 = 0, H22 = 0;

   static periodic_lattice axis(int64_t X, int64_t Y) {
      return { (X or Y) ? kind::AXIS : kind::NONE, X, 0, Y };
   }

   std::pair<int64_t, int64_t> wrap(int64_t I, int64_t J) const {
      using namespace periodic_lattice_detail;
      switch (Kind) {
         case kind::AXIS:
            return { H11 ? floor_mod(I, H11) : I, H22 ? floor_mod(J, H22) : J };
         case kind::STRIP_X: {
            const auto q = floor_div(I, H11);
            // The other coordinate can grow along the unwrapped direction.  Unsigned intermediates preserve
            // the signed result when representable, including when q * H12 alone would overflow.
            return { floor_mod(I, H11), int64_t(uint64_t(J) - uint64_t(q) * uint64_t(H12)) };
         }
         case kind::STRIP_Y: {
            const auto q = floor_div(J, H12);
            return { int64_t(uint64_t(I) - uint64_t(q) * uint64_t(H11)), floor_mod(J, H12) };
         }
         case kind::TILTED: {
            const auto q = floor_div(J, H22);
            const auto shift = mul_mod(floor_mod(q, H11), H12, H11);
            return { floor_mod(floor_mod(I, H11) - shift, H11), floor_mod(J, H22) };
         }
         default: return { I, J };
      }
   }

   // Callers check the finest octave against their lattice limit before scaling.

   periodic_lattice scaled(int64_t Factor) const {
      return { Kind, H11 * Factor, H12 * Factor, H22 * Factor };
   }

   int64_t max_modulus() const {
      return std::max({ std::abs(H11), std::abs(H12), H22 });
   }
};

struct periodic_domain_matrix {
   double M00, M10; // Horizontal tile direction
   double M01, M11; // Vertical tile direction
};

namespace periodic_lattice_detail {

struct lattice_vector {
   int64_t X, Y;
};

inline double squared(double Value) { return Value * Value; }

inline periodic_lattice strip(lattice_vector Basis)
{
   if (not Basis.Y) return periodic_lattice::axis(std::abs(Basis.X), 0);
   if (not Basis.X) return periodic_lattice::axis(0, std::abs(Basis.Y));
   const bool horizontal = std::abs(Basis.X) >= std::abs(Basis.Y);
   if ((horizontal ? Basis.X : Basis.Y) < 0) Basis = { -Basis.X, -Basis.Y };
   return { horizontal ? periodic_lattice::kind::STRIP_X : periodic_lattice::kind::STRIP_Y, Basis.X, Basis.Y, 0 };
}

// Extended Euclidean algorithm on the Y components.  The coefficients are bounded by the basis components.

inline periodic_lattice hermite(lattice_vector A, lattice_vector B, int64_t Determinant)
{
   int64_t a = std::abs(A.Y), b = std::abs(B.Y);
   int64_t u = 1, v = 0, next_u = 0, next_v = 1;
   while (b) {
      const int64_t q = a / b, remainder = a % b;
      a = b;
      b = remainder;
      const int64_t new_u = u - q * next_u, new_v = v - q * next_v;
      u = next_u;
      v = next_v;
      next_u = new_u;
      next_v = new_v;
   }

   const int64_t h11 = Determinant / a;
   const auto left = mul_mod(floor_mod(A.Y < 0 ? -u : u, h11), floor_mod(A.X, h11), h11);
   const auto right = mul_mod(floor_mod(B.Y < 0 ? -v : v, h11), floor_mod(B.X, h11), h11);
   const auto h12 = int64_t((uint64_t(left) + uint64_t(right)) % uint64_t(h11));
   return h12 ? periodic_lattice{ periodic_lattice::kind::TILTED, h11, h12, a } : periodic_lattice::axis(h11, a);
}

} // namespace periodic_lattice_detail

// Snap the periodic columns of the rotated, anisotropically scaled domain to whole lattice vectors.  A tile still
// spans PeriodX / ScaleX by PeriodY / ScaleY in primitive coordinates.  Zero periods leave their direction open.

inline ERR build_periodic_lattice(int PeriodX, int PeriodY, double ScaleX, double ScaleY, double AngleDegrees,
   int64_t MaxModulus, periodic_lattice &Lattice, periodic_domain_matrix &Matrix)
{
   using namespace periodic_lattice_detail;

   if ((not std::isfinite(AngleDegrees)) or (not std::isfinite(ScaleX)) or (not std::isfinite(ScaleY)) or
       (ScaleX < 0) or (ScaleY < 0) or (PeriodX < 0) or (PeriodY < 0) or
       (PeriodX and (not ScaleX)) or (PeriodY and (not ScaleY))) return ERR::InvalidValue;

   const double remainder = std::fmod(AngleDegrees, 360.0);
   const double angle = (remainder < 0) ? remainder + 360.0 : remainder;
   double c, s;
   if ((angle IS 0) or (angle IS 360)) { c = 1; s = 0; }
   else if (angle IS 90) { c = 0; s = 1; }
   else if (angle IS 180) { c = -1; s = 0; }
   else if (angle IS 270) { c = 0; s = -1; }
   else {
      c = std::cos(angle * std::numbers::pi / 180.0);
      s = std::sin(angle * std::numbers::pi / 180.0);
   }

   periodic_domain_matrix matrix { ScaleX * c, -ScaleY * s, ScaleX * s, ScaleY * c };
   periodic_lattice lattice;
   const double inv_width = PeriodX ? ScaleX / PeriodX : 0.0;
   const double inv_height = PeriodY ? ScaleY / PeriodY : 0.0;
   if ((PeriodX and (not inv_width)) or (PeriodY and (not inv_height))) return ERR::OutOfRange;
   const double ax = PeriodX * c, by = PeriodY * c;
   const double ay = (PeriodX and (s != 0)) ? -s * PeriodX * (ScaleY / ScaleX) : 0.0;
   const double bx = (PeriodY and (s != 0)) ? s * PeriodY * (ScaleX / ScaleY) : 0.0;

   // The candidate integers must be exactly representable in the domain matrix and safe to convert.

   constexpr double basis_limit = 9007199254740992.0;
   if ((not (std::abs(ay) < basis_limit)) or (not (std::abs(bx) < basis_limit))) return ERR::OutOfRange;

   if (PeriodX and PeriodY) {
      lattice_vector a{}, b{};
      constexpr double infinity = std::numeric_limits<double>::infinity();
      auto best = std::tuple(infinity, infinity, infinity);
      const double ideal_det = double(PeriodX) * PeriodY;

      // Visit the surrounding corners in lexicographic order, retaining the first exact tie.
      for (const auto i : { std::floor(ax), std::ceil(ax) }) {
         for (const auto j : { std::floor(ay), std::ceil(ay) }) {
            for (const auto k : { std::floor(bx), std::ceil(bx) }) {
               for (const auto l : { std::floor(by), std::ceil(by) }) {
                  const double det = i * l - j * k;
                  if (det <= 0) continue;
                  const double dx = i - ax, dy = j - ay, ex = k - bx, ey = l - by;
                  // Frobenius norm of the relative change (candidate - ideal) * inverse(ideal).
                  const double error = squared((dx * by - ex * ay) / ideal_det) +
                     squared((ex * ax - dx * bx) / ideal_det) + squared((dy * by - ey * ay) / ideal_det) +
                     squared((ey * ax - dy * bx) / ideal_det);
                  const auto score = std::tuple(error, std::abs(det - ideal_det),
                     squared(dx) + squared(dy) + squared(ex) + squared(ey));
                  if (score < best) {
                     best = score;
                     a = { int64_t(i), int64_t(j) };
                     b = { int64_t(k), int64_t(l) };
                  }
               }
            }
         }
      }

      // Floor and ceil preserve the signs of the ideal components, so the determinant is a sum of non-negative
      // products.  Compute it exactly with integer arithmetic once the optimal basis is known.
      constexpr int64_t max = std::numeric_limits<int64_t>::max();
      if ((a.X and (std::abs(b.Y) > max / std::abs(a.X))) or
          (a.Y and (std::abs(b.X) > max / std::abs(a.Y)))) return ERR::OutOfRange;
      const int64_t diagonal = a.X * b.Y, cross = -a.Y * b.X;
      if (diagonal > max - cross) return ERR::OutOfRange;
      const int64_t det = diagonal + cross;
      if (det <= 0) return ERR::OutOfRange;
      lattice = hermite(a, b, det);
      matrix = { a.X * inv_width, a.Y * inv_width, b.X * inv_height, b.Y * inv_height };
   }
   else if (PeriodX or PeriodY) {
      const bool horizontal = PeriodX > 0;
      const double x = horizontal ? ax : bx, y = horizontal ? ay : by;
      const double inverse_tile = horizontal ? inv_width : inv_height;
      // If the noise is constant along the periodic axis, it already repeats there.
      if ((ScaleX and ScaleY) or (x != 0) or (y != 0)) {
         lattice_vector basis{};
         double best = INFINITY;
         for (const auto i : { std::floor(x), std::ceil(x) }) {
            for (const auto j : { std::floor(y), std::ceil(y) }) {
               if ((i IS 0) and (j IS 0)) continue;
               const double dx = ScaleX ? (i - x) * (inverse_tile / ScaleX) : 0.0;
               const double dy = ScaleY ? (j - y) * (inverse_tile / ScaleY) : 0.0;
               const double error = squared(dx) + squared(dy);
               if (error < best) {
                  best = error;
                  basis = { int64_t(i), int64_t(j) };
               }
            }
         }
         if (not std::isfinite(best)) return ERR::OutOfRange;
         lattice = strip(basis);

         // Rotate the snapped column in stretch-normalised coordinates to obtain the open direction.
         if (horizontal) {
            matrix.M00 = basis.X * inverse_tile;
            matrix.M10 = basis.Y * inverse_tile;
            if (ScaleY) {
               matrix.M01 = -(matrix.M10 / ScaleY) * ScaleX;
               matrix.M11 = (matrix.M00 / ScaleX) * ScaleY;
            }
         }
         else {
            matrix.M01 = basis.X * inverse_tile;
            matrix.M11 = basis.Y * inverse_tile;
            if (ScaleX) {
               matrix.M00 = (matrix.M11 / ScaleY) * ScaleX;
               matrix.M10 = -(matrix.M01 / ScaleX) * ScaleY;
            }
         }
      }
   }

   if ((lattice.max_modulus() > MaxModulus) or (not std::isfinite(matrix.M00)) or
       (not std::isfinite(matrix.M10)) or (not std::isfinite(matrix.M01)) or
       (not std::isfinite(matrix.M11))) return ERR::OutOfRange;
   Lattice = lattice;
   Matrix = matrix;
   return ERR::Okay;
}
