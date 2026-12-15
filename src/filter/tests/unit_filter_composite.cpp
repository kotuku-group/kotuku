// Exercises the standalone compositing kernels through MODTest("filter:composite").

#include "composite_simd.h"
#include "unit_filter_check.h"

namespace {

namespace cb = composite_blend;
using cb::rgba;
using enum cb::OP;

bool near(double Actual, double Expected, double Tolerance = 1e-6)
{
   return std::abs(Actual - Expected) <= Tolerance;
}

bool near_pixel(const rgba &Actual, const rgba &Expected)
{
   return near(Actual.r, Expected.r) and near(Actual.g, Expected.g) and near(Actual.b, Expected.b) and
      near(Actual.a, Expected.a);
}

bool in_gamut(const rgba &Pixel)
{
   return (Pixel.r >= 0.0f) and (Pixel.r <= 1.0f) and (Pixel.g >= 0.0f) and (Pixel.g <= 1.0f) and
      (Pixel.b >= 0.0f) and (Pixel.b <= 1.0f) and (Pixel.a >= 0.0f) and (Pixel.a <= 1.0f);
}

bool test_mask_alignment(kt::Log &Log)
{
   const float pixels[] = { -1, 0.5f, 2, INVALID_FILTER_SAMPLE, std::numeric_limits<float>::infinity() };
   const TClipRectangle<int> valid{ 0, 0, 5, 1 };
   filter_map_view mask;
   mask.Source = { .Data = (const uint8_t *)pixels, .Width = 5, .Height = 1, .Stride = sizeof(pixels),
      .OriginX = 9, .OriginY = -2, .Valid = valid, .Format = filter_surface_format::SCALAR_F32 };
   CHECK(cb::aligned_mask(mask, 9, -2, valid), "Accept aligned scalar mask");
   for (int x = 0; x < 5; x++) {
      const float reference = std::clamp(mask.sample(9.5 + x, -1.5)[0], 0.0f, 1.0f);
      CHECK(cb::mask_value(pixels[x]) IS reference, "Mask fallback or clamping at %d", x);
   }
   CHECK(not cb::aligned_mask(mask, 8, -2, valid), "Shifted mask needs scene coordinates");
   CHECK(not cb::aligned_mask(mask, 9, -2, { 1, 0, 5, 1 }), "Different valid rectangles");
   mask.Contract.Interpolation = filter_interpolation::BILINEAR;
   CHECK(not cb::aligned_mask(mask, 9, -2, valid), "Bilinear mask must use the general sampler");
   return true;
}

bool test_transfer(kt::Log &Log)
{
   for (unsigned i=0; i < 256; ++i) {
      const auto byte = uint8_t(i);
      const double srgb = double(i) / 255.0;
      const double linear = (i <= 10) ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
      CHECK(cb::decode<false>(byte) IS float(srgb), "sRGB decode at %u", i);
      CHECK(cb::decode<true>(byte) IS float(linear), "Linear RGB decode at %u", i);
      CHECK(cb::encode<false>(cb::decode<false>(byte)) IS byte, "sRGB round trip at %u", i);
      CHECK(cb::encode<true>(cb::decode<true>(byte)) IS byte, "Linear RGB round trip at %u", i);
   }

   for (unsigned i=0; i < 65536; ++i) {
      const float value = float(i) / 65535.0f;
      CHECK(cb::encode<true>(value) IS glLinearRGB.invert16(uint16_t(i)), "Linear RGB encode at %u", i);
   }
   for (int i = 0; i < 255; i++) {
      const float half = (float(i) + 0.5f) / 255.0f;
      for (float v : { std::nextafter(half, 0.0f), half, std::nextafter(half, 1.0f) }) {
         CHECK(cb::encode<false>(v) IS std::lround(v * 255.0f), "Half step %d", i);
      }
   }
   CHECK(cb::encode<false>(0.5f) IS 128, "sRGB rounds half up");
   CHECK((cb::encode<true>(-1.0f) IS 0) and (cb::encode<true>(2.0f) IS 255), "Linear RGB encode clamps");
   CHECK((cb::encode<false>(-1.0f) IS 0) and (cb::encode<false>(2.0f) IS 255), "sRGB encode clamps");
   return true;
}

template<cb::OP Op>
bool test_simd(kt::Log &Log)
{
#ifdef KOTUKU_SSE42
   if (not filter_simd_lerp_available()) return true;
   uint32_t state = 12345;
   auto next = [&]() { return uint8_t((state = state * 1664525u + 1013904223u) >> 24); };
   for (int i = 0; i < 4096; i++) {
      uint8_t src[16], mix[16], output[16];
      for (int j = 0; j < 16; j++) {
         src[j] = next();
         mix[j] = next();
         if ((i % 4 IS 0) and (j % 4 IS 3)) src[j] = mix[j] = 255;
         if ((i % 4 IS 1) and (j % 4 IS 3)) src[j] = 0;
      }
      const float mask[] = { INVALID_FILTER_SAMPLE, 0.5f, next() / 255.0f, 1.25f };
      const float amount = (i & 4) ? 1.0f : 0.37f;
      const bool masked = i & 8;
      cb::composite_row<Op>(output, src, mix, masked ? mask : nullptr, amount, 4);
      auto read = [](const uint8_t *P) {
         return rgba{ P[0] / 255.0f, P[1] / 255.0f, P[2] / 255.0f, P[3] / 255.0f };
      };
      for (int j = 0; j < 4; j++) {
         const auto backdrop = read(mix + j * 4);
         auto result = cb::evaluate<Op>(read(src + j * 4), backdrop);
         const float strength = masked ? amount * (j ? std::min(mask[j], 1.0f) : 0.0f) : amount;
         result = cb::apply_amount(backdrop, result, strength);
         const auto a = cb::encode<false>(result.a);
         const uint8_t expected[] = { cb::encode<false>(result.r), cb::encode<false>(result.g),
            cb::encode<false>(result.b), a };
         for (int c = 0; c < 4; c++) {
            CHECK(output[j * 4 + c] IS (a ? expected[c] : 0), "Operator %d group %d lane %d channel %d",
               int(Op), i, j, c);
         }
      }
   }
#endif
   return true;
}

template<cb::OP Op>
bool check_separable(kt::Log &Log, const rgba &Expected)
{
   constexpr rgba source { 0.75f, 0.25f, 0.5f, 1.0f }, backdrop { 0.25f, 0.75f, 0.5f, 1.0f };
   CHECK(near_pixel(cb::evaluate<Op>(source, backdrop), Expected), "Opaque separable operator %d", int(Op));

   constexpr rgba src { 0.75f, 0.25f, 0.5f, 0.25f }, mix { 0.25f, 0.75f, 0.5f, 0.5f };
   const rgba expected { 0.30f + 0.2f * Expected.r, 0.50f + 0.2f * Expected.g, 0.4f + 0.2f * Expected.b, 0.625f };
   CHECK(near_pixel(cb::evaluate<Op>(src, mix), expected), "Translucent separable operator %d", int(Op));

   constexpr rgba hidden { 1.0f, 1.0f, 0.0f, 0.0f };
   CHECK(near_pixel(cb::evaluate<Op>(src, hidden), src), "Transparent backdrop for operator %d", int(Op));
   CHECK(near_pixel(cb::evaluate<Op>(hidden, mix), mix), "Transparent source for operator %d", int(Op));
   CHECK(near_pixel(cb::evaluate<Op>(hidden, hidden), {}), "Transparent pair for operator %d", int(Op));

   constexpr rgba primaries[] = { { 0, 0, 0, 1 }, { 1, 1, 1, 1 }, { 1, 0, 0, 1 }, { 0, 1, 1, 1 } };
   for (const auto &s : primaries) {
      for (const auto &b : primaries) {
         CHECK(in_gamut(cb::evaluate<Op>(s, b)), "Black, white and saturated inputs for operator %d", int(Op));
      }
   }
   return true;
}

bool test_separable(kt::Log &Log)
{
   return check_separable<MULTIPLY>(Log, { 0.1875f, 0.1875f, 0.25f, 1 }) and
      check_separable<SCREEN>(Log, { 0.8125f, 0.8125f, 0.75f, 1 }) and
      check_separable<DARKEN>(Log, { 0.25f, 0.25f, 0.5f, 1 }) and
      check_separable<LIGHTEN>(Log, { 0.75f, 0.75f, 0.5f, 1 }) and
      check_separable<OVERLAY>(Log, { 0.375f, 0.625f, 0.5f, 1 }) and
      check_separable<HARD_LIGHT>(Log, { 0.625f, 0.375f, 0.5f, 1 }) and
      check_separable<SOFT_LIGHT>(Log, { 0.375f, 0.65625f, 0.5f, 1 }) and
      check_separable<DODGE>(Log, { 1, 1, 1, 1 }) and
      check_separable<BURN>(Log, { 0, 0, 0, 1 }) and
      check_separable<DIFFERENCE>(Log, { 0.5f, 0.5f, 0, 1 }) and
      check_separable<EXCLUSION>(Log, { 0.625f, 0.625f, 0.5f, 1 }) and
      check_separable<LINEAR_BURN>(Log, { 0, 0, 0, 1 }) and
      check_separable<LINEAR_DODGE>(Log, { 1, 1, 1, 1 }) and
      check_separable<VIVID_LIGHT>(Log, { 0.5f, 0.5f, 0.5f, 1 }) and
      check_separable<LINEAR_LIGHT>(Log, { 0.75f, 0.25f, 0.5f, 1 }) and
      check_separable<PIN_LIGHT>(Log, { 0.5f, 0.5f, 0.5f, 1 }) and
      check_separable<HARD_MIX>(Log, { 1, 1, 1, 1 }) and
      check_separable<DIVIDE>(Log, { 1.0f / 3, 1, 1, 1 });
}

bool test_separable_identities(kt::Log &Log)
{
   using cb::blend_channel;
   constexpr float b = 0.1875f, s = 0.625f;

   CHECK(near(blend_channel<OVERLAY>(b, 0.5f), b), "Overlay neutral");
   CHECK(near(blend_channel<HARD_LIGHT>(b, 0.5f), b), "Hard light neutral");
   CHECK(near(blend_channel<SOFT_LIGHT>(b, 0.5f), b), "Soft light neutral");
   CHECK(near(blend_channel<VIVID_LIGHT>(b, 0.5f), b), "Vivid light neutral");
   CHECK(near(blend_channel<LINEAR_LIGHT>(b, 0.5f), b), "Linear light neutral");
   CHECK(near(blend_channel<PIN_LIGHT>(b, 0.5f), b), "Pin light neutral");
   CHECK(near(blend_channel<MULTIPLY>(b, 1.0f), b), "Multiply neutral");
   CHECK(near(blend_channel<BURN>(b, 1.0f), b), "Burn neutral");
   CHECK(near(blend_channel<LINEAR_BURN>(b, 1.0f), b), "Linear burn neutral");
   CHECK(near(blend_channel<DIVIDE>(b, 1.0f), b), "Divide neutral");
   CHECK(near(blend_channel<SCREEN>(b, 0.0f), b), "Screen neutral");
   CHECK(near(blend_channel<DODGE>(b, 0.0f), b), "Dodge neutral");
   CHECK(near(blend_channel<LINEAR_DODGE>(b, 0.0f), b), "Linear dodge neutral");

   const auto commutes = [&]<cb::OP Op>() { return near(blend_channel<Op>(b, s), blend_channel<Op>(s, b)); };
   CHECK(commutes.operator()<MULTIPLY>(), "Multiply commutes");
   CHECK(commutes.operator()<SCREEN>(), "Screen commutes");
   CHECK(commutes.operator()<DARKEN>(), "Darken commutes");
   CHECK(commutes.operator()<LIGHTEN>(), "Lighten commutes");
   CHECK(commutes.operator()<DIFFERENCE>(), "Difference commutes");
   CHECK(commutes.operator()<EXCLUSION>(), "Exclusion commutes");
   CHECK(commutes.operator()<LINEAR_BURN>(), "Linear burn commutes");
   CHECK(commutes.operator()<LINEAR_DODGE>(), "Linear dodge commutes");
   CHECK(commutes.operator()<HARD_MIX>(), "Hard mix commutes");
   CHECK(near(blend_channel<OVERLAY>(b, s), blend_channel<HARD_LIGHT>(s, b)), "Overlay and hard light duality");

   CHECK(blend_channel<DODGE>(0.0f, 1.0f) IS 0.0f, "Dodge black backdrop takes precedence over white source");
   CHECK(blend_channel<BURN>(1.0f, 0.0f) IS 1.0f, "Burn white backdrop takes precedence over black source");
   CHECK(near(blend_channel<DODGE>(0.25f, 0.5f), 0.5), "Dodge unsaturated");
   CHECK(near(blend_channel<BURN>(0.75f, 0.5f), 0.5), "Burn unsaturated");
   CHECK(blend_channel<DIVIDE>(0.0f, 0.0f) IS 0.0f, "Divide gives black for two black channels");
   CHECK(blend_channel<DIVIDE>(b, 0.0f) IS 1.0f, "Divide by black gives white for nonzero backdrop");
   CHECK(near(blend_channel<SOFT_LIGHT>(0.0625f, 1.0f), 0.20703125), "Soft light cubic branch");
   CHECK(near(blend_channel<SOFT_LIGHT>(0.5625f, 1.0f), 0.75), "Soft light square root branch");
   return true;
}

template<cb::OP Op>
bool check_non_separable(kt::Log &Log, const rgba &Expected)
{
   constexpr rgba blue { 0, 0, 1, 1 }, green { 0, 1, 0, 1 };
   CHECK(near_pixel(cb::evaluate<Op>(blue, green), Expected), "Opaque non-separable operator %d", int(Op));

   const rgba expected { Expected.r * 0.2f, 0.6f + Expected.g * 0.2f, 0.2f + Expected.b * 0.2f, 0.625f };
   CHECK(near_pixel(cb::evaluate<Op>({ 0, 0, 1, 0.25f }, { 0, 1, 0, 0.5f }), expected),
      "Translucent non-separable operator %d", int(Op));
   CHECK(near_pixel(cb::evaluate<Op>({ 1, 0, 0, 0 }, green), green), "Transparent source for operator %d", int(Op));
   CHECK(near_pixel(cb::evaluate<Op>(blue, { 1, 1, 0, 0 }), blue), "Transparent backdrop for operator %d", int(Op));
   CHECK(near_pixel(cb::evaluate<Op>({}, {}), {}), "Transparent pair for operator %d", int(Op));
   return true;
}

bool test_non_separable(kt::Log &Log)
{
   constexpr float raised_blue = 0.48f / 0.89f;
   return check_non_separable<HUE>(Log, { raised_blue, raised_blue, 1, 1 }) and
      check_non_separable<SATURATION>(Log, { 0, 1, 0, 1 }) and
      check_non_separable<COLOUR>(Log, { raised_blue, raised_blue, 1, 1 }) and
      check_non_separable<LUMINOSITY>(Log, { 0, 0.11f / 0.59f, 0, 1 }) and
      check_non_separable<DARKER_COLOUR>(Log, { 0, 0, 1, 1 }) and
      check_non_separable<LIGHTER_COLOUR>(Log, { 0, 1, 0, 1 });
}

bool test_luma_chroma(kt::Log &Log)
{
   CHECK(near(cb::lum(1, 0, 0), 0.30), "Red luma coefficient");
   CHECK(near(cb::lum(0, 1, 0), 0.59), "Green luma coefficient");
   CHECK(near(cb::lum(0, 0, 1), 0.11), "Blue luma coefficient");
   float r = 0.8f, g = 0.6f, b = 0.3f;
   cb::set_sat(r, g, b, 0.75f);
   CHECK(near(r, 0.75) and near(g, 0.45) and near(b, 0), "SetSat preserves order and relative channel distances");
   r = g = b = 0.5f;
   cb::set_sat(r, g, b, 1.0f);
   CHECK((r IS 0) and (g IS 0) and (b IS 0), "SetSat handles achromatic inputs");
   r = -0.4f;
   g = 1.4f;
   b = 0.5f;
   const float luma = cb::lum(r, g, b);
   cb::clip_colour(r, g, b);
   CHECK(in_gamut({ r, g, b, 1.0f }) and near(cb::lum(r, g, b), luma), "ClipColour handles both gamut limits");

   constexpr rgba colours[] = {
      { 0, 0, 0, 1 }, { 0.5f, 0.5f, 0.5f, 1 }, { 1, 1, 1, 1 },
      { 1, 0, 0, 1 }, { 0, 1, 0, 1 }, { 0, 0, 1, 1 }, { 0.2f, 0.4f, 0.3f, 1 }
   };
   for (const auto &src : colours) {
      for (const auto &mix : colours) {
         const float ls = cb::lum(src.r, src.g, src.b), lb = cb::lum(mix.r, mix.g, mix.b);
         const rgba results[] = { cb::evaluate<HUE>(src, mix), cb::evaluate<SATURATION>(src, mix),
            cb::evaluate<COLOUR>(src, mix), cb::evaluate<LUMINOSITY>(src, mix) };
         for (unsigned i=0; i < std::size(results); ++i) {
            const auto &result = results[i];
            CHECK(in_gamut(result), "Non-separable mode %u produces finite, in-gamut pixels", i);
            CHECK(near(cb::lum(result.r, result.g, result.b), (i IS 3) ? ls : lb),
               "Non-separable mode %u preserves the expected luma", i);
         }
      }
   }

   constexpr rgba equal_luma { 0.30f, 0.30f, 0.30f, 1 }, red { 1, 0, 0, 1 };
   CHECK(near_pixel(cb::evaluate<DARKER_COLOUR>(red, equal_luma), equal_luma), "Darker colour ties retain the mix");
   CHECK(near_pixel(cb::evaluate<LIGHTER_COLOUR>(red, equal_luma), equal_luma), "Lighter colour ties retain the mix");
   return true;
}

template<cb::OP Op>
bool check_porter_duff(kt::Log &Log, const rgba &Expected, const rgba &Opaque,
   const rgba &HiddenSrc, const rgba &HiddenMix)
{
   constexpr rgba src { 1, 0, 0, 0.25f }, mix { 0, 0, 1, 0.5f };
   CHECK(near_pixel(cb::evaluate<Op>(src, mix), Expected), "Translucent Porter-Duff operator %d", int(Op));
   CHECK(near_pixel(cb::evaluate<Op>({ 1, 0, 0, 1 }, { 0, 0, 1, 1 }), Opaque),
      "Opaque Porter-Duff operator %d", int(Op));
   CHECK(near_pixel(cb::evaluate<Op>({ 1, 1, 1, 0 }, mix), HiddenSrc), "Transparent source for operator %d", int(Op));
   CHECK(near_pixel(cb::evaluate<Op>(src, { 1, 1, 1, 0 }), HiddenMix), "Transparent mix for operator %d", int(Op));
   CHECK(near_pixel(cb::evaluate<Op>({ 1, 1, 1, 0 }, { 1, 1, 1, 0 }), {}), "Transparent pair for operator %d", int(Op));
   return true;
}

bool test_porter_duff(kt::Log &Log)
{
   constexpr rgba src { 1, 0, 0, 0.25f }, mix { 0, 0, 1, 0.5f }, red { 1, 0, 0, 1 }, blue { 0, 0, 1, 1 };
   CHECK(near_pixel(cb::evaluate<DEST_OVER>(src, mix), cb::evaluate<OVER>(mix, src)), "Over and dest-over duality");
   CHECK(near_pixel(cb::evaluate<DEST_IN>(src, mix), cb::evaluate<IN>(mix, src)), "In and dest-in duality");
   CHECK(near_pixel(cb::evaluate<DEST_OUT>(src, mix), cb::evaluate<OUT>(mix, src)), "Out and dest-out duality");
   CHECK(near_pixel(cb::evaluate<DEST_ATOP>(src, mix), cb::evaluate<ATOP>(mix, src)), "Atop and dest-atop duality");
   CHECK(near_pixel(cb::evaluate<XOR>(src, mix), cb::evaluate<XOR>(mix, src)), "Xor commutes");
   CHECK(near_pixel(cb::evaluate<PLUS>(src, mix), cb::evaluate<PLUS>(mix, src)), "Plus commutes");

   return check_porter_duff<CLEAR>(Log, {}, {}, {}, {}) and
      check_porter_duff<COPY>(Log, src, red, {}, src) and
      check_porter_duff<DEST>(Log, mix, blue, mix, {}) and
      check_porter_duff<OVER>(Log, { 0.4f, 0, 0.6f, 0.625f }, red, mix, src) and
      check_porter_duff<DEST_OVER>(Log, { 0.2f, 0, 0.8f, 0.625f }, blue, mix, src) and
      check_porter_duff<IN>(Log, { 1, 0, 0, 0.125f }, red, {}, {}) and
      check_porter_duff<DEST_IN>(Log, { 0, 0, 1, 0.125f }, blue, {}, {}) and
      check_porter_duff<OUT>(Log, { 1, 0, 0, 0.125f }, {}, {}, src) and
      check_porter_duff<DEST_OUT>(Log, { 0, 0, 1, 0.375f }, {}, mix, {}) and
      check_porter_duff<ATOP>(Log, { 0.25f, 0, 0.75f, 0.5f }, red, mix, {}) and
      check_porter_duff<DEST_ATOP>(Log, { 0.5f, 0, 0.5f, 0.25f }, blue, {}, src) and
      check_porter_duff<XOR>(Log, { 0.25f, 0, 0.75f, 0.5f }, {}, mix, src);
}

bool test_custom(kt::Log &Log)
{
   constexpr rgba src { 1, 0, 0, 0.25f }, mix { 0, 0, 1, 0.5f };
   CHECK(near_pixel(cb::evaluate<PLUS>(src, mix), { 1.0f / 3, 0, 2.0f / 3, 0.75f }), "Plus adds premultiplied colour");
   CHECK(near_pixel(cb::evaluate<LINEAR_DODGE>(src, mix), { 0.4f, 0, 0.8f, 0.625f }),
      "Linear dodge uses source-over alpha");
   CHECK(near_pixel(cb::evaluate<PLUS>({ 1, 0.5f, 0, 1 }, { 1, 0.25f, 1, 1 }), { 1, 0.75f, 1, 1 }),
      "Plus clamps the additive premultiplied result");
   CHECK(near_pixel(cb::evaluate<MINUS>(src, mix), { 0, 0, 0.8f, 0.625f }), "Minus subtracts premultiplied colour");
   CHECK(near_pixel(cb::evaluate<INVERT>(src, mix), { 0.2f, 0.2f, 0.6f, 0.625f }), "Invert reads the mix");
   CHECK(near_pixel(cb::evaluate<INVERT_RGB>(src, mix), { 0.2f, 0, 0.6f, 0.625f }), "InvertRGB reads the mix");
   CHECK(near_pixel(cb::evaluate<CONTRAST>(src, mix), { 0.375f, 0.625f, 0.375f, 0.5f }),
      "Contrast scales by source strength and uses mix alpha");
   CHECK(near_pixel(cb::evaluate<CONTRAST>({ 1, 1, 1, 1 }, mix), mix), "Opaque white is neutral contrast");
   CHECK(near_pixel(cb::evaluate<CONTRAST>(src, {}), {}), "Contrast clears a transparent mix");
   CHECK(near_pixel(cb::evaluate<INVERT>(src, {}), { 0, 0, 0, 0.25f }), "Source-only invert is black");
   CHECK(near_pixel(cb::evaluate<INVERT_RGB>({}, mix), mix), "Transparent source leaves invert mix colour intact");

   constexpr cb::arithmetic_coefficients k { 1, 0.5, 0.25, 0.125 };
   CHECK(near_pixel(cb::evaluate<ARITHMETIC>(src, { 1, 0, 1, 0.5f }, k), { 1, 0.25f, 0.5f, 0.5f }),
      "Arithmetic uses all four coefficients on premultiplied channels");
   CHECK(near_pixel(cb::evaluate<ARITHMETIC>({}, {}, k), { 1, 1, 1, 0.125f }), "Arithmetic constant term");
   CHECK(near_pixel(cb::evaluate<ARITHMETIC>(src, mix, { .k2 = 20 }), { 1, 0, 0, 1 }), "Arithmetic clamps high");
   CHECK(near_pixel(cb::evaluate<ARITHMETIC>(src, mix, { .k2 = -20 }), {}), "Arithmetic clamps low");
   return true;
}

bool test_alpha_and_amount(kt::Log &Log)
{
   using enum cb::CAM;
   constexpr rgba src { 1, 0, 0, 0.25f }, mix { 0, 0, 1, 0.5f };
   CHECK((near_pixel(cb::evaluate<SCREEN, STANDARD>(src, mix), { 0.4f, 0, 0.8f, 0.625f })), "Standard alpha");
   CHECK((near_pixel(cb::evaluate<SCREEN, PRESERVE_MIX>(src, mix), { 0.25f, 0, 1, 0.5f })), "Preserve mix alpha");
   CHECK((near_pixel(cb::evaluate<SCREEN, PRESERVE_INPUT>(src, mix), { 1, 0, 0.5f, 0.25f })), "Preserve input alpha");
   CHECK((near_pixel(cb::evaluate<SCREEN, OPAQUE>(src, mix), { 1, 0, 1, 1 })), "Opaque alpha");
   CHECK((near_pixel(cb::evaluate<SCREEN, PRESERVE_MIX>(src, {}), {})), "Preserve mix clips to an empty silhouette");
   CHECK((near_pixel(cb::evaluate<SCREEN, PRESERVE_INPUT>({}, mix), {})),
      "Preserve input clips to an empty silhouette");
   CHECK((near_pixel(cb::evaluate<SCREEN, OPAQUE>({ 1, 0, 0, 0 }, { 0, 0, 1, 0 }), { 1, 0, 1, 1 })),
      "Opaque mode evaluates straight RGB even on transparent inputs");
   CHECK((near_pixel(cb::evaluate<DARKER_COLOUR, PRESERVE_MIX>(src, mix), mix)),
      "Non-separable modes support alpha policies");
   CHECK((near_pixel(cb::evaluate<INVERT, PRESERVE_MIX>(src, mix), { 0.25f, 0.25f, 0.75f, 0.5f })),
      "Custom modes support alpha policies");

   const auto copied = cb::evaluate<COPY>(src, mix);
   CHECK(near_pixel(cb::apply_amount(mix, copied, 0.0f), mix), "Zero amount copies the backdrop");
   CHECK(near_pixel(cb::apply_amount(mix, copied, 1.0f), src), "Full amount copies the source");
   CHECK(near_pixel(cb::apply_amount(mix, copied, 0.5f), { 1.0f / 3, 0, 2.0f / 3, 0.375f }), "COPY cross-fade");
   CHECK(near_pixel(cb::apply_amount(mix, { 1, 1, 1, 0 }, 0.5f), { 0, 0, 1, 0.25f }), "Fade to transparency");
   CHECK(near_pixel(cb::apply_amount({ 1, 1, 1, 0 }, {}, 0.5f), {}), "Clear hidden RGB when fading empty inputs");
   return true;
}

bool test_translucent_linear(kt::Log &Log)
{
   const rgba src { cb::decode<true>(188), 0, 0, 0.25f }, mix { cb::decode<true>(137), 0, 0, 0.5f };
   const auto result = cb::evaluate<MULTIPLY>(src, mix);
   CHECK(near_pixel(result, { 0.2758325f, 0, 0, 0.625f }), "Multiply returns straight linear RGB");
   CHECK(cb::encode<true>(result.r) IS 143, "Encode straight linear colour after compositing");
   CHECK(cb::encode<false>(result.a) IS 159, "Alpha uses linear byte scaling");
   return true;
}

bool test_height(kt::Log &Log)
{
   const auto at = []<cb::OP Op>() { return cb::evaluate_height<Op>(0.75, 0.25); };
   CHECK(near(at.operator()<CLEAR>(), 0), "Height clear");
   CHECK(near(at.operator()<COPY>(), 0.75), "Height copy");
   CHECK(near(at.operator()<DEST>(), 0.25), "Height dest");
   CHECK(near(at.operator()<OVER>(), 0.8125), "Height over");
   CHECK(near(at.operator()<DEST_OVER>(), 0.8125), "Height dest-over");
   CHECK(near(at.operator()<IN>(), 0.1875), "Height in");
   CHECK(near(at.operator()<DEST_IN>(), 0.1875), "Height dest-in");
   CHECK(near(at.operator()<OUT>(), 0.5625), "Height out");
   CHECK(near(at.operator()<DEST_OUT>(), 0.0625), "Height dest-out");
   CHECK(near(at.operator()<ATOP>(), 0.25), "Height atop");
   CHECK(near(at.operator()<DEST_ATOP>(), 0.75), "Height dest-atop");
   CHECK(near(at.operator()<XOR>(), 0.625), "Height xor");
   CHECK(near(at.operator()<MULTIPLY>(), 0.1875), "Height multiply");
   CHECK(near(at.operator()<SCREEN>(), 0.8125), "Height screen");
   CHECK(near(at.operator()<DARKEN>(), 0.25), "Height darken");
   CHECK(near(at.operator()<LIGHTEN>(), 0.75), "Height lighten");
   CHECK(near(at.operator()<OVERLAY>(), 0.375), "Height overlay");
   CHECK(near(at.operator()<HARD_LIGHT>(), 0.625), "Height hard light");
   CHECK(near(at.operator()<SOFT_LIGHT>(), 0.375), "Height soft light");
   CHECK(near(cb::evaluate_height<DODGE>(0.5, 0.25), 0.5), "Height dodge");
   CHECK(near(cb::evaluate_height<BURN>(0.5, 0.75), 0.5), "Height burn");
   CHECK(near(at.operator()<VIVID_LIGHT>(), 0.5), "Height vivid light");
   CHECK(near(at.operator()<DIFFERENCE>(), 0.5), "Height difference");
   CHECK(near(at.operator()<EXCLUSION>(), 0.625), "Height exclusion");
   CHECK(near(cb::evaluate_height<LINEAR_BURN>(-2, 0.5), -2.5), "Height linear burn remains signed");
   CHECK(near(cb::evaluate_height<LINEAR_DODGE>(2, 0.5), 2.5), "Height linear dodge can exceed one");
   CHECK(near(cb::evaluate_height<LINEAR_LIGHT>(2, 0.5), 3.5), "Height linear light can exceed one");
   CHECK(near(cb::evaluate_height<PIN_LIGHT>(2, 0.5), 3), "Height pin light can exceed one");
   CHECK(near(cb::evaluate_height<HARD_MIX>(2, -1.1), 0), "Height hard mix thresholds the signed sum");
   CHECK(near(cb::evaluate_height<DIVIDE>(0.5, 2), 4), "Height divide can exceed one");
   CHECK(near(cb::evaluate_height<DIVIDE>(0, 2), 1), "Height divide has a finite result at zero");
   CHECK(near(cb::evaluate_height<PLUS>(2, 0.5), 2.5), "Height plus can exceed one");
   CHECK(near(cb::evaluate_height<MINUS>(2, 0.5), -1.5), "Height minus remains signed");
   CHECK(near(cb::evaluate_height<ARITHMETIC>(-1, 2, { 1, 2, 3, 4 }), 6), "Height arithmetic is unbounded");
   CHECK(near(cb::evaluate_height<SOFT_LIGHT>(2, -1), 0), "Height soft light clamps the transfer domain");
   CHECK(near(cb::evaluate_height<DODGE>(2, -1), 0), "Height dodge clamps the transfer domain");
   CHECK(near(cb::evaluate_height<BURN>(-1, 2), 1), "Height burn clamps the transfer domain");
   CHECK(near(cb::evaluate_height<VIVID_LIGHT>(2, -1), 0), "Height vivid light clamps the transfer domain");
   return true;
}

static_assert(not cb::height_supported<HUE> and not cb::height_supported<SATURATION> and
   not cb::height_supported<COLOUR> and not cb::height_supported<LUMINOSITY> and
   not cb::height_supported<DARKER_COLOUR> and not cb::height_supported<LIGHTER_COLOUR> and
   not cb::height_supported<INVERT> and not cb::height_supported<INVERT_RGB> and not cb::height_supported<CONTRAST>);

#undef CHECK

} // namespace

void filter_composite_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterCompositeTests");
   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "simd_screen", test_simd<SCREEN> },
      { "simd_multiply", test_simd<MULTIPLY> },
      { "simd_lighten", test_simd<LIGHTEN> },
      { "simd_darken", test_simd<DARKEN> },
      { "simd_over", test_simd<OVER> },
      { "simd_copy", test_simd<COPY> },
      { "simd_plus", test_simd<PLUS> },
      { "mask_alignment", test_mask_alignment },
      { "transfer", test_transfer },
      { "separable", test_separable },
      { "separable_identities", test_separable_identities },
      { "non_separable", test_non_separable },
      { "luma_chroma", test_luma_chroma },
      { "porter_duff", test_porter_duff },
      { "custom", test_custom },
      { "alpha_and_amount", test_alpha_and_amount },
      { "translucent_linear", test_translucent_linear },
      { "height", test_height }
   };

   for (const auto &[name, test] : tests) {
      ++Total;
      if (test(log)) ++Passed;
      else log.error("Test '%s' failed.", name);
   }
}
