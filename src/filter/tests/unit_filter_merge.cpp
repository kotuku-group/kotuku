#include "filter_merge_kernels.h"
#include "unit_filter_check.h"
#include "unit_filter_scene.h"

namespace merge_tests {

using namespace merge_kernels;

// Include an unaligned start, tails, a strip boundary, all alpha positions and untouched guard pixels.
// Comparing to a single scalar batch also checks that strip boundaries do not introduce rounding.

template<bool HDR, bool Linear>
static bool parity(kt::Log &Log, compositor Merge)
{
   constexpr int count = 139;
   using component = std::conditional_t<HDR, float, uint8_t>;
   using buffer = std::array<component, count * 4>;
   std::array<buffer, 12> input;
   std::array<row, 12> layers;
   for (int alpha = HDR ? 3 : 0; alpha < 4; ++alpha) {
      for (int k = 0; k < 12; ++k) {
         layers[k] = { (const uint8_t *)input[k].data(), (k % 3) ? 0.375f : 1.0f };
         for (int x = 0; x < count; ++x) {
            auto p = input[k].data() + 4 * x;
            const int a = (x <= 8) ? 255 : (x <= 16) ? 0 : (x * 13 + k * 47) % 256;
            if constexpr (HDR) {
               p[0] = (x - 64) * 0.125f;
               p[1] = k * 4.3f;
               p[2] = (x % 7) ? -1.5f : std::numeric_limits<float>::infinity();
               p[3] = (x % 23) ? a / 255.0f : INVALID_FILTER_SAMPLE;
            }
            else {
               for (int c = 0; c < 4; ++c) p[c] = uint8_t(x * (c + 1) + k * 79);
               p[alpha] = uint8_t(a);
            }
         }
      }
      for (int n : { 0, 1, 2, 4, 12 }) {
         const rows stack = { layers.data(), size_t(n) };
         for (int width = 1; width <= 137; ++width) {
            if ((width > 33) and (width < 127)) continue;
            buffer expected, result;
            expected.fill(42);
            result.fill(42);
            scalar<HDR, Linear>::blend(stack, (uint8_t *)expected.data(), 1, width + 1, alpha, nullptr, true);
            Merge(stack, (uint8_t *)result.data(), 1, width + 1, alpha);
            CHECK(not std::memcmp(result.data(), expected.data(), sizeof(result)),
               "HDR %d linear %d alpha %d width %d layers %d", HDR, Linear, alpha, width, n);
         }
      }
   }
   return true;
}

static bool test_coverage(kt::Log &Log)
{
   using pixel = std::array<float, 4>;
   constexpr float inf = std::numeric_limits<float>::infinity();
   const pixel top[] = { { 6, -3, inf, 1 }, { inf, 0, -1, inf }, { 1, 1, 1, -1 } };
   const pixel bottom[] = { { 0, 0, 9, 1 }, { 4, 0, -3, 2 }, {} };
   const row stack[] = { { (const uint8_t *)top, 0.5f }, { (const uint8_t *)bottom, 0.5f } };
   pixel result[3];
   const auto hdr = merge_kernels::select(true, false);
   hdr.Merge({ stack, 2 }, (uint8_t *)result, 0, 3, 3);
   CHECK((result[0] IS pixel{ 4, -2, 3, 0.75f }), "Weight signed radiance and replace infinite colour");
   CHECK((result[1] IS pixel{ 4, 0, -3, 0.5f }), "Ignore infinite coverage and clamp before weighting");
   CHECK(result[2] IS pixel{}, "Negative coverage must leave transparent black");

   // Any read of the second row would fault.  Cover a complete SIMD vector and a tail.
   std::array<pixel, 9> opaque;
   opaque.fill({ 4, -1, 0, 1 });
   const row hidden[] = { { (const uint8_t *)opaque.data(), 1 }, { nullptr, 1 } };
   std::array<pixel, 9> output;
   hdr.Merge({ hidden, 2 }, (uint8_t *)output.data(), 0, 9, 3);
   CHECK(output IS opaque, "Opaque HDR must hide all lower layers");
   hdr.Scale(output.front().data(), opaque.front().data(), 9, 0.25f);
   for (const auto &p : output) CHECK((p IS pixel{ 4, -1, 0, 0.25f }), "Scale only HDR coverage");

   std::array<uint8_t, 36> bytes, out;
   bytes.fill(255);
   const row white[] = { { bytes.data(), 1 }, { nullptr, 1 } };
   for (bool linear : { false, true }) {
      merge_kernels::select(false, linear).Merge({ white, 2 }, out.data(), 0, 9, 3);
      CHECK(out IS bytes, "Opaque bytes must hide all lower layers");
   }

   const auto table = alpha_weights(0.25);
   for (int a = 0; a < 4; ++a) {
      for (int i = 0; i < 256; ++i) {
         bytes.fill(127);
         bytes[a] = uint8_t(i);
         scale_bytes(out.data(), bytes.data(), 1, a, table);
         const int expected = (i + 2) / 4;
         for (int c = 0; c < 4; ++c) {
            CHECK(out[c] IS (c IS a ? expected : (expected ? 127 : 0)), "Scale alpha byte %d at %d", a, i);
         }
      }
   }
   return true;
}

static bool test_regions(kt::Log &Log)
{
   using namespace lookup_tests;
   lookup_scene scene;
   CHECK(scene.ready(), "Create merge scene");
   auto left = objFloodFX::create::local(scene.owner(), fl::X(1), fl::Y(2), fl::Width(5), fl::Height(8));
   auto right = objFloodFX::create::local(scene.owner(), fl::X(8), fl::Y(4), fl::Width(6), fl::Height(7));
   auto merge = objMergeFX::create::local(scene.owner(), fl::X(3), fl::Y(1), fl::Width(9), fl::Height(8));
   CHECK(left and right and merge, "Create clipped producers and merge");
   CHECK(describe_filter_operation((extFilterEffect *)merge).WritesFullTarget, "Merge must initialise the target");
   const MergeLayer layers[] = { { VSF::REFERENCE, left->UID, 1, 1 }, { VSF::REFERENCE, right->UID, 1, 1 } };
   std::array<float, SIZE * SIZE * 4> samples;
   for (auto precision : { VFP::SDR, VFP::HDR }) {
      CHECK(scene.Filter->setPrecision(precision) IS ERR::Okay, "Set precision");
      for (size_t n : { 2, 1, 0 }) {
         CHECK(merge->setLayers({ layers, n }) IS ERR::Okay, "Set layers");
         CHECK(scene.Filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay, "Evaluate clip");
         for (int y = 0; y < SIZE; ++y) {
            for (int x = 0; x < SIZE; ++x) {
               const bool a = n and (x >= 3) and (x < 6) and (y >= 2) and (y < 9);
               const bool b = (n > 1) and (x >= 8) and (x < 12) and (y >= 4) and (y < 9);
               const auto p = samples.data() + 4 * (y * SIZE + x);
               CHECK(p[3] IS float(a or b), "Unexpected coverage at %d,%d for %zu layers", x, y, n);
               if (not (a or b)) CHECK((not p[0]) and (not p[1]) and (not p[2]), "Dirty margin at %d,%d", x, y);
            }
         }
      }
   }
   return true;
}

#undef CHECK
} // namespace merge_tests

void filter_merge_unit_tests(int &Passed, int &Total)
{
   using namespace merge_kernels;
   using namespace merge_tests;
   kt::Log log("FilterMergeTests");
   Total += 2;
   if (test_regions(log)) ++Passed;
   if (test_coverage(log)) ++Passed;
   auto check = [&](compositor Bytes, compositor Linear, compositor HDR) {
      Total += 3;
      if (parity<false, false>(log, Bytes)) ++Passed;
      if (parity<false, true>(log, Linear)) ++Passed;
      if (parity<true, false>(log, HDR)) ++Passed;
   };
   check(run<scalar<false>>, run<scalar<false, true>>, run<scalar<true>>);
#ifdef KOTUKU_SSE42
   check(composite<sse42_bytes<false>, false>, composite<sse42_bytes<true>, false, true>, composite<sse42_hdr, true>);
#endif
#ifdef KOTUKU_AVX2
   if (simd_has_avx2()) {
      check(composite<avx2_bytes<false>, false>, composite<avx2_bytes<true>, false, true>, composite<avx2_hdr, true>);
   }
#endif
}
