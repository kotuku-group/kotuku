// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Independent RK2 streamlines share the grain and direction lattices of an output tile.

#pragma once

#include "flow_direction_field.h"
#include "filter_simd.h"

#ifdef KOTUKU_AVX2

namespace flow_lic_simd {

constexpr int TILE_WIDTH = 64, TILE_HEIGHT = 16;
constexpr int MAX_VERTICES = 8192;

struct grid {
   int64_t Left, Top;
   int Width, Height;
   TClipRectangle<double> SeedBounds;

   bool set(double X0, double X1, double Y0, double Y1, double PadX, double PadY, int Limit) {
      // A unit RK2 direction bounds the displacement along either axis. Include the bilinear neighbour
      // and a cell of slack for floating-point roundoff at the edge of the halo.
      const double left = std::floor(X0 - PadX) - 1, right = std::ceil(X1 + PadX) + 2;
      const double top = std::floor(Y0 - PadY) - 1, bottom = std::ceil(Y1 + PadY) + 2;
      if (not ((std::abs(left) < FLOW_ANGLE_INDEX_LIMIT) and (std::abs(right) < FLOW_ANGLE_INDEX_LIMIT) and
         (std::abs(top) < FLOW_ANGLE_INDEX_LIMIT) and (std::abs(bottom) < FLOW_ANGLE_INDEX_LIMIT) and
         ((right - left) * (bottom - top) <= Limit))) return false;
      SeedBounds = { X0 - 0.25, Y0 - 0.25, X1 + 0.25, Y1 + 0.25 };
      Left = int64_t(left);
      Top = int64_t(top);
      Width = int(right - left);
      Height = int(bottom - top);
      return true;
   }
};

template<class NoiseType, int FieldSize>
struct tile_storage {
   grid Grain, Field;
   bool Uniform;
   NoiseType Noise[MAX_VERTICES];
   float DX[FieldSize], DY[FieldSize];

   // Project the four corner seeds in double precision before bounding the lattices.
   bool prepare(const auto &Clip, int X, int Y, int Width, int Height, const flow_grain_noise &G,
      const flow_direction_field &F, double Reach) {
      auto g = TCR_EXPANDING, f = TCR_EXPANDING;
      const auto &m = F.ToScene;
      for (int y : { Y, Y + Height - 1 }) {
         for (int x : { X, X + Width - 1 }) {
            bool valid = true;
            Clip.sample_row(y, { x, x + 1 }, [&](int, double PX, double PY) {
               // A seed-relative float trace cannot reproduce double steps lost at a huge primitive origin.
               valid = (std::abs(PX) < FLOW_ANGLE_INDEX_LIMIT * Reach) and
                  (std::abs(PY) < FLOW_ANGLE_INDEX_LIMIT * Reach) and
                  (std::abs(PX * m.sx) + std::abs(PY * m.shx) < FLOW_ANGLE_INDEX_LIMIT) and
                  (std::abs(PX * m.shy) + std::abs(PY * m.sy) < FLOW_ANGLE_INDEX_LIMIT);
               const double gx = (PX - G.OriginX) * G.InvSpacingX, gy = (PY - G.OriginY) * G.InvSpacingY;
               F.ToScene.transform(&PX, &PY);
               PX -= 0.5;
               PY -= 0.5;
               valid = valid and std::isfinite(gx) and std::isfinite(gy) and
                  std::isfinite(PX) and std::isfinite(PY);
               g.expanding({ gx, gy, gx, gy });
               f.expanding({ PX, PY, PX, PY });
            });
            if (not valid) return false;
         }
      }
      if (not Grain.set(g.left, g.right, g.top, g.bottom, Reach * G.InvSpacingX, Reach * G.InvSpacingY,
          MAX_VERTICES) or
          not Field.set(f.left, f.right, f.top, f.bottom, Reach * (std::abs(m.sx) + std::abs(m.shx)),
             Reach * (std::abs(m.shy) + std::abs(m.sy)), FieldSize)) return false;

      for (int y = 0; y < Grain.Height; y++) {
         const auto j = cellular_wrap(Grain.Top + y, G.PeriodY);
         for (int x = 0; x < Grain.Width; x++) {
            const auto i = cellular_wrap(Grain.Left + x, G.PeriodX);
            const auto key = cellular_row_key(cellular_column_key(G.Seed, i), j);
            Noise[y * Grain.Width + x] = NoiseType(2.0 * cellular_unit(key) - 1.0);
         }
      }

      Uniform = true;
      auto probe = *F.Map;
      probe.Contract.Interpolation = filter_interpolation::NEAREST;
      for (int y = 0; y < Field.Height; y++) {
         for (int x = 0; x < Field.Width; x++) {
            const auto sx = Field.Left + x, sy = Field.Top + y;
            flow_vec2 v;
            if (F.Angle) {
               v = F.Angles->unit(sx - F.Angles->OriginX, sy - F.Angles->OriginY);
               if (std::isnan(v.X)) v = {};
            }
            else {
               const auto value = probe.sample(double(sx) + 0.5, double(sy) + 0.5);
               v = { value[0], value[1] };
               if (not ((std::abs(v.X) < 1.e15) and (std::abs(v.Y) < 1.e15))) return false;
            }
            DX[y * Field.Width + x] = float(v.X);
            DY[y * Field.Width + x] = float(v.Y);
            if ((DX[0] != float(v.X)) or (DY[0] != float(v.Y))) Uniform = false;
         }
      }
      return true;
   }
};

using tile = tile_storage<float, MAX_VERTICES>;
using wide_tile = tile_storage<double, 2 * MAX_VERTICES>;

// Keep an integer lattice index and a fractional offset for each seed. This preserves sub-pixel precision
// for translated scenes and makes the integration independent of where the tile begins.
struct seeds {
   int Index[8];
   float X[8], Y[8];

   bool set(int Lane, double PX, double PY, const grid &Grid) {
      // Reject a numerically unstable projection before converting a coordinate into a gather index.
      if (not Grid.SeedBounds.hit_test(PX, PY)) return false;
      const double ix = std::floor(PX), iy = std::floor(PY);
      Index[Lane] = int(int64_t(iy) - Grid.Top) * Grid.Width + int(int64_t(ix) - Grid.Left);
      X[Lane] = float(PX - ix);
      Y[Lane] = float(PY - iy);
      return true;
   }

   void fill_tail(int Count) {
      for (int i = Count; i < 8; i++) {
         Index[i] = Index[0];
         X[i] = X[0];
         Y[i] = Y[0];
      }
   }
};

struct point { __m256 X, Y; };
struct lattice {
   __m256i Base, Stride;
   point Offset;
};

KOTUKU_TARGET_AVX2 inline lattice load(const seeds &Seeds, int Stride)
{
   return { _mm256_loadu_si256((const __m256i *)Seeds.Index), _mm256_set1_epi32(Stride),
      { _mm256_loadu_ps(Seeds.X), _mm256_loadu_ps(Seeds.Y) } };
}

struct cell { __m256i Index; __m256 X, Y; };

KOTUKU_TARGET_AVX2 inline cell locate(const lattice &L, __m256 X, __m256 Y)
{
   X = _mm256_add_ps(L.Offset.X, X);
   Y = _mm256_add_ps(L.Offset.Y, Y);
   const auto ix = _mm256_floor_ps(X), iy = _mm256_floor_ps(Y);
   const auto row = _mm256_mullo_epi32(_mm256_cvttps_epi32(iy), L.Stride);
   return { _mm256_add_epi32(L.Base, _mm256_add_epi32(row, _mm256_cvttps_epi32(ix))),
      _mm256_sub_ps(X, ix), _mm256_sub_ps(Y, iy) };
}

KOTUKU_TARGET_AVX2 inline __m256 lerp(__m256 A, __m256 B, __m256 T)
{
   return _mm256_add_ps(A, _mm256_mul_ps(T, _mm256_sub_ps(B, A)));
}

KOTUKU_TARGET_AVX2 inline __m256 bilinear(const float *Data, int Width, const cell &C)
{
   const auto a = _mm256_i32gather_ps(Data, C.Index, 4), b = _mm256_i32gather_ps(Data + 1, C.Index, 4);
   const auto c = _mm256_i32gather_ps(Data + Width, C.Index, 4);
   const auto d = _mm256_i32gather_ps(Data + Width + 1, C.Index, 4);
   return lerp(lerp(a, b, C.X), lerp(c, d, C.X), C.Y);
}

KOTUKU_TARGET_AVX2 inline __m256 fade(__m256 T)
{
   const auto p = _mm256_sub_ps(_mm256_mul_ps(T, _mm256_set1_ps(6)), _mm256_set1_ps(15));
   const auto cubic = _mm256_mul_ps(_mm256_mul_ps(T, T), T);
   return _mm256_mul_ps(cubic, _mm256_add_ps(_mm256_mul_ps(T, p), _mm256_set1_ps(10)));
}

struct batch {
   const tile &Tile;
   lattice Grain, Field;
   __m256 GX, GY, SX, SHX, SHY, SY;
   point Base;
   float Strength;
   bool Angle, Encoded;

   KOTUKU_TARGET_AVX2 __m256 grain(point P) const {
      auto c = locate(Grain, _mm256_mul_ps(P.X, GX), _mm256_mul_ps(P.Y, GY));
      c.X = fade(c.X);
      c.Y = fade(c.Y);
      return bilinear(Tile.Noise, Tile.Grain.Width, c);
   }

   KOTUKU_TARGET_AVX2 point direction(point P) const {
      const auto c = locate(Field, _mm256_add_ps(_mm256_mul_ps(P.X, SX), _mm256_mul_ps(P.Y, SHX)),
         _mm256_add_ps(_mm256_mul_ps(P.X, SHY), _mm256_mul_ps(P.Y, SY)));
      auto x = bilinear(Tile.DX, Tile.Field.Width, c), y = bilinear(Tile.DY, Tile.Field.Width, c);
      const auto one = _mm256_set1_ps(1);
      if (Encoded and not Angle) {
         x = _mm256_sub_ps(_mm256_add_ps(x, x), one);
         y = _mm256_sub_ps(_mm256_add_ps(y, y), one);
      }
      auto len2 = _mm256_add_ps(_mm256_mul_ps(x, x), _mm256_mul_ps(y, y));
      const auto eps2 = _mm256_set1_ps(float(FLOW_CURL_EPSILON * FLOW_CURL_EPSILON));
      auto valid = _mm256_cmp_ps(len2, eps2, _CMP_GE_OQ);
      if (Strength < 1.0f) {
         auto pull = _mm256_set1_ps(Strength);
         if (Angle) pull = _mm256_div_ps(pull, _mm256_sqrt_ps(_mm256_max_ps(len2, eps2)));
         const auto base = _mm256_set1_ps(1.0f - Strength);
         x = _mm256_add_ps(_mm256_mul_ps(base, Base.X), _mm256_mul_ps(pull, x));
         y = _mm256_add_ps(_mm256_mul_ps(base, Base.Y), _mm256_mul_ps(pull, y));
         len2 = _mm256_add_ps(_mm256_mul_ps(x, x), _mm256_mul_ps(y, y));
         valid = _mm256_and_ps(valid, _mm256_cmp_ps(len2, eps2, _CMP_GE_OQ));
      }
      const auto n = _mm256_max_ps(len2, eps2);
      // One Newton iteration recovers float precision from the reciprocal square-root estimate.
      const auto estimate = _mm256_rsqrt_ps(n);
      const auto error = _mm256_sub_ps(one, _mm256_mul_ps(_mm256_mul_ps(n, estimate), estimate));
      const auto inv = _mm256_add_ps(estimate, _mm256_mul_ps(_mm256_mul_ps(_mm256_set1_ps(0.5f), estimate), error));
      return { _mm256_blendv_ps(Base.X, _mm256_mul_ps(x, inv), valid),
         _mm256_blendv_ps(Base.Y, _mm256_mul_ps(y, inv), valid) };
   }
};

KOTUKU_TARGET_AVX2 inline point advance(point P, point V, __m256 H)
{
   return { _mm256_add_ps(P.X, _mm256_mul_ps(H, V.X)), _mm256_add_ps(P.Y, _mm256_mul_ps(H, V.Y)) };
}

template<bool Uniform>
KOTUKU_TARGET_AVX2 inline __m256 convolve(const batch &B, const flow_lic_kernel &Kernel)
{
   const point origin { _mm256_setzero_ps(), _mm256_setzero_ps() };
   auto sum = _mm256_mul_ps(B.grain(origin), _mm256_set1_ps(float(Kernel.Weight[0])));
   const auto centre = B.direction(origin);
   for (int sign : { -1, 1 }) {
      const auto h = _mm256_set1_ps(float(sign)), half = _mm256_set1_ps(0.5f * float(sign));
      point a = origin, end = origin;
      int traced = 0;
      for (int k = 1; k <= Kernel.taps(); k++) {
         const double position = double(k) * Kernel.TapStep;
         while (double(traced) < position) {
            a = end;
            // A constant lattice gives every midpoint the centre direction. Keep the same order of
            // float steps and taps so that rendering a smaller tile produces identical samples.
            auto midpoint = centre;
            if constexpr (not Uniform) {
               const auto v = traced ? B.direction(a) : centre;
               midpoint = B.direction(advance(a, v, half));
            }
            end = advance(a, midpoint, h);
            traced++;
         }
         const auto t = _mm256_set1_ps(float(position - double(traced - 1)));
         const auto noise = B.grain({ lerp(a.X, end.X, t), lerp(a.Y, end.Y, t) });
         sum = _mm256_add_ps(sum, _mm256_mul_ps(noise, _mm256_set1_ps(float(Kernel.Weight[k]))));
      }
   }
   return _mm256_mul_ps(sum, _mm256_set1_ps(float(Kernel.Norm)));
}

KOTUKU_TARGET_AVX2 inline void sample(const tile &Tile, const seeds &G, const seeds &F, const flow_grain_noise &Noise,
   const flow_lic_kernel &Kernel, const flow_direction_field &Field, flow_vec2 Base, double Strength,
   double StepLength, float *Result)
{
   const auto &m = Field.ToScene;
   const batch b { Tile, load(G, Tile.Grain.Width), load(F, Tile.Field.Width),
      _mm256_set1_ps(float(StepLength * Noise.InvSpacingX)), _mm256_set1_ps(float(StepLength * Noise.InvSpacingY)),
      _mm256_set1_ps(float(StepLength * m.sx)), _mm256_set1_ps(float(StepLength * m.shx)),
      _mm256_set1_ps(float(StepLength * m.shy)), _mm256_set1_ps(float(StepLength * m.sy)),
      { _mm256_set1_ps(float(Base.X)), _mm256_set1_ps(float(Base.Y)) }, float(Strength), Field.Angle, Field.Encoded };
   _mm256_storeu_ps(Result, Tile.Uniform ? convolve<true>(b, Kernel) : convolve<false>(b, Kernel));
}

// The original float kernel and the scalar fallback round differently.  For larger vector fields keep the
// scalar sampler's absolute primitive coordinates, double grain and RK2 arithmetic, four pixels at a time.

struct wide_point { __m256d X, Y; };
struct wide_cell { __m128i Index; __m256d X, Y; };

KOTUKU_TARGET_AVX2 inline __m256d broadcast(double Value)
{
   return _mm256_set1_pd(Value);
}

KOTUKU_TARGET_AVX2 inline wide_point advance(wide_point P, wide_point V, double H)
{
   return { _mm256_add_pd(P.X, _mm256_mul_pd(broadcast(H), V.X)),
      _mm256_add_pd(P.Y, _mm256_mul_pd(broadcast(H), V.Y)) };
}

KOTUKU_TARGET_AVX2 inline __m256d lerp(__m256d A, __m256d B, __m256d T)
{
   return _mm256_add_pd(A, _mm256_mul_pd(T, _mm256_sub_pd(B, A)));
}

KOTUKU_TARGET_AVX2 inline __m256d fade(__m256d T)
{
   const auto p = _mm256_sub_pd(_mm256_mul_pd(T, broadcast(6)), broadcast(15));
   const auto cubic = _mm256_mul_pd(_mm256_mul_pd(T, T), T);
   return _mm256_mul_pd(cubic, _mm256_add_pd(_mm256_mul_pd(T, p), broadcast(10)));
}

struct wide_batch {
   const wide_tile &Tile;
   const flow_grain_noise &Noise;
   const flow_direction_field &Field;
   flow_vec2 Base;
   double Strength;
   bool Valid = true;

   KOTUKU_TARGET_AVX2 wide_cell locate(const grid &Grid, __m256d X, __m256d Y, int OriginX = 0, int OriginY = 0) {
      const auto fx = _mm256_floor_pd(X), fy = _mm256_floor_pd(Y);
      const auto ix = _mm256_sub_pd(fx, broadcast(double(Grid.Left - OriginX)));
      const auto iy = _mm256_sub_pd(fy, broadcast(double(Grid.Top - OriginY)));
      const auto x_ok = _mm256_and_pd(_mm256_cmp_pd(ix, broadcast(0), _CMP_GE_OQ),
         _mm256_cmp_pd(ix, broadcast(Grid.Width - 1), _CMP_LT_OQ));
      const auto y_ok = _mm256_and_pd(_mm256_cmp_pd(iy, broadcast(0), _CMP_GE_OQ),
         _mm256_cmp_pd(iy, broadcast(Grid.Height - 1), _CMP_LT_OQ));
      if (_mm256_movemask_pd(_mm256_and_pd(x_ok, y_ok)) != 15) {
         Valid = false;
         return { _mm_setzero_si128(), broadcast(0), broadcast(0) };
      }
      const auto index = _mm256_add_pd(ix, _mm256_mul_pd(iy, broadcast(Grid.Width)));
      return { _mm256_cvttpd_epi32(index), _mm256_sub_pd(X, fx), _mm256_sub_pd(Y, fy) };
   }

   KOTUKU_TARGET_AVX2 __m256d grain(wide_point P) {
      const auto gx = _mm256_mul_pd(_mm256_sub_pd(P.X, broadcast(Noise.OriginX)), broadcast(Noise.InvSpacingX));
      const auto gy = _mm256_mul_pd(_mm256_sub_pd(P.Y, broadcast(Noise.OriginY)), broadcast(Noise.InvSpacingY));
      const auto c = locate(Tile.Grain, gx, gy);
      const auto s = fade(c.X), t = fade(c.Y);
      const auto *a = Tile.Noise, *b = a + Tile.Grain.Width;
      const auto top = lerp(_mm256_i32gather_pd(a, c.Index, 8), _mm256_i32gather_pd(a + 1, c.Index, 8), s);
      const auto bottom = lerp(_mm256_i32gather_pd(b, c.Index, 8), _mm256_i32gather_pd(b + 1, c.Index, 8), s);
      return lerp(top, bottom, t);
   }

   // filter_map_view::sample interpolates in double but returns a float per channel.

   KOTUKU_TARGET_AVX2 __m256d component(const float *Data, const wide_cell &C) const {
      const auto *next = Data + Tile.Field.Width;
      const auto a = _mm256_cvtps_pd(_mm_i32gather_ps(Data, C.Index, 4));
      const auto b = _mm256_cvtps_pd(_mm_i32gather_ps(Data + 1, C.Index, 4));
      const auto c = _mm256_cvtps_pd(_mm_i32gather_ps(next, C.Index, 4));
      const auto d = _mm256_cvtps_pd(_mm_i32gather_ps(next + 1, C.Index, 4));
      const auto value = filter_simd_lerp(filter_simd_lerp(a, b, C.X), filter_simd_lerp(c, d, C.X), C.Y);
      const auto v = _mm256_cvtps_pd(_mm256_cvtpd_ps(value));
      return Field.Encoded ? _mm256_sub_pd(_mm256_add_pd(v, v), broadcast(1)) : v;
   }

   KOTUKU_TARGET_AVX2 __m256d project(wide_point P, double SX, double SY, double Offset, int Origin) const {
      const auto q = _mm256_add_pd(_mm256_mul_pd(P.X, broadcast(SX)), _mm256_mul_pd(P.Y, broadcast(SY)));
      const auto local = _mm256_sub_pd(_mm256_add_pd(q, broadcast(Offset)), broadcast(Origin));
      return _mm256_sub_pd(local, broadcast(0.5));
   }

   KOTUKU_TARGET_AVX2 wide_point direction(wide_point P) {
      const auto &m = Field.ToScene;
      const auto &src = Field.Map->Source;
      const auto cell = locate(Tile.Field, project(P, m.sx, m.shx, m.tx, src.OriginX),
         project(P, m.shy, m.sy, m.ty, src.OriginY), src.OriginX, src.OriginY);
      auto x = component(Tile.DX, cell), y = component(Tile.DY, cell);
      auto len2 = _mm256_add_pd(_mm256_mul_pd(x, x), _mm256_mul_pd(y, y));
      auto valid = _mm256_cmp_pd(len2, broadcast(FLOW_CURL_EPSILON * FLOW_CURL_EPSILON), _CMP_GE_OQ);
      if (Strength < 1.0) {
         x = _mm256_add_pd(broadcast((1.0 - Strength) * Base.X), _mm256_mul_pd(broadcast(Strength), x));
         y = _mm256_add_pd(broadcast((1.0 - Strength) * Base.Y), _mm256_mul_pd(broadcast(Strength), y));
         len2 = _mm256_add_pd(_mm256_mul_pd(x, x), _mm256_mul_pd(y, y));
      }
      const auto len = _mm256_sqrt_pd(len2);
      const auto usable = _mm256_cmp_pd(len, broadcast(FLOW_CURL_EPSILON), _CMP_GE_OQ);
      valid = (Strength < 1.0) ? _mm256_and_pd(valid, usable) : usable;
      const auto divisor = _mm256_blendv_pd(broadcast(1), len, valid);
      return { _mm256_blendv_pd(broadcast(Base.X), _mm256_div_pd(x, divisor), valid),
         _mm256_blendv_pd(broadcast(Base.Y), _mm256_div_pd(y, divisor), valid) };
   }

   KOTUKU_TARGET_AVX2 bool sample(const double *X, const double *Y, const flow_lic_kernel &Kernel,
      double StepLength, double *Result) {
      const wide_point origin { _mm256_loadu_pd(X), _mm256_loadu_pd(Y) };
      auto sum = _mm256_mul_pd(grain(origin), broadcast(Kernel.Weight[0]));
      const auto centre = direction(origin);
      for (double h : { -StepLength, StepLength }) {
         wide_point a = origin, end = origin;
         int traced = 0;
         for (int k = 1; k <= Kernel.taps(); k++) {
            const double position = double(k) * Kernel.TapStep;
            while (double(traced) < position) {
               a = end;
               const auto v = traced ? direction(a) : centre;
               end = advance(a, direction(advance(a, v, 0.5 * h)), h);
               traced++;
            }
            const double t = position - double(traced - 1);
            const auto p = (t IS 1.0) ? end : wide_point {
               lerp(a.X, end.X, broadcast(t)), lerp(a.Y, end.Y, broadcast(t)) };
            sum = _mm256_add_pd(sum, _mm256_mul_pd(grain(p), broadcast(Kernel.Weight[k])));
         }
      }
      _mm256_storeu_pd(Result, _mm256_mul_pd(sum, broadcast(Kernel.Norm)));
      return Valid;
   }
};

} // namespace flow_lic_simd
#endif
