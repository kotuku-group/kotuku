#include "../filter_feedback.h"
#include "unit_filter_check.h"

namespace {

using namespace filter_feedback;
using format = filter_surface_format;
using rgba = std::array<uint8_t, 4>;
using pair = std::array<float, 2>;

filter_feedback_state make_state(format Format, int Width, int Height, int Padding = 0)
{
   const int stride = int(size_t(Width) * filter_pixel_bytes(Format)) + Padding;
   const size_t bytes = size_t(stride) * Height;
   return { .Data = std::unique_ptr<uint8_t[]>(new uint8_t[bytes]{}), .Bytes = bytes,
      .Width = Width, .Height = Height, .Stride = stride, .Format = Format };
}

template<class Pixel, size_t Count>
target_view target(std::array<Pixel, Count> &Pixels, int Width, int Height, int Padding = 0)
{
   return { { (uint8_t *)Pixels.data(), sizeof(Pixels) }, Width, Height, int(Width * sizeof(Pixel)) + Padding };
}

//********************************************************************************************************************

bool test_geometry(kt::Log &Log)
{
   auto state = make_state(format::SCALAR_F32, 2, 3);
   state.OriginX = -10;
   state.FilterOriginY = 5;
   state.Scale = 0.5;
   CHECK(feedback_geometry_matches(state, 2, 3, state.Format, 0.5, { 1, -5e-7, 5e-7, 1 }),
      "Geometry ignores translation and allows small linear transform differences");
   CHECK((not feedback_geometry_matches(state, 3, 3, state.Format, 0.5, state.Linear)), "Changed width");
   CHECK((not feedback_geometry_matches(state, 2, 4, state.Format, 0.5, state.Linear)), "Changed height");
   CHECK((not feedback_geometry_matches(state, 2, 3, format::VECTOR_F32, 0.5, state.Linear)), "Changed format");
   CHECK((not feedback_geometry_matches(state, 2, 3, state.Format, 1.0, state.Linear)), "Changed density");
   CHECK((not feedback_linear_matches(state.Linear, { 1, 0, 0.01, 1 })), "Changed shear");
   const auto nan = std::numeric_limits<double>::quiet_NaN();
   CHECK((not feedback_linear_matches(state.Linear, { 1, 0, 0, nan })), "Non-finite transform");
   return true;
}

bool test_exact_copy(kt::Log &Log)
{
   for (auto surface_format : { format::RGBA8, format::SCALAR_F32, format::VECTOR_F32 }) {
      auto state = make_state(surface_format, 2, 2, 4);
      const auto row_bytes = 2 * filter_pixel_bytes(surface_format);
      const std::array<uint32_t, 4> bits{ 0x7fc00123,
         (surface_format IS format::RGBA8) ? 0x00190807u : 0x80000000u, 0xff800000, 0x00000000 };
      for (int y = 0; y < state.Height; ++y) {
         std::memcpy(state.Data.get() + y * state.Stride, bits.data(), row_bytes);
      }
      alignas(float) std::array<uint8_t, 48> output;
      output.fill(0xff);
      const int stride = int(row_bytes) + 8;
      CHECK(copy_overlap(state, { output, 2, 2, stride }), "Copy %d without decay", int(surface_format));
      for (int y = 0; y < state.Height; ++y) {
         auto row = output.data() + y * stride;
         CHECK(std::memcmp(row, state.Data.get() + y * state.Stride, row_bytes) IS 0,
            "Format %d changed sample bits, including non-finite and transparent samples", int(surface_format));
         CHECK(std::all_of(row + row_bytes, row + stride, [](uint8_t Byte) { return Byte IS 0xff; }),
            "Row padding was overwritten");
      }
   }
   return true;
}

bool test_colour_decay(kt::Log &Log)
{
   const std::array<rgba, 3> pixels{ rgba{ 17, 192, 220, 201 }, rgba{ 10, 20, 30, 1 }, rgba{ 250, 4, 2, 0 } };
   auto state = make_state(format::RGBA8, 3, 1);
   std::memcpy(state.Data.get(), pixels.data(), sizeof(pixels));
   std::array<rgba, 3> output{};
   CHECK(copy_overlap(state, target(output, 3, 1), 0, 0, { .Decay = 0.5 }), "Fade straight alpha");
   CHECK(output[0] IS (rgba{ 17, 192, 220, 101 }), "Straight RGB is preserved and alpha rounds up");
   CHECK(output[1] IS rgba{}, "The smallest non-zero alpha must decay to zero");
   CHECK(output[2] IS rgba{}, "Clear fully transparent RGB");
   CHECK(copy_overlap(state, target(output, 3, 1), 0, 0, { .Decay = 0.25 }), "Fade low alpha to zero");
   CHECK((output[1] IS rgba{}) and (output[2] IS rgba{}), "Clear pixels that round down to zero alpha");
   CHECK(copy_overlap(state, target(output, 3, 1), 0, 0, { .Decay = 0.0 }), "Zero decay");
   CHECK(output IS (std::array<rgba, 3>{}), "Zero decay clears every channel");

   const rgba normal{ 255, 128, 128, 255 }; // Alpha, blue, green, red
   std::memcpy(state.Data.get(), normal.data(), sizeof(normal));
   state.NormalMap = true;
   CHECK(copy_overlap(state, target(output, 3, 1), 0, 0, { .Decay = 0.5, .AlphaByte = 0, .BlueByte = 1 }),
      "Decay a normal map with swizzled channels");
   CHECK(output[0] IS (rgba{ 128, 192, 128, 192 }), "Blend the encoded normal toward (0, 0, 1)");
   return true;
}

bool test_premultiplied_decay(kt::Log &Log)
{
   auto state = make_state(format::RGBA8, 1, 1);
   state.Alpha = filter_alpha::PREMULTIPLIED;
   const rgba seed{ 255, 128, 0, 255 };
   std::memcpy(state.Data.get(), seed.data(), sizeof(seed));
   std::array<rgba, 1> output{};
   const auto view = target(output, 1, 1);

   for (int alpha = 254; alpha >= 0; --alpha) {
      CHECK(copy_overlap(state, view, 0, 0, { .Decay = 0.9999 }), "Fade premultiplied colour");
      const rgba expected{ uint8_t(alpha), uint8_t((alpha + 1) / 2), 0, uint8_t(alpha) };
      CHECK(output[0] IS expected, "Premultiplied red and green must track alpha at %d", alpha);
      std::memcpy(state.Data.get(), output.data(), sizeof(seed));
   }
   return true;
}

bool test_decay_lookup_rounding(kt::Log &Log)
{
   auto state = make_state(format::RGBA8, 256, 1);
   std::array<rgba, 256> pixels, output;
   for (size_t i = 0; i < pixels.size(); ++i) {
      pixels[i] = { uint8_t(i), uint8_t(255 - i), uint8_t(i ^ 0x55), uint8_t(i ^ 0xaa) };
   }
   std::memcpy(state.Data.get(), pixels.data(), sizeof(pixels));
   const auto view = target(output, 256, 1);

   for (const double decay : { 0.001, 0.25, std::nextafter(0.5, 0.0), 0.5, 0.9, std::nextafter(1.0, 0.0) }) {
      for (const auto alpha_mode : { filter_alpha::STRAIGHT, filter_alpha::PREMULTIPLIED }) {
         state.Alpha = alpha_mode;
         for (const bool normal_map : { false, true }) {
            state.NormalMap = normal_map;
            for (int alpha_byte = 0; alpha_byte < 4; ++alpha_byte) {
               const int blue_byte = (alpha_byte + 1) % 4;
               const options opts{ decay, alpha_byte, blue_byte };
               for (const auto resize : { false, true }) {
                  CHECK((resize ? resample(state, view, opts) : copy_overlap(state, view, 0, 0, opts)),
                     "Apply RGBA8 decay");
                  for (size_t i = 0; i < pixels.size(); ++i) {
                     const auto &pixel = pixels[i];
                     const auto source_alpha = pixel[alpha_byte];
                     auto alpha = uint8_t(source_alpha * decay + 0.5);
                     if ((not normal_map) and alpha and (alpha IS source_alpha)) --alpha;
                     rgba expected{};
                     if (alpha) {
                        for (int c = 0; c < 4; ++c) {
                           if (c IS alpha_byte) expected[c] = alpha;
                           else if (normal_map) {
                              const double neutral = NORMAL_MAP_CENTRE + ((c IS blue_byte) ? NORMAL_MAP_RANGE : 0);
                              expected[c] = uint8_t(std::lerp(neutral, double(pixel[c]), decay) + 0.5);
                           }
                           else if (alpha_mode IS filter_alpha::PREMULTIPLIED) {
                              const auto scaled = std::round(double(pixel[c]) * alpha / source_alpha);
                              expected[c] = uint8_t(std::min(scaled, double(alpha)));
                           }
                           else expected[c] = pixel[c];
                        }
                     }
                     CHECK(output[i] IS expected, "Pixel %zu, decay %.17g, alpha %d, mode %d, normal %d, resize %d",
                        i, decay, alpha_byte, int(alpha_mode), int(normal_map), int(resize));
                  }
               }
            }
         }
      }
   }
   return true;
}

bool test_numeric_decay(kt::Log &Log)
{
   const auto nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
   const std::array<float, 6> pixels{ 2.5f, -3.0f, 0.0f, nan, inf, -inf };
   const std::array<float, 6> expected{ 1.25f, -1.5f, 0.0f, 0.0f, 0.0f, 0.0f };
   for (auto surface_format : { format::SCALAR_F32, format::VECTOR_F32 }) {
      const int width = int(pixels.size()) / filter_components(surface_format);
      auto state = make_state(surface_format, width, 1);
      std::memcpy(state.Data.get(), pixels.data(), sizeof(pixels));
      std::array<float, 6> output{};
      const target_view view{ { (uint8_t *)output.data(), sizeof(output) }, width, 1, int(sizeof(output)) };
      CHECK(copy_overlap(state, view, 0, 0, { .Decay = 0.5 }), "Fade numeric format %d", int(surface_format));
      CHECK(output IS expected, "Each finite component decays and each invalid component becomes zero");
      CHECK(copy_overlap(state, view, 0, 0, { .Decay = 0.0 }), "Clear numeric format %d", int(surface_format));
      CHECK(output IS (std::array<float, 6>{}), "Zero decay clears the frame");
   }
   return true;
}

bool test_overlap(kt::Log &Log)
{
   auto state = make_state(format::SCALAR_F32, 3, 2);
   const std::array<float, 6> pixels{ 1, 2, 3, 4, 5, 6 };
   std::memcpy(state.Data.get(), pixels.data(), sizeof(pixels));
   constexpr float seed = -99;
   std::array<float, 12> output;
   const auto view = target(output, 4, 3);

   for (int dy : { -1, 1 }) {
      for (int dx : { -1, 1 }) {
         output.fill(seed);
         CHECK(copy_overlap(state, view, dx, dy), "Copy for shift (%d, %d)", dx, dy);
         for (int y = 0; y < view.Height; ++y) {
            for (int x = 0; x < view.Width; ++x) {
               const int sx = x - dx, sy = y - dy;
               const bool covered = (sx >= 0) and (sx < state.Width) and (sy >= 0) and (sy < state.Height);
               const float expected = covered ? pixels[sy * state.Width + sx] : seed;
               CHECK(output[y * view.Width + x] IS expected, "Pixel (%d, %d), shift (%d, %d)", x, y, dx, dy);
            }
         }
      }
   }

   output.fill(seed);
   CHECK(copy_overlap(state, view, std::numeric_limits<int64_t>::min(), 0), "Copy disjoint bounds");
   CHECK(std::all_of(output.begin(), output.end(), [&](float Value) { return Value IS seed; }), "Keep seed");
   CHECK(copy_overlap(state, view), "Grow the target with top-left alignment");
   CHECK(output IS (std::array<float, 12>{ 1, 2, 3, seed, 4, 5, 6, seed, seed, seed, seed, seed }),
      "Grow and keep the seed outside the old bounds");
   std::array<float, 2> smaller{};
   CHECK(copy_overlap(state, target(smaller, 2, 1)), "Shrink the target with top-left alignment");
   CHECK(smaller IS (std::array<float, 2>{ 1, 2 }), "Shrink to the target bounds");
   return true;
}

bool test_vertical_overlap(kt::Log &Log)
{
   const std::array<float, 6> pixels{ 1, 2, 3, 4, 5, 6 };
   constexpr float seed = -99;
   std::array<float, 6> output;
   const auto view = target(output, 2, 3);

   for (int padding : { 0, int(sizeof(float)) }) {
      auto state = make_state(format::SCALAR_F32, 2, 3, padding);
      for (int y = 0; y < state.Height; ++y) {
         std::memcpy(state.Data.get() + size_t(y) * state.Stride, pixels.data() + 2 * y, 2 * sizeof(float));
      }

      output.fill(seed);
      CHECK(copy_overlap(state, view, 0, -1), "Copy from the second source row with padding %d", padding);
      CHECK(output IS (std::array<float, 6>{ 3, 4, 5, 6, seed, seed }), "Copy two rows and keep the last row");

      output.fill(seed);
      CHECK(copy_overlap(state, view, 0, 1, { .Decay = 0.0 }), "Clear from the second target row");
      CHECK(output IS (std::array<float, 6>{ seed, seed, 0, 0, 0, 0 }), "Clear two rows and keep the first row");
   }
   return true;
}

bool test_parallel_decay(kt::Log &Log)
{
   constexpr int width = 512, height = 160; // Enough pixels for multiple workers when available
   auto state = make_state(format::SCALAR_F32, width, height);
   auto samples = (float *)state.Data.get();
   for (int y = 0; y < height; ++y) std::fill_n(samples + y * width, width, float(y));

   constexpr float seed = -99;
   std::vector<float> output(width * height, seed);
   const target_view view{ { (uint8_t *)output.data(), output.size() * sizeof(float) },
      width, height, int(width * sizeof(float)) };
   CHECK(copy_overlap(state, view, 1, -1, { .Decay = 0.5 }), "Decay the overlapping rows of a large frame");
   for (int y = 0; y < height - 1; ++y) {
      const auto row = output.data() + y * width;
      CHECK(row[0] IS seed, "Retain the first column of the seed");
      CHECK(std::all_of(row + 1, row + width, [&](float Value) { return Value IS (y + 1) * 0.5f; }),
         "Sample and decay the correct source row for row %d", y);
   }
   CHECK(std::all_of(output.end() - width, output.end(), [&](float Value) { return Value IS seed; }),
      "Retain the last row of the seed");
   return true;
}

bool test_colour_resize(kt::Log &Log)
{
   auto state = make_state(format::RGBA8, 2, 1);
   constexpr rgba colour{ 100, 50, 200, 200 };
   const std::array<rgba, 2> constant{ colour, colour };
   std::memcpy(state.Data.get(), constant.data(), sizeof(constant));
   std::array<rgba, 6> output{};
   const auto view = target(output, 3, 2);
   CHECK(resample(state, view), "Resize a constant image non-uniformly");
   CHECK(std::all_of(output.begin(), output.end(), [&](const rgba &Pixel) { return Pixel IS colour; }),
      "Constant colour and alpha survive resampling and edge clamping");

   const std::array<rgba, 2> partial{ colour, rgba{ 255, 0, 0, 0 } };
   std::memcpy(state.Data.get(), partial.data(), sizeof(partial));
   CHECK(resample(state, view), "Bilinearly resize across a transparent pixel");
   CHECK(output[1] IS (rgba{ 100, 50, 200, 100 }), "Alpha weighting prevents colour bleed at the transparent edge");
   CHECK(output[2] IS rgba{}, "Fully transparent resampled pixels are clear");

   state.Alpha = filter_alpha::PREMULTIPLIED;
   const std::array<rgba, 2> premultiplied{ colour, rgba{} };
   std::memcpy(state.Data.get(), premultiplied.data(), sizeof(premultiplied));
   CHECK(resample(state, view), "Resize a premultiplied image");
   CHECK(output[1] IS (rgba{ 50, 25, 100, 100 }), "Sample premultiplied colour and alpha together");
   CHECK(resample(state, view, { .Decay = 0.0 }), "Resize with zero decay");
   CHECK(output IS (std::array<rgba, 6>{}), "Zero decay clears even pixels outside the old bounds");
   return true;
}

bool test_numeric_resize(kt::Log &Log)
{
   auto scalar = make_state(format::SCALAR_F32, 3, 1);
   auto vector = make_state(format::VECTOR_F32, 3, 1);
   constexpr float value = -2.5f;
   constexpr pair direction{ 3.0f, -7.0f };
   const std::array<float, 3> heights{ value, value, value };
   const std::array<pair, 3> directions{ direction, direction, direction };
   std::memcpy(scalar.Data.get(), heights.data(), sizeof(heights));
   std::memcpy(vector.Data.get(), directions.data(), sizeof(directions));
   std::array<float, 5> scalar_out{};
   std::array<pair, 5> vector_out{};
   const auto scalar_target = target(scalar_out, 5, 1);
   const auto vector_target = target(vector_out, 5, 1);
   CHECK(resample(scalar, scalar_target), "Resize a scalar field");
   CHECK(resample(vector, vector_target), "Resize a vector field");
   CHECK((scalar_out IS std::array{ value, value, value, value, value }), "Constant scalar field");
   CHECK((vector_out IS std::array{ direction, direction, direction, direction, direction }), "Constant vector field");

   const auto nan = std::numeric_limits<float>::quiet_NaN();
   const std::array<float, 3> missing_heights{ value, nan, 9.0f };
   const std::array<pair, 3> missing_directions{ direction, { nan, 42.0f }, { 7.0f, 5.0f } };
   std::memcpy(scalar.Data.get(), missing_heights.data(), sizeof(missing_heights));
   std::memcpy(vector.Data.get(), missing_directions.data(), sizeof(missing_directions));
   CHECK(resample(scalar, scalar_target), "Resize scalar samples with a missing tap");
   CHECK(resample(vector, vector_target), "Resize vector samples with a missing tap");
   CHECK((scalar_out IS std::array{ value, value, 0.0f, 9.0f, 9.0f }), "Skip invalid scalar taps");
   CHECK((vector_out IS std::array{ direction, direction, pair{}, pair{ 7, 5 }, pair{ 7, 5 } }),
      "Skip the whole invalid vector tap and zero a footprint with no valid sample");

   const std::array<float, 3> ramp{ 1, 10, 20 };
   std::memcpy(scalar.Data.get(), ramp.data(), sizeof(ramp));
   std::array<float, 2> smaller{};
   CHECK(resample(scalar, target(smaller, 2, 1)), "Reduce a non-constant field");
   CHECK(smaller IS (std::array<float, 2>{ 3.25f, 17.5f }), "Reduction samples at destination pixel centres");

   auto grid = make_state(format::SCALAR_F32, 2, 2);
   const std::array<float, 4> corners{ 2, 6, 10, 14 };
   std::memcpy(grid.Data.get(), corners.data(), sizeof(corners));
   std::array<float, 1> centre{};
   CHECK(resample(grid, target(centre, 1, 1)), "Reduce in both axes");
   CHECK(centre[0] IS 8.0f, "Bilinear interpolation uses all four taps");
   return true;
}

bool test_resize_matches_sampler(kt::Log &Log)
{
   constexpr int src_width = 8, src_height = 6, width = 13, height = 9;
   auto coordinate = [](int Index, int SrcSize, int DstSize) {
      return filter_pixel_centre(Index) * (double(SrcSize) / DstSize) - 0.5;
   };

   auto image = make_state(format::RGBA8, src_width, src_height, 4);
   for (int y = 0; y < src_height; ++y) {
      auto row = image.Data.get() + size_t(y) * image.Stride;
      for (int x = 0; x < src_width; ++x) {
         const rgba pixel{ uint8_t(29 * x + 5 * y), uint8_t(27 * y + x), uint8_t(43 * x + 37 * y),
            uint8_t((x + y) % 3 ? 31 * x + 43 * y : 0) };
         std::memcpy(row + 4 * x, pixel.data(), pixel.size());
      }
   }
   const filter_rgba_sampler colours{ image.Data.get(), image.Stride, 0, 0, src_width, src_height };
   std::array<rgba, width * height> pixels;
   for (int mode : { 0, 1, 2 }) {
      image.Alpha = mode IS 1 ? filter_alpha::PREMULTIPLIED : filter_alpha::STRAIGHT;
      image.NormalMap = mode IS 2;
      CHECK(resample(image, target(pixels, width, height), { .AlphaByte = 1, .BlueByte = 0 }), "Resize RGBA8");
      for (int y = 0; y < height; ++y) {
         for (int x = 0; x < width; ++x) {
            rgba expected;
            colours.sample<filter_interpolation::BILINEAR, FEM::CLAMP>(expected.data(),
               coordinate(x, src_width, width), coordinate(y, src_height, height), FEM::CLAMP, mode IS 0 ? 1 : -1);
            if ((not image.NormalMap) and (not expected[1])) expected.fill(0);
            CHECK(pixels[y * width + x] IS expected, "RGBA8 sample (%d, %d), mode %d", x, y, mode);
         }
      }
   }

   for (auto surface_format : { format::SCALAR_F32, format::VECTOR_F32 }) {
      const int components = filter_components(surface_format);
      auto state = make_state(surface_format, src_width, src_height, 4);
      const auto nan = std::numeric_limits<float>::quiet_NaN();
      for (int y = 0; y < src_height; ++y) {
         auto row = (float *)(state.Data.get() + size_t(y) * state.Stride);
         for (int i = 0; i < src_width * components; ++i) {
            row[i] = (i + y) % 7 ? float((i - 4) * (y - 2)) * 0.12345f : nan;
         }
      }

      const filter_float_sampler numeric{ state.Data.get(), state.Stride, components, 0, 0, src_width, src_height };
      std::array<float, 2 * width * height> output;
      const target_view view{ { (uint8_t *)output.data(), sizeof(output) }, width, height, 4 * width * components };
      constexpr float decay = 0.625f;
      CHECK(resample(state, view, { .Decay = decay }), "Resize numeric format %d", int(surface_format));
      for (int y = 0; y < height; ++y) {
         for (int x = 0; x < width; ++x) {
            pair expected;
            const bool valid = numeric.sample<filter_interpolation::BILINEAR>(expected.data(),
               coordinate(x, src_width, width), coordinate(y, src_height, height), FEM::CLAMP);
            for (int c = 0; c < components; ++c) expected[c] = valid ? expected[c] * decay : 0.0f;
            CHECK(std::memcmp(output.data() + (y * width + x) * components, expected.data(),
               components * sizeof(float)) IS 0, "Numeric sample (%d, %d), format %d", x, y, int(surface_format));
         }
      }
   }
   return true;
}

} // namespace

void filter_feedback_unit_tests(int &Passed, int &Total)
{
   kt::Log log(__FUNCTION__);
   for (auto test : { test_geometry, test_exact_copy, test_colour_decay, test_premultiplied_decay,
         test_decay_lookup_rounding, test_numeric_decay, test_overlap, test_vertical_overlap, test_parallel_decay,
         test_colour_resize, test_numeric_resize, test_resize_matches_sampler }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
