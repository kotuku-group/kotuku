#pragma once

// Pointwise MathFX kernels.  Strips contain doubles until the surface store validates and quantises the result.
// An invalid operation produces a non-finite lane so that stores can apply either domain policy independently.

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include "filter_sampling.h"
#include "../../link/linear_rgb.h"
#include "../../link/simd_avx2.h"

namespace math_kernels {

constexpr int STRIP_WIDTH = 64;
constexpr double FLOAT_LIMIT = std::numeric_limits<float>::max();
constexpr double INVALID = std::numeric_limits<double>::quiet_NaN();
constexpr double HYPOT_MIN = 1e-150, HYPOT_MAX = 1e150;
constexpr double HYPOT_SQ_MIN = HYPOT_MIN * HYPOT_MIN, HYPOT_SQ_MAX = HYPOT_MAX * HYPOT_MAX;

struct alignas(32) strip {
   double Data[STRIP_WIDTH];
};

inline bool needs_scaled_hypot(double Magnitude)
{
   return (Magnitude > HYPOT_MAX) or ((Magnitude != 0) and (Magnitude < HYPOT_MIN));
}

// An immediate occupies no strip.  Bound numerical inputs have already been sanitised by their loader.

struct source {
   const double *Data = nullptr;
   double Value = 0;

   double operator[](int I) const { return Data ? Data[I] : Value; }

   bool needs_hypot() const { return (not Data) and needs_scaled_hypot(std::abs(Value)); }
};

struct inputs {
   source A, B, C, D; // DOT uses (A, B) and (C, D).  POSITION takes the first centre, scale, row term and offset.
};

using rows = std::array<const float *, 3>;
using row_kernel = int (*)(const inputs &, const rows &, float *, int);
using kernel = void (*)(const inputs &, double *, double *, int);

//********************************************************************************************************************
// A reduced, axis-aligned grid keeps partial cells at the filter edges.  If the nominal centre falls outside
// the primitive, use the midpoint of the covered interval.  Leave interior samples on their original grid.
// Each POSITION strip is either a horizontal ramp (of either sign) or a constant Y coordinate.

inline void adjust_position_edges(double *Values, int Count, double DX, double DY)
{
   auto outside = [](double V) { return (V < 0.0) or (V >= 1.0); };
   auto midpoint = [](double V, double Span) {
      const double radius = 0.5 * std::abs(Span);
      return 0.5 * (std::clamp(V - radius, 0.0, 1.0) + std::clamp(V + radius, 0.0, 1.0));
   };

   if (DX IS 0.0) {
      if (outside(Values[0])) std::fill_n(Values, Count, midpoint(Values[0], DY));
   }
   else {
      int i = 0;
      for (; (i < Count) and outside(Values[i]); ++i) Values[i] = midpoint(Values[i], DX);
      for (int j = Count - 1; (j >= i) and outside(Values[j]); --j) Values[j] = midpoint(Values[j], DX);
   }
}

//********************************************************************************************************************
// Scalar reference and tails.  Preserve the excluded endpoint of floored modulo even after rounding.

template<MTH Op>
inline void scalar_op(const inputs &In, double *Out, double *Y, int Count, int Start = 0)
{
   for (int i = Start; i < Count; i++) {
      const double a = In.A[i], b = In.B[i], c = In.C[i];
      double v;
      switch (Op) {
         case MTH::ADD:      v = a + b; break;
         case MTH::SUBTRACT: v = a - b; break;
         case MTH::MULTIPLY: v = a * b; break;
         case MTH::DIVIDE:   v = (b IS 0) ? INVALID : a / b; break;
         case MTH::MODULO: {
            if (b IS 0) v = INVALID;
            else {
               v = std::fmod(a, b);
               if ((v != 0) and (std::signbit(v) != std::signbit(b))) v += b;
               if (v IS b) v = 0;
            }
            break;
         }
         case MTH::MIN: v = std::min(a, b); break;
         case MTH::MAX: v = std::max(a, b); break;
         case MTH::POW: v = std::pow(a, b); break;
         case MTH::HYPOT:
         case MTH::LENGTH:
         case MTH::NORMALISE: {
            const double sum = a * a + b * b;
            double len;
            if ((sum >= HYPOT_SQ_MIN) and (sum <= HYPOT_SQ_MAX)) [[likely]] len = std::sqrt(sum);
            else if ((a IS 0) and (b IS 0)) len = 0;
            else len = std::hypot(a, b);
            if constexpr (Op IS MTH::NORMALISE) {
               const bool ok = (len != 0) and std::isfinite(len);
               v = ok ? a / len : INVALID;
               Y[i] = ok ? b / len : INVALID;
            }
            else v = len;
            break;
         }
         case MTH::SQRT:   v = std::sqrt(a); break;
         case MTH::EXP:    v = std::exp(a); break;
         case MTH::LOG:    v = (a <= 0) ? INVALID : std::log(a); break;
         case MTH::NEGATE: v = -a; break;
         case MTH::ABS:    v = std::abs(a); break;
         case MTH::SIGN:   v = (a > 0) - (a < 0); break;
         case MTH::FLOOR:  v = std::floor(a); break;
         case MTH::CEIL:   v = std::ceil(a); break;
         case MTH::ROUND:  v = std::round(a); break;
         case MTH::FRACT:  v = a - std::floor(a); if (v >= 1) v = 0; break;
         case MTH::SIN:    v = std::sin(a); break;
         case MTH::COS:    v = std::cos(a); break;
         case MTH::TAN:    v = std::tan(a); break;
         case MTH::ASIN:   v = std::asin(a); break;
         case MTH::ACOS:   v = std::acos(a); break;
         case MTH::ATAN:   v = std::atan(a); break;
         case MTH::ATAN2:  v = ((a IS 0) and (b IS 0)) ? 0 : std::atan2(a, b); break;
         case MTH::LESS:          v = a < b; break;
         case MTH::LESS_EQUAL:    v = a <= b; break;
         case MTH::GREATER:       v = a > b; break;
         case MTH::GREATER_EQUAL: v = a >= b; break;
         case MTH::EQUAL:         v = a IS b; break;
         case MTH::NOT_EQUAL:     v = a != b; break;
         case MTH::LERP:          v = a + c * (b - a); break;
         case MTH::CLAMP:         v = (b > c) ? INVALID : std::min(std::max(a, b), c); break;
         case MTH::SMOOTHSTEP: {
            if (b IS c) v = INVALID;
            else {
               const double t = std::clamp((a - b) / (c - b), 0.0, 1.0);
               v = t * t * (3.0 - 2.0 * t);
            }
            break;
         }
         case MTH::SELECT:    v = (a != 0) ? b : c; break;
         case MTH::PACK:      v = a; Y[i] = b; break;
         case MTH::VEC_X:     v = a; break;
         case MTH::VEC_Y:     v = b; break;
         case MTH::DOT:       v = a * c + b * In.D[i]; break;
         case MTH::POSITION:  v = (a + i) * b + c + In.D.Value; break;
         default:             v = INVALID; break;
      }
      Out[i] = v;
   }
}

//********************************************************************************************************************
// The optional alpha strip records source validity for PRESERVE, independently of the sanitised sample value.

struct scalar {
   template<MTH Op>
   static void eval(const inputs &In, double *Out, double *Y, int Count) {
      scalar_op<Op>(In, Out, Y, Count);
   }

   static void eval_trunc(const inputs &In, double *Out, double *, int Count) {
      for (int i = 0; i < Count; i++) Out[i] = std::trunc(In.A[i]);
   }

   static bool all_finite(const double *Data, int Count) {
      for (int i = 0; i < Count; i++) {
         if (not std::isfinite(Data[i])) return false;
      }
      return true;
   }

   template<bool Vector>
   static void load(const float *Src, double *X, double *Y, int Count, double *Alpha, int Start = 0) {
      for (int i = Start; i < Count; i++) {
         const double x = Src[Vector ? 2 * i : i], y = Vector ? Src[2 * i + 1] : 0;
         const bool ok = std::isfinite(x) and std::isfinite(y);
         X[i] = ok ? x : 0;
         if constexpr (Vector) Y[i] = ok ? y : 0;
         if (Alpha) Alpha[i] = ok ? 1 : 0;
      }
   }

   template<bool Strict>
   static bool round_f32(double *Data, int Count) {
      for (int i = 0; i < Count; i++) {
         const bool ok = std::abs(Data[i]) <= FLOAT_LIMIT;
         if (Strict and (not ok)) return false;
         const float sample = ok ? float(Data[i]) : 0.0f;
         Data[i] = (sample IS 0) ? 0.0 : double(sample);
      }
      return true;
   }

   template<bool Strict, bool Vector>
   static void store(const double *X, const double *Y, float *Dst, int Count, bool &Failed, int Start = 0) {
      for (int i = Start; i < Count; i++) {
         for (int j = 0; j < (Vector ? 2 : 1); j++) {
            const double v = j ? Y[i] : X[i];
            const bool ok = std::abs(v) <= FLOAT_LIMIT;
            if (Strict and (not ok)) { Failed = true; return; }
            const float sample = ok ? float(v) : 0.0f;
            Dst[(Vector ? 2 * i : i) + j] = (sample IS 0) ? 0.0f : sample;
         }
      }
   }
};

#if defined(KOTUKU_SSE42) or defined(KOTUKU_AVX2)

// Keep the common loops inside the ISA-specific entry points, including when compiling without -mavx2.

#if defined(__GNUC__) or defined(__clang__)
   #define MATH_INLINE inline __attribute__((always_inline))
   #define MATH_NOINLINE __attribute__((noinline, cold))
#else
   #define MATH_INLINE __forceinline
   #define MATH_NOINLINE __declspec(noinline)
#endif

template<MTH Op>
MATH_NOINLINE void hypot_fallback(const inputs &In, double *Out, double *Y, int End, int Start)
{
   scalar_op<Op>(In, Out, Y, End, Start);
}

// The direct form reads and stores scalar surfaces in registers.  The caller passes any tail to the strip path.

template<class Ops>
MATH_INLINE typename Ops::value sanitise(const float *Src)
{
   const auto v = Ops::widen(Src);
   return Ops::mask(v, Ops::le(Ops::abs(v), Ops::splat(FLOAT_LIMIT)));
}

template<class Ops, MTH Op, bool Direct = false, bool Rounded = false>
MATH_INLINE int eval_simd(const inputs &In, double *Out, double *Y, int Count,
   const rows *Rows = nullptr, float *Dst = nullptr)
{
   using V = typename Ops::value;
   const V zero = Ops::splat(0), one = Ops::splat(1);
   const V hypot_lo = Ops::splat(HYPOT_SQ_MIN), hypot_hi = Ops::splat(HYPOT_SQ_MAX);
   const V av = Ops::splat(In.A.Value), bv = Ops::splat(In.B.Value);
   const V cv = Ops::splat(In.C.Value), dv = Ops::splat(In.D.Value);
   const bool varying_edges = Direct ? ((*Rows)[1] or (*Rows)[2]) : (In.B.Data or In.C.Data);
   int i = 0;
   for (; i + Ops::Width <= Count; i += Ops::Width) {
      V a, b, c;
      if constexpr (Direct) {
         a = (*Rows)[0] ? sanitise<Ops>((*Rows)[0] + i) : av;
         b = (*Rows)[1] ? sanitise<Ops>((*Rows)[1] + i) : bv;
         c = (*Rows)[2] ? sanitise<Ops>((*Rows)[2] + i) : cv;
      }
      else {
         a = In.A.Data ? Ops::read(In.A.Data + i) : av;
         b = In.B.Data ? Ops::read(In.B.Data + i) : bv;
         c = In.C.Data ? Ops::read(In.C.Data + i) : cv;
      }
      V v;
      switch (Op) {
         case MTH::ADD:      v = Ops::add(a, b); break;
         case MTH::SUBTRACT: v = Ops::sub(a, b); break;
         case MTH::MULTIPLY: v = Ops::mul(a, b); break;
         case MTH::DIVIDE:
            v = Ops::div(a, b);
            // Unrounded results may feed comparisons in an expression.  Match scalar division by zero.
            if constexpr (not Direct and not Rounded) {
               if (In.B.Data) v = Ops::blend(v, Ops::splat(INVALID), Ops::eq(b, zero));
            }
            break;
         case MTH::MIN:      v = Ops::min(b, a); break;
         case MTH::MAX:      v = Ops::max(b, a); break;
         case MTH::SQRT:     v = Ops::sqrt(a); break;
         case MTH::NEGATE:   v = Ops::flip(a, Ops::splat(-0.0)); break;
         case MTH::ABS:      v = Ops::abs(a); break;
         case MTH::SIGN:     v = Ops::sub(Ops::mask(Ops::lt(zero, a), one), Ops::mask(Ops::lt(a, zero), one)); break;
         case MTH::FLOOR:    v = Ops::floor(a); break;
         case MTH::CEIL:     v = Ops::ceil(a); break;
         case MTH::ROUND: {
            const V magnitude = Ops::abs(a), f = Ops::floor(magnitude);
            const V up = Ops::le(Ops::splat(0.5), Ops::sub(magnitude, f));
            v = Ops::flip(Ops::add(f, Ops::mask(up, one)), Ops::mask(a, Ops::splat(-0.0)));
            break;
         }
         case MTH::FRACT: {
            const V r = Ops::sub(a, Ops::floor(a));
            v = Ops::blend(r, zero, Ops::le(one, r));
            break;
         }
         case MTH::LESS:          v = Ops::mask(Ops::lt(a, b), one); break;
         case MTH::LESS_EQUAL:    v = Ops::mask(Ops::le(a, b), one); break;
         case MTH::GREATER:       v = Ops::mask(Ops::lt(b, a), one); break;
         case MTH::GREATER_EQUAL: v = Ops::mask(Ops::le(b, a), one); break;
         case MTH::EQUAL:         v = Ops::mask(Ops::eq(a, b), one); break;
         case MTH::NOT_EQUAL:     v = Ops::blend(one, zero, Ops::eq(a, b)); break;
         case MTH::LERP:          v = Ops::add(a, Ops::mul(c, Ops::sub(b, a))); break;
         case MTH::CLAMP:
            v = Ops::min(c, Ops::max(b, a));
            if (varying_edges) v = Ops::blend(v, Ops::splat(INVALID), Ops::lt(c, b));
            break;
         case MTH::SMOOTHSTEP: {
            const V ratio = Ops::div(Ops::sub(a, b), Ops::sub(c, b));
            const V t = Ops::min(one, Ops::max(zero, ratio));
            v = Ops::mul(Ops::mul(t, t), Ops::sub(Ops::splat(3), Ops::add(t, t)));
            if (varying_edges) v = Ops::blend(v, Ops::splat(INVALID), Ops::eq(b, c));
            break;
         }
         case MTH::SELECT: v = Ops::blend(b, c, Ops::eq(a, zero)); break;
         case MTH::PACK:   v = a; Ops::write(Y + i, b); break;
         case MTH::VEC_X:  v = a; break;
         case MTH::VEC_Y:  v = b; break;
         case MTH::DOT: {
            const V d = In.D.Data ? Ops::read(In.D.Data + i) : dv;
            v = Ops::add(Ops::mul(a, c), Ops::mul(b, d));
            break;
         }
         case MTH::POSITION:
            v = Ops::add(Ops::add(Ops::mul(Ops::ramp(In.A.Value + i), b), c), dv);
            break;
         case MTH::HYPOT:
         case MTH::LENGTH:
         case MTH::NORMALISE: {
            // Expression registers can exceed the safe squaring range even when both inputs started as floats.
            const V sum = Ops::add(Ops::mul(a, a), Ops::mul(b, b));
            const V safe = Ops::mask(Ops::le(hypot_lo, sum), Ops::le(sum, hypot_hi));
            if (not Ops::all(safe)) [[unlikely]] {
               const V both_zero = Ops::mask(Ops::eq(a, zero), Ops::eq(b, zero));
               if (not Ops::all(Ops::blend(safe, Ops::eq(zero, zero), both_zero))) {
                  hypot_fallback<Op>(In, Out, Y, i + Ops::Width, i);
                  continue;
               }
            }
            v = Ops::sqrt(sum);
            if constexpr (Op IS MTH::NORMALISE) {
               Ops::write(Y + i, Ops::div(b, v));
               v = Ops::div(a, v);
            }
            break;
         }
         default: v = Ops::splat(INVALID); break;
      }
      if constexpr (Direct or Rounded) {
         const V valid = Ops::le(Ops::abs(v), Ops::splat(FLOAT_LIMIT));
         const auto f = Ops::narrow(Ops::mask(valid, v));
         if constexpr (Direct) Ops::save(Dst + i, f);
         else Ops::write(Out + i, Ops::expand(f));
      }
      else Ops::write(Out + i, v);
   }
   if constexpr (not Direct) {
      if (i < Count) {
         scalar_op<Op>(In, Out, Y, Count, i);
         if constexpr (Rounded) scalar::round_f32<false>(Out + i, Count - i);
      }
   }
   return i;
}

//********************************************************************************************************************

template<class Ops, bool Vector>
MATH_INLINE void load_simd(const float *Src, double *X, double *Y, int Count, double *Alpha)
{
   int i = 0;
   for (; i + Ops::Width <= Count; i += Ops::Width) {
      typename Ops::value x, y;
      if constexpr (Vector) Ops::split(Src + 2 * i, x, y);
      else x = Ops::widen(Src + i);
      auto valid = Ops::le(Ops::abs(x), Ops::splat(FLOAT_LIMIT));
      if constexpr (Vector) {
         valid = Ops::mask(valid, Ops::le(Ops::abs(y), Ops::splat(FLOAT_LIMIT)));
         Ops::write(Y + i, Ops::mask(y, valid));
      }
      Ops::write(X + i, Ops::mask(x, valid));
      if (Alpha) Ops::write(Alpha + i, Ops::mask(valid, Ops::splat(1)));
   }
   if (i < Count) scalar::load<Vector>(Src, X, Y, Count, Alpha, i);
}

template<class Ops>
MATH_INLINE void eval_trunc_simd(const inputs &In, double *Out, int Count)
{
   const auto av = Ops::splat(In.A.Value);
   int i = 0;
   for (; i + Ops::Width <= Count; i += Ops::Width) {
      const auto a = In.A.Data ? Ops::read(In.A.Data + i) : av;
      Ops::write(Out + i, Ops::trunc(a));
   }
   for (; i < Count; i++) Out[i] = std::trunc(In.A[i]);
}

template<class Ops>
MATH_INLINE bool all_finite_simd(const double *Data, int Count)
{
   const auto limit = Ops::splat(std::numeric_limits<double>::max());
   const auto zero = Ops::splat(0);
   auto valid = Ops::le(zero, zero);
   int i = 0;
   for (; i + Ops::Width <= Count; i += Ops::Width) {
      valid = Ops::mask(valid, Ops::le(Ops::abs(Ops::read(Data + i)), limit));
   }
   if (not Ops::all(valid)) return false;
   for (; i < Count; i++) {
      if (not std::isfinite(Data[i])) return false;
   }
   return true;
}

// A fused numerical edge has exactly the precision and domain of a store followed by a load.

template<class Ops, bool Strict>
MATH_INLINE bool round_simd(double *Data, int Count)
{
   int i = 0;
   for (; i + Ops::Width <= Count; i += Ops::Width) {
      const auto v = Ops::read(Data + i);
      const auto valid = Ops::le(Ops::abs(v), Ops::splat(FLOAT_LIMIT));
      if (Strict and (not Ops::all(valid))) return false;
      Ops::write(Data + i, Ops::expand(Ops::narrow(Ops::mask(valid, v))));
   }
   return scalar::round_f32<Strict>(Data + i, Count - i);
}

template<class Ops, bool Strict, bool Vector>
MATH_INLINE void store_simd(const double *X, const double *Y, float *Dst, int Count, bool &Failed)
{
   int i = 0;
   for (; i + Ops::Width <= Count; i += Ops::Width) {
      const auto x = Ops::read(X + i);
      const auto valid = Ops::le(Ops::abs(x), Ops::splat(FLOAT_LIMIT));
      if (Strict and (not Ops::all(valid))) { Failed = true; return; }
      const auto fx = Ops::narrow(Ops::mask(valid, x));
      if constexpr (Vector) {
         const auto y = Ops::read(Y + i);
         const auto valid_y = Ops::le(Ops::abs(y), Ops::splat(FLOAT_LIMIT));
         if (Strict and (not Ops::all(valid_y))) { Failed = true; return; }
         Ops::join(Dst + 2 * i, fx, Ops::narrow(Ops::mask(valid_y, y)));
      }
      else Ops::save(Dst + i, fx);
   }
   if (i < Count) scalar::store<Strict, Vector>(X, Y, Dst, Count, Failed, i);
}

#ifdef KOTUKU_SSE42

struct sse42 {
   using value = __m128d;
   static constexpr int Width = 2;

   static value splat(double X) { return _mm_set1_pd(X); }
   static value ramp(double X) { return _mm_setr_pd(X, X + 1); }
   static value read(const double *P) { return _mm_loadu_pd(P); }
   static void write(double *P, value X) { _mm_storeu_pd(P, X); }
   static value add(value X, value Y) { return _mm_add_pd(X, Y); }
   static value sub(value X, value Y) { return _mm_sub_pd(X, Y); }
   static value mul(value X, value Y) { return _mm_mul_pd(X, Y); }
   static value div(value X, value Y) { return _mm_div_pd(X, Y); }
   static value min(value X, value Y) { return _mm_min_pd(X, Y); }
   static value max(value X, value Y) { return _mm_max_pd(X, Y); }
   static value mask(value X, value Y) { return _mm_and_pd(X, Y); }
   static value flip(value X, value Y) { return _mm_xor_pd(X, Y); }
   static value floor(value X) { return _mm_floor_pd(X); }
   static value ceil(value X) { return _mm_ceil_pd(X); }
   static value trunc(value X) { return _mm_round_pd(X, _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC); }
   static value sqrt(value X) { return _mm_sqrt_pd(X); }
   static value abs(value X) { return _mm_andnot_pd(splat(-0.0), X); }
   static value lt(value X, value Y) { return _mm_cmplt_pd(X, Y); }
   static value le(value X, value Y) { return _mm_cmple_pd(X, Y); }
   static value eq(value X, value Y) { return _mm_cmpeq_pd(X, Y); }
   static value blend(value X, value Y, value M) { return _mm_blendv_pd(X, Y, M); }
   static bool all(value X) { return _mm_movemask_pd(X) IS 3; }
   static value widen(const float *P) { return _mm_cvtps_pd(_mm_castsi128_ps(_mm_loadu_si64(P))); }
   static void save(float *P, __m128 X) { _mm_storeu_si64(P, _mm_castps_si128(X)); }

   static value expand(__m128 X) { return _mm_cvtps_pd(X); }

   template<bool Strict>
   static bool round_f32(double *Data, int Count) {
      return round_simd<sse42, Strict>(Data, Count);
   }

   static __m128 narrow(value X) {
      const auto f = _mm_cvtpd_ps(X);
      return _mm_andnot_ps(_mm_cmpeq_ps(f, _mm_setzero_ps()), f);
   }

   static void split(const float *P, value &X, value &Y) {
      const auto lo = _mm_loadu_ps(P);
      X = _mm_cvtps_pd(_mm_shuffle_ps(lo, lo, _MM_SHUFFLE(2, 0, 2, 0)));
      Y = _mm_cvtps_pd(_mm_shuffle_ps(lo, lo, _MM_SHUFFLE(3, 1, 3, 1)));
   }

   static void join(float *P, __m128 X, __m128 Y) {
      _mm_storeu_ps(P, _mm_unpacklo_ps(X, Y));
   }

   template<MTH Op>
   static void rounded(const inputs &In, double *Out, double *Y, int Count) {
      eval_simd<sse42, Op, false, true>(In, Out, Y, Count);
   }

   template<MTH Op>
   static int direct(const inputs &In, const rows &Rows, float *Dst, int Count) {
      return eval_simd<sse42, Op, true>(In, nullptr, nullptr, Count, &Rows, Dst);
   }

   template<MTH Op>
   static void eval(const inputs &In, double *Out, double *Y, int Count) {
      eval_simd<sse42, Op>(In, Out, Y, Count);
   }

   static void eval_trunc(const inputs &In, double *Out, double *, int Count) {
      eval_trunc_simd<sse42>(In, Out, Count);
   }

   static bool all_finite(const double *Data, int Count) {
      return all_finite_simd<sse42>(Data, Count);
   }

   template<bool Vector>
   static void load(const float *Src, double *X, double *Y, int Count, double *Alpha) {
      load_simd<sse42, Vector>(Src, X, Y, Count, Alpha);
   }

   template<bool Strict, bool Vector>
   static void store(const double *X, const double *Y, float *Dst, int Count, bool &Failed) {
      store_simd<sse42, Strict, Vector>(X, Y, Dst, Count, Failed);
   }
};

#endif // KOTUKU_SSE42

#ifdef KOTUKU_AVX2

struct avx2 {
#if defined(_MSC_VER) and !defined(__clang__)
   using value = __m256d;
#else
   // The wrapper keeps the generic loop's calling convention independent of the baseline AVX ABI.
   struct value {
      __m256d Data;
      value() = default;
      KOTUKU_TARGET_AVX2 value(__m256d Data) : Data(Data) { }
      KOTUKU_TARGET_AVX2 operator __m256d() const { return Data; }
   };
#endif
   static constexpr int Width = 4;

   KOTUKU_TARGET_AVX2 static value splat(double X) { return _mm256_set1_pd(X); }
   KOTUKU_TARGET_AVX2 static value ramp(double X) { return _mm256_setr_pd(X, X + 1, X + 2, X + 3); }
   KOTUKU_TARGET_AVX2 static value read(const double *P) { return _mm256_loadu_pd(P); }
   KOTUKU_TARGET_AVX2 static void write(double *P, value X) { _mm256_storeu_pd(P, X); }
   KOTUKU_TARGET_AVX2 static value add(value X, value Y) { return _mm256_add_pd(X, Y); }
   KOTUKU_TARGET_AVX2 static value sub(value X, value Y) { return _mm256_sub_pd(X, Y); }
   KOTUKU_TARGET_AVX2 static value mul(value X, value Y) { return _mm256_mul_pd(X, Y); }
   KOTUKU_TARGET_AVX2 static value div(value X, value Y) { return _mm256_div_pd(X, Y); }
   KOTUKU_TARGET_AVX2 static value min(value X, value Y) { return _mm256_min_pd(X, Y); }
   KOTUKU_TARGET_AVX2 static value max(value X, value Y) { return _mm256_max_pd(X, Y); }
   KOTUKU_TARGET_AVX2 static value mask(value X, value Y) { return _mm256_and_pd(X, Y); }
   KOTUKU_TARGET_AVX2 static value flip(value X, value Y) { return _mm256_xor_pd(X, Y); }
   KOTUKU_TARGET_AVX2 static value floor(value X) { return _mm256_floor_pd(X); }
   KOTUKU_TARGET_AVX2 static value ceil(value X) { return _mm256_ceil_pd(X); }
   KOTUKU_TARGET_AVX2 static value trunc(value X) {
      return _mm256_round_pd(X, _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC);
   }
   KOTUKU_TARGET_AVX2 static value sqrt(value X) { return _mm256_sqrt_pd(X); }
   KOTUKU_TARGET_AVX2 static value abs(value X) { return _mm256_andnot_pd(splat(-0.0), X); }
   KOTUKU_TARGET_AVX2 static value lt(value X, value Y) { return _mm256_cmp_pd(X, Y, _CMP_LT_OQ); }
   KOTUKU_TARGET_AVX2 static value le(value X, value Y) { return _mm256_cmp_pd(X, Y, _CMP_LE_OQ); }
   KOTUKU_TARGET_AVX2 static value eq(value X, value Y) { return _mm256_cmp_pd(X, Y, _CMP_EQ_OQ); }
   KOTUKU_TARGET_AVX2 static value blend(value X, value Y, value M) { return _mm256_blendv_pd(X, Y, M); }
   KOTUKU_TARGET_AVX2 static bool all(value X) { return _mm256_movemask_pd(X) IS 15; }
   KOTUKU_TARGET_AVX2 static value widen(const float *P) { return _mm256_cvtps_pd(_mm_loadu_ps(P)); }
   KOTUKU_TARGET_AVX2 static void save(float *P, __m128 X) { _mm_storeu_ps(P, X); }

   KOTUKU_TARGET_AVX2 static value expand(__m128 X) { return _mm256_cvtps_pd(X); }

   template<bool Strict>
   KOTUKU_TARGET_AVX2 static bool round_f32(double *Data, int Count) {
      return round_simd<avx2, Strict>(Data, Count);
   }

   KOTUKU_TARGET_AVX2 static __m128 narrow(value X) {
      const auto f = _mm256_cvtpd_ps(X);
      return _mm_andnot_ps(_mm_cmpeq_ps(f, _mm_setzero_ps()), f);
   }

   KOTUKU_TARGET_AVX2 static void split(const float *P, value &X, value &Y) {
      const auto lo = _mm_loadu_ps(P);
      const auto hi = _mm_loadu_ps(P + 4);
      X = _mm256_cvtps_pd(_mm_shuffle_ps(lo, hi, _MM_SHUFFLE(2, 0, 2, 0)));
      Y = _mm256_cvtps_pd(_mm_shuffle_ps(lo, hi, _MM_SHUFFLE(3, 1, 3, 1)));
   }

   KOTUKU_TARGET_AVX2 static void join(float *P, __m128 X, __m128 Y) {
      _mm_storeu_ps(P, _mm_unpacklo_ps(X, Y));
      _mm_storeu_ps(P + 4, _mm_unpackhi_ps(X, Y));
   }

   template<MTH Op>
   KOTUKU_TARGET_AVX2 static void rounded(const inputs &In, double *Out, double *Y, int Count) {
      eval_simd<avx2, Op, false, true>(In, Out, Y, Count);
   }

   template<MTH Op>
   KOTUKU_TARGET_AVX2 static int direct(const inputs &In, const rows &Rows, float *Dst, int Count) {
      return eval_simd<avx2, Op, true>(In, nullptr, nullptr, Count, &Rows, Dst);
   }

   template<MTH Op>
   KOTUKU_TARGET_AVX2 static void eval(const inputs &In, double *Out, double *Y, int Count) {
      eval_simd<avx2, Op>(In, Out, Y, Count);
   }

   KOTUKU_TARGET_AVX2 static void eval_trunc(const inputs &In, double *Out, double *, int Count) {
      eval_trunc_simd<avx2>(In, Out, Count);
   }

   KOTUKU_TARGET_AVX2 static bool all_finite(const double *Data, int Count) {
      return all_finite_simd<avx2>(Data, Count);
   }

   template<bool Vector>
   KOTUKU_TARGET_AVX2 static void load(const float *Src, double *X, double *Y, int Count, double *Alpha) {
      load_simd<avx2, Vector>(Src, X, Y, Count, Alpha);
   }

   template<bool Strict, bool Vector>
   KOTUKU_TARGET_AVX2 static void store(const double *X, const double *Y, float *Dst, int Count, bool &Failed) {
      store_simd<avx2, Strict, Vector>(X, Y, Dst, Count, Failed);
   }
};

#endif // KOTUKU_AVX2

#undef MATH_INLINE
#undef MATH_NOINLINE
#endif

//********************************************************************************************************************
// Select once per worker.  Scalar math library calls and uncommon exponents run over whole strips.

template<class Ops>
inline kernel select(MTH Op)
{
   switch (Op) {
      case MTH::ADD:           return Ops::template eval<MTH::ADD>;
      case MTH::SUBTRACT:      return Ops::template eval<MTH::SUBTRACT>;
      case MTH::MULTIPLY:      return Ops::template eval<MTH::MULTIPLY>;
      case MTH::DIVIDE:        return Ops::template eval<MTH::DIVIDE>;
      case MTH::MODULO:        return scalar::eval<MTH::MODULO>;
      case MTH::MIN:           return Ops::template eval<MTH::MIN>;
      case MTH::MAX:           return Ops::template eval<MTH::MAX>;
      case MTH::POW:           return scalar::eval<MTH::POW>;
      case MTH::HYPOT:         return Ops::template eval<MTH::HYPOT>;
      case MTH::SQRT:          return Ops::template eval<MTH::SQRT>;
      case MTH::EXP:           return scalar::eval<MTH::EXP>;
      case MTH::LOG:           return scalar::eval<MTH::LOG>;
      case MTH::NEGATE:        return Ops::template eval<MTH::NEGATE>;
      case MTH::ABS:           return Ops::template eval<MTH::ABS>;
      case MTH::SIGN:          return Ops::template eval<MTH::SIGN>;
      case MTH::FLOOR:         return Ops::template eval<MTH::FLOOR>;
      case MTH::CEIL:          return Ops::template eval<MTH::CEIL>;
      case MTH::ROUND:         return Ops::template eval<MTH::ROUND>;
      case MTH::FRACT:         return Ops::template eval<MTH::FRACT>;
      case MTH::SIN:           return scalar::eval<MTH::SIN>;
      case MTH::COS:           return scalar::eval<MTH::COS>;
      case MTH::TAN:           return scalar::eval<MTH::TAN>;
      case MTH::ASIN:          return scalar::eval<MTH::ASIN>;
      case MTH::ACOS:          return scalar::eval<MTH::ACOS>;
      case MTH::ATAN:          return scalar::eval<MTH::ATAN>;
      case MTH::ATAN2:         return scalar::eval<MTH::ATAN2>;
      case MTH::LESS:          return Ops::template eval<MTH::LESS>;
      case MTH::LESS_EQUAL:    return Ops::template eval<MTH::LESS_EQUAL>;
      case MTH::GREATER:       return Ops::template eval<MTH::GREATER>;
      case MTH::GREATER_EQUAL: return Ops::template eval<MTH::GREATER_EQUAL>;
      case MTH::EQUAL:         return Ops::template eval<MTH::EQUAL>;
      case MTH::NOT_EQUAL:     return Ops::template eval<MTH::NOT_EQUAL>;
      case MTH::LERP:          return Ops::template eval<MTH::LERP>;
      case MTH::CLAMP:         return Ops::template eval<MTH::CLAMP>;
      case MTH::SMOOTHSTEP:    return Ops::template eval<MTH::SMOOTHSTEP>;
      case MTH::SELECT:        return Ops::template eval<MTH::SELECT>;
      case MTH::PACK:          return Ops::template eval<MTH::PACK>;
      case MTH::VEC_X:         return Ops::template eval<MTH::VEC_X>;
      case MTH::VEC_Y:         return Ops::template eval<MTH::VEC_Y>;
      case MTH::LENGTH:        return Ops::template eval<MTH::LENGTH>;
      case MTH::DOT:           return Ops::template eval<MTH::DOT>;
      case MTH::NORMALISE:     return Ops::template eval<MTH::NORMALISE>;
      case MTH::POSITION:      return Ops::template eval<MTH::POSITION>;
      case MTH::TIME:          return [](const inputs &In, double *Out, double *, int N) {
         std::fill_n(Out, N, In.A.Value);
      };
      default:                 return nullptr;
   }
}

// Direct rows and fused ZERO operations share the same set of cheap arithmetic kernels.  The latter
// narrow and widen in registers to avoid an extra validation pass over the strip.

template<class Ops, bool Rounded = false>
inline std::conditional_t<Rounded, kernel, row_kernel> select_row(MTH Op)
{
   auto choose = []<MTH Operator>() -> std::conditional_t<Rounded, kernel, row_kernel> {
      if constexpr (std::is_same_v<Ops, scalar>) return nullptr;
      else if constexpr (Rounded) return Ops::template rounded<Operator>;
      else return Ops::template direct<Operator>;
   };
   switch (Op) {
      case MTH::ADD:        return choose.template operator()<MTH::ADD>();
      case MTH::SUBTRACT:   return choose.template operator()<MTH::SUBTRACT>();
      case MTH::MULTIPLY:   return choose.template operator()<MTH::MULTIPLY>();
      case MTH::DIVIDE:     return choose.template operator()<MTH::DIVIDE>();
      case MTH::MIN:        return choose.template operator()<MTH::MIN>();
      case MTH::MAX:        return choose.template operator()<MTH::MAX>();
      case MTH::ABS:        return choose.template operator()<MTH::ABS>();
      case MTH::FRACT:      return choose.template operator()<MTH::FRACT>();
      case MTH::LERP:       return choose.template operator()<MTH::LERP>();
      case MTH::CLAMP:      return choose.template operator()<MTH::CLAMP>();
      case MTH::SMOOTHSTEP: return choose.template operator()<MTH::SMOOTHSTEP>();
      default:              return nullptr;
   }
}

// Specialise immediate arguments before entering the row loop.  Keep IEEE division for SMOOTHSTEP since
// multiplying by a rounded reciprocal can move samples across quantisation boundaries.

inline void invalid_strip(const inputs &, double *Out, double *, int Count)
{
   std::fill_n(Out, Count, INVALID);
}

template<class Ops>
inline kernel prepare(MTH Op, const inputs &In)
{
   if (((Op IS MTH::LENGTH) or (Op IS MTH::NORMALISE) or (Op IS MTH::HYPOT)) and
       (In.A.needs_hypot() or In.B.needs_hypot())) return select<scalar>(Op);

   if ((Op IS MTH::POW) and (not In.A.Data) and (In.A.Value IS 2.0) and In.B.Data) {
      return [](const inputs &P, double *Out, double *, int N) {
         for (int i = 0; i < N; i++) Out[i] = std::exp2(P.B.Data[i]);
      };
   }

   if (not In.B.Data) {
      const double b = In.B.Value;
      if ((Op IS MTH::DIVIDE) and (b IS 0)) return invalid_strip;
      if (not In.C.Data) {
         if ((Op IS MTH::CLAMP) and (b > In.C.Value)) return invalid_strip;
         if ((Op IS MTH::SMOOTHSTEP) and (b IS In.C.Value)) return invalid_strip;
      }
      if (Op IS MTH::POW) {
         if (b IS 0) return [](const inputs &, double *Out, double *, int N) { std::fill_n(Out, N, 1.0); };
         if (b IS 1) return Ops::template eval<MTH::VEC_X>;
         if (b IS 0.5) return Ops::template eval<MTH::SQRT>;
         if (b IS -1) {
            if ((not In.A.Data) and (In.A.Value IS 0)) return invalid_strip;
            return [](const inputs &P, double *Out, double *, int N) {
               Ops::template eval<MTH::DIVIDE>({ { nullptr, 1 }, P.A }, Out, nullptr, N);
            };
         }
         if ((b IS 2) or (b IS 3)) return [](const inputs &P, double *Out, double *, int N) {
            Ops::template eval<MTH::MULTIPLY>({ P.A, P.A }, Out, nullptr, N);
            if (P.B.Value IS 3) Ops::template eval<MTH::MULTIPLY>({ { Out }, P.A }, Out, nullptr, N);
         };
         if (b IS 4) return [](const inputs &P, double *Out, double *, int N) {
            Ops::template eval<MTH::MULTIPLY>({ P.A, P.A }, Out, nullptr, N);
            Ops::template eval<MTH::MULTIPLY>({ { Out }, { Out } }, Out, nullptr, N);
         };
      }
   }
   const auto run = select<Ops>(Op);
   return run ? run : invalid_strip;
}

//********************************************************************************************************************

template<class Ops = scalar>
inline void load_scalar_f32(const float *Src, double *Dst, int Count, double *Alpha = nullptr)
{
   Ops::template load<false>(Src, Dst, nullptr, Count, Alpha);
}

template<class Ops = scalar>
inline void load_vector_f32_deinterleave(const float *Src, double *X, double *Y, int Count, double *Alpha = nullptr)
{
   Ops::template load<true>(Src, X, Y, Count, Alpha);
}

template<bool Strict, class Ops = scalar>
inline void store_scalar_f32(const double *Src, float *Dst, int Count, bool &Failed)
{
   Ops::template store<Strict, false>(Src, nullptr, Dst, Count, Failed);
}

template<bool Strict, class Ops = scalar>
inline void store_vector_f32(const double *X, const double *Y, float *Dst, int Count, bool &Failed)
{
   Ops::template store<Strict, true>(X, Y, Dst, Count, Failed);
}

// Match the precision and coverage of a materialised HDR surface at every MathFX boundary.

inline void store_hdr_f32(float *Pixel, double R, double G, double B, double A, bool &Error)
{
   auto channel = [&](double Value) {
      if (std::abs(Value) <= FLOAT_LIMIT) return float(Value);
      Error = true;
      return 0.0f;
   };
   write_hdr_pixel(Pixel, channel(R), channel(G), channel(B), channel(A));
}

//********************************************************************************************************************
// IMAGE validates in double precision.  Check the first midpoint explicitly because the double immediately
// below 0.5 rounds up to 1.0 when added to 0.5.

inline int quantise(double Value, double Scale)
{
   const double scaled = std::clamp(Value, 0.0, 1.0) * Scale;
   return (scaled < 0.5) ? 0 : int(scaled + 0.5);
}

using channels = std::array<int, 4>;
using colours = std::array<const double *, 4>;

#ifdef KOTUKU_AVX2

template<bool Strict>
KOTUKU_TARGET_AVX2 inline __m128i encode_bytes(const double *Src, bool &Failed)
{
   const auto v = avx2::read(Src);
   const auto valid = avx2::le(avx2::abs(v), avx2::splat(std::numeric_limits<double>::max()));
   if (Strict and (not avx2::all(valid))) Failed = true;
   const auto clamped = avx2::min(avx2::splat(1), avx2::max(avx2::splat(0), avx2::mask(v, valid)));
   const auto scaled = avx2::mul(clamped, avx2::splat(255));
   const auto half = avx2::splat(0.5);
   return _mm256_cvttpd_epi32(avx2::mask(avx2::le(half, scaled), avx2::add(scaled, half)));
}

template<MAM Mode, bool Strict>
KOTUKU_TARGET_AVX2 inline int store_srgb(const colours &In, uint8_t *Dst, int Count, const channels &Offset,
   bool &Failed)
{
   const auto sr = _mm_set1_epi32(Offset[0] * 8), sg = _mm_set1_epi32(Offset[1] * 8);
   const auto sb = _mm_set1_epi32(Offset[2] * 8), sa = _mm_set1_epi32(Offset[3] * 8);
   int i = 0;
   for (; i + 4 <= Count; i += 4) {
      const auto r = encode_bytes<Strict>(In[0] + i, Failed);
      const auto g = encode_bytes<Strict>(In[1] + i, Failed);
      const auto b = encode_bytes<Strict>(In[2] + i, Failed);
      const auto a = (Mode IS MAM::OPAQUE) ? _mm_set1_epi32(255) :
         encode_bytes<Strict and (Mode IS MAM::COMPONENT)>(In[3] + i, Failed);
      if (Strict and Failed) return Count;
      const auto rg = _mm_or_si128(_mm_sllv_epi32(r, sr), _mm_sllv_epi32(g, sg));
      const auto ba = _mm_or_si128(_mm_sllv_epi32(b, sb), _mm_sllv_epi32(a, sa));
      const auto visible = _mm_cmpgt_epi32(a, _mm_setzero_si128());
      _mm_storeu_si128((__m128i *)(Dst + 4 * i), _mm_and_si128(visible, _mm_or_si128(rg, ba)));
   }
   return i;
}

#endif

template<bool Linear, MAM Mode, bool Strict, class Ops>
inline void store_rgba8(const colours &In, const double *AlphaIn, uint8_t *Dst, int Count, const channels &Offset,
   bool &Failed)
{
   auto src = In;
   if constexpr (Mode IS MAM::PRESERVE) src[3] = AlphaIn;
   int i = 0;
#ifdef KOTUKU_AVX2
   if constexpr ((not Linear) and std::is_same_v<Ops, avx2>) {
      i = store_srgb<Mode, Strict>(src, Dst, Count, Offset, Failed);
   }
#endif
   for (; i < Count; i++) {
      auto pixel = Dst + 4 * i;
      const double alpha = (Mode IS MAM::OPAQUE) ? 1.0 : src[3][i];
      if (Strict and (Mode IS MAM::COMPONENT) and (not std::isfinite(alpha))) { Failed = true; return; }
      const int a = std::isfinite(alpha) ? quantise(alpha, 255) : 0;
      pixel[Offset[3]] = uint8_t(a);
      for (int j = 0; j < 3; j++) {
         double v = src[j][i];
         if (not std::isfinite(v)) {
            if (Strict) { Failed = true; return; }
            v = 0;
         }
         if (not a) v = 0;
         if constexpr (Linear) pixel[Offset[j]] = glLinearRGB.invert16(uint16_t(quantise(v, 65535)));
         else pixel[Offset[j]] = uint8_t(quantise(v, 255));
      }
   }
}

} // namespace math_kernels
