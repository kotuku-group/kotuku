#include "filter_ao.h"
#include "filter_cache.h"
#include "filter_lighting_env.h"
#include "unit_filter_check.h"
#include "unit_filter_effect.h"
#include "unit_filter_scene.h"

#include <cstring>
#include <numbers>
#include <thread>
#include <vector>

namespace {

using namespace lighting_env;

constexpr direction FRONT = { 0, 0, 1 }, BACK = { 0, 0, -1 }, RIGHT = { 1, 0, 0 }, LEFT = { -1, 0, 0 };
constexpr direction ZENITH = { 0, -1, 0 }, NADIR = { 0, 1, 0 };

bool near(float Actual, float Expected)
{
   return std::abs(Actual - Expected) < 1e-6f;
}

bool near_direction(const direction &Actual, const direction &Expected)
{
   return near(Actual[0], Expected[0]) and near(Actual[1], Expected[1]) and near(Actual[2], Expected[2]);
}

//********************************************************************************************************************

bool test_projection(kt::Log &Log)
{
   constexpr int width = 16, height = 8;
   std::array<float, width * height * 4> image{};
   for (int y=0; y < height; ++y) {
      for (int x=0; x < width; ++x) {
         const auto index = std::size_t(y * width + x) * 4;
         image[index] = (x + 0.5f) / width;
         image[index + 1] = float(y) / (height - 1);
      }
   }

   env_pyramid env;
   CHECK(build_env_pyramid(env, image, width, height, { .Equirectangular = true }), "Build a coordinate panorama");
   const auto front = sample_env_equirect(env, FRONT);
   CHECK(near(front[0], 0.5f) and near(front[1], 0.5f), "+Z samples the middle");
   CHECK(near(sample_env_equirect(env, RIGHT)[0], 0.75f), "+X samples a positive quarter turn");
   CHECK(near(sample_env_equirect(env, LEFT)[0], 0.25f), "-X samples a negative quarter turn");
   CHECK(near(sample_env_equirect(env, ZENITH)[1], 0), "-Y samples the first row");
   CHECK(near(sample_env_equirect(env, NADIR)[1], 1), "+Y samples the last row");
   CHECK(near(sample_env_equirect(env, BACK)[0], 0.5f), "-Z blends the first and last columns at the seam");

   const float diagonal = std::sqrt(0.5f);
   CHECK(near_direction(reflection_direction({ diagonal, 0, diagonal }), RIGHT), "Reflection uses the fixed +Z view");
   const auto panorama_right = sample_env_equirect(env, RIGHT);
   set_rotation(env, 90);
   CHECK(sample_env_equirect(env, FRONT) IS panorama_right, "Yaw moves +Z to +X in the panorama");
   set_rotation(env, 360);
   CHECK((not env.Rotated) and (sample_env_equirect(env, FRONT) IS front), "Full rotation preserves sampling");

   CHECK(build_env_pyramid(env, image, width, height), "Build a sphere map");
   const auto right = sample_env_sphere(env, RIGHT);
   CHECK(near(right[0], 1.0f - 0.5f / width) and near(right[1], 0.5f), "Sphere samples edge columns without wrapping");
   const auto sphere_bottom = sample_env_sphere(env, NADIR);
   set_rotation(env, 90, 1, 0, 0);
   CHECK(sample_env_sphere(env, RIGHT) IS sphere_bottom, "Sphere rotates its XY projection around view Z");

   const float nan = std::numeric_limits<float>::quiet_NaN();
   const float inf = std::numeric_limits<float>::infinity();
   CHECK(sample_env_sphere(env, { nan, 0, 1 }) IS texel{}, "Invalid sphere direction returns black");
   CHECK(sample_env_equirect(env, { 0, 0, inf }) IS texel{}, "Invalid panorama direction returns black");
   CHECK(sample_env_diffuse(env, FRONT) IS texel{}, "Absent irradiance returns black");
   return true;
}

bool test_rotation(kt::Log &Log)
{
   CHECK(make_axis_angle_matrix(1, 2, 3, 0) IS IDENTITY, "Zero rotation is exactly identity");
   CHECK(make_axis_angle_matrix(1, 2, 3, 360) IS IDENTITY, "Full rotation is exactly identity");
   CHECK(make_axis_angle_matrix(0, 0, 0, 90) IS IDENTITY, "A zero axis is ignored");
   const auto yaw = make_axis_angle_matrix(0, 1, 0, 180);
   CHECK(near_direction(lighting_env::detail::rotate(yaw, FRONT), BACK), "180 degree yaw");
   const auto pitch = make_axis_angle_matrix(3, 0, 0, 90);
   CHECK(near_direction(lighting_env::detail::rotate(pitch, FRONT), ZENITH), "90 degree pitch normalises the axis");
   const auto tilted = make_axis_angle_matrix(1, 1, 1, 120);
   CHECK(near_direction(lighting_env::detail::rotate(tilted, RIGHT), NADIR), "120 degree rotation cycles the axes");
   const auto matrix = make_axis_angle_matrix(1e-300, 2e-300, 3e-300, 62.4);
   for (int i=0; i < 3; ++i) {
      for (int j=0; j < 3; ++j) {
         float dot = 0;
         for (int k=0; k < 3; ++k) dot += matrix[i * 3 + k] * matrix[j * 3 + k];
         CHECK(near(dot, i IS j ? 1.0f : 0.0f), "Rotation rows %d and %d are orthonormal", i, j);
      }
   }
   return true;
}

bool test_exposure_and_energy(kt::Log &Log)
{
   constexpr texel colour = { 0.19f, 0.47f, 0.91f, 0 };
   constexpr int width = 33, height = 17;
   std::array<float, width * height * 4> image;
   for (std::size_t i=0; i < image.size(); i += 4) std::copy(colour.begin(), colour.end(), image.begin() + i);
   env_pyramid env;
   CHECK(build_env_pyramid(env, image, width, height), "Build the unblurred sphere");
   CHECK((env.LevelCount IS 1) and (not env.HasDiffuse), "Unused blur levels and diffuse coefficients are omitted");
   CHECK(sample_env_sphere(env, FRONT) IS colour, "Default exposure preserves the uploaded colour");
   CHECK((not build_env_pyramid(env, image, width + 1, height)) and (sample_env_sphere(env, FRONT) IS colour),
      "A short source leaves the current environment usable");

   for (bool panorama : { false, true }) {
      CHECK(build_env_pyramid(env, image, width, height, { .Equirectangular = panorama, .NeedsDiffuse = true }),
         "Build all levels from a constant map with odd dimensions");
      CHECK(env.HasDiffuse, "Diffuse coefficients are prepared when requested");
      for (int i=0; i < env.LevelCount; ++i) {
         const auto &level = env.Levels[i];
         for (std::size_t j=0; j < std::size_t(level.Width) * level.Height * 4; j += 4) {
            const auto pixel = env.Texels + level.Offset + j;
            CHECK(std::equal(colour.begin(), colour.end(), pixel), "Constant colour changed at level %d", i);
         }
      }
      CHECK(sample_env_diffuse(env, NADIR) IS colour, "Irradiance preserves the energy of a constant environment");
   }

   CHECK(build_env_pyramid(env, colour, 1, 1, { .Brightness = 0 }), "Build a darkened map");
   CHECK(sample_env_sphere(env, FRONT) IS texel{}, "Zero brightness extinguishes the source");
   CHECK(build_env_pyramid(env, colour, 1, 1, { .Brightness = 3.75f }), "Build a brightened map");
   const auto bright = sample_env_sphere(env, FRONT);
   CHECK(near(bright[0], colour[0] * 3.75f) and near(bright[1], colour[1] * 3.75f) and
      near(bright[2], colour[2] * 3.75f), "Brightness preserves values above one");
   CHECK(build_env_pyramid(env, colour, 1, 1, { .Saturation = 0 }), "Build a desaturated map");
   const float luma = (0.2126f * colour[0]) + (0.7152f * colour[1]) + (0.0722f * colour[2]);
   const auto grey = sample_env_sphere(env, FRONT);
   CHECK(near(grey[0], luma) and (grey[0] IS grey[1]) and (grey[1] IS grey[2]), "Zero saturation produces luma");
   CHECK(build_env_pyramid(env, colour, 1, 1, { .Saturation = 2 }), "Build a more saturated map");
   const auto saturated = sample_env_sphere(env, FRONT);
   CHECK((saturated[0] IS 0) and near(saturated[2], luma + 2.0f * (colour[2] - luma)),
      "Saturation boosts chroma and floors negative channels");
   return true;
}

bool test_sharp_view(kt::Log &Log)
{
   // Two BGRA rows with padding, partial alpha and a fully transparent coloured pixel.
   constexpr std::array<uint8_t, 24> bytes{
      16, 52, 220, 255, 32, 190, 10, 128, 0, 0, 0, 0,
      255, 0, 120, 0, 230, 180, 10, 192, 0, 0, 0, 0
   };
   rgba8_view view{ bytes.data(), 12, 2, 1, 0, 3, { .Brightness = 1.7, .Saturation = 1.3 }, {} };
   for (int i=0; i < 256; ++i) view.Colour[i] = float(i * i) / (255 * 255);
   std::array<float, 16> image{};
   for (int i=0; i < 4; ++i) {
      const auto pixel = bytes.data() + (i / 2) * 12 + (i % 2) * 4;
      const float alpha = float(pixel[3]) * (1.0f / 255.0f);
      for (int c=0; c < 3; ++c) image[i * 4 + c] = view.Colour[pixel[2 - c]] * alpha;
   }

   env_pyramid direct, reference;
   CHECK(not try_bind_sharp_view(direct, view, 2, 2, 32), "Keep the float upload when there is room");
   for (bool panorama : { false, true }) {
      view.Options.Equirectangular = panorama;
      CHECK(try_bind_sharp_view(direct, view, 2, 2, 8), "A sharp lookup can omit the float copy");
      CHECK((not direct.Texels) and (direct.FloatCount IS 0), "Direct sampling needs no float surface");
      CHECK(build_env_pyramid(reference, image, 2, 2, view.Options), "Build the float reference");
      for (auto dir : { FRONT, BACK, LEFT, RIGHT, ZENITH, NADIR }) {
         const auto sample = panorama ? sample_env_equirect : sample_env_sphere;
         CHECK(sample(direct, dir, 0) IS sample(reference, dir, 0), "Direct sampling must match the float upload");
      }
   }
   view.Options.NeedsPyramid = true;
   CHECK(not try_bind_sharp_view(direct, view, 2, 2, 8), "Blur requires the pyramid even under memory pressure");
   return true;
}

bool test_cache_options(kt::Log &Log)
{
   constexpr env_options sharp{ .Equirectangular = true };
   constexpr env_options blurred{ .Equirectangular = true, .NeedsPyramid = true };
   CHECK(blurred.satisfies(sharp) and blurred.satisfies(blurred), "A pyramid serves both sharp and blurred draws");
   CHECK(sharp.satisfies(sharp) and (not sharp.satisfies(blurred)), "A base-only cache cannot serve a blurred draw");
   CHECK(not blurred.satisfies({ .NeedsPyramid = true }), "A projection change requires a rebuild");
   CHECK(not blurred.satisfies({ .Equirectangular = true, .Brightness = 2 }), "Exposure requires a rebuild");
   CHECK(not blurred.satisfies({ .Equirectangular = true, .Saturation = 0 }), "Saturation requires a rebuild");
   constexpr env_options diffuse{ .Equirectangular = true, .NeedsPyramid = true, .NeedsDiffuse = true };
   CHECK((not blurred.satisfies(diffuse)) and (not diffuse.satisfies(sharp)),
      "Irradiance must match the requested mode");
   return true;
}

bool test_blur_and_diffuse(kt::Log &Log)
{
   constexpr int width = 64, height = 32;
   std::array<float, width * height * 4> image{};
   for (int y=0; y < height; ++y) {
      for (int x=0; x < width; ++x) {
         const auto pixel = image.data() + std::size_t(y * width + x) * 4;
         pixel[0] = float((x / 4 + y / 4) % 2);
         pixel[1] = y < height / 2 ? 1.0f : 0.0f;
         const auto dir = lighting_env::detail::spherical_direction((x + 0.5) / width, (y + 0.5) / height);
         pixel[2] = dir[0] * dir[0];
      }
   }

   env_pyramid env;
   CHECK(build_env_pyramid(env, image, width, height, { .Equirectangular = true, .NeedsDiffuse = true }),
      "Build directional panorama with a checkerboard");
   double previous = 1;
   for (float blur : { 0.0f, 0.125f, 0.25f, 0.5f, 0.75f, 1.0f }) {
      double variance = 0;
      for (int y=0; y < height; ++y) {
         for (int x=0; x < width; ++x) {
            const auto dir = lighting_env::detail::spherical_direction((x + 0.5) / width, (y + 0.5) / height);
            const double value = sample_env_equirect(env, dir, blur)[0] - 0.5;
            variance += value * value;
         }
      }
      variance /= width * height;
      CHECK(variance <= previous + 1e-10, "Increasing blur must smooth the checkerboard (blur %.3f)", blur);
      if (blur IS 0.125f) CHECK(variance < 0.23 and variance > 0.05, "Fractional LOD blends both levels");
      const auto seam = sample_env_equirect(env, BACK, blur);
      CHECK(sample_env_equirect(env, { -0.0f, 0, -1 }, blur) IS seam, "Both sides agree exactly at the seam");
      const auto left = sample_env_equirect(env, { -0.0000001f, 0, -1 }, blur);
      const auto right = sample_env_equirect(env, { 0.0000001f, 0, -1 }, blur);
      for (int c=0; c < 3; ++c) {
         CHECK(std::abs(left[c] - right[c]) < 3e-6f, "Longitude is continuous near the seam at blur %.3f", blur);
      }
      previous = variance;
   }
   CHECK(previous < 1e-6, "Maximum blur removes the checkerboard");

   const auto north = sample_env_diffuse(env, ZENITH);
   const auto south = sample_env_diffuse(env, NADIR);
   CHECK(north[1] > south[1] + 0.3f, "Diffuse convolution retains broad directional lighting");
   CHECK(sample_env_diffuse(env, RIGHT)[2] > sample_env_diffuse(env, FRONT)[2] + 0.1f,
      "Diffuse convolution retains the quadratic band");
   set_rotation(env, 180, 1, 0, 0);
   CHECK(near(sample_env_diffuse(env, ZENITH)[1], south[1]), "Diffuse irradiance rotates with the source");
   const auto normal = lighting_env::detail::spherical_direction(0.7, 0.35);
   const auto rotation = make_axis_angle_matrix(2, 3, -1, 67);
   set_rotation(env, 0);
   const auto rotated_normal = lighting_env::detail::rotate(rotation, normal);
   const auto expected = sample_env_diffuse(env, rotated_normal);
   set_rotation(env, 67, 2, 3, -1);
   const auto actual = sample_env_diffuse(env, normal);
   for (int c=0; c < 3; ++c) {
      CHECK(near(actual[c], expected[c]), "Rotating diffuse coefficients agrees with rotating the normal");
   }
   CHECK(sample_env_diffuse(env, { 0, std::numeric_limits<float>::infinity(), 0 }) IS texel{},
      "Invalid irradiance direction returns black");
   return true;
}

bool test_pyramid_edges(kt::Log &Log)
{
   constexpr int side = 16;
   std::array<float, side * side * 4> image{};
   for (int y=0; y < side; ++y) image[y * side * 4] = 1.0f;
   env_pyramid sphere, panorama;
   CHECK(build_env_pyramid(sphere, image, side, side, { .NeedsPyramid = true }), "Build a sphere pyramid");
   CHECK(build_env_pyramid(panorama, image, side, side, { .Equirectangular = true, .NeedsPyramid = true }),
      "Build a panorama pyramid");

   const auto &level = panorama.Levels[1];
   const std::size_t middle_row = std::size_t(level.Height / 2) * level.Width * 4;
   const std::size_t last_column = std::size_t(level.Width - 1) * 4;
   const auto sphere_mip = sphere.Texels + sphere.Levels[1].Offset;
   const auto panorama_mip = panorama.Texels + level.Offset;
   CHECK(sphere_mip[middle_row + last_column] IS 0, "The sphere kernel clamps at the edges");
   CHECK(panorama_mip[middle_row + last_column] > 0.1f, "The panorama kernel blurs across the longitude seam");
   CHECK(panorama_mip[0] < panorama_mip[middle_row], "The panorama kernel blends towards the row mean near the poles");
   return true;
}

bool test_parallel_pyramid(kt::Log &Log)
{
   constexpr env_options options{ .Equirectangular = true, .NeedsDiffuse = true, .Brightness = 1.5, .Saturation = 0.7 };
   const auto concurrent_rows = [](int, int Height, const auto &Work) {
      if (Height <= 1) Work(0, Height);
      else {
         const int middle = Height / 2;
         std::jthread worker([&] { Work(middle, Height); });
         Work(0, middle);
      }
   };

   for (const auto &[width, height] : { std::pair{ 64, 32 }, { 65, 33 }, { 3, 33 }, { 1, 33 }, { 65, 1 } }) {
      const auto size = std::size_t(width) * height * 4;
      std::vector<float> image(size), texels(size * 3), work(size);
      for (std::size_t i=0; i < size; i += 4) {
         image[i] = float(i % 23) / 23;
         image[i + 1] = float(i % 17) / 17;
         image[i + 2] = float(i % 11) / 11;
      }
      const auto allocate = [&](env_pyramid &Env, std::size_t Count, float *&Work, std::size_t WorkSize) {
         if ((Count > texels.size()) or (WorkSize > work.size())) return false;
         Env.Texels = texels.data();
         Work = work.data();
         return true;
      };
      const auto upload = [&](std::span<float> Rows, int Start, int) {
         std::copy_n(image.data() + std::size_t(Start) * width * 4, Rows.size(), Rows.data());
      };
      env_pyramid expected, actual;
      for (int draw=0; draw < 2; ++draw) {
         CHECK(build_env_pyramid(expected, image, width, height, options), "Build a serial reference");
         CHECK(build_env_pyramid(actual, width, height, options, texels.size() + work.size(), allocate, upload,
            concurrent_rows), "Build a parallel pyramid in reusable storage");
         CHECK((actual.Texels IS texels.data()) and (not actual.OwnedTexels), "The parallel build borrows storage");
         CHECK((actual.FloatCount IS expected.FloatCount) and
            std::equal(actual.Texels, actual.Texels + actual.FloatCount, expected.Texels),
            "Serial and parallel texels agree for a %d x %d image", width, height);
         CHECK(actual.Diffuse IS expected.Diffuse, "Serial and parallel diffuse coefficients agree");
         image[0] = 0.99f;
      }
   }
   return true;
}

//********************************************************************************************************************

constexpr auto serial_rows = [](int Count, auto Work) { Work(0, Count); };

bool test_ao_shapes(kt::Log &Log)
{
   using namespace heightfield_ao;
   constexpr int side = 25, centre = side / 2;
   std::array<float, side * side> heights{}, output;
   const field map{ heights.data(), side, side, side, output.data(), -2, 5 };
   compute_heightfield_ao(map, 0.1, 10, 1, serial_rows);
   CHECK(std::ranges::all_of(output, [](float V) { return V IS 1; }), "Flat height field has no occlusion");

   for (int y=0; y < side; ++y) {
      for (int x=0; x < side; ++x) {
         if ((std::abs(x - centre) >= 4) or (std::abs(y - centre) >= 4)) heights[y * side + x] = 48;
      }
   }
   compute_heightfield_ao(map, 0.1, 3, 1, serial_rows);
   const int floor = centre * side + centre;
   CHECK(output[floor] IS 1.0f, "A short radius does not reach the walls");
   compute_heightfield_ao(map, 0.1, 10, 0.5, serial_rows);
   const float weak = output[floor];
   compute_heightfield_ao(map, 0.1, 10, 1, serial_rows);
   const float strong = output[floor];
   CHECK((weak < 1) and (strong < weak) and (strong > 0), "A pit darkens monotonically with AO strength");
   for (auto &height : heights) height *= 2;
   compute_heightfield_ao(map, 0.1, 10, 1, serial_rows);
   CHECK(output[floor] < strong, "A deeper pit produces more occlusion");
   compute_heightfield_ao(map, 0.1, 10, 0, serial_rows);
   CHECK(output[floor] IS 1.0f, "Zero strength disables AO");

   heights.fill(0);
   for (int y=0; y < side; ++y) heights[y * side + centre] = 96;
   compute_heightfield_ao(map, 0.1, 10, 1, serial_rows);
   CHECK(output[floor] IS 1.0f, "The ridge top has an unobstructed horizon");
   CHECK(output[floor + 1] < 1.0f, "The ridge casts occlusion beside its base");
   return true;
}

bool test_ao_clip_and_rows(kt::Log &Log)
{
   using namespace heightfield_ao;
   constexpr int width = 48, height = 42, stride = width + 3;
   constexpr int crop_x = 3, crop_y = 5, crop_w = 42, crop_h = 34;
   constexpr int halo = 11;
   std::array<float, stride * height> heights{};
   std::array<float, width * height> full, threaded;
   std::array<float, crop_w * crop_h> clipped;

   for (int y=0; y < height; ++y) {
      for (int x=0; x < width; ++x) heights[y * stride + x] = float((x * x + 5 * y + x * y) % 79);
   }
   field map{ heights.data(), stride, width, height, full.data(), -89, -15 };
   compute_heightfield_ao(map, 0.2, 10.25, 1, serial_rows);
   const auto concurrent_rows = [](int Count, auto Work) {
      const int middle = Count / 2;
      std::jthread worker([&] { Work(middle, Count); });
      Work(0, middle);
   };
   map.Output = threaded.data();
   compute_heightfield_ao(map, 0.2, 10.25, 1, concurrent_rows);
   CHECK(std::memcmp(full.data(), threaded.data(), full.size() * sizeof(float)) IS 0,
      "Concurrent and serial rows produce bit-for-bit identical occlusion");

   const field crop{ heights.data() + crop_y * stride + crop_x, stride, crop_w, crop_h, clipped.data(),
      map.SceneX + crop_x, map.SceneY + crop_y };
   compute_heightfield_ao(crop, 0.2, 10.25, 1, concurrent_rows);
   bool has_occlusion = false;
   for (int y=halo; y < crop_h - halo; ++y) {
      const auto a = full.data() + (y + crop_y) * width + crop_x + halo;
      const auto b = clipped.data() + y * crop_w + halo;
      const int count = crop_w - 2 * halo;
      CHECK(std::memcmp(a, b, count * sizeof(float)) IS 0, "Cropped AO differs at row %d", y);
      has_occlusion |= std::ranges::any_of(std::span(b, count), [](float V) { return V < 1; });
   }
   CHECK(has_occlusion, "The crop comparison includes occluded pixels");
   return true;
}

//********************************************************************************************************************
// At normal incidence a white surface isolates each transfer function.  Use unclipped radiance so that a
// sharp highlight cannot pass by saturating the byte output.

bool test_standard_transfer(kt::Log &Log)
{
   using namespace lookup_tests;
   lookup_scene scene;
   CHECK(scene.ready(), "Create material transfer scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto filter = scene.Filter;
   auto white = objFloodFX::create::local(scene.owner());
   auto grazing = objFloodFX::create::local(scene.owner());
   auto light = objLightingFX::create::local(scene.owner());
   CHECK(white and grazing and light and (filter->setPrecision(VFP::HDR) IS ERR::Okay) and
      (white->setColour({ 1, 1, 1, 1 }) IS ERR::Okay), "Create white HDR surface");
   CHECK((light->setType(LT::COMBINED) IS ERR::Okay) and (light->setMaterialModel(LMM::STANDARD) IS ERR::Okay) and
      (light->setInput(white) IS ERR::Okay) and (light->setMix(white) IS ERR::Okay) and
      (light->setFeatures(LFX::NIL) IS ERR::Okay) and (light->setConstant(0) IS ERR::Okay) and
      (light->setDistantLight(0, 90) IS ERR::Okay), "Set facing highlight");

   std::array<float, SIZE * SIZE * 4> samples{};
   constexpr double values[] = { 0, 0.5, 1 };
   constexpr double powers[] = { 2048, 30, 1 };
   for (size_t i=0; i < std::size(values); ++i) {
      CHECK(light->setRoughness(values[i]) IS ERR::Okay, "Set roughness");
      for (double m : values) {
         CHECK(light->setMetalness(m) IS ERR::Okay, "Set metalness");
         for (double r : values) {
            CHECK((light->setReflectivity(r) IS ERR::Okay) and
               (filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay), "Evaluate peak");
            const double expected = r * (0.08 + 0.92 * m) * (powers[i] + 2) / (8 * std::numbers::pi);
            CHECK(std::abs(samples[0] - expected) < 0.00001, "R %g M %g roughness %g expected %g got %g",
               r, m, values[i], expected, samples[0]);
         }
      }
   }

   // A uniform environment returns the diffuse and reflected shares of the same unit of light.
   CHECK((light->setIntensity(0) IS ERR::Okay) and (light->setConstant(1) IS ERR::Okay) and
      (light->setMatcapEffect(white) IS ERR::Okay) and (light->setMatcapMode(MTC::ENVIRONMENT) IS ERR::Okay) and
      (light->setMatcapProjection(MTP::EQUIRECTANGULAR) IS ERR::Okay), "Create white furnace");
   for (double roughness : { 0.0, 0.1, 0.25, 0.38, 0.5, 0.75, 1.0 }) {
      CHECK(light->setRoughness(roughness) IS ERR::Okay, "Set furnace roughness");
      for (double m : values) {
         CHECK((light->setMetalness(m) IS ERR::Okay) and (light->setReflectivity(0.5) IS ERR::Okay) and
            (filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay), "Evaluate white furnace");
         const double expected = 1 - m * (1 - (0.04 + 0.46 * m));
         for (float sample : std::span(samples).first<3>()) {
            CHECK((sample <= 1.0001) and (std::abs(sample - expected) < 0.0001),
               "Furnace M %g roughness %g expected %g got %g", m, roughness, expected, sample);
         }
      }
   }

   CHECK((grazing->setColour({ 1, 0.5f, 0.5f, 1 }) IS ERR::Okay) and
      (light->setNormalMap(grazing) IS ERR::Okay) and (light->setMetalness(0) IS ERR::Okay) and
      (light->setConstant(0) IS ERR::Okay) and (light->setReflectivity(1) IS ERR::Okay) and
      (filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay) and (samples[0] > 0.8),
      "A grazing dielectric must reflect the white environment, got %g", samples[0]);
   CHECK((light->setReflectivity(0) IS ERR::Okay) and (filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay) and
      (samples[0] IS 0) and (samples[1] IS 0) and (samples[2] IS 0), "Zero strength must remove the grazing rim");
   return true;
}

//********************************************************************************************************************
// A red metal has no facing green or blue reflection.  At grazing angles even those channels must fade with coverage.

bool test_standard_coverage(kt::Log &Log)
{
   using namespace lookup_tests;
   lookup_scene scene;
   CHECK(scene.ready(), "Create material coverage scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto filter = scene.Filter;
   auto normal = objFloodFX::create::local(scene.owner());
   auto paint = objFloodFX::create::local(scene.owner());
   auto light = objLightingFX::create::local(scene.owner());
   CHECK(normal and paint and light and (normal->setColour({ 1, 128 / 255.0f, 1, 1 }) IS ERR::Okay) and
      (paint->setColour({ 1, 0, 0, 1 }) IS ERR::Okay), "Create tilted normal and red albedo");
   CHECK((light->setType(LT::COMBINED) IS ERR::Okay) and (light->setMaterialModel(LMM::STANDARD) IS ERR::Okay) and
      (light->setInput(normal) IS ERR::Okay) and (light->setNormalMap(normal) IS ERR::Okay) and
      (light->setMix(paint) IS ERR::Okay) and (light->setFeatures(LFX::NIL) IS ERR::Okay) and
      (light->setConstant(0) IS ERR::Okay) and (light->setReflectivity(1) IS ERR::Okay) and
      (light->setRoughness(1) IS ERR::Okay) and (light->setDistantLight(0, 90) IS ERR::Okay), "Isolate direct light");

   std::array<float, SIZE * SIZE * 4> samples{};
   for (auto precision : { VFP::SDR, VFP::HDR }) {
      CHECK(filter->setPrecision(precision) IS ERR::Okay, "Set coverage precision");
      const bool hdr = precision IS VFP::HDR;
      const double tolerance = hdr ? 1e-6 : 0.501 / 255;
      for (int angle : { 0, 80 }) {
         // Equal X and Z in the map give the requested tilt when X is scaled by tan(angle).
         const double radians = angle * std::numbers::pi / 180;
         CHECK(light->setNormalStrength(std::tan(radians)) IS ERR::Okay, "Set normal angle");
         const double z = std::cos(radians);
         const double lobe = 3 * z / (8 * std::numbers::pi);
         const double grazing = std::pow(1 - z, 5);
         for (double m : { 0.0, 0.5, 1.0 }) {
            CHECK(light->setMetalness(m) IS ERR::Okay, "Set coverage metalness");
            const double glass = (1 - m) * (0.08 + 0.92 * grazing);
            for (double a : { 0.0, 0.25, 0.5, 1.0 }) {
               CHECK((paint->setOpacity(a) IS ERR::Okay) and
                  (filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay), "Evaluate coverage");
               const double coverage = hdr ? a : std::floor(a * 255) / 255;
               const double red = lobe * (glass + m * coverage);
               const double other = lobe * (glass + m * coverage * grazing);
               const double alpha = std::max(coverage, red);
               const double scale = alpha > 0 ? 1 / alpha : 0;
               const double expected[] = { red * scale, other * scale, other * scale, alpha };
               for (int c=0; c < 4; ++c) {
                  CHECK(std::abs(samples[c] - expected[c]) < tolerance,
                     "%s angle %d M %g alpha %g channel %d expected %g got %g",
                     hdr ? "HDR" : "SDR", angle, m, a, c, expected[c], samples[c]);
               }
            }
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// A numerical map covering half the surface distinguishes an invalid sample, an absent sample and a valid zero.

bool test_standard_map_range(kt::Log &Log)
{
   using namespace lookup_tests;
   auto test_class = register_test_class();
   CHECK(test_class.ok(), "Register numerical producer");
   const filter_effect_extension scalar = { {}, filter_surface_format::SCALAR_F32 };
   lookup_scene scene;
   CHECK(scene.ready(), "Create scalar material scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto filter = scene.Filter;
   auto white = objFloodFX::create::local(scene.owner());
   auto map = extLookupTestFX::create::local(scene.owner(), fl::X(0), fl::Y(0), fl::Width(8), fl::Height(SIZE));
   auto light = objLightingFX::create::local(scene.owner());
   CHECK(white and map and light and (filter->setPrecision(VFP::HDR) IS ERR::Okay) and
      (white->setColour({ 1, 1, 1, 1 }) IS ERR::Okay), "Create map inputs");
   map->FilterExtension = &scalar;
   map->DrawRoutine = [](extLookupTestFX *Self) {
      filter_surface_view layout;
      float *data;
      if (auto error = get_numeric_target(Self, layout, data); error != ERR::Okay) return error;
      constexpr float values[] = { -1, 0, 0.5f, 1, 2, std::numeric_limits<float>::quiet_NaN(), 0.25f, 0.75f };
      for (int y=0; y < layout.Height; ++y) {
         auto row = (float *)((uint8_t *)data + std::ptrdiff_t(y) * layout.Stride);
         for (int x=0; x < layout.Width; ++x) row[x] = values[x % std::size(values)];
      }
      return ERR::Okay;
   };
   CHECK((light->setType(LT::COMBINED) IS ERR::Okay) and (light->setMaterialModel(LMM::STANDARD) IS ERR::Okay) and
      (light->setInput(white) IS ERR::Okay) and (light->setMix(white) IS ERR::Okay) and
      (light->setFeatures(LFX::NIL) IS ERR::Okay) and (light->setConstant(0) IS ERR::Okay) and
      (light->setDistantLight(0, 90) IS ERR::Okay) and (light->setMetalness(0.5) IS ERR::Okay), "Set map fallbacks");
   std::array<float, SIZE * SIZE * 4> samples{};
   CHECK(filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay, "Evaluate without maps");
   const float fallback = samples[0];
   auto check_map = [&](auto Setter) {
      CHECK(((light->*Setter)(map) IS ERR::Okay) and (filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay),
         "Evaluate numerical map");
      CHECK((samples[0] IS samples[4]) and (samples[12] IS samples[16]) and (samples[0] != samples[12]),
         "Clamp signed and over-range map values to distinct endpoints");
      CHECK((samples[8] IS fallback) and (samples[20] IS fallback) and (samples[40] IS fallback),
         "Midpoint, NaN and outside must match %g, got %g %g %g", fallback, samples[8], samples[20], samples[40]);
      return (light->*Setter)(nullptr) IS ERR::Okay;
   };
   CHECK(check_map(&objLightingFX::setReflectivityMap), "Reflectivity map range");
   CHECK(check_map(&objLightingFX::setMetallicMap), "Metallic map range");
   CHECK(check_map(&objLightingFX::setRoughnessMap), "Roughness map range");
   return true;
}

//********************************************************************************************************************
// Force both grid shapes on the same graph.  Discard the step cache before each render so that no comparison
// can pass by reading an earlier lighting result.

bool test_tiled_lighting(kt::Log &Log)
{
   constexpr int width = 131, height = 97;
   objBitmap::create bitmap({ fl::Width(width), fl::Height(height), fl::BitsPerPixel(32),
      fl::Flags(BMF::ALPHA_CHANNEL) });
   extVectorScene::create scene({ fl::PageWidth(width), fl::PageHeight(height) });
   CHECK(scene.ok() and bitmap.ok(), "Create lighting scene");
   auto filter = extVectorFilter::create::local(fl::Owner(scene->UID), fl::Units(VUNIT::USERSPACE),
      fl::ColourSpace(VCS::SRGB), fl::X(0), fl::Y(0), fl::Width(width), fl::Height(height));
   CHECK(filter, "Create lighting filter");
   const auto release = kt::Defer([&] { FreeResource(filter); });
   filter->PrimitiveUnits = VUNIT::USERSPACE;
   auto bump = objTurbulenceFX::create::local(fl::Owner(filter->UID));
   auto colour = objTurbulenceFX::create::local(fl::Owner(filter->UID));
   auto light = objLightingFX::create::local(fl::Owner(filter->UID));
   CHECK(bump and colour and light, "Create lighting effects");
   CHECK((bump->setFX(0.073) IS ERR::Okay) and (bump->setFY(0.051) IS ERR::Okay) and
      (colour->setFX(0.037) IS ERR::Okay) and (colour->setFY(0.14) IS ERR::Okay), "Set noise frequencies");
   CHECK((light->setType(LT::COMBINED) IS ERR::Okay) and (light->setScale(28) IS ERR::Okay) and
      (light->setInput(bump) IS ERR::Okay) and (light->setMix(colour) IS ERR::Okay), "Set height and albedo");
   CHECK((light->setDetail(1.8) IS ERR::Okay) and (light->setCavity(0.6) IS ERR::Okay) and
      (light->setAmbient({ 0.3f, 0.4f, 0.2f, 1 }) IS ERR::Okay), "Enable detail and indirect illumination");

   const auto reset = kt::Defer([] { glLightingTileWidth = glLightingTileHeight = 0; });
   std::vector<uint8_t> expected(size_t(bitmap->LineWidth) * height);
   auto compare = [&](CSTRING Label) {
      for (int mode : { 0, 1, 2 }) {
         glLightingTileWidth = mode IS 2 ? 37 : 0;
         glLightingTileHeight = mode ? 29 : 0;
         if (filter->StepCache) filter->SurfaceBytes -= filter->StepCache->clear();
         std::memset(bitmap->Data, 0, expected.size());
         const auto error = filter->renderTo(bitmap.get(), nullptr);
         CHECK(error IS ERR::Okay, "%s mode %d failed with %d", Label, mode, int(error));
         if (not mode) {
            std::memcpy(expected.data(), bitmap->Data, expected.size());
            CHECK(std::ranges::any_of(expected, [](uint8_t V) { return V != 0; }), "%s is empty", Label);
         }
         else for (size_t i=0; i < expected.size(); ++i) {
            CHECK(expected[i] IS bitmap->Data[i], "%s mode %d at %d,%d channel %d expected %d got %d", Label, mode,
               int(i % bitmap->LineWidth / 4), int(i / bitmap->LineWidth), int(i % 4), expected[i], bitmap->Data[i]);
         }
      }
      return true;
   };

   constexpr auto features = LFX::ALL & ~LFX::LOCAL_SHADOWS;
   CHECK(light->setDistantLight(23, 18) IS ERR::Okay, "Set initial light");
   for (auto flags : { LFX::NIL, LFX::DEQUANTISE, LFX::DEQUANTISE_WIDE, features }) {
      CHECK((light->setFeatures(flags) IS ERR::Okay) and compare("features"), "Flags %u", unsigned(flags));
   }
   CHECK((light->setUnitX(2.4) IS ERR::Okay) and (light->setUnitY(2.4) IS ERR::Okay) and
      (light->setWrap(0.37) IS ERR::Okay) and (light->setPenumbra(8) IS ERR::Okay), "Enable blur and wrap");
   for (int azimuth : { 7, 76, 121, 162, 202, 240, 309, 345 }) {
      CHECK((light->setDistantLight(azimuth, 15) IS ERR::Okay) and compare("shadow"), "Azimuth %d", azimuth);
   }
   CHECK((light->addDistantLight(112, 25) IS ERR::Okay) and (light->addDistantLight(224, 12) IS ERR::Okay) and
      (light->setAORadius(128) IS ERR::Okay) and (light->setAOStrength(0.8) IS ERR::Okay) and
      compare("opposing shadows and AO"), "Opposing sweeps");
   LightOptions options{ .Intensity = 0.9, .Range = 87 };
   CHECK((light->setPointLight(69.125, 30.7, 32) IS ERR::Okay) and
      (light->setLightOptions(0, &options) IS ERR::Okay) and compare("point"), "Ranged point");
   CHECK((light->addSpotLight(17.3, 50.3, 25, 48, 30, 0, 2, 55) IS ERR::Okay) and
      (light->setLightOptions(1, &options) IS ERR::Okay) and compare("point and spot"), "Ranged spot");

   CHECK((light->setAORadius(8) IS ERR::Okay) and (light->setResolutionScale(2) IS ERR::Okay) and
      (filter->setOutputMode(VFM::AO) IS ERR::Okay) and compare("AO export"), "Derived AO");
   CHECK(filter->setOutputMode(VFM::NORMAL) IS ERR::Okay, "Select normal export");
   for (auto edge : { FEM::CLAMP, FEM::REPEAT }) {
      CHECK((filter->setNormalEdge(edge) IS ERR::Okay) and compare("normal export"), "Edge %d", int(edge));
   }

   CHECK((filter->setOutputMode(VFM::FINAL) IS ERR::Okay) and (light->setNormalMap(colour) IS ERR::Okay) and
      (light->setOcclusionMap(colour) IS ERR::Okay) and (light->setRoughnessMap(colour) IS ERR::Okay) and
      (light->setMatcapEffect(colour) IS ERR::Okay), "Bind colour maps");
   CHECK(acSetKey(light, "Metalness", std::format("in=#{} min=0 max=1", colour->UID)) IS ERR::Okay,
      "Bind metalness");
   for (double scale : { 0.5, 2.0 }) {
      CHECK(light->setResolutionScale(scale) IS ERR::Okay, "Set scale");
      for (auto method : { VSM::BILINEAR, VSM::BICUBIC }) {
         CHECK(light->setScaleFilter(method) IS ERR::Okay, "Set resampling");
         for (auto mode : { FOM::IMAGE, FOM::HEIGHT }) {
            CHECK((bump->setOutputMode(mode) IS ERR::Okay) and compare("scaled maps"),
               "Scale %g method %d mode %d", scale, int(method), int(mode));
         }
      }
   }
   CHECK((light->setFeatures(LFX::NIL) IS ERR::Okay) and compare("mapped normals"), "Disable Toksvig");
   CHECK((acSetKey(light, "Metalness", "none") IS ERR::Okay) and
      (light->setMaterialModel(LMM::STANDARD) IS ERR::Okay) and (light->setFeatures(features) IS ERR::Okay) and
      (light->setMetallicMap(colour) IS ERR::Okay) and (light->setMetallicChannel(MCH::BLUE) IS ERR::Okay) and
      (light->setReflectivityMap(bump) IS ERR::Okay) and (light->setRoughnessChannel(MCH::GREEN) IS ERR::Okay) and
      compare("standard packed and scalar maps"), "Standard point and spot with scaled maps");
   CHECK((light->setDistantLight(42, 25) IS ERR::Okay) and (light->setResolutionScale(1) IS ERR::Okay) and
      compare("standard single light"), "Standard shadow and AO");

   bitmap->Clip = { 23, 17, 115, 71 };
   if (filter->StepCache) filter->SurfaceBytes -= filter->StepCache->clear();
   std::memset(bitmap->Data, 0, expected.size());
   CHECK(filter->renderTo(bitmap.get(), nullptr) IS ERR::Okay, "Render clipped standard finish");
   for (int y=bitmap->Clip.Top; y < bitmap->Clip.Bottom; ++y) {
      const auto offset = y * bitmap->LineWidth + bitmap->Clip.Left * 4;
      const auto bytes = (bitmap->Clip.Right - bitmap->Clip.Left) * 4;
      CHECK(std::memcmp(expected.data() + offset, bitmap->Data + offset, bytes) IS 0, "Crop differs on row %d", y);
   }
   return true;
}

//********************************************************************************************************************
// Repeat a 2x2 region across both block boundaries.  Adjacent samples alternate between cached blocks.

bool test_repeated_export_blocks(kt::Log &Log)
{
   constexpr int width = 144, height = 48;
   objBitmap::create bitmap({ fl::Width(width), fl::Height(height), fl::BitsPerPixel(32),
      fl::Flags(BMF::ALPHA_CHANNEL) });
   extVectorScene::create scene({ fl::PageWidth(width), fl::PageHeight(height) });
   CHECK(scene.ok() and bitmap.ok(), "Create repeat fixture");
   auto filter = extVectorFilter::create::local(fl::Owner(scene->UID), fl::Units(VUNIT::USERSPACE),
      fl::ColourSpace(VCS::LINEAR_RGB), fl::X(0), fl::Y(0), fl::Width(width), fl::Height(height));
   CHECK(filter, "Create normal export filter");
   const auto release = kt::Defer([&] { FreeResource(filter); });
   filter->PrimitiveUnits = VUNIT::USERSPACE;
   auto bump = objFloodFX::create::local(fl::Owner(filter->UID), fl::X(127), fl::Y(31), fl::Width(2), fl::Height(2));
   CHECK(bump and (bump->setResolutionScale(2) IS ERR::Okay), "Supersample the repeating height");
   CHECK((filter->bindMap(VFM::BUMP, bump, MCH::ALPHA) IS ERR::Okay) and
      (filter->setNormalEdge(FEM::REPEAT) IS ERR::Okay) and (filter->setOutputMode(VFM::NORMAL) IS ERR::Okay),
      "Select repeating normals");
   const auto reset = kt::Defer([] { glLightingTileWidth = glLightingTileHeight = 0; });
   glLightingTileWidth = width;
   glLightingTileHeight = height;
   glLightingExportBlocks = 0;
   CHECK(filter->renderTo(bitmap.get(), nullptr) IS ERR::Okay, "Render the repeating normal map");
   CHECK(glLightingExportBlocks IS 4, "Expected four block loads, got %zu", glLightingExportBlocks);
   for (int y : { 31, 32 }) {
      for (int x : { 127, 128 }) {
         RGB8 pixel;
         bitmap->ReadUCRPixel(bitmap.get(), x, y, &pixel);
         CHECK((pixel.Blue IS 255) and (pixel.Alpha IS 255), "Expected an opaque upright normal at %d,%d", x, y);
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_rotated_tiles(kt::Log &Log)
{
   lookup_tests::lookup_scene scene("rotate(30 8 8)");
   CHECK(scene.ready(), "Create rotated normal fixture");
   auto filter = scene.Filter;
   auto bump = objTurbulenceFX::create::local(scene.owner(), fl::X(2), fl::Y(2), fl::Width(12), fl::Height(12));
   CHECK(bump and (bump->setFX(0.23) IS ERR::Okay) and (bump->setFY(0.12) IS ERR::Okay), "Create bump map");
   CHECK((filter->bindMap(VFM::BUMP, bump, MCH::ALPHA) IS ERR::Okay) and
      (filter->setOutputMode(VFM::NORMAL) IS ERR::Okay), "Export normals");
   const auto reset = kt::Defer([] { glLightingTileWidth = glLightingTileHeight = 0; });
   const size_t bytes = size_t(scene.Bitmap->LineWidth) * scene.Bitmap->Height;
   std::vector<uint8_t> expected(bytes);
   for (double scale : { 1.0, 0.5, 2.0 }) {
      CHECK(bump->setResolutionScale(scale) IS ERR::Okay, "Set rotated producer scale");
      for (auto edge : { FEM::CLAMP, FEM::REPEAT }) {
         CHECK(filter->setNormalEdge(edge) IS ERR::Okay, "Set rotated producer edge");
         glLightingTileWidth = glLightingTileHeight = 0;
         if (filter->StepCache) filter->SurfaceBytes -= filter->StepCache->clear();
         CHECK(scene.draw() IS ERR::Okay, "Draw rotated reference");
         CHECK(scene.alpha(8, 8) > 0, "Rotated reference must be visible");
         std::memcpy(expected.data(), scene.Bitmap->Data, bytes);
         glLightingTileWidth = 7;
         glLightingTileHeight = 5;
         if (filter->StepCache) filter->SurfaceBytes -= filter->StepCache->clear();
         CHECK(scene.draw() IS ERR::Okay, "Draw rotated tiles");
         CHECK(std::memcmp(expected.data(), scene.Bitmap->Data, bytes) IS 0,
            "Rotated export differs at scale %g edge %d", scale, int(edge));
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_lighting_simd_parity(kt::Log &Log)
{
   constexpr int width = 37, height = 23;
   objBitmap::create bitmap({ fl::Width(width), fl::Height(height), fl::BitsPerPixel(32),
      fl::Flags(BMF::ALPHA_CHANNEL) });
   extVectorScene::create scene({ fl::PageWidth(width), fl::PageHeight(height) });
   CHECK(scene.ok() and bitmap.ok(), "Create SIMD lighting parity scene");
   auto filter = extVectorFilter::create::local(fl::Owner(scene->UID), fl::Units(VUNIT::USERSPACE),
      fl::ColourSpace(VCS::LINEAR_RGB), fl::X(0), fl::Y(0), fl::Width(width), fl::Height(height));
   CHECK(filter, "Create SIMD lighting parity filter");
   const auto release = kt::Defer([&] { FreeResource(filter); });
   filter->PrimitiveUnits = VUNIT::USERSPACE;

   auto bump = objTurbulenceFX::create::local(fl::Owner(filter->UID));
   auto albedo = objTurbulenceFX::create::local(fl::Owner(filter->UID));
   auto rough = objTurbulenceFX::create::local(fl::Owner(filter->UID));
   auto refl = objTurbulenceFX::create::local(fl::Owner(filter->UID));
   auto light = objLightingFX::create::local(fl::Owner(filter->UID));
   CHECK(bump and albedo and rough and refl and light, "Create SIMD parity effects");

   CHECK((bump->setFX(0.09) IS ERR::Okay) and (bump->setFY(0.07) IS ERR::Okay) and
      (bump->setOutputMode(FOM::HEIGHT) IS ERR::Okay), "Configure bump");
   CHECK((albedo->setFX(0.06) IS ERR::Okay) and (albedo->setFY(0.11) IS ERR::Okay), "Configure albedo");
   CHECK((rough->setFX(0.13) IS ERR::Okay) and (rough->setFY(0.08) IS ERR::Okay) and
      (rough->setOutputMode(FOM::HEIGHT) IS ERR::Okay), "Configure roughness");
   CHECK((refl->setFX(0.05) IS ERR::Okay) and (refl->setFY(0.09) IS ERR::Okay) and
      (refl->setOutputMode(FOM::HEIGHT) IS ERR::Okay), "Configure reflectivity");

   CHECK((light->setType(LT::COMBINED) IS ERR::Okay) and (light->setMaterialModel(LMM::STANDARD) IS ERR::Okay) and
      (light->setScale(42) IS ERR::Okay) and (light->setInput(bump) IS ERR::Okay) and
      (light->setMix(albedo) IS ERR::Okay) and (light->setRoughnessMap(rough) IS ERR::Okay) and
      (light->setReflectivityMap(refl) IS ERR::Okay) and (light->setWrap(0.12) IS ERR::Okay) and
      (light->setAmbient({ 0.2f, 0.25f, 0.15f, 1.0f }) IS ERR::Okay), "Configure standard lighting");

   CHECK((light->setDistantLight(348, 63) IS ERR::Okay) and
      (light->addDistantLight(224, 58) IS ERR::Okay) and
      (light->addPointLight(29.5, 11.25, 22.0) IS ERR::Okay), "Configure three-light rig");
   LightOptions fill_opts{ .Intensity = 0.25, .Range = 0 };
   LightOptions point_opts{ .Intensity = 0.65, .Range = 28.0 };
   CHECK((light->setLightOptions(1, &fill_opts) IS ERR::Okay) and
      (light->setLightOptions(2, &point_opts) IS ERR::Okay), "Configure light options");

   const auto reset = kt::Defer([] {
      glLightingTileWidth = glLightingTileHeight = 0;
      glLightingDisableSIMD.store(false, std::memory_order_relaxed);
   });

   const size_t bytes = size_t(bitmap->LineWidth) * height;
   std::vector<uint8_t> scalar_buf(bytes), simd_buf(bytes), tiled_buf(bytes);

   for (auto space : { VCS::LINEAR_RGB, VCS::SRGB }) {
      CHECK(filter->setColourSpace(space) IS ERR::Okay, "Set colour space %d", int(space));
      for (int tiled : { 0, 1 }) {
         glLightingTileWidth = tiled ? 11 : 0;
         glLightingTileHeight = tiled ? 9 : 0;

         glLightingDisableSIMD.store(true, std::memory_order_relaxed);
         if (filter->StepCache) filter->SurfaceBytes -= filter->StepCache->clear();
         std::memset(bitmap->Data, 0, bytes);
         CHECK(filter->renderTo(bitmap.get(), nullptr) IS ERR::Okay, "Scalar draw");
         std::memcpy(scalar_buf.data(), bitmap->Data, bytes);

         glLightingDisableSIMD.store(false, std::memory_order_relaxed);
         if (filter->StepCache) filter->SurfaceBytes -= filter->StepCache->clear();
         std::memset(bitmap->Data, 0, bytes);
         CHECK(filter->renderTo(bitmap.get(), nullptr) IS ERR::Okay, "SIMD draw");
         std::memcpy(simd_buf.data(), bitmap->Data, bytes);

         for (size_t i = 0; i < bytes; ++i) {
            const int delta = std::abs(int(scalar_buf[i]) - int(simd_buf[i]));
            CHECK(delta <= 1, "SIMD parity space=%d tiled=%d at %d,%d ch %d: scalar=%d simd=%d",
               int(space), tiled, int((i % bitmap->LineWidth) / 4), int(i / bitmap->LineWidth), int(i % 4),
               scalar_buf[i], simd_buf[i]);
         }

         if (not tiled) tiled_buf = simd_buf;
         else CHECK(std::memcmp(tiled_buf.data(), simd_buf.data(), bytes) IS 0,
            "SIMD tiled vs full mismatch in space=%d", int(space));
      }
   }
   return true;
}

} // namespace

void filter_lighting_env_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterLightingEnvTests");
   for (auto test : { test_projection, test_rotation, test_exposure_and_energy, test_sharp_view, test_cache_options,
         test_blur_and_diffuse, test_pyramid_edges, test_parallel_pyramid }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

void filter_lighting_ao_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterLightingAOTests");
   for (auto test : { test_ao_shapes, test_ao_clip_and_rows }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

void filter_lighting_tile_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterLightingTileTests");
   for (auto test : { test_standard_transfer, test_standard_coverage, test_standard_map_range, test_tiled_lighting,
         test_repeated_export_blocks, test_rotated_tiles, test_lighting_simd_parity }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
