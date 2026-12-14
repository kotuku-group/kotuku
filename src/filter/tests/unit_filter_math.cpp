// Differential tests for the MathFX strip kernels and surface conversions.

#include "math_kernels.h"
#include "unit_filter_check.h"

namespace math_tests {

using namespace math_kernels;

constexpr int glLengths[] = { 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 63, 64, 65 };
constexpr int SIZE = 65;

template<class T>
static bool same(T A, T B)
{
   return std::bit_cast<std::array<uint8_t, sizeof(T)>>(A) IS std::bit_cast<std::array<uint8_t, sizeof(T)>>(B);
}

//********************************************************************************************************************

template<class Ops>
static bool test_samples(kt::Log &Log)
{
   constexpr float nan = std::numeric_limits<float>::quiet_NaN();
   constexpr float inf = std::numeric_limits<float>::infinity();
   constexpr float samples[] = { 1, nan, inf, 3, -inf, 1, -0.0f, 0.0f, 1e-40f, -1e-40f, float(FLOAT_LIMIT), -1 };
   float src[SIZE * 2], dst[SIZE * 2 + 1];
   for (int i = 0; i < SIZE * 2; i++) src[i] = samples[i % std::size(samples)];
   double x[SIZE + 1], y[SIZE + 1], alpha[SIZE + 1];

   for (int n : glLengths) {
      x[n] = y[n] = alpha[n] = 17;
      load_scalar_f32<Ops>(src, x, n, alpha);
      for (int i = 0; i < n; i++) {
         const bool valid = std::isfinite(src[i]);
         CHECK(same(x[i], valid ? double(src[i]) : 0.0) and (alpha[i] IS double(valid)), "Scalar load %d/%d", i, n);
      }

      load_vector_f32_deinterleave<Ops>(src, x, y, n, alpha);
      for (int i = 0; i < n; i++) {
         const bool valid = std::isfinite(src[2 * i]) and std::isfinite(src[2 * i + 1]);
         CHECK(same(x[i], valid ? double(src[2 * i]) : 0.0) and (alpha[i] IS double(valid)), "Vector X %d/%d", i, n);
         CHECK(same(y[i], valid ? double(src[2 * i + 1]) : 0.0), "Vector Y %d/%d", i, n);
      }
      CHECK((x[n] IS 17) and (y[n] IS 17) and (alpha[n] IS 17), "Load overrun at %d", n);

      bool failed = false;
      dst[2 * n] = 17;
      store_vector_f32<true, Ops>(x, y, dst, n, failed);
      CHECK((not failed) and (dst[2 * n] IS 17), "Valid vector store at %d", n);
      for (int i = 0; i < n; i++) {
         CHECK(same(dst[2 * i], x[i] ? float(x[i]) : 0.0f), "Interleaved X at %d/%d", i, n);
         CHECK(same(dst[2 * i + 1], y[i] ? float(y[i]) : 0.0f), "Interleaved Y at %d/%d", i, n);
      }

      for (double bad : { INVALID, double(inf), -double(inf), std::nextafter(FLOAT_LIMIT, double(inf)) }) {
         for (int pos : { 0, n - 1 }) {
            x[pos] = bad;
            y[pos] = 5;
            failed = false;
            store_vector_f32<false, Ops>(x, y, dst, n, failed);
            CHECK((not failed) and same(dst[2 * pos], 0.0f) and (dst[2 * pos + 1] IS 5), "ZERO at %d/%d", pos, n);
            store_vector_f32<true, Ops>(y, x, dst, n, failed);
            CHECK(failed, "ERROR on second component at %d/%d", pos, n);
            x[pos] = -double(1e-30f) * double(1e-30f);
            failed = false;
            store_scalar_f32<true, Ops>(x, dst, n, failed);
            CHECK((not failed) and same(dst[pos], 0.0f), "Signed underflow at %d/%d", pos, n);
         }
      }
   }
   return true;
}

//********************************************************************************************************************

template<class Ops>
static bool test_operators(kt::Log &Log)
{
   constexpr double edges[] = { 0, -0.0, -1e-17, 0.49999999999999994, 0.5, -0.5, 1.5, -1.5, 2.5, -2.5,
      0x1p52, -0x1p52, FLOAT_LIMIT, -FLOAT_LIMIT, 1e-40, -1e-40, 3.125, 1, -1, 0.25, 0.75 };
   double a[SIZE], b[SIZE], c[SIZE], d[SIZE];
   for (int i = 0; i < SIZE; i++) {
      a[i] = edges[i % std::size(edges)];
      b[i] = edges[(i * 5) % std::size(edges)];
      c[i] = edges[(i * 11) % std::size(edges)];
      d[i] = edges[(i + 3) % std::size(edges)];
   }

   for (int op = 0; op <= int(MTH::POSITION); op++) {
      const auto code = MTH(op);
      for (int n : glLengths) {
         for (inputs in : { inputs{ {a}, {b}, {c}, {d} }, inputs{ {a}, {nullptr, 2}, {nullptr, -1} },
               inputs{ {nullptr, -0.75}, {b}, {c} }, inputs{ {a}, {nullptr, 0}, {nullptr, 0} } }) {
            if (code IS MTH::POSITION) in = { {nullptr, -17.5}, {nullptr, 0.03}, {nullptr, 0.17}, {nullptr, 0.8} };
            double x[SIZE + 1], y[SIZE + 1], ref_x[SIZE], ref_y[SIZE];
            x[n] = y[n] = 13;
            select<scalar>(code)(in, ref_x, ref_y, n);
            prepare<Ops>(code, in)(in, x, y, n);
            CHECK((x[n] IS 13) and (y[n] IS 13), "Overrun for op %d, length %d", op, n);
            for (int i = 0; i < n; i++) {
               // Domain errors have no prescribed NaN payload.  Compare the stored value and failure state.
               const bool valid = std::isfinite(ref_x[i]);
               CHECK((valid IS std::isfinite(x[i])) and ((not valid) or same(x[i], ref_x[i])),
                  "Op %d at %d/%d, got %.17g expected %.17g", op, i, n, x[i], ref_x[i]);
               if ((code IS MTH::PACK) or (code IS MTH::NORMALISE)) {
                  CHECK(same(y[i], ref_y[i]) or (std::isnan(y[i]) and std::isnan(ref_y[i])),
                     "Op %d Y at %d/%d", op, i, n);
               }
            }
         }
      }
   }

   for (double exponent : { 0.0, 1.0, 2.0, 3.0, 0.5, -1.0, 2.2 }) {
      inputs in { {a}, {nullptr, exponent} };
      double out[SIZE], ref[SIZE];
      prepare<Ops>(MTH::POW, in)(in, out, nullptr, SIZE);
      select<scalar>(MTH::POW)(in, ref, nullptr, SIZE);
      float actual[SIZE], expected[SIZE];
      bool failed = false;
      store_scalar_f32<false, Ops>(out, actual, SIZE, failed);
      store_scalar_f32<false>(ref, expected, SIZE, failed);
      CHECK(not std::memcmp(actual, expected, sizeof(actual)), "POW exponent %g", exponent);
   }

   for (double value : { 1e200, 1e-200 }) {
      inputs in { {nullptr, value}, {nullptr, -value} };
      double x[5], y[5];
      prepare<Ops>(MTH::NORMALISE, in)(in, x, y, 5);
      CHECK((x[0] IS value / std::hypot(value, value)) and (y[4] IS -x[0]), "Extreme constant %g", value);
   }
   return true;
}

//********************************************************************************************************************

template<class Ops>
static bool test_rows(kt::Log &Log)
{
   float values[3][SIZE];
   double clean[3][SIZE];
   for (int j = 0; j < 3; j++) {
      for (int i = 0; i < SIZE; i++) values[j][i] = float(i - 20) / (j + 1);
      values[j][j] = std::numeric_limits<float>::quiet_NaN();
      values[j][j + 8] = std::numeric_limits<float>::infinity();
      values[j][12] = float(FLOAT_LIMIT);
      load_scalar_f32(values[j], clean[j], SIZE);
   }

   for (int code = 0; code <= int(MTH::POSITION); code++) {
      const auto op = MTH(code);
      const auto direct = select_row<Ops>(op);
      if (not direct) continue;
      for (int mask = 0; mask < 8; mask++) {
         rows src = {};
         source lane[3];
         for (int j = 0; j < 3; j++) {
            if (mask & (1 << j)) {
               src[j] = values[j];
               lane[j].Data = clean[j];
            }
            else lane[j].Value = -1.75;
         }

         inputs in { lane[0], lane[1], lane[2] };
         double result[SIZE];
         float expected[SIZE], dst[SIZE + 1];
         bool failed = false;
         select<scalar>(op)(in, result, nullptr, SIZE);
         store_scalar_f32<false>(result, expected, SIZE, failed);
         for (int n : glLengths) {
            std::fill_n(dst, SIZE + 1, 17.0f);
            const int done = direct(in, src, dst, n);
            CHECK((done <= n) and (done > n - 4) and (dst[done] IS 17), "Direct %d tail %d/%d", code, done, n);
            CHECK(not std::memcmp(expected, dst, done * sizeof(float)), "Direct %d mask %d at %d", code, mask, n);
         }
      }
   }
   return true;
}

//********************************************************************************************************************

template<class Ops>
static bool test_domains(kt::Log &Log)
{
   struct example {
      MTH Op;
      double A, B, C;
   };
   constexpr example errors[] = {
      { MTH::DIVIDE, 1, 0 }, { MTH::MODULO, 1, 0 }, { MTH::LOG, 0 }, { MTH::LOG, -1 },
      { MTH::POW, -1, 0.5 }, { MTH::POW, 0, -1 }, { MTH::ASIN, -2 }, { MTH::ACOS, 2 },
      { MTH::SQRT, -1 }, { MTH::EXP, 1000 }, { MTH::CLAMP, 0.5, 2, 1 }, { MTH::SMOOTHSTEP, 1, 2, 2 },
      { MTH::NORMALISE, 0, 0 }, { MTH::MULTIPLY, FLOAT_LIMIT, 2 }
   };

   for (auto e : errors) {
      for (int pos = 0; pos < 9; pos++) {
         double a[9], b[9], c[9], x[9], y[9];
         float dst[9];
         std::fill_n(a, 9, 0.75);
         std::fill_n(b, 9, 0.25);
         std::fill_n(c, 9, 1.0);
         inputs in { {a}, {b}, {c} };
         const auto eval = prepare<Ops>(e.Op, in);
         eval(in, x, y, 9);
         bool failed = false;
         store_scalar_f32<true, Ops>(x, dst, 9, failed);
         CHECK(not failed, "Valid inputs for %d", int(e.Op));
         a[pos] = e.A;
         b[pos] = e.B;
         c[pos] = e.C;
         eval(in, x, y, 9);
         store_scalar_f32<false, Ops>(x, dst, 9, failed);
         CHECK((not failed) and same(dst[pos], 0.0f), "ZERO for %d lane %d", int(e.Op), pos);
         store_scalar_f32<true, Ops>(x, dst, 9, failed);
         CHECK(failed, "ERROR for %d lane %d", int(e.Op), pos);
      }
   }
   return true;
}

//********************************************************************************************************************

template<class Ops, bool Linear, MAM Mode>
static bool test_image(kt::Log &Log)
{
   constexpr channels offset = { 2, 1, 0, 3 };
   constexpr double scale = Linear ? 65535.0 : 255.0;
   for (int level = 0; level < 256; level++) {
      const double v = level / 255.0;
      const double middle = (level * (Linear ? 257 : 1) + 0.5) / scale;
      const double data[] = { v, middle, std::nextafter(middle, 0.0), std::nextafter(middle, 1.0),
         -1, 2, 0, INVALID, v };
      const double alpha[] = { 1, v, 1, middle, 0, 1, INVALID, 1, v };
      colours src = { data, data, data, alpha };
      uint8_t dst[37];
      dst[36] = 19;
      bool failed = false;
      store_rgba8<Linear, Mode, false, Ops>(src, alpha, dst, 9, offset, failed);
      CHECK((not failed) and (dst[36] IS 19), "Image store at level %d", level);
      for (int i = 0; i < 9; i++) {
         const double a = (Mode IS MAM::OPAQUE) ? 1 : alpha[i];
         const int byte = std::isfinite(a) ? int(std::lround(std::clamp(a, 0.0, 1.0) * 255)) : 0;
         const double colour = (byte and std::isfinite(data[i])) ? std::clamp(data[i], 0.0, 1.0) : 0;
         const int scaled = int(std::lround(colour * scale));
         const int rgb = Linear ? glLinearRGB.invert16(uint16_t(scaled)) : scaled;
         const auto p = dst + 4 * i;
         CHECK((p[0] IS rgb) and (p[1] IS rgb) and (p[2] IS rgb) and (p[3] IS byte),
            "Encoding level %d, sample %d", level, i);
      }
      store_rgba8<Linear, Mode, true, Ops>(src, alpha, dst, 9, offset, failed);
      CHECK(failed, "Invalid image result under ERROR");
   }

   // A preserved alpha is independent of the arithmetic alpha.  Exercise distinct channel offsets, including
   // a finite result beyond FLT_MAX and an invalid component behind a transparent pixel.

   double red[5], green[5], blue[5], component[5], preserved[5];
   std::fill_n(red, 5, FLOAT_LIMIT * 2);
   std::fill_n(green, 5, 0.5);
   std::fill_n(blue, 5, 0.0);
   std::fill_n(component, 5, 0.25);
   std::fill_n(preserved, 5, 0.75);
   colours src = { red, green, blue, component };
   uint8_t dst[20];
   bool failed = false;
   store_rgba8<Linear, Mode, true, Ops>(src, preserved, dst, 5, offset, failed);
   const int expected = (Mode IS MAM::COMPONENT) ? 64 : ((Mode IS MAM::PRESERVE) ? 191 : 255);
   for (int i = 0; i < 5; i++) {
      const auto pixel = dst + 4 * i;
      CHECK((not failed) and (pixel[0] IS 0) and (pixel[2] IS 255) and (pixel[3] IS expected) and
         (pixel[1] IS (Linear ? glLinearRGB.invert16(32768) : 128)), "Colour and alpha selection at %d", i);
   }
   component[0] = preserved[0] = 0;
   green[0] = INVALID;
   store_rgba8<Linear, Mode, true, Ops>(src, preserved, dst, 5, offset, failed);
   CHECK(failed, "Validate RGB even when the output is transparent");
   return true;
}

template<class Ops>
static void run(kt::Log &Log, int &Passed, int &Total)
{
   for (auto test : { test_samples<Ops>, test_operators<Ops>, test_domains<Ops>, test_rows<Ops>,
         test_image<Ops, false, MAM::PRESERVE>, test_image<Ops, false, MAM::COMPONENT>,
         test_image<Ops, false, MAM::OPAQUE>, test_image<Ops, true, MAM::PRESERVE>,
         test_image<Ops, true, MAM::COMPONENT>, test_image<Ops, true, MAM::OPAQUE> }) {
      Total++;
      if (test(Log)) Passed++;
   }
}

#undef CHECK

} // namespace math_tests

//********************************************************************************************************************

void filter_math_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterMathTests");
   math_tests::run<math_kernels::scalar>(log, Passed, Total);
#ifdef KOTUKU_SSE42
   math_tests::run<math_kernels::sse42>(log, Passed, Total);
#endif
#ifdef KOTUKU_AVX2
   if (simd_has_avx2()) math_tests::run<math_kernels::avx2>(log, Passed, Total);
#endif
}
