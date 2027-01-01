// Differential tests for the MathFX strip kernels and surface conversions.

#include "../../link/simd_avx2.h"
#include "math_expr.h"
#include "unit_filter_check.h"
#include "unit_filter_scene.h"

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
// A clock is uniform across the draw.  Fusing it must retain float rounding and the two independent rates.

static bool test_time(kt::Log &Log)
{
   lookup_tests::lookup_scene scene;
   CHECK(scene.ready(), "Create clock fixture");
   scene.Scene->setCompliance(VSC::NONE);
   auto clock = objMathFX::create::local(scene.owner(), kt::FieldValue("Operator", int(MTH::TIME)));
   CHECK(clock, "Create a time generator");

   constexpr int size = lookup_tests::SIZE;
   std::array<float, size * size> scalar;
   auto evaluate = [&](auto &Samples) { return scene.Filter->evaluate(size, size, nullptr, Samples); };
   CHECK((evaluate(scalar) IS ERR::Okay) and (scalar.front() IS 0), "An unset clock starts at zero");
   scene.Scene->Time = 0.75;
   CHECK((evaluate(scalar) IS ERR::Okay) and std::ranges::all_of(scalar, [](float V) { return V IS 0.75f; }),
      "TIME defaults to unscaled scene seconds");

   std::array<float, size * size * 2> samples;
   CHECK((clock->setValueA(std::array { 2.0, -3.0 }) IS ERR::Okay) and
      (clock->setValueB(std::array { 0.25 }) IS ERR::Okay) and (clock->setOutputMode(FOM::VECTOR) IS ERR::Okay),
      "Set two rates and a shared offset");
   CHECK((evaluate(samples) IS ERR::Okay) and (samples[0] IS 1.75f) and (samples[1] IS -2.0f),
      "Standalone vector clock");

   auto vector_op = [&](MTH Op) {
      return objMathFX::create::local(scene.owner(), kt::FieldValue("Operator", int(Op)),
         kt::FieldValue("OutputMode", int(FOM::VECTOR)));
   };
   auto position = vector_op(MTH::POSITION);
   auto add = vector_op(MTH::ADD);
   auto wave = vector_op(MTH::SIN);
   CHECK(position and add and wave and (add->setMix(clock) IS ERR::Okay), "Build the plasma graph");

   for (double time : { 1.1, 0.5 }) {
      scene.Scene->Time = time;
      const auto before = math_fusion::glFusedSteps;
      CHECK(evaluate(samples) IS ERR::Okay, "Evaluate the plasma graph");
      CHECK(math_fusion::glFusedSteps IS before + 4, "Fuse TIME, POSITION, ADD and SIN");
      for (int y = 0; y < size; ++y) {
         for (int x = 0; x < size; ++x) {
            const float px = (x + 0.5f) / size + float(time * 2 + 0.25);
            const float py = (y + 0.5f) / size + float(time * -3 + 0.25);
            const auto i = 2 * (y * size + x);
            CHECK((samples[i] IS float(std::sin(double(px)))) and (samples[i+1] IS float(std::sin(double(py)))),
               "Fused sample at %d,%d for time %g", x, y, time);
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Compare span clipping with the original pixel-centre predicate, including untouched pixels outside Valid.

static bool test_clipping(kt::Log &Log)
{
   lookup_tests::lookup_scene scene;
   CHECK(scene.ready(), "Clip fixture");
   objMathFX::create effect({ scene.owner() });
   CHECK(effect.ok(), "Clip effect");
   filter_render_context render = {};
   filter_surface surface;
   filter_step step = {};
   step.Effect = (extFilterEffect *)effect.get();
   step.Surface = &surface;
   const TClipRectangle<int> valid = { 1, 2, 15, 13 };
   scene.Bitmap->Clip = { valid.left, valid.top, valid.right, valid.bottom };

   const agg::trans_affine transforms[] = {
      {}, { 1, 0, 0, 1, 0.25, -0.5 }, { 0.75, 0, 0, 1.5, -1, 2 },
      { -1, 0, 0, 1, 16, 0 }, { -0.5, 0, 0, -2, 11, 18 }, { 0, 1, -1, 0, 16, 0 },
      { 0.8, 0.6, -0.6, 0.8, 6, -3 }, { 1, -0.25, 0.5, 1, -1, 3 }, { 1, 0, 0, 1, 0x1p54, 0 }
   };
   const TClipRectangle<double> regions[] = {
      { 2.5, 3.5, 9.5, 11.5 }, { 4, 2, 4, 6 }, { 5, 2, 6, 2.1 }, { -3, -9, 10, 19 },
      { -10, -10, 25, 25 }, { 19, 20, 30, 40 }, { 0x1p54, 1, 0x1p54 + 8, 12 }
   };

   using enum filter_surface_format;
   for (auto format : { RGBA8, SCALAR_F32, VECTOR_F32 }) {
      const bool image = format IS RGBA8;
      const int components = int(filter_pixel_bytes(format) / sizeof(uint32_t));
      const int stride = image ? scene.Bitmap->LineWidth : (16 * components + 3) * sizeof(float);
      surface.Bytes = stride * 16;
      surface.Data = std::make_unique<uint8_t[]>(surface.Bytes);
      auto data = image ? scene.Bitmap->Data : surface.Data.get();
      step.Format = format;
      step.Result = { .Data = data, .Width = 16, .Height = 16, .Stride = stride, .Valid = valid, .Format = format };
      step.Effect->Target = image ? scene.Bitmap.get() : nullptr;

      for (const auto &inverse : transforms) {
         render.Inverse = render.Transform = inverse;
         CHECK(invert_filter_transform(render.Transform), "Clip transform");
         render.FilterRegion = { 0, 0, 16, 16 };
         if ((inverse.shx IS 0) and (inverse.shy IS 0)) {
            CHECK(transform_filter_region(render.FilterRegion, inverse), "Filter bounds");
         }

         for (const auto &region : regions) {
            step.Subregion = region;
            auto sub = region;
            if ((inverse.shx != 0) or (inverse.shy != 0)) sub.shrinking(render.FilterRegion);

            for (float fill : { 0.0f, INVALID_FILTER_SAMPLE }) {
               step.Operation.NumericClipValue = fill;
               std::memset(data, 0x55, surface.Bytes);
               clip_to_subregion(render, step);
               for (int y = 0; y < 16; y++) {
                  const auto row = (const uint32_t *)step.Result.row(y);
                  for (int i = 0; i < stride / int(sizeof(float)); i++) {
                     const int x = i / components;
                     double px, py;
                     map_filter_pixel_centre(inverse, x, y, px, py);
                     const bool clear = valid.hit_test(x, y) and (not sub.hit_test(px, py));
                     const auto value = image ? 0u : std::bit_cast<uint32_t>(fill);
                     CHECK(row[i] IS (clear ? value : 0x55555555u), "Format %d at %d,%d, transform %td, region %td",
                        int(format), x, y, &inverse - transforms, &region - regions);
                  }
               }
            }
         }
      }
   }
   return true;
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

   for (int op = 0; op <= int(MTH::TIME); op++) {
      const auto code = MTH(op);
      for (int n : glLengths) {
         for (inputs in : { inputs{ {a}, {b}, {c}, {d} }, inputs{ {a}, {nullptr, 2}, {nullptr, -1} },
               inputs{ {nullptr, -0.75}, {b}, {c} }, inputs{ {a}, {nullptr, 0}, {nullptr, 0} } }) {
            if (code IS MTH::TIME) in = { { nullptr, -2.75 } };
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

      const double mixed[] = { 3, -value, 0, 4, value };
      in = { {mixed}, {nullptr, 0} };
      prepare<Ops>(MTH::HYPOT, in)(in, x, nullptr, 5);
      for (int i = 0; i < 5; ++i) CHECK(x[i] IS std::abs(mixed[i]), "Mixed HYPOT lane %d at %g", i, value);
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
      values[j][14] = -0.0f;
      values[j][15] = 0.5f;
      load_scalar_f32(values[j], clean[j], SIZE);
   }

   for (int code = 0; code <= int(MTH::TIME); code++) {
      const auto op = MTH(code);
      const auto direct = select_row<Ops>(op);
      if (not direct) continue;

      // Test all row bindings, then ascending and descending constant edges with a varying A.
      const bool edges = (op IS MTH::CLAMP) or (op IS MTH::SMOOTHSTEP);
      for (int sample = 0; sample < (edges ? 10 : 8); sample++) {
         const int mask = (sample < 8) ? sample : 1;
         rows src = {};
         source lane[3];
         for (int j = 0; j < 3; j++) {
            if (mask & (1 << j)) {
               src[j] = values[j];
               lane[j].Data = clean[j];
            }
            else lane[j].Value = -1.75;
         }

         if (sample >= 8) {
            lane[1].Value = (sample IS 8) ? -4.0 : 4.0;
            lane[2].Value = -lane[1].Value;
         }

         inputs in { lane[0], lane[1], lane[2] };
         double result[SIZE];
         float expected[SIZE], dst[SIZE + 1];
         bool failed = false;
         select<scalar>(op)(in, result, nullptr, SIZE);
         store_scalar_f32<false>(result, expected, SIZE, failed);

         // Both callers use prepare() to reject constant invalid edges before selecting a row kernel.
         if (prepare<Ops>(op, in) IS invalid_strip) {
            for (auto value : expected) CHECK(same(value, 0.0f), "Invalid constants for %d", code);
            continue;
         }

         // Direct kernels get their varying inputs exclusively from the float rows.
         auto constants = in;
         constants.A.Data = constants.B.Data = constants.C.Data = nullptr;
         for (int n : glLengths) {
            std::fill_n(dst, SIZE + 1, 17.0f);
            auto rounded = select_row<Ops, true>(op);
            rounded(in, result, nullptr, n);
            for (int i = 0; i < n; i++) {
               CHECK(same(result[i], double(expected[i])), "Rounded %d mask %d at %d/%d", code, mask, i, n);
            }
            const int done = direct(constants, src, dst, n);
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

//********************************************************************************************************************
// Compare the register machine with explicit surface stores, including cancellation after a rounded edge,
// overflow under both policies, multiple live-outs and enough instructions to require register recycling.

template<class Ops>
static bool test_fusion(kt::Log &Log)
{
   using namespace math_fusion;

   constexpr double samples[] = { -0.0, -1e-80, 1e40, -1e40, 0.1, 1, -1, INVALID, FLOAT_LIMIT, 16777217 };
   strip regs[MAX_REGS];
   float first[STRIP_WIDTH], pair[2 * STRIP_WIDTH], expected[STRIP_WIDTH], vector[2 * STRIP_WIDTH];
   uint8_t *rows[] = { (uint8_t *)first, (uint8_t *)pair };
   auto no_image = [](const lanes &, uint8_t *) { return false; };
   for (bool strict : { false, true }) {
      program code;
      const auto a = code.load();
      const auto b = code.eval<Ops>(MTH::ADD, { a, { -1, 0 } }, true, strict);
      code.store(opcode::STORE_SCALAR, { b }, 0);
      auto c = code.eval<Ops>(MTH::SUBTRACT, { b, { -1, 16777216 } }, true, false);
      for (int i = 0; i < 128; i++) c = code.eval<Ops>(MTH::NEGATE, { c }, true, false);
      code.store(opcode::STORE_VECTOR, { c, b }, 1);
      CHECK(code.allocate(), "A long chain must fit the strip register file");

      for (int n : glLengths) {
         if (n > STRIP_WIDTH) continue;
         auto src = regs[code.Physical[a.ID]].Data;
         for (int i = 0; i < n; i++) src[i] = samples[i % std::size(samples)];
         bool error = false;
         if (strict) store_scalar_f32<true, Ops>(src, expected, n, error);
         else store_scalar_f32<false, Ops>(src, expected, n, error);
         const bool ok = run_strip<Ops, true>(code, regs, rows, 0, n, 0, 0, no_image);
         CHECK(ok != error, "Intermediate domain failure at length %d", n);
         if (error) continue;
         CHECK(not std::memcmp(first, expected, n * sizeof(float)), "First output at length %d", n);
         for (int i = 0; i < n; i++) {
            vector[2 * i] = float(double(expected[i]) - 16777216);
            vector[2 * i + 1] = expected[i];
         }
         CHECK(not std::memcmp(pair, vector, 2 * n * sizeof(float)), "Aliased output at length %d", n);
      }
   }

   program wide;
   for (int i = 0; i < MAX_REGS + 1; i++) wide.load();
   wide.store(opcode::STORE_SCALAR, { operand{ 0 } }, 0);
   CHECK(not wide.allocate(), "Excessive simultaneous inputs must request a split");
   return true;
}

//********************************************************************************************************************

static bool test_expression_parser(kt::Log &Log)
{
   math_expr::program expr;
   std::string error;
   auto parse = [&](std::string_view Text) { return math_expr::compile(Text, expr, error) IS ERR::Okay; };
   struct example { CSTRING Text; double Expected; };
   const example folded[] = {
      { "dot(vec2(3,4), vec2(1,2))", 11 }, { "length(vec2(3,4))", 5 }, { "distance(vec2(0), vec2(3,4))", 5 },
      { "vec2(1,2).y", 2 }, { "vec2(.5,3).yx.x^2", 9 },
      { "2^3^2", 512 }, { "-2^2 + 2^-2", -3.75 }, { "0^0", 1 }, { "1e-2 + .5 * +2", 1.01 },
      { "1 + 2*3 >= 7 == 1 and !0 or 0", 1 }, { "0 ? 1 : 0 ? 2 : 3", 3 }, { "1 ? 0 ? 1 : 2 : 3", 2 },
      { "0 || 2 && not(0)", 1 }, { "(-7 % 3) + mod(7,-3)", 0 }, { "abs(-2) + sign(-4)", 1 },
      { "floor(1.8) + ceil(1.2) + round(-1.5)", 1 }, { "fract(-1.25) + trunc(-1.9)", -0.25 },
      { "min(8,3,9,2) + max(2,8,1)", 10 }, { "clamp(4,1,3)", 3 }, { "mix(1,5,.5)+lerp(2,3,2)", 7 },
      { "step(1,2) + step(1,1)", 2 }, { "smoothstep(0,2,.5)", 0.15625 }, { "smoothstep(2,0,.5)", 0.84375 },
      { "sqrt(4) + pow(2,3) + inversesqrt(4)", 10.5 }, { "exp(0)+log(e)+exp2(3)+log2(4)", 12 },
      { "sin(pi/2)+cos(tau)+tan(pi/4)", 3 }, { "asin(1)+acos(0)+atan(1)", 1.25 * std::numbers::pi },
      { "degrees(atan(1,0)) + degrees(atan2(0,-1))", 270 }, { "radians(180)", std::numbers::pi },
      { "select(-1,hypot(3,4),0)", 5 }, { "lt(1,2)+le(1,1)+gt(2,1)+ge(2,2)+eq(1,1)+ne(1,2)", 6 }
   };
   for (auto [text, expected] : folded) {
      CHECK(parse(text) and (expr.Nodes.size() IS 1) and (expr.Nodes.back().Kind IS math_expr::kind::CONSTANT) and
         (std::abs(expr.Nodes.back().Value - expected) < 1e-12), "Fold %s: %s", text, error.c_str());
   }

   for (auto text : { "", " ", "a +", "1 2", "(a", "a?b", "a ** 2", "a = b", "PI", "f(a)", "log()", "min(a)",
         "atan(a,b,c)", "step(0)", "smoothstep(1,2)", "a.z", "1e999", "nan", "inf", "vec2()", "pos()", "dot",
         "length", "normalise", "normalize", "a{b}", "1e-" }) {
      CHECK((not parse(text)) and (error.find("byte") != std::string_view::npos), "Reject '%s' with location", text);
   }
   CHECK((not parse(std::string(16385, '1'))) and (error.find("16384") != std::string_view::npos), "Source limit");
   CHECK((not parse(std::string(33, '-') + "a")) and (error.find("32") != std::string_view::npos), "Recursion limit");
   std::string chain = "a";
   for (int i = 0; i < 255; ++i) chain += "+a";
   CHECK(parse(chain) and (expr.Nodes.size() IS 256) and (expr.PeakRegs IS 2), "Long linear expression");
   CHECK((not parse(chain + "+a")) and (error.find("512") != std::string_view::npos), "AST node limit");

   auto tree = [&](auto &Tree, int Start, int Count) -> std::string {
      if (Count IS 1) return "(a+" + std::to_string(Start) + ")";
      return "(" + Tree(Tree, Start, Count / 2) + "*" + Tree(Tree, Start + Count / 2, Count / 2) + ")";
   };
   CHECK(parse(tree(tree, 1, 64)) and (expr.PeakRegs IS 8), "Balanced tree retains one result per level");

   std::string shared = "a";
   for (int i = 1; i <= 44; ++i) shared += "+sin(a+" + std::to_string(i) + ")";
   std::string reverse = "a";
   for (int i = 44; i >= 1; --i) reverse += "+sin(a+" + std::to_string(i) + ")";
   CHECK((not parse(shared + "-(" + reverse + ")")) and (error.find("register") != std::string_view::npos),
      "Shared DAG register limit");
   CHECK(parse("fract(a)*fract(a)") and (expr.Nodes.size() IS 3), "Intern the repeated fract(a)");
   math_fusion::program code;
   math_fusion::lanes inputs[3] = { { code.load() } };
   math_expr::emit_expression<scalar>(expr, code, inputs, {}, {}, 0, 1, true, false);
   CHECK(code.Ops.size() IS 2, "Emit one FRACT and one MULTIPLY");
   CHECK(parse("trunc(a)") and (expr.Nodes.size() IS 2) and (expr.Nodes.back().Kind IS math_expr::kind::TRUNC),
      "Lower trunc(a) to one TRUNC node");
   CHECK(parse("a^2 + a^4") and (expr.Nodes.size() IS 4), "Share a*a between a^2 and a^4");
   CHECK(parse("a^1") and (expr.Nodes.size() IS 1) and (expr.Nodes.back().Kind IS math_expr::kind::INPUT_A),
      "Simplify a^1 to a");
   CHECK(parse("a > 1 && a != 0") and (expr.Nodes.size() IS 6), "Skip redundant truth conversion on comparisons");
   CHECK(parse("select(0, 1/0, 5)") and (expr.Nodes.back().Kind IS math_expr::kind::OP),
      "Leave domain errors for runtime validation");
   CHECK(parse("u+time+c") and expr.UsesU and expr.UsesTime and expr.UsesC and
      (not expr.UsesV) and (not expr.UsesA) and (not expr.UsesB), "Track variables independently");
   return true;
}

//********************************************************************************************************************

static bool test_vector_expression_parser(kt::Log &Log)
{
   using enum math_expr::input_role;
   using math_expr::kind;
   math_expr::program expr;
   std::string error;
   auto parse = [&](std::string_view Text) { return math_expr::compile(Text, expr, error) IS ERR::Okay; };
   struct example { CSTRING Text; bool Vector; std::array<math_expr::input_role, 3> Roles; };
   const example cases[] = {
      { "a + b * c", false, { LANE, LANE, LANE } },
      { "a / max(length(b), .01)", false, { LANE, VEC2_EMBED } },
      { "length(fract(a * 8) - .5)", false, { VEC2_BROADCAST } },
      { "normalise(a - b)", true, { VEC2_BROADCAST, VEC2_BROADCAST } },
      { "dot(a + b, pos)", false, { VEC2_BROADCAST, VEC2_BROADCAST } },
      { "a - normalise(b) * c", true, { VEC2_BROADCAST, VEC2_EMBED, VEC2_BROADCAST } },
      { "a + (vec2(b, c) - .5) * .2", true, { VEC2_BROADCAST, SCALAR, SCALAR } },
      { "vec2(sin(a), b) * a", true, { SCALAR, SCALAR } },
      { "a / length(a)", true, { VEC2_EMBED } },
      { "vec2(a)", true, { VEC2_BROADCAST } },
      { "length(+a)", false, { VEC2_BROADCAST } },
      { "vec2(a, b).x", false, { SCALAR, UNUSED } },
      { "(a + b).yx.x", false, { VEC2_BROADCAST, VEC2_BROADCAST } },
      { "normalise(a).x", false, { VEC2_EMBED } },
      { "distance(a, b)", false, { VEC2_EMBED, VEC2_EMBED } },
      { "mix(a, pos, b)", true, { VEC2_BROADCAST, VEC2_BROADCAST } },
      { "a * smoothstep(.5, .2, length(pos - .5))", false, { LANE } }
   };
   for (auto &[text, vector, roles] : cases) {
      CHECK(parse(text) and (expr.IsVector IS vector) and (expr.Inputs IS roles), "Roles for %s: %s", text,
         error.c_str());
      CHECK((expr.RootX >= 0) and ((expr.RootY >= 0) IS vector), "Result indices for %s", text);
   }
   CHECK(parse("pos.x") and expr.UsesU and (not expr.UsesV), "Prune unused coordinates");
   CHECK(parse("vec2(a,b).x") and expr.UsesA and (not expr.UsesB), "Prune unused inputs");
   CHECK(parse("a.xx") and (expr.RootX IS expr.RootY) and (expr.Nodes.size() IS 1), "Alias a repeated component");
   CHECK(parse("normalise(a).y") and (expr.PeakRegs IS 2) and (expr.Nodes[expr.RootX].Kind IS kind::NORMALISE_Y),
      "Allocate both normalisation outputs even if X is dead");
   CHECK(parse("dot(a,b)") and (expr.Nodes[expr.RootX].Op IS MTH::DOT) and (expr.Nodes[expr.RootX].Args[3] >= 0),
      "Use the four-input dot kernel");
   CHECK(parse("normalise(vec2(3,4))") and (expr.Nodes.size() IS 2) and
      (expr.Nodes[expr.RootX].Value IS 0.6) and (expr.Nodes[expr.RootY].Value IS 0.8), "Fold both normalised values");

   for (auto text : { "a.", "a.xyz", "a.r", "u.x", "length(1)", "length(u+v)", "dot(a,1)", "vec2(1,2,3)",
         "vec2(pos,1)", "vec2(1,abs(pos))", "vec2(a,a.y)", "dot(a,b) + vec2(a,0).x" }) {
      CHECK((not parse(text)) and error.starts_with("At byte "), "Reject %s with location", text);
   }
   CHECK((not parse("  a.z")) and error.starts_with("At byte 4: Invalid vec2 swizzle"), "Swizzle diagnostic");
   CHECK((not parse("1.x")) and error.starts_with("At byte 2: Swizzle"), "Numeric swizzle diagnostic");
   CHECK((not parse("dot(a, 1)")) and error.starts_with("At byte 8: dot() requires"), "Argument diagnostic");
   CHECK((not parse("vec2(a, a.y)")) and (error.find("both scalar and vec2") != error.npos), "Role conflict");

   std::string chain = "pos";
   for (int i = 0; i < 128; ++i) chain += "+pos";
   CHECK((not parse(chain)) and (error.find("256") != error.npos), "Lowered node limit before the AST limit");
   std::string x = "a", y = "a";
   for (int i = 1; i <= 46; ++i) {
      x += "+sin(a+" + std::to_string(i) + ")";
      y += "+sin(a+" + std::to_string(47 - i) + ")";
   }
   CHECK((not parse("vec2(" + x + "," + y + ")")) and (error.find("register") != error.npos),
      "Reject excessive sharing across vector roots");
   return true;
}

//********************************************************************************************************************
// Fused numerical inputs already hold rounded values.  Check register reuse as well as the copies still needed
// for unrounded operands, since both paths normally produce identical pixels.

template<class Ops>
static bool test_expression_aliases(kt::Log &Log)
{
   using namespace math_fusion;
   for (bool strict : { false, true }) {
      program code;
      auto x = code.eval<Ops>(MTH::ABS, { code.load() }, true, strict);
      auto y = code.eval<Ops>(MTH::ABS, { code.load() }, true, strict);
      const auto external = code.load();
      lanes inputs[3] = { { x, y }, { external }, { y } };
      math_expr::program expr;
      std::string error;
      auto compile = [&](CSTRING Text) { return math_expr::compile(Text, expr, error) IS ERR::Okay; };
      auto emit = [&]() {
         return math_expr::emit_expression<Ops>(expr, code, inputs, external, {}, 0, 1, true, strict,
            { true, false, true });
      };

      const auto before = code.Ops.size();
      CHECK(compile("vec2(a, c)"), "Compile pack");
      auto pair = emit();
      CHECK((pair[0].ID IS x.ID) and (pair[1].ID IS y.ID), "Pack reuses both registers");
      CHECK(compile("a.yx"), "Compile swizzle");
      pair = emit();
      CHECK((pair[0].ID IS y.ID) and (pair[1].ID IS x.ID), "Swizzle reorders registers");
      CHECK(compile("a.x") and (emit()[0].ID IS x.ID), "Select X by reference");
      CHECK(compile("a.y") and (emit()[0].ID IS y.ID), "Select Y by reference");
      CHECK(code.Ops.size() IS before, "Packing and selecting fused inputs must emit no copies");

      CHECK(compile("vec2(a, b)"), "Compile mixed pack");
      pair = emit();
      CHECK((pair[0].ID IS x.ID) and (pair[1].ID != external.ID) and (code.Ops.size() IS before + 1),
         "Round only the external component");
      CHECK(compile("vec2(u, 0.1)"), "Compile coordinate and constant");
      pair = emit();
      CHECK((pair[0].ID != external.ID) and (pair[1].ID >= 0) and (code.Ops.size() IS before + 3),
         "Materialise both the coordinate and the constant");
   }
   return true;
}

//********************************************************************************************************************
// Exercise the compiler directly with already-bound operands, independent of surface format conversions.

template<class Ops>
static bool test_vector_expression_strips(kt::Log &Log)
{
   using namespace math_fusion;
   math_expr::program expr;
   std::string error;
   struct example { CSTRING Text; double X, Y; bool Invalid = false; };
   const example cases[] = {
      { "vec2(1,2)", 1, 2 }, { "a.yy", 4, 4 }, { "-a.yx ^ 2", -16, -9 }, { "vec2(a.x^2, -a.y)", 9, -4 },
      { "a.xx + (a + b).yx.x", 9, 9 }, { "pos.xx + a.xy", 3.5, 4.5 },
      { "mix(a, b, .5)*pos.y + min(a, b, 2)", 1.5, 2.75 },
      { "normalize(a).xy", .6, .8 }, { "vec2(normalise(a).y, normalize(a).x)", .8, .6 },
      { "normalise(a*1e200)", .6, .8 }, { "normalise(a*1e-200)", .6, .8 },
      { "vec2(length(a*1e200)/1e200, length(a*1e-200)*1e200)", 5, 5 },
      { "vec2(distance(a*1e200,b*1e200)/1e200, distance(a*1e-200,b*1e-200)*1e200)", std::sqrt(8.), std::sqrt(8.) },
      { "vec2(dot(a,b), distance(a,b))", 11, std::sqrt(8.0) },
      { "vec2(a.x+16777214, (a.x+16777214)-16777216)", 16777216, 1 },
      { "normalise(vec2(0))", 0, 0, true }, { "select(0, normalize(vec2(0)), vec2(1,0))", 1, 0, true },
      { "vec2(length(a*4e307), 1)", 0, 1, true }, { "select(0, vec2(length(a*4e307)), vec2(1,0))", 1, 0, true },
      { "select(0, vec2(dot(a*1e200, b*1e200)), vec2(1,0))", 1, 0, true }
   };
   for (auto [text, x, y, invalid] : cases) {
      CHECK(math_expr::compile(text, expr, error) IS ERR::Okay, "Compile %s: %s", text, error.c_str());
      for (bool strict : { false, true }) {
         program code;
         lanes inputs[3] = { { code.load(), code.load() }, { code.load(), code.load() } };
         const operand u { -1, 0.5 }, v { -1, 0.25 };
         auto out = math_expr::emit_expression<Ops>(expr, code, inputs, u, v, 0, 2, true, strict);
         CHECK((out[0].ID >= 0) and (out[1].ID >= 0), "Materialise %s", text);
         if (expr.RootX IS expr.RootY) CHECK(out[0].ID IS out[1].ID, "Reuse shared roots for %s", text);
         code.store(opcode::STORE_VECTOR, out, 0);
         CHECK(code.allocate(), "Allocate %s", text);
         strip regs[MAX_REGS];
         constexpr double values[] = { 3, 4, 1, 2 };
         for (int j = 0; j < 4; ++j) std::fill_n(regs[code.External[j]].Data, 9, values[j]);
         float samples[18];
         uint8_t *rows[] = { (uint8_t *)samples };
         auto unused = [](const lanes &, uint8_t *) { return false; };
         const bool ok = run_strip<Ops, true>(code, regs, rows, 0, 9, 0, 0, unused);
         CHECK(ok != (strict and invalid), "Domain handling of %s, strict %d", text, strict);
         if (ok) {
            for (int j = 0; j < 18; j += 2) {
               CHECK((samples[j] IS float(x)) and (samples[j + 1] IS float(y)), "%s returned %g,%g", text,
                  samples[j], samples[j + 1]);
            }
         }
      }
   }

   CHECK(math_expr::compile("a * smoothstep(.5, .2, length(pos - .5))", expr, error) IS ERR::Okay,
      "Compile radial mask");
   program code;
   lanes inputs[3] = { { code.load(), code.load(), code.load(), code.load() } };
   const auto u = code.load(), v = code.load();
   auto out = math_expr::emit_expression<Ops>(expr, code, inputs, u, v, 0, 4, false, true);
   CHECK(code.Ops.size() IS 8, "Emit one four-step mask and four multiplies");
   code.store_hdr(out, 0, false, true);
   CHECK(code.allocate(), "Allocate shared mask and four output lanes");
   return true;
}

//********************************************************************************************************************
// Include an odd tail so each SIMD path also exercises scalar evaluation of the same domain errors.

template<class Ops>
static bool test_expression_strips(kt::Log &Log)
{
   using namespace math_fusion;
   struct example { CSTRING Text; double Expected; bool Invalid = false; };
   const example cases[] = {
      { "-a^2 + a^-2", -3.75 }, { "a > 1 && a != 0 ? a + 1 : 0", 3 },
      { "a^1 + a^2 + a^3 + a^4", 30 }, { "exp2(a) + 2^(a + 1)", 12 },
      { "trunc(a + 0.9) + trunc(-a - 0.9)", 0 }, { "trunc(a * 1.4) + trunc(-a * 0.4)", 2 },
      { "0^-1 > 0", 0, true }, { "(-0)^-1 < 0", 0, true }, { "(a-2)^-1 > 0", 0, true },
      { "hypot(a*1e200,0)/1e200", 2 }, { "hypot(0,a*1e-200)*1e200", 2 },
      { "hypot(a*3e200,-a*4e200)/1e200", 10 }, { "hypot(a*3e-200,-a*4e-200)*1e200", 10 },
      { "(a + 33554432) - 33554432 + 1", 3 }, { "(a + 1) * 1e80 / 1e80", 3 },
      { "smoothstep(0,4,a) + step(1,a)", 1.5 }, { "fract(a/3) * fract(a/3)", 4.0 / 9 },
      { "select(0,1/0,5)", 5, true }, { "select(0,a*1e308,5)", 5, true }, { "select(0,exp2(a*1000),5)", 5, true },
      { "sqrt(-a)*0", 0, true }, { "min(sqrt(-a),1)", 0, true },
      { "max(1,sqrt(-a))", 1, true }, { "clamp(sqrt(-a),1,2)", 0, true }, { "1/(a-2)>0", 0, true },
      { "fract(sqrt(-a))+1", 0, true }, { "exp(999) ? 2 : 4", 2, true }, { "0 and log(-a)", 0, true },
      { "a * 1e100", 0, true }
   };
   for (auto [text, expected, invalid] : cases) {
      math_expr::program expr;
      std::string error;
      CHECK(math_expr::compile(text, expr, error) IS ERR::Okay, "Compile %s: %s", text, error.c_str());
      for (bool strict : { false, true }) {
         for (bool round_op : { true, false }) {
            program code;
            auto a = code.load();
            lanes inputs[3] = { { a } };
            auto out = math_expr::emit_expression<Ops>(expr, code, inputs, {}, {}, 0, 1, round_op, strict);
            code.store(opcode::STORE_SCALAR, out, 0, strict and (not round_op));
            CHECK(code.allocate(), "Allocate %s", text);
            strip regs[MAX_REGS];
            float samples[9];
            uint8_t *rows[] = { (uint8_t *)samples };
            std::fill_n(regs[code.Physical[a.ID]].Data, 9, 2.0);
            auto unused = [](const lanes &, uint8_t *) { return false; };
            const bool ok = run_strip<Ops, true>(code, regs, rows, 0, 9, 0, 0, unused);
            CHECK(ok != (strict and invalid), "Domain handling of %s, strict %d, round %d", text, strict, round_op);
            if (ok) {
               for (auto sample : samples) CHECK(sample IS float(expected), "%s returned %g", text, sample);
            }
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Compare each store with the same four-component expression evaluated in double precision.

template<class Ops>
static bool test_expression_formats(kt::Log &Log)
{
   using namespace math_fusion;
   math_expr::program expr;
   std::string error;
   CHECK(math_expr::compile("a^2 + b", expr, error) IS ERR::Okay, "Compile a colour expression");
   constexpr int count = 13;
   program code;
   lanes inputs[3] = {};
   const auto a = code.load();
   inputs[0].fill(a);
   for (int j = 0; j < 4; ++j) inputs[1][j].Value = 0.1 * j;
   auto colour = math_expr::emit_expression<Ops>(expr, code, inputs, {}, {}, 0, 4, false, true);
   CHECK(code.Ops.front().Strict and (not code.Ops.back().Strict), "Check the square and defer the sum to the store");
   auto vector = math_expr::emit_expression<Ops>(expr, code, inputs, {}, {}, 0, 2, true, true);
   CHECK(code.Ops.back().Strict and code.Ops.back().Round, "Validate a sum rounded in place");
   code.store(opcode::STORE_SCALAR, { vector[0] }, 0);
   code.store(opcode::STORE_VECTOR, vector, 1);
   code.store_hdr(colour, 2, false, true);
   code.store(opcode::STORE_IMAGE, colour, 3, true);
   CHECK(code.allocate(), "Allocate surface conversions");
   strip regs[MAX_REGS];
   float field[count], pair[2 * count], hdr[4 * count];
   uint8_t image[4 * count];
   uint8_t *rows[] = { (uint8_t *)field, (uint8_t *)pair, (uint8_t *)hdr, image };
   for (int i = 0; i < count; ++i) regs[code.Physical[a.ID]].Data[i] = i / 10.0;
   auto encode = [&](const lanes &Args, uint8_t *Dst) {
      colours src;
      for (int j = 0; j < 4; ++j) src[j] = Args[j].bind(regs).Data;
      bool failed = false;
      store_rgba8<false, MAM::COMPONENT, true, Ops>(src, nullptr, Dst, count, { 0, 1, 2, 3 }, failed);
      return not failed;
   };
   const bool ok = run_strip<Ops, true>(code, regs, rows, 0, count, 0, 0, encode);
   CHECK(ok, "Execute surface conversions");
   for (int i = 0; i < count; ++i) {
      const double x = i / 10.0;
      CHECK(field[i] IS float(x * x), "Scalar sample %d", i);
      for (int j = 0; j < 4; ++j) {
         const double v = x * x + 0.1 * j;
         if (j < 2) CHECK(pair[2 * i + j] IS float(v), "Vector sample %d,%d", i, j);
         CHECK(hdr[4 * i + j] IS float(j IS 3 ? std::min(1.0, v) : v), "HDR sample %d,%d", i, j);
         CHECK(image[4 * i + j] IS quantise(v, 255), "Image sample %d,%d", i, j);
      }
   }
   return true;
}

//********************************************************************************************************************

static bool test_expression_graph(kt::Log &Log)
{
   lookup_tests::lookup_scene scene;
   CHECK(scene.ready(), "Expression fixture");
   scene.Scene->setCompliance(VSC::NONE);
   constexpr int size = lookup_tests::SIZE;
   std::array<float, size * size * 4> samples;
   auto evaluate = [&](int Lanes = 1) {
      return scene.Filter->evaluate(size, size, nullptr, std::span(samples).first(size * size * Lanes));
   };
   auto fx = objMathFX::create::local(scene.owner());
   CHECK(fx and (fx->setExpression("b * 2 + time") IS ERR::Okay), "Create clock expression");
   CHECK((fx->setSourceType(VSF::REFERENCE) IS ERR::Okay) and (evaluate() IS ERR::Okay) and (samples[0] IS 2),
      "Skip missing A and default B to 1 with an unset clock");
   scene.Scene->Time = 0.5;
   CHECK((evaluate() IS ERR::Okay) and (samples[0] IS 2.5), "Time invalidates the step cache");
   CHECK((fx->setValueB(std::array{ 0.25 }) IS ERR::Okay) and (evaluate() IS ERR::Okay) and (samples[0] IS 1),
      "Change a constant without recompiling");
   std::string_view message, text;
   CHECK((fx->setExpression("a ** 2") != ERR::Okay) and (fx->getExpressionError(message) IS ERR::Okay) and
      (message.find("^") != std::string_view::npos) and (fx->getExpression(text) IS ERR::Okay) and
      (text IS "b * 2 + time"), "A malformed assignment preserves the installed formula");
   CHECK((fx->setExpression("  ") IS ERR::Okay) and (fx->getExpressionError(message) IS ERR::Okay) and message.empty()
      and (fx->getExpression(text) IS ERR::Okay) and text.empty(), "Blank assignment restores operator mode");
   CHECK((fx->setSourceType(VSF::NONE) IS ERR::Okay) and (fx->setValueA(std::array{ 1.0, 2.0, 3.0, 0.5 }) IS ERR::Okay)
      and (fx->setExpression("a + b + c") IS ERR::Okay), "Configure componentwise operands");
   for (auto mode : { FOM::VECTOR, FOM::HDR }) {
      CHECK(fx->setOutputMode(mode) IS ERR::Okay, "Expression output mode");
      for (auto alpha : { MAM::PRESERVE, MAM::OPAQUE, MAM::COMPONENT }) {
         CHECK((fx->setAlphaMode(alpha) IS ERR::Okay) and (evaluate(mode IS FOM::HDR ? 4 : 2) IS ERR::Okay),
            "Evaluate componentwise");
         CHECK((samples[0] IS 1.75f) and (samples[1] IS 2.75f), "Vector channels");
         if (mode IS FOM::HDR) {
            CHECK((samples[2] IS 3.75f) and (samples[3] IS (alpha IS MAM::PRESERVE ? 0.5f : 1.0f)), "HDR alpha");
         }
      }
   }

   // Hoisting all 44 sine terms would exhaust the register file before the first addition.

   std::string wide = "a";
   for (int i = 1; i <= 44; ++i) wide += "+sin(u+" + std::to_string(i) + ")";
   CHECK(fx->setExpression(wide) IS ERR::Okay, "Compile a long componentwise sum");
   for (auto mode : { FOM::SCALAR, FOM::VECTOR }) {
      const int lanes = mode IS FOM::VECTOR ? 2 : 1;
      CHECK((fx->setOutputMode(mode) IS ERR::Okay) and (evaluate(lanes) IS ERR::Okay), "Evaluate the long sum");
      for (int x = 0; x < size; ++x) {
         const double u = (x + 0.5) / size;
         for (int j = 0; j < lanes; ++j) {
            double expected = j + 1;
            for (int i = 1; i <= 44; ++i) expected += std::sin(u + i);
            CHECK(samples[lanes * x + j] IS float(expected), "Long sum at %d, lane %d", x, j);
         }
      }
   }

   CHECK((fx->setOutputMode(FOM::SCALAR) IS ERR::Okay) and (fx->setExpression("") IS ERR::Okay),
      "Return to scalar addition");
   auto second = objMathFX::create::local(scene.owner());
   auto third = objMathFX::create::local(scene.owner());
   auto last = objMathFX::create::local(scene.owner());
   CHECK(second and third and last and (second->setExpression("a * 2") IS ERR::Okay) and
      (third->setMix(second) IS ERR::Okay) and (third->setThird(fx) IS ERR::Okay) and
      (third->setExpression("b - c") IS ERR::Okay), "Sparse B/C expression graph");
   const auto before = math_fusion::glFusedSteps;
   CHECK((evaluate() IS ERR::Okay) and (samples[0] IS 2.25f) and (math_fusion::glFusedSteps IS before + 4),
      "Fuse operators around two adjacent expressions");
   CHECK((third->setExpression("c") IS ERR::Okay) and (evaluate() IS ERR::Okay) and (samples[0] IS 2.25f),
      "A generator can read C alone");
   CHECK((third->setExpression("b - c") IS ERR::Okay), "Reactivate B");
   CHECK((second->setExpression("select(0,1/0,a)") IS ERR::Okay) and
      (second->setDomainPolicy(MDP::ERROR) IS ERR::Okay) and (evaluate() IS ERR::OutOfRange),
      "Strict fused expression catches an invalid unselected branch");
   return true;
}

//********************************************************************************************************************
// One scalar producer supplies a scalar, a broadcast pair and an embedded pair to the same expression.

static bool test_vector_expression_graph(kt::Log &Log)
{
   lookup_tests::lookup_scene scene;
   CHECK(scene.ready(), "Vector expression fixture");
   scene.Scene->setCompliance(VSC::NONE);
   constexpr int size = lookup_tests::SIZE;
   std::array<float, size * size> samples;
   auto evaluate = [&]() { return scene.Filter->evaluate(size, size, nullptr, samples); };

   auto source = objMathFX::create::local(scene.owner());
   auto pair = objMathFX::create::local(scene.owner());
   auto result = objMathFX::create::local(scene.owner());
   CHECK(source and pair and result and (source->setExpression("2") IS ERR::Okay) and
      (pair->setMix(source) IS ERR::Okay) and (pair->setThird(source) IS ERR::Okay) and
      (pair->setExpression("vec2(a,3) + vec2(b) + c.yx") IS ERR::Okay) and
      (pair->setOutputMode(FOM::VECTOR) IS ERR::Okay) and
      (result->setExpression("dot(a,vec2(1,2))") IS ERR::Okay), "Configure mixed operand reads");

   const auto before = math_fusion::glFusedSteps;
   CHECK((evaluate() IS ERR::Okay) and (math_fusion::glFusedSteps IS before + 3) and
      std::ranges::all_of(samples, [](float V) { return V IS 18; }), "Fuse (4,7) with the dot product");

   CHECK((result->setExpression("a.yx") IS ERR::Okay) and (evaluate() IS ERR::InvalidValue),
      "A vector expression must fail in SCALAR mode even when preceded by a fusible producer");
   CHECK((result->setExpression("length(a)") IS ERR::Okay) and (pair->setExpression("normalise(vec2(0))") IS ERR::Okay)
      and (evaluate() IS ERR::Okay) and (samples[0] IS 0), "Sanitise a zero-length normal at the vector boundary");
   CHECK((pair->setDomainPolicy(MDP::ERROR) IS ERR::Okay) and (evaluate() IS ERR::OutOfRange),
      "Strict vector normalisation fails the draw");
   return true;
}

//********************************************************************************************************************
// Byte surfaces are external inputs.  HDR producers can supply the same channels directly from registers.

static bool test_vector_expression_colour(kt::Log &Log)
{
   for (auto mode : { FOM::IMAGE, FOM::HDR }) {
      lookup_tests::lookup_scene scene;
      CHECK(scene.ready(), "Vector colour fixture");
      scene.Scene->setCompliance(VSC::NONE);
      constexpr int size = lookup_tests::SIZE;
      std::array<float, size * size * 4> samples;
      auto evaluate = [&]() { return scene.Filter->evaluate(size, size, nullptr, samples); };

      auto source = objMathFX::create::local(scene.owner());
      auto result = objMathFX::create::local(scene.owner());
      CHECK(source and result and (source->setSourceType(VSF::NONE) IS ERR::Okay) and
         (source->setValueA(std::array{ 1., 0.5, 0., 0.25 }) IS ERR::Okay) and
         (source->setExpression("a") IS ERR::Okay) and (source->setOutputMode(mode) IS ERR::Okay) and
         (result->setMix(source) IS ERR::Okay) and (result->setThird(source) IS ERR::Okay) and
         (result->setChannel(MCH::GREEN) IS ERR::Okay) and (result->setOutputMode(mode) IS ERR::Okay) and
         (result->setExpression("a.yx + vec2(b) * vec2(c,0)") IS ERR::Okay), "Read green three ways");

      const float half = mode IS FOM::HDR ? 0.5f : 128.f / 255;
      const float quarter = mode IS FOM::HDR ? 0.25f : 64.f / 255;
      const auto before = math_fusion::glFusedSteps;
      for (auto alpha : { MAM::PRESERVE, MAM::OPAQUE, MAM::COMPONENT }) {
         CHECK((result->setAlphaMode(alpha) IS ERR::Okay) and (evaluate() IS ERR::Okay), "Draw vector colour");
         CHECK((samples[0] IS quarter) and (samples[1] IS half) and (samples[2] IS 0) and
            (samples[3] IS (alpha IS MAM::PRESERVE ? quarter : 1.f)), "Vector colour and alpha, mode %d", int(mode));
      }
      if (mode IS FOM::HDR) CHECK(math_fusion::glFusedSteps > before, "Fuse HDR channel extraction");

      CHECK((result->setExpression("a * length(b)") IS ERR::Okay) and (evaluate() IS ERR::Okay) and
         (samples[0] IS half) and (samples[1] IS quarter) and (samples[2] IS 0) and (samples[3] IS quarter * 0.5f),
         "Read RGBA lanes and an embedded channel from the same source");
      CHECK((result->setExpression("vec2(b)") IS ERR::Okay) and (result->setAlphaMode(MAM::PRESERVE) IS ERR::Okay)
         and (evaluate() IS ERR::Okay) and (samples[0] IS half) and (samples[1] IS half) and (samples[3] IS 1),
         "An unused A leaves preserved alpha opaque");
   }
   return true;
}

//********************************************************************************************************************
// Match every vector operator bit for bit.  Colour producers and a different working space keep the operands in
// surfaces, while numeric producers in the same space supply registers.

static bool test_vector_operator_parity(kt::Log &Log)
{
   struct example { MTH Op; CSTRING Text; int Arity; bool Vector; };
   constexpr example cases[] = {
      { MTH::PACK, "vec2(a,b)", 2, true }, { MTH::VEC_X, "a.x", 1, false }, { MTH::VEC_Y, "a.y", 1, false },
      { MTH::LENGTH, "length(a)", 1, false }, { MTH::DOT, "dot(a,b)", 2, false },
      { MTH::NORMALISE, "normalise(a)", 1, true }, { MTH::POSITION, "pos", 0, true },
      { MTH::MULTIPLY, "vec2(a)*vec2(b)", 2, true }
   };

   constexpr int size = lookup_tests::SIZE;
   std::array<float, size * size * 2> expected, actual;

   auto compare = [&](lookup_tests::lookup_scene &Scene, objMathFX *Effect, CSTRING Label, bool Pair, bool Fuse) {
      for (auto space : { VCS::SRGB, VCS::LINEAR_RGB }) {
         CHECK(Effect->setColourSpace(space) IS ERR::Okay, "Set the working space");
         for (const auto &test : cases) {
            for (auto mode : { FOM::SCALAR, FOM::VECTOR }) {
               if (test.Vector and (mode IS FOM::SCALAR)) continue;
               const size_t count = size * size * (mode IS FOM::VECTOR ? 2 : 1);
               auto evaluate = [&](auto &Samples) {
                  return Scene.Filter->evaluate(size, size, nullptr, std::span(Samples).first(count));
               };
               CHECK((Effect->setOperator(test.Op) IS ERR::Okay) and (Effect->setOutputMode(mode) IS ERR::Okay) and
                  (Effect->setExpression("") IS ERR::Okay) and (evaluate(expected) IS ERR::Okay),
                  "Draw the operator for %s from %s", test.Text, Label);
               // A scalar embeds as (s, 0), leaving nothing for VEC_Y to read.
               const bool empty = (test.Op IS MTH::VEC_Y) and (not Pair);
               CHECK(std::ranges::any_of(std::span(expected).first(count), [](float V) { return V != 0; }) != empty,
                  "Unexpected reference for %s from %s", test.Text, Label);

               const auto before = math_fusion::glFusedSteps;
               CHECK((Effect->setExpression(test.Text) IS ERR::Okay) and (evaluate(actual) IS ERR::Okay),
                  "Draw %s from %s", test.Text, Label);
               CHECK(not std::memcmp(expected.data(), actual.data(), count * sizeof(float)),
                  "Mismatch for %s from %s, mode %d, space %d", test.Text, Label, int(mode), int(space));
               if (Fuse and test.Arity and (space IS VCS::SRGB)) {
                  CHECK(math_fusion::glFusedSteps > before, "Fuse %s with %s", test.Text, Label);
               }
            }
         }
      }
      return true;
   };

   struct source { CSTRING Label, A, B; FOM Mode; };
   constexpr source sources[] = {
      { "scalars", "3*u - v", "v*v - u", FOM::SCALAR },
      { "vectors", "vec2(3*u - v, v - 0.7)", "vec2(v*v, -u)", FOM::VECTOR },
      { "colours", "vec2(u, v)", "vec2(v, u*v)", FOM::IMAGE }
   };
   for (const auto &src : sources) {
      lookup_tests::lookup_scene scene;
      CHECK(scene.ready(), "Operator parity fixture");
      scene.Scene->setCompliance(VSC::NONE);
      auto b = objMathFX::create::local(scene.owner());
      auto a = objMathFX::create::local(scene.owner());
      auto effect = objMathFX::create::local(scene.owner());
      CHECK(a and b and effect and (a->setExpression(src.A) IS ERR::Okay) and (a->setOutputMode(src.Mode) IS ERR::Okay)
         and (b->setExpression(src.B) IS ERR::Okay) and (b->setOutputMode(src.Mode) IS ERR::Okay) and
         (effect->setMix(b) IS ERR::Okay) and (effect->setChannel(MCH::GREEN) IS ERR::Okay), "Bind %s", src.Label);
      if (not compare(scene, effect, src.Label, src.Mode IS FOM::VECTOR, src.Mode != FOM::IMAGE)) return false;
   }

   for (int count : { 1, 2 }) {
      lookup_tests::lookup_scene scene;
      CHECK(scene.ready(), "Constant parity fixture");
      scene.Scene->setCompliance(VSC::NONE);
      auto effect = objMathFX::create::local(scene.owner());
      constexpr double a[] = { 1.7, -2.3 }, b[] = { -0.6, 0.9 };
      CHECK(effect and (effect->setSourceType(VSF::NONE) IS ERR::Okay) and
         (effect->setValueA(std::span(a, count)) IS ERR::Okay) and
         (effect->setValueB(std::span(b, count)) IS ERR::Okay), "Set %d-value constants", count);
      if (not compare(scene, effect, count IS 1 ? "a constant" : "constant pairs", count IS 2, false)) return false;
   }
   return true;
}

//********************************************************************************************************************
// A shared radial mask scales every colour lane, and COMPONENT alpha as well.

static bool test_expression_vignette(kt::Log &Log)
{
   constexpr int size = lookup_tests::SIZE;
   std::array<float, size * size * 4> samples;
   for (auto mode : { FOM::IMAGE, FOM::HDR }) {
      lookup_tests::lookup_scene scene;
      CHECK(scene.ready(), "Vignette fixture");
      scene.Scene->setCompliance(VSC::NONE);
      auto source = objMathFX::create::local(scene.owner());
      auto result = objMathFX::create::local(scene.owner());
      const std::array colour = { 1.0, 0.5, 0.25, 0.5 };
      CHECK(source and result and (source->setSourceType(VSF::NONE) IS ERR::Okay) and
         (source->setValueA(colour) IS ERR::Okay) and (source->setExpression("a") IS ERR::Okay) and
         (source->setOutputMode(mode) IS ERR::Okay) and (result->setOutputMode(mode) IS ERR::Okay),
         "Create a translucent colour");

      auto stored = [&](double Value) { return mode IS FOM::HDR ? Value : quantise(Value, 255) / 255.0; };
      auto evaluate = [&]() { return scene.Filter->evaluate(size, size, nullptr, samples); };
      for (auto alpha : { MAM::PRESERVE, MAM::OPAQUE, MAM::COMPONENT }) {
         CHECK((result->setAlphaMode(alpha) IS ERR::Okay) and
            (result->setExpression("a * smoothstep(0.55, 0.2, length(pos - 0.5))") IS ERR::Okay) and
            (evaluate() IS ERR::Okay), "Draw the vignette");
         for (int i = 0; i < size * size; ++i) {
            const double radius = std::hypot((i % size + 0.5) / size - 0.5, (i / size + 0.5) / size - 0.5);
            const double t = std::clamp((0.55 - radius) / 0.35, 0.0, 1.0);
            const double mask = t * t * (3 - 2 * t);
            double opacity = 1;
            if (alpha IS MAM::PRESERVE) opacity = stored(colour[3]);
            else if (alpha IS MAM::COMPONENT) opacity = stored(stored(colour[3]) * mask);
            for (int j = 0; j < 4; ++j) {
               const double value = j IS 3 ? opacity : (opacity > 0 ? stored(stored(colour[j]) * mask) : 0);
               CHECK(std::abs(samples[i * 4 + j] - value) < 1e-6, "Vignette mode %d, alpha %d, sample %d,%d: %g not %g",
                  int(mode), int(alpha), i, j, samples[i * 4 + j], value);
            }
         }

         CHECK((result->setExpression("vec2(1, 0.5)") IS ERR::Okay) and (evaluate() IS ERR::Okay) and
            (samples[0] IS 1) and (samples[1] IS float(stored(0.5))) and (samples[2] IS 0) and (samples[3] IS 1),
            "Constant vector colour, mode %d, alpha %d", int(mode), int(alpha));
      }
   }
   return true;
}

//********************************************************************************************************************
// Alternate operators with scalar and vector formulas in one cluster.

static bool test_vector_expression_chain(kt::Log &Log)
{
   lookup_tests::lookup_scene scene;
   CHECK(scene.ready(), "Vector chain fixture");
   scene.Scene->setCompliance(VSC::NONE);
   auto field  = objMathFX::create::local(scene.owner());
   auto place  = objMathFX::create::local(scene.owner());
   auto warp   = objMathFX::create::local(scene.owner());
   auto normal = objMathFX::create::local(scene.owner());
   auto result = objMathFX::create::local(scene.owner());
   CHECK(field and place and warp and normal and result, "Create five steps");
   CHECK((field->setExpression("u + 2*v") IS ERR::Okay) and (place->setOperator(MTH::POSITION) IS ERR::Okay) and
      (place->setOutputMode(FOM::VECTOR) IS ERR::Okay) and (warp->setMix(field) IS ERR::Okay) and
      (warp->setExpression("a + (vec2(b, v) - 0.5).yx * 0.25") IS ERR::Okay) and
      (warp->setOutputMode(FOM::VECTOR) IS ERR::Okay) and (normal->setOperator(MTH::NORMALISE) IS ERR::Okay) and
      (normal->setOutputMode(FOM::VECTOR) IS ERR::Okay) and (result->setMix(warp) IS ERR::Okay) and
      (result->setExpression("dot(a, pos) + length(b)") IS ERR::Okay), "Configure the chain");

   constexpr int size = lookup_tests::SIZE;
   std::array<float, size * size> samples;
   const auto before = math_fusion::glFusedSteps;
   CHECK((scene.Filter->evaluate(size, size, nullptr, samples) IS ERR::Okay) and
      (math_fusion::glFusedSteps IS before + 5), "Fuse every step");
   for (int i = 0; i < size * size; ++i) {
      const double u = (i % size + 0.5) / size, v = (i / size + 0.5) / size;
      const double x = u + (v - 0.5) * 0.25, y = v + (u + 2 * v - 0.5) * 0.25;
      const double length = std::hypot(x, y);
      CHECK(std::abs(samples[i] - ((x * u + y * v) / length + length)) < 1e-6, "Chain sample %d", i);
   }
   return true;
}

//********************************************************************************************************************
// Match the POSITION kernel at transformed pixel centres and along the edges of a reduced grid.

static bool test_expression_coordinates(kt::Log &Log)
{
   for (auto transform : { "", "rotate(27 8 8)", "translate(1 2) scale(0.75)" }) {
      lookup_tests::lookup_scene scene(*transform ? transform : nullptr, 14.5);
      CHECK(scene.ready(), "Create coordinate fixture");
      scene.Scene->setCompliance(VSC::NONE);
      auto fx = objMathFX::create::local(scene.owner(), kt::FieldValue("Operator", int(MTH::POSITION)),
         kt::FieldValue("OutputMode", int(FOM::IMAGE)));
      CHECK(fx and (fx->setValueB(std::array{ 1., 0., 0. }) IS ERR::Okay) and
         (fx->setValueC(std::array{ 0., 1., 0. }) IS ERR::Okay), "Set up coordinate channels");
      auto bitmap = scene.Bitmap.get();
      const auto bytes = bitmap->LineWidth * bitmap->Height;
      for (double scale : { 1., 0.5, 2. }) {
         CHECK((fx->setResolutionScale(scale) IS ERR::Okay) and (fx->setExpression("") IS ERR::Okay) and
            (scene.draw() IS ERR::Okay), "Render POSITION");
         std::vector<uint8_t> reference(bitmap->Data, bitmap->Data + bytes);
         CHECK(std::ranges::any_of(reference, [](uint8_t V) { return V != 0; }), "Visible coordinate sample");
         for (auto expression : { "u*b + v*c", "pos" }) {
            CHECK((fx->setExpression(expression) IS ERR::Okay) and (scene.draw() IS ERR::Okay) and
               (std::memcmp(reference.data(), bitmap->Data, bytes) IS 0),
               "Coordinate mismatch for %s at %g, %s", expression, scale, transform);
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Standalone expressions rely on the ordinary post-draw clip.  Fused outputs must clear their own margins.

static bool test_expression_margins(kt::Log &Log)
{
   for (bool fused : { false, true }) {
      lookup_tests::lookup_scene scene;
      CHECK(scene.ready(), "Create margin fixture");
      scene.Scene->setCompliance(VSC::NONE);
      auto fx = objMathFX::create::local(scene.owner(), fl::X(3), fl::Y(2), fl::Width(8), fl::Height(10));
      CHECK(fx and (fx->setExpression("sqrt(u*(1-u))") IS ERR::Okay) and
         (fx->setDomainPolicy(MDP::ERROR) IS ERR::Okay), "Evaluate only inside the primitive");
      if (fused) {
         fx = objMathFX::create::local(scene.owner());
         CHECK(fx and (fx->setExpression("a") IS ERR::Okay), "Inherit the producer subregion");
      }
      CHECK(fx->setOutputMode(FOM::IMAGE) IS ERR::Okay, "Set image output");
      const auto before = math_fusion::glFusedSteps;
      CHECK((scene.draw() IS ERR::Okay) and (math_fusion::glFusedSteps IS before + (fused ? 2 : 0)),
         "Draw clipped expression, fused %d", fused);
      for (int y = 0; y < lookup_tests::SIZE; ++y) {
         for (int x = 0; x < lookup_tests::SIZE; ++x) {
            const bool inside = (x >= 3) and (x < 11) and (y >= 2) and (y < 12);
            CHECK(scene.alpha(x, y) IS (inside ? 255 : 0), "Margin at %d,%d, fused %d", x, y, fused);
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Keep more live results than the register file can hold, then consume each one on a different edge.

static bool test_expression_split(kt::Log &Log)
{
   for (bool vector : { false, true }) {
      lookup_tests::lookup_scene scene;
      CHECK(scene.ready(), "Create split fixture");
      const auto mode = vector ? FOM::VECTOR : FOM::SCALAR;
      std::array<objMathFX *, math_fusion::MAX_REGS + 4> sources;
      for (auto &source : sources) {
         source = objMathFX::create::local(scene.owner());
         CHECK(source and (source->setExpression(vector ? "vec2(u + v, u - v)" : "u + v") IS ERR::Okay) and
            (source->setOutputMode(mode) IS ERR::Okay), "Create a live output");
      }
      for (size_t i = 0; i + 1 < sources.size(); ++i) {
         auto sum = objMathFX::create::local(scene.owner());
         CHECK(sum and (sum->setMix(sources[i]) IS ERR::Okay) and
            (sum->setExpression(vector ? "vec2(a.x + b.x, a.y + b.y)" : "a+b") IS ERR::Okay) and
            (sum->setOutputMode(mode) IS ERR::Okay), "Accumulate branch %zu", i);
      }

      constexpr int size = lookup_tests::SIZE;
      const int lanes = vector ? 2 : 1;
      std::array<float, size * size * 2> samples;
      const auto before = math_fusion::glFusedSteps;
      CHECK((scene.Filter->evaluate(size, size, nullptr, std::span(samples).first(size * size * lanes)) IS ERR::Okay)
         and (math_fusion::glFusedSteps > before), "Split a wide expression cluster, vector %d", vector);
      for (int y = 0; y < size; ++y) {
         for (int x = 0; x < size; ++x) {
            const auto sample = &samples[(y * size + x) * lanes];
            CHECK(sample[0] IS float(int(sources.size()) * (x + y + 1)) / size, "Split result at %d,%d", x, y);
            if (vector) CHECK(sample[1] IS float(int(sources.size()) * (x - y)) / size, "Split Y at %d,%d", x, y);
         }
      }
   }
   return true;
}

template<class Ops>
static void run(kt::Log &Log, int &Passed, int &Total)
{
   for (auto test : { test_samples<Ops>, test_operators<Ops>, test_domains<Ops>, test_rows<Ops>, test_fusion<Ops>,
         test_expression_strips<Ops>, test_expression_aliases<Ops>, test_vector_expression_strips<Ops>,
         test_expression_formats<Ops>,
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
   Total++;
   if (math_tests::test_clipping(log)) Passed++;
   Total++;
   if (math_tests::test_time(log)) Passed++;
   Total++;
   if (math_tests::test_expression_parser(log)) Passed++;
   Total++;
   if (math_tests::test_vector_expression_parser(log)) Passed++;
   Total++;
   if (math_tests::test_expression_graph(log)) Passed++;
   Total++;
   if (math_tests::test_vector_expression_graph(log)) Passed++;
   Total++;
   if (math_tests::test_vector_expression_colour(log)) Passed++;
   Total++;
   if (math_tests::test_vector_operator_parity(log)) Passed++;
   Total++;
   if (math_tests::test_expression_vignette(log)) Passed++;
   Total++;
   if (math_tests::test_vector_expression_chain(log)) Passed++;
   Total++;
   if (math_tests::test_expression_coordinates(log)) Passed++;
   Total++;
   if (math_tests::test_expression_margins(log)) Passed++;
   Total++;
   if (math_tests::test_expression_split(log)) Passed++;
   math_tests::run<math_kernels::scalar>(log, Passed, Total);
#ifdef KOTUKU_SSE42
   math_tests::run<math_kernels::sse42>(log, Passed, Total);
#endif
#ifdef KOTUKU_AVX2
   if (simd_has_avx2()) math_tests::run<math_kernels::avx2>(log, Passed, Total);
#endif
}
