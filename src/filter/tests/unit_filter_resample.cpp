#include "filter_resample.h"
#include "unit_filter_check.h"

namespace {

using namespace filter_resample;
using rect = TClipRectangle<int>;

template<class Channel, size_t Components>
struct grid {
   using pixel = std::array<Channel, Components>;
   static constexpr auto FORMAT = std::is_same_v<Channel, uint8_t> ? filter_surface_format::RGBA8 :
      (Components IS 1) ? filter_surface_format::SCALAR_F32 : filter_surface_format::VECTOR_F32;

   rect Clip;
   std::vector<pixel> Pixels;

   grid(const rect &Bounds, const pixel &Value = {}) :
      Clip(Bounds), Pixels(size_t(Bounds.width()) * Bounds.height(), Value) {}

   pixel & at(int X, int Y) { return Pixels[size_t(Y - Clip.top) * Clip.width() + size_t(X - Clip.left)]; }

   filter_surface_view view() const {
      return {
         .Data = (const uint8_t *)Pixels.data(),
         .Width = Clip.width(), .Height = Clip.height(), .Stride = int(Clip.width() * sizeof(pixel)),
         .OriginX = Clip.left, .OriginY = Clip.top,
         .Valid = { 0, 0, Clip.width(), Clip.height() }, .Format = FORMAT
      };
   }

   target_view target(double Scale) {
      return { { (uint8_t *)Pixels.data(), Pixels.size() * sizeof(pixel) }, Clip,
         int(Clip.width() * sizeof(pixel)), Scale };
   }
};

using image = grid<uint8_t, 4>;
using scalar = grid<float, 1>;
using vector = grid<float, 2>;

//********************************************************************************************************************

bool test_grid(kt::Log &Log)
{
   const rect scene{ -5, -7, 9, 11 };
   const rect limit{ -8, -10, 10, 17 };
   const auto clip = scaled_step_clip(scene, limit, 0.5, 2);
   CHECK(clip.as_array() IS (std::array{ -4, -5, 5, 8 }),
      "Scale, expand, then clamp bounds including negative origins");
   CHECK((not scaled_step_clip({ 0 }, limit, 0.5, 2).valid()), "A halo cannot turn an empty clip into a draw");
   CHECK(scene_to_step(step_to_scene(-3.5, 2.0), 2.0) IS -3.5, "Pixel centres use the origin-anchored grid");
   CHECK(resample_halo(0.5, 1.0, VSM::AUTO) IS 1, "Bilinear reconstruction takes one source pixel of halo");
   CHECK(resample_halo(1.0, 0.33, VSM::BILINEAR) IS 2, "Fractional box reduction rounds its support up");
   CHECK(resample_halo(1.0, 0.5, VSM::BICUBIC) IS 4, "Cubic reduction widens its support");
   CHECK(resample_halo(0.5, 1.0, VSM::BICUBIC) IS 2, "Cubic reconstruction takes two source pixels of halo");
   CHECK(resample_halo(1.0, 0.5, VSM::NEIGHBOUR) IS 0, "Nearest samples the pixel containing the centre");
   CHECK(resample_halo(0.5, 0.5, VSM::BICUBIC) IS 0, "Equal-density grids need no halo");
   return true;
}

bool test_constants(kt::Log &Log)
{
   const rect bounds{ -11, -9, 15, 13 };
   constexpr image::pixel colour{ 26, 137, 207, 63 };
   constexpr scalar::pixel height{ -0.3f };
   constexpr vector::pixel direction{ 0.1f, -28.2f };
   const image colours(bounds, colour);
   const scalar heights(bounds, height);
   const vector directions(bounds, direction);
   for (double scale : { 0.125, 0.25, 0.33, 0.5, 0.75, 1.0, 1.5, 2.0, 4.0 }) {
      const auto clip = scaled_step_clip(bounds, bounds, scale);
      for (auto method : { VSM::AUTO, VSM::NEIGHBOUR, VSM::BILINEAR, VSM::BICUBIC }) {
         const options settings{ .Method = method, .ColourSpace = CS::LINEAR_RGB,
            .ScratchLimit = (method IS VSM::NEIGHBOUR) ? size_t(0) : MAX_FILTER_SURFACE_BYTES };
         image colour_out(clip);
         scalar height_out(clip);
         vector direction_out(clip);
         CHECK(resample(colours.view(), 1.0, colour_out.target(scale), settings) IS ERR::Okay, "Resample colour");
         CHECK(resample(heights.view(), 1.0, height_out.target(scale), settings) IS ERR::Okay, "Resample scalar");
         CHECK(resample(directions.view(), 1.0, direction_out.target(scale), settings) IS ERR::Okay, "Resample vector");
         CHECK(std::ranges::all_of(colour_out.Pixels, [&](auto &P) { return P IS colour; }),
            "Constant colour changed at scale %.2f, method %d", scale, int(method));
         CHECK(std::ranges::all_of(height_out.Pixels, [&](auto &P) { return P IS height; }),
            "Constant scalar changed at scale %.2f, method %d", scale, int(method));
         CHECK(std::ranges::all_of(direction_out.Pixels, [&](auto &P) { return P IS direction; }),
            "Constant vector changed at scale %.2f, method %d", scale, int(method));
      }
   }
   return true;
}

bool test_box_and_nearest(kt::Log &Log)
{
   const rect bounds{ 0, 0, 100, 100 };
   scalar checker(bounds);
   for (int y = 0; y < 100; ++y) {
      for (int x = 0; x < 100; ++x) checker.at(x, y)[0] = float((x + y) % 2);
   }

   for (double scale : { 0.25, 0.33, 0.5 }) {
      const auto clip = scaled_step_clip(bounds, bounds, scale);
      scalar area(clip), nearest(clip);
      CHECK(resample(checker.view(), 1.0, area.target(scale), { .Method = VSM::BILINEAR }) IS ERR::Okay,
         "Bilinear selects area integration for reductions");
      CHECK(resample(checker.view(), 1.0, nearest.target(scale), { .Method = VSM::NEIGHBOUR }) IS ERR::Okay,
         "Resample the checkerboard with nearest");

      double energy = 0.0;
      for (size_t i = 0; i < area.Pixels.size(); ++i) {
         const double value = area.Pixels[i][0];
         energy += value;
         CHECK(std::abs(value - 0.5) < 0.055, "Area integration suppresses checkerboard aliasing at %.2f", scale);
         CHECK(std::abs(nearest.Pixels[i][0] - 0.5) IS 0.5, "Nearest selects a single checkerboard pixel");
         if (scale != 0.33) CHECK(value IS 0.5, "Aligned boxes average whole pixels exactly");
      }
      CHECK(std::abs(energy / (scale * scale) - 5000.0) < 0.001, "Area integration conserves energy at %.2f", scale);
   }

   // At 2/3 scale the first pixel covers [0, 1.5) on each axis.  The corner impulse contributes (0.5/1.5)^2.
   scalar impulse({ 0, 0, 3, 3 });
   impulse.at(1, 1)[0] = 9.0f;
   scalar reduced({ 0, 0, 2, 2 });
   CHECK(resample(impulse.view(), 1.0, reduced.target(2.0 / 3.0)) IS ERR::Okay, "Resample a fractional box");
   CHECK(reduced.at(0, 0)[0] IS 1.0f, "Box integration uses fractional coverage on both axes");
   return true;
}

bool test_cubic(kt::Log &Log)
{
   scalar impulse({ 0, 0, 8, 1 });
   scalar expanded({ 0, 0, 16, 2 });
   scalar reduced({ 0, 0, 4, 1 });
   const options settings{ .Method = VSM::BICUBIC };
   impulse.at(1, 0)[0] = 1.0f;
   CHECK(resample(impulse.view(), 1.0, expanded.target(2.0), settings) IS ERR::Okay, "Upsample a cubic impulse");
   CHECK(expanded.at(1, 0)[0] IS 0.2265625f, "Catmull-Rom takes the impulse at distance 0.75");
   CHECK(expanded.at(0, 0)[0] IS -0.0703125f, "Numeric Catmull-Rom retains its negative lobe");
   impulse.at(1, 0)[0] = 0.0f;
   impulse.at(2, 0)[0] = 1.0f;
   CHECK(resample(impulse.view(), 1.0, reduced.target(0.5), settings) IS ERR::Okay, "Downsample a cubic impulse");
   CHECK(reduced.at(0, 0)[0] IS 0.11328125f, "Cubic reduction uses a window widened by the reduction ratio");

   const scalar dense({ -64, -64, 64, 64 }, { 7.25f });
   scalar sparse({ -2, -2, 2, 2 });
   CHECK(resample(dense.view(), 4.0, sparse.target(0.125), settings) IS ERR::Okay, "Filter at the maximum reduction");
   CHECK(std::ranges::all_of(sparse.Pixels, [](auto &P) { return P[0] IS 7.25f; }),
      "The widest cubic footprint preserves a constant field");
   return true;
}

bool test_colour(kt::Log &Log)
{
   image source({ 0, 0, 2, 2 });
   source.at(0, 0) = source.at(0, 1) = { 230, 45, 10, 255 };
   image reduced({ 0, 0, 1, 1 });
   image expanded({ 0, 0, 4, 4 });
   const options linear{ .ColourSpace = CS::LINEAR_RGB };
   CHECK(resample(source.view(), 1.0, reduced.target(0.5), linear) IS ERR::Okay, "Downsample a transparent edge");
   CHECK(reduced.at(0, 0) IS (image::pixel{ 230, 45, 10, 128 }), "Area filtering preserves straight edge colour");
   CHECK(resample(source.view(), 1.0, expanded.target(2.0)) IS ERR::Okay, "Upsample a transparent edge");
   CHECK(expanded.at(2, 0) IS (image::pixel{ 230, 45, 10, 64 }), "Bilinear filtering preserves straight edge colour");

   const options bgra{
      .SourceChannels = { .Red = 2, .Blue = 0 },
      .TargetChannels = { .Red = 2, .Blue = 0 }
   };
   CHECK(resample(source.view(), 1.0, reduced.target(0.5), bgra) IS ERR::Okay, "Read and write BGRA as raw bytes");
   CHECK(reduced.at(0, 0) IS (image::pixel{ 230, 45, 10, 128 }), "BGRA round trip preserves channel order");

   auto clipped = source.view();
   clipped.Valid.bottom = 1;
   CHECK(resample(clipped, 1.0, reduced.target(0.5)) IS ERR::Okay, "Exclude an uninitialised row");
   CHECK(reduced.at(0, 0) IS (image::pixel{ 230, 45, 10, 64 }), "Missing rows contribute transparent coverage");

   source.at(0, 0) = source.at(0, 1) = { 0, 0, 0, 255 };
   source.at(1, 0) = source.at(1, 1) = { 255, 255, 255, 255 };
   CHECK(resample(source.view(), 1.0, reduced.target(0.5), linear) IS ERR::Okay,
      "Average black and white in linear RGB");
   CHECK(reduced.at(0, 0) IS (image::pixel{ 188, 188, 188, 255 }), "The average is encoded back to sRGB");
   return true;
}

bool test_normals(kt::Log &Log)
{
   image source({ 0, 0, 2, 2 });
   source.at(0, 0) = source.at(0, 1) = { 255, 128, 128, 255 };
   source.at(1, 0) = source.at(1, 1) = { 128, 128, 255, 0 };
   auto view = source.view();
   view.NormalMap = true;
   image reduced({ 0, 0, 1, 1 });
   image expanded({ 0, 0, 4, 4 });
   CHECK(resample(view, 1.0, reduced.target(0.5)) IS ERR::Okay, "Downsample unit normals");
   CHECK(reduced.at(0, 0) IS (image::pixel{ 218, 128, 218, 128 }), "Normals filter independently from alpha");
   CHECK(resample(view, 1.0, expanded.target(2.0), { .ColourSpace = CS::LINEAR_RGB }) IS ERR::Okay,
      "Upsample normals without colour transfer");
   CHECK(expanded.at(2, 0) IS (image::pixel{ 168, 128, 248, 64 }),
      "Interpolated normal points in the expected direction");
   for (auto *output : { &reduced, &expanded }) {
      for (const auto &pixel : output->Pixels) {
         const double x = (pixel[0] - 128) / 127.0, y = (pixel[1] - 128) / 127.0, z = (pixel[2] - 128) / 127.0;
         CHECK(std::abs(std::sqrt(x * x + y * y + z * z) - 1.0) < 0.007, "Normals are unit length to byte precision");
      }
   }
   source.at(1, 0) = source.at(1, 1) = { 1, 128, 128, 255 };
   CHECK(resample(view, 1.0, reduced.target(0.5)) IS ERR::Okay, "Filter opposite normals");
   CHECK(reduced.at(0, 0) IS (image::pixel{ 128, 128, 255, 255 }), "A zero-length normal falls back to flat");
   return true;
}

bool test_invalid_samples(kt::Log &Log)
{
   constexpr float invalid = INVALID_FILTER_SAMPLE;
   constexpr float infinity = std::numeric_limits<float>::infinity();
   const rect clip{ 0, 0, 8, 8 };
   scalar heights(clip, { invalid });
   vector directions(clip, { invalid, 1000.0f });
   heights.at(0, 0) = { 2.0f };
   heights.at(1, 0) = { 6.0f };
   heights.at(0, 1) = { 10.0f };
   heights.at(1, 1) = { infinity };
   directions.at(0, 0) = { 2.0f, -2.0f };
   directions.at(1, 0) = { 6.0f, -6.0f };
   directions.at(0, 1) = { 10.0f, -10.0f };
   directions.at(1, 1) = { infinity, -1000.0f };
   scalar height_out({ 0, 0, 4, 4 });
   vector dir_out({ 0, 0, 4, 4 });
   CHECK(resample(heights.view(), 1.0, height_out.target(0.5)) IS ERR::Okay, "Reduce an incomplete scalar field");
   CHECK(resample(directions.view(), 1.0, dir_out.target(0.5)) IS ERR::Okay, "Reduce an incomplete vector field");
   CHECK(height_out.at(0, 0)[0] IS 6.0f, "Scalar area weights exclude all non-finite taps across both passes");
   CHECK(dir_out.at(0, 0) IS (vector::pixel{ 6.0f, -6.0f }), "The entire vector must be finite to contribute");
   CHECK(std::isnan(height_out.at(1, 1)[0]), "An empty scalar footprint stays invalid");
   CHECK(std::isnan(dir_out.at(1, 1)[0]) and std::isnan(dir_out.at(1, 1)[1]),
      "All empty vector components stay invalid");

   scalar expanded({ 0, 0, 16, 16 });
   vector dir_expanded({ 0, 0, 16, 16 });
   CHECK(resample(heights.view(), 1.0, expanded.target(2.0)) IS ERR::Okay, "Upsample next to missing scalar taps");
   CHECK(resample(directions.view(), 1.0, dir_expanded.target(2.0)) IS ERR::Okay,
      "Upsample next to missing vector taps");
   CHECK(expanded.at(3, 0)[0] IS 6.0f, "Bilinear weights renormalise the remaining scalar tap");
   CHECK(dir_expanded.at(3, 0) IS (vector::pixel{ 6.0f, -6.0f }),
      "Bilinear weights renormalise the remaining vector tap");
   CHECK(std::isnan(expanded.at(5, 5)[0]) and std::isnan(dir_expanded.at(5, 5)[0]),
      "Bilinear does not invent samples in empty footprints");

   heights.at(1, 0)[0] = invalid;
   heights.at(0, 1)[0] = invalid;
   const options cubic{ .Method = VSM::BICUBIC };
   CHECK(resample(heights.view(), 1.0, expanded.target(2.0), cubic) IS ERR::Okay, "Cubic with missing taps");
   CHECK(expanded.at(3, 0)[0] IS 2.0f, "A finite sample in a negative lobe still contributes");
   return true;
}

bool test_clip_invariance(kt::Log &Log)
{
   const rect full{ 0, 0, 128, 128 }, crop{ 17, 17, 73, 73 };
   for (double scale : { 0.125, 0.25, 0.33, 0.5, 0.75, 1.5, 2.0, 4.0 }) {
      const auto source_clip = scaled_step_clip(full, full, scale);
      scalar source(source_clip);
      for (int y = 0; y < source_clip.bottom; ++y) {
         for (int x = 0; x < source_clip.right; ++x) {
            source.at(x, y)[0] = float((x * 113 + y * 87 + x * y) % 43) / 13.0f;
         }
      }
      for (auto method : { VSM::AUTO, VSM::NEIGHBOUR, VSM::BICUBIC }) {
         const auto cropped_clip = scaled_step_clip(crop, full, scale, resample_halo(scale, 1.0, method));
         scalar cropped(cropped_clip);
         for (int y = cropped_clip.top; y < cropped_clip.bottom; ++y) {
            for (int x = cropped_clip.left; x < cropped_clip.right; ++x) cropped.at(x, y) = source.at(x, y);
         }

         scalar full_out(full), crop_out(crop);
         const options settings{ .Method = method };
         CHECK(resample(source.view(), scale, full_out.target(1.0), settings) IS ERR::Okay, "Resample full grid");
         CHECK(resample(cropped.view(), scale, crop_out.target(1.0), settings) IS ERR::Okay, "Resample cropped grid");
         for (int y = crop.top; y < crop.bottom; ++y) {
            const auto &a = full_out.at(crop.left, y);
            const auto &b = crop_out.at(crop.left, y);
            CHECK(std::memcmp(a.data(), b.data(), crop.width() * sizeof(scalar::pixel)) IS 0,
               "Cropped row %d differs at source scale %.2f, method %d", y, scale, int(method));
         }
      }
   }
   return true;
}

// A scalar and a vector with duplicated components should agree even at holes and partial valid bands.  A
// cleared image with explicit transparent pixels gives the corresponding reference for colour band skipping.

bool test_upsample_bands(kt::Log &Log)
{
   const rect bounds{ 0, 0, 7, 8 };
   scalar heights(bounds);
   vector pairs(bounds);
   image colours(bounds, { 255, 255, 255, 255 }), cleared(bounds);
   for (int y = 0; y < 8; y++) {
      for (int x = 0; x < 7; x++) {
         const bool valid = (y >= 2) and (y < 6);
         float value = (valid and ((x != 3) or (y != 4))) ? float(x - y) / 13 : INVALID_FILTER_SAMPLE;
         if (valid and (x < 2)) value = -0.0f;
         heights.at(x, y) = { value };
         pairs.at(x, y) = { value, value };
         if (valid) {
            colours.at(x, y) = { uint8_t(x * 40), uint8_t(y * 34), 29, uint8_t(11 * x + 27 * y) };
            cleared.at(x, y) = colours.at(x, y);
         }
      }
   }
   auto input = heights.view(), rgba = colours.view();
   input.Valid = rgba.Valid = { 0, 2, 7, 6 };
   for (int scale : { 2, 4 }) {
      const rect clip{ 1, 0, scale * 7, scale * 8 };
      for (auto edge : { FEM::TRANSPARENT, FEM::CLAMP }) {
         const options settings{ .Method = VSM::BILINEAR, .Edge = edge };
         scalar out(clip, { 99 });
         vector reference(clip);
         image result(clip, { 255, 255, 255, 255 }), expected(clip);
         CHECK(resample(input, 1, out.target(scale), settings) IS ERR::Okay, "Upsample scalar");
         CHECK(resample(pairs.view(), 1, reference.target(scale), settings) IS ERR::Okay, "Upsample vector");
         CHECK(resample(rgba, 1, result.target(scale), settings) IS ERR::Okay, "Upsample partial colour");
         CHECK(resample(cleared.view(), 1, expected.target(scale), settings) IS ERR::Okay, "Upsample full colour");
         CHECK(result.Pixels IS expected.Pixels, "Colour bands differ at scale %d", scale);
         for (size_t i = 0; i < out.Pixels.size(); i++) {
            const float a = out.Pixels[i][0], b = reference.Pixels[i][0];
            CHECK(std::bit_cast<uint32_t>(a) IS std::bit_cast<uint32_t>(b),
               "Scalar mismatch at %zu scale %d", i, scale);
         }
      }
   }
   return true;
}

bool test_layout_and_limits(kt::Log &Log)
{
   const image source({ -2, -2, -1, -1 }, { 211, 0, 72, 255 });
   std::array<uint8_t, 24> pixels;
   pixels.fill(42);
   const target_view target{ pixels, { -1, -1, 0, 1 }, 12, 0.5 };
   const options settings{ .Edge = FEM::TRANSPARENT, .TargetChannels = { .Red = 2, .Blue = 0 } };
   CHECK(resample(source.view(), 1.0, target, settings) IS ERR::Okay,
      "Resample with negative origins and padded stride");
   CHECK((pixels[0] IS 72) and (pixels[2] IS 211) and (pixels[3] IS 64), "The source covers a quarter of one box");
   CHECK((pixels[12] IS 0) and (pixels[15] IS 0), "A disjoint box is transparent");
   CHECK((pixels[4] IS 42) and (pixels[16] IS 42), "Resampling preserves row padding");
   CHECK(resample(source.view(), 0.0, target) IS ERR::InvalidValue, "Reject a zero scale");
   CHECK(resample(source.view(), INVALID_FILTER_SAMPLE, target) IS ERR::InvalidValue, "Reject a NaN scale");
   CHECK(resample(source.view(), 1.0, target, { .Method = VSM::LANCZOS }) IS ERR::NoSupport,
      "Reject an unsupported kernel");
   CHECK(resample(source.view(), 1.0, target, { .ScratchLimit = 1 }) IS ERR::AllocMemory, "Respect the scratch limit");
   auto truncated = target;
   truncated.Data = truncated.Data.first(15);
   CHECK(resample(source.view(), 1.0, truncated) IS ERR::InvalidValue, "Reject a short destination buffer");
   return true;
}

} // namespace

void filter_resample_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterResampleTests");
   for (auto test : { test_grid, test_constants, test_box_and_nearest, test_cubic, test_colour, test_normals,
         test_invalid_samples, test_clip_invariance, test_upsample_bands, test_layout_and_limits }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
