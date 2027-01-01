#include "filter_diffusion.h"
#include "unit_filter_check.h"

namespace {

filter_map_view diffusion_test_map(std::span<const float> Values, int Height = 1)
{
   const int width = int(Values.size()) / Height;
   filter_map_view view;
   view.Source = { .Data = (const uint8_t *)Values.data(), .Width = width, .Height = Height,
      .Stride = int(width * sizeof(float)), .OriginX = 7, .OriginY = 9, .Valid = { 0, 0, width, Height },
      .Format = filter_surface_format::SCALAR_F32 };
   view.Contract.Kind = filter_input_kind::SCALAR_MAP;
   view.ParameterBounds = { 0, 0, width, Height };
   return view;
}

//********************************************************************************************************************

bool test_diffusion_screening(kt::Log &Log)
{
   std::vector<diffusion::DiffusionSolverLevel<1>> pyramid(1);
   pyramid.reserve(2);
   auto &fine = pyramid.front();
   CHECK(fine.resize(2, 1, true), "Could not initialise a two-pixel grid");
   fine.solution = { 0, 1 };
   filter_diffusion::constraints settings {};
   settings.Radius.Constant = 2;
   settings.build(fine, false);
   CHECK((fine.wx[0] IS 1) and (fine.wdir[0] IS 0.25f) and (fine.rhs[1] IS -0.25f), "Screening terms");
   CHECK(diffusion::diffusion_solve_multigrid(pyramid) >= 0, "Screened solve");
   CHECK((std::abs(fine.solution[0] - 4.0f / 9) < 1e-6f) and (std::abs(fine.solution[1] - 5.0f / 9) < 1e-6f),
      "Two-pixel screened solution");

   fine.solution = { 0, 1 };
   settings.Radius.Constant = 12;
   settings.build(fine, false);
   CHECK(diffusion::diffusion_solve_multigrid(pyramid) >= 0, "Weak screening");
   CHECK(std::abs(fine.solution[0] - 144.0f / 289) < 1e-5f, "Weak screening must retain the mean");

   const float radius[] = { 0, 1 };
   const float strength[] = { 0.75f, 0 };
   const float mask[] = { 1, 0.25f };
   settings.OriginX = 7;
   settings.OriginY = 9;
   settings.Mask = diffusion_test_map(mask);
   settings.Radius = { .Map = diffusion_test_map(radius), .Max = 2, .Bound = true };
   settings.Strength = { .Map = diffusion_test_map(strength), .Max = 1, .Bound = true };
   settings.Threshold = 0.5;
   settings.Sharpness = 2;
   fine.solution = { 0, 1 };
   settings.build(fine, false);
   CHECK((fine.mask[0] IS 255) and (fine.wdir[1] IS 0.0625f), "Mapped zero radius and mask fidelity");
   CHECK(std::abs(fine.wx[0] - 0.4f) < 1e-6f, "Modulated WLS conductance");
   for (double sharpness : { 1.0, 1.2, 2.0, 4.0 }) {
      settings.Sharpness = sharpness;
      settings.build(fine, false);
      const double weight = 1 / (1 + std::pow(2.0, sharpness));
      CHECK(std::abs(fine.wx[0] - std::lerp(1.0, weight, 0.75)) < 1e-6, "Sharpness %g", sharpness);
   }
   return true;
}

//********************************************************************************************************************

bool test_diffusion_weak_screening(kt::Log &Log)
{
   constexpr int width = 16, count = width * width;
   std::array<float, count> mask;
   mask.fill(144.0f / 16777216);
   for (double radius : { 12.0, 3500.0, 4096.0, 20000.0, 1.0e8 }) {
      std::vector<diffusion::DiffusionSolverLevel<1>> pyramid(1);
      CHECK(pyramid[0].resize(width, width, true), "Could not initialise a screened grid");
      filter_diffusion::constraints settings {};
      settings.OriginX = 7;
      settings.OriginY = 9;
      if (radius IS 12) settings.Mask = diffusion_test_map(mask, width);
      settings.Radius.Constant = radius;
      for (int i = 0; i < count; i++) pyramid[0].solution[i] = i % width < width / 2 ? 1 : 0;
      settings.build(pyramid[0], false);
      CHECK(diffusion::diffusion_solve_multigrid(pyramid) >= 0, "Weakly screened solve");
      for (float value : pyramid[0].solution) {
         CHECK(std::abs(value - 0.5f) < 1e-5f, "Radius %g lost the step mean: %g", radius, value);
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_diffusion_small_grid(kt::Log &Log)
{
   std::vector<diffusion::DiffusionSolverLevel<1>> pyramid(1);
   CHECK(pyramid[0].resize(4, 4), "Could not initialise the small grid");
   pyramid[0].solution[0] = 1;
   pyramid[0].mask[0] = 255;
   pyramid[0].row_has_rhs.resize(4);
   CHECK(diffusion::diffusion_solve_multigrid(pyramid) >= 0, "One-pin solve");
   for (float value : pyramid[0].solution) {
      CHECK(std::abs(value - 1) < 1e-5f, "A corner pin must fill the grid: %g", value);
   }

   // Reusing a level with a new source must invalidate the previous homogeneous row flags.
   pyramid[0].rhs[5] = 0.25f;
   CHECK(diffusion::diffusion_solve_multigrid(pyramid) >= 0, "Changed source solve");
   CHECK(diffusion::diffusion_max_residual(pyramid[0]) < 1e-5f, "Changed source was skipped");

   CHECK(pyramid[0].resize(33, 13), "Could not initialise the fixed grid");
   std::ranges::fill(pyramid[0].mask, 255);
   CHECK(diffusion::diffusion_solve_multigrid(pyramid) IS 0, "All fixed samples must bypass the solve");
   CHECK(pyramid.size() IS 1, "An all-fixed grid must not allocate coarse levels");
   return true;
}

//********************************************************************************************************************

bool test_diffusion_inpaint(kt::Log &Log)
{
   std::vector<diffusion::DiffusionSolverLevel<1>> pyramid(1);
   const float mask[] = { 1, 0, 0, 0, 1 };
   const float barrier[] = { 0, 0, 1, 0, 0 };
   filter_diffusion::constraints settings {};
   settings.Inpaint = true;
   settings.OriginX = 7;
   settings.OriginY = 9;
   settings.MaskThreshold = 0.5;
   settings.Mask = diffusion_test_map(mask);
   CHECK(pyramid[0].resize(5, 1), "Could not initialise a scalar strip");
   pyramid[0].solution = { INVALID_FILTER_SAMPLE, 0, 0, 0, -1 };
   settings.build(pyramid[0], false);
   CHECK((pyramid[0].mask[0] IS 0) and (pyramid[0].solution[0] IS 0), "A mask cannot pin an invalid sample");
   CHECK(diffusion::diffusion_solve_multigrid(pyramid) >= 0, "Negative scalar fill");
   CHECK(std::abs(pyramid[0].solution[0] + 1) < 1e-4f, "A finite negative seed should fill the strip");

   settings.Barrier = diffusion_test_map(barrier);
   for (float strength : { 1.0f, 0.5f, 0.0f }) {
      CHECK(pyramid[0].resize(5, 1, true), "Could not initialise a strip");
      pyramid[0].solution = { 0, 0, 0.75f, 0, 1 };
      settings.Strength.Constant = strength;
      settings.build(pyramid[0], false);
      CHECK((pyramid[0].wx[1] IS 1 - strength) and (pyramid[0].wx[2] IS 1 - strength), "Incident faces");
      CHECK(diffusion::diffusion_solve_multigrid(pyramid) >= 0, "Inpaint solve");
      const auto &values = pyramid[0].solution;
      if (strength IS 1) {
         CHECK((values[1] IS 0) and (values[2] IS 0.75f) and (values[3] IS 1), "Sealed barrier");
      }
      else {
         const float expected = strength ? 1.0f / 6 : 0.25f;
         CHECK(std::abs(values[1] - expected) < 1e-5f, "Partially conducting barrier");
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_diffusion_colour(kt::Log &Log)
{
   for (bool lab : { false, true }) {
      const filter_diffusion::colour_space space { true, lab };
      float pixel[4];
      space.prepare(pixel, 4, -0.5f, 0.125f, 0.25f);
      const auto colour = space.straight(pixel, true);
      CHECK((std::abs(colour.r - 4) < 1e-5) and (std::abs(colour.g + 0.5) < 1e-5) and (colour.a IS 0.25),
         "Linear HDR round trip through premultiplication");
      space.prepare(pixel, 4, INVALID_FILTER_SAMPLE, 3, 0);
      const auto clear = space.straight(pixel, false);
      CHECK((clear.r IS 0) and (clear.g IS 0) and (clear.b IS 0) and (clear.a IS 0), "Hidden colour");
   }

   diffusion::DiffusionSolverLevel<4> fine;
   CHECK(fine.resize(3, 1), "Could not initialise a guide");
   fine.solution[4] = 1;
   float temp[12];
   filter_diffusion::smooth_guide(fine, temp, 1, FEM::CLAMP, nullptr);
   CHECK((fine.rhs[0] > 0) and (fine.rhs[0] IS fine.rhs[8]) and (fine.rhs[4] > fine.rhs[0]), "Guide symmetry");
   CHECK((fine.rhs[1] IS 0) and (fine.solution[4] IS 1), "Guide must preserve channels and the sharp input");
   return true;
}

//********************************************************************************************************************

bool test_diffusion_guide(kt::Log &Log)
{
   using namespace filter_diffusion;
   diffusion::DiffusionSolverLevel<1> fine;
   constexpr int width = 257, centre = width / 2;
   CHECK(fine.resize(width, 1), "Could not initialise a scalar guide");
   float temp[width];
   for (double sigma : { 1.0, 3.0, 3.25, 16.0, 32.0 }) {
      std::ranges::fill(fine.solution, 0.0f);
      fine.solution[centre] = 1;
      fine.solution[0] = INVALID_FILTER_SAMPLE;
      const double response = smooth_guide(fine, temp, sigma, FEM::CLAMP, nullptr);
      double mass = 0, variance = 0;
      for (int x = 0; x < width; x++) {
         mass += fine.rhs[x];
         variance += double(fine.rhs[x]) * (x - centre) * (x - centre);
      }
      CHECK(std::isnan(fine.solution[0]) and (std::abs(mass - 1) < 1e-6), "Keep holes out of the guide");
      CHECK(std::abs(variance / (sigma * sigma) - 1) < 1e-6, "Guide variance at sigma %g", sigma);
      CHECK(std::abs(response - fine.rhs[centre] - fine.rhs[centre + 1]) < 1e-7, "Step response at sigma %g", sigma);
   }

   CHECK(fine.resize(3, 1), "Could not initialise a narrow guide");
   fine.solution = { 1, 2, 6 };
   for (auto edge : { FEM::CLAMP, FEM::REPEAT, FEM::MIRROR, FEM::TRANSPARENT }) {
      smooth_guide(fine, temp, MAX_AXIS, edge, nullptr);
      const double expected = edge IS FEM::TRANSPARENT ? 0 : edge IS FEM::CLAMP ? 3.5 : 3;
      for (float value : fine.rhs) {
         CHECK(std::abs(value - expected) < 0.002, "Large guide on a narrow strip, edge mode %d", int(edge));
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_diffusion_transfer(kt::Log &Log)
{
   using namespace filter_diffusion;
   const colour_space space { true, false };
   for (int i = 0; i <= 65535; i++) {
      const double value = i / 65535.0;
      CHECK(space.encode(value) IS srgb_transfer::encode_byte(value), "sRGB rounding at sample %d", i);
   }

   objBitmap::create bitmap({ fl::Width(2), fl::Height(1), fl::BitsPerPixel(32), fl::Flags(BMF::ALPHA_CHANNEL) });
   CHECK(bitmap.ok(), "Bitmap creation failed");
   const int alpha = bitmap->ColourFormat->AlphaPos >> 3;
   std::fill_n(bitmap->Data, 8, 128);
   bitmap->Data[4 + alpha] = 0;
   filter_map_view map;
   map.Source = { .Bitmap = bitmap.get(), .Data = bitmap->Data, .Width = 2, .Height = 1,
      .Stride = bitmap->LineWidth, .OriginX = 7, .OriginY = 9, .Valid = { 0, 0, 2, 1 } };
   map.Contract = { .Kind = filter_input_kind::SCALAR_MAP, .XChannel = filter_map_channel::LUMINANCE,
      .Transfer = filter_map_transfer::LINEAR, .TransparentFallback = true };
   const map_reader read(map);
   CHECK(read.UseLUT and (read(7, 9) IS map.sample(7.5, 9.5)[0]), "Linear luminance lookup");
   CHECK((read(8, 9) IS 0) and (read(6, 9) IS 0), "Transparent and out-of-bounds fallbacks");
   map.Contract.Interpolation = filter_interpolation::BILINEAR;
   CHECK(map.sample(8, 9.5, read.LUT.data()) IS map.sample(8, 9.5), "Bilinear lookup");
   return true;
}

//********************************************************************************************************************

// Compare the fused sweeps with separate full-grid passes. Odd dimensions leave both SIMD tails
// and an incomplete restriction block. Exercise both the fine stencil and parallel Galerkin sweeps.

template <int Channels>
bool check_diffusion_sweeps(kt::Log &Log, BS::thread_pool<> &Pool, bool Coarsen)
{
   using namespace diffusion;
   const int width = Coarsen ? 517 : 259, height = Coarsen ? 513 : 257;
   DiffusionSolverLevel<Channels> fine, coarse;
   CHECK(fine.resize(width, height), "Could not initialise a diffusion grid");
   for (int i = 0; i < width * height; i++) {
      if ((i % 29) IS 0) fine.mask[i] = 255;
      for (int c = 0; c < Channels; c++) {
         fine.solution[i * Channels + c] = float((i * 37 + c) % 251) / 250;
         if (not ((i / width) % 13)) fine.rhs[i * Channels + c] = float(c + 1) / 73;
      }
   }
   if (Coarsen) {
      CHECK(diffusion_coarsen_galerkin(fine, coarse, false, &Pool), "Could not build the Galerkin stencil");
      diffusion_restrict_residual(fine, coarse, &Pool);
      fine = std::move(coarse);
   }
   CHECK(diffusion_coarsen_galerkin(fine, coarse, false), "Could not coarsen the diffusion grid");
   auto reference = fine;
   auto restricted = coarse;
   if (not Coarsen) {
      fine.row_has_rhs.resize(height);
      for (int y = 0; y < height; y++) fine.row_has_rhs[y] = not (y % 13);
   }

   diffusion_smooth_rbgs(reference, DIFFUSION_PRE_SMOOTH);
   diffusion_restrict_residual(reference, restricted);
   diffusion_sweep_band<false>(fine, coarse, &Pool);
   CHECK(fine.solution IS reference.solution, "Pre-smoothing changed the %d-channel solution", Channels);
   CHECK(coarse.rhs IS restricted.rhs, "Restriction changed the %d-channel residual", Channels);

   coarse.solution = coarse.rhs;
   const float expected = diffusion_prolongate<DiffusionProlongation::ADD_AND_MEASURE>(coarse, reference,
      nullptr, DIFFUSION_PROLONG_OVERRELAX);
   diffusion_smooth_rbgs(reference, DIFFUSION_POST_SMOOTH);
   const float update = diffusion_sweep_band<true>(fine, coarse, &Pool);
   CHECK(update IS (Coarsen ? 0 : expected), "Incorrect maximum correction for %d channels", Channels);
   CHECK(fine.solution IS reference.solution, "Post-smoothing changed the %d-channel solution", Channels);
   return true;
}

//********************************************************************************************************************

bool test_diffusion_sweeps(kt::Log &Log)
{
   BS::thread_pool<> pool(3);
   for (bool coarsen : { false, true }) {
      if (not check_diffusion_sweeps<1>(Log, pool, coarsen)) return false;
      if (not check_diffusion_sweeps<4>(Log, pool, coarsen)) return false;
   }
   return true;
}

//********************************************************************************************************************

bool test_diffusion_coarse_solve(kt::Log &Log)
{
   using namespace diffusion;
   DiffusionSolverLevel<4> fine, coarse;
   CHECK(fine.resize(8, 8), "Could not initialise the coarse solve test");
   DiffusionCholesky factor;
   CHECK(diffusion_coarsen_galerkin(fine, coarse, false), "Could not coarsen a floating grid");
   CHECK(not factor.prepare(coarse), "Unanchored grids must fall back to relaxation");
   fine.mask[0] = 255;
   CHECK(diffusion_coarsen_galerkin(fine, coarse, false), "Could not coarsen a one-pin grid");
   CHECK(not factor.prepare(coarse), "A weakly anchored grid must keep its original relaxation");

   // One fixed child per aggregate and one completely fixed block.
   for (int y = 0; y < 8; y += 2) {
      for (int x = 0; x < 8; x += 2) fine.mask[8 * y + x] = 255;
   }
   fine.mask[1] = fine.mask[8] = fine.mask[9] = 255;
   CHECK(diffusion_coarsen_galerkin(fine, coarse, false), "Could not coarsen a pinned grid");
   CHECK(factor.prepare(coarse), "Expected a direct solve on a well anchored grid");
   for (int i = 0; i < 64; i++) coarse.rhs[i] = float(i % 13) / 13;
   factor.solve(coarse);
   CHECK(diffusion_max_residual(coarse) < 1e-6f, "Incorrect coarse correction");
   for (int c = 0; c < 4; c++) CHECK(not coarse.solution[c], "Fixed block received a correction");
   return true;
}

//********************************************************************************************************************

bool test_diffusion_parallel(kt::Log &Log)
{
   using namespace filter_diffusion;
   constexpr int width = 259, height = 257, count = width * height;
   diffusion::DiffusionSolverLevel<4> fine;
   CHECK(fine.resize(width, height), "Could not initialise a parallel guide");
   for (int i = 0; i < count * 4; i++) fine.solution[i] = float((i * 37) % 251) / 250;

   BS::thread_pool<> pool(3);
   std::vector<float> temp(count * 4);
   std::vector<edge_sample> samples(count);
   std::vector<uint8_t> flags(count);
   std::vector<int> queue(count);
   const edge_field field { width, height, FEM::MIRROR, samples, flags };
   for (double sigma : { 1.0, 6.25 }) {
      auto run = [&](BS::thread_pool<> *Pool) {
         const auto response = smooth_guide(fine, temp.data(), sigma, field.Edge, Pool);
         field.detect<4>(fine.rhs.data(), response, {}, 0, 0, Pool);
         return field.link(0.01, 0.4, queue, Pool);
      };
      CHECK(run(nullptr), "No serial crests at sigma %g", sigma);
      const auto guide = fine.rhs;
      const auto crests = flags;
      CHECK(run(&pool), "No parallel crests at sigma %g", sigma);
      CHECK((guide IS fine.rhs) and (crests IS flags), "Worker boundaries changed the result at sigma %g", sigma);
   }
   return true;
}

//********************************************************************************************************************

bool check_diffusion_slab(kt::Log &Log, int Width, int Height, int Strip, BS::thread_pool<> *Pool)
{
   using namespace filter_diffusion;
   const int count = Width * Height;
   std::vector<uint8_t> slab(workspace_bytes<4>(Width, Height, true));
   std::pmr::monotonic_buffer_resource workspace(slab.data(), slab.size(), std::pmr::null_memory_resource());
   std::vector<level<4>> pyramid;
   auto &fine = pyramid.emplace_back(&workspace);
   CHECK(fine.resize(Width, Height, true), "Could not initialise bounded storage");
   for (int i = 0; i < count; i++) {
      const int x = i % Width;
      fine.wx[i] = (x % Strip) IS Strip - 1 ? 0 : 1;
      fine.wy[i] = 1;
      if ((x % Strip) IS 0) {
         fine.mask[i] = 255;
         fine.solution[4 * i] = float(x) / Width;
      }
   }
   std::span<int> queue { (int *)(slab.data() + slab.size() - count * sizeof(int)), count };
   CHECK(diffusion::diffusion_solve_multigrid(pyramid, Pool, queue) >= 0, "Repeated domain solves");
   for (int x = 0; x < Width; x++) {
      CHECK(std::abs(pyramid[0].solution[4 * x] - float(x - x % Strip) / Width) < 1e-4f, "Domain %d", x / Strip);
   }
   return true;
}

//********************************************************************************************************************

bool test_diffusion_workspace(kt::Log &Log)
{
   using namespace filter_diffusion;
   // Exercise an allocator rebind of the kind used for iterator proxies in debug standard libraries.
   alignas(float) uint8_t storage[sizeof(float)];
   std::pmr::monotonic_buffer_resource workspace(storage, sizeof(storage), std::pmr::null_memory_resource());
   plane_allocator<float> planes(&workspace);
   std::allocator_traits<decltype(planes)>::rebind_alloc<void *> metadata(planes);
   auto proxy = metadata.allocate(1);
   metadata.deallocate(proxy, 1);
   level<1>::floats pixels(1, planes);
   CHECK((void *)pixels.data() IS storage, "Only pixel data may consume the bounded workspace");

   BS::thread_pool<> pool(4);
   CHECK(check_diffusion_slab(Log, 41, 17, 8, nullptr), "Serial domain scratch");
   CHECK(check_diffusion_slab(Log, 273, 241, 23, &pool), "Concurrent domain scratch");
   CHECK(workspace_bytes<4>(2560, 1440, true) < MAX_FILTER_SURFACE_BYTES, "Weighted workspace exceeds budget");
   CHECK(workspace_bytes<4>(4096, 4096, false) > MAX_FILTER_SURFACE_BYTES, "Oversized workspace must be refused");
   return true;
}

//********************************************************************************************************************

bool test_diffusion_fragmented(kt::Log &Log)
{
   using namespace filter_diffusion;
   constexpr int width = 4 * 17, height = 128, count = width * height;
   std::vector<uint8_t> slab(workspace_bytes<1>(width, height, true));
   std::pmr::monotonic_buffer_resource workspace(slab.data(), slab.size(), std::pmr::null_memory_resource());
   std::vector<level<1>> pyramid;
   auto &fine = pyramid.emplace_back(&workspace);
   CHECK(fine.resize(width, height, true), "Could not initialise the fragmented grid");
   for (int i = 0; i < count; i++) {
      const int x = i % width;
      fine.wx[i] = x % 4 < 2 ? 1 : 0;
      fine.wy[i] = x % 4 IS 3 ? 0 : 1;
      if ((i < width) and (x % 4 != 3)) {
         fine.mask[i] = 255;
         fine.solution[i] = x / 4 % 2 ? -1 : 1;
      }
   }
   std::span<int> queue { (int *)(slab.data() + slab.size() - count * sizeof(int)), count };
   CHECK(diffusion::diffusion_solve_multigrid(pyramid, nullptr, queue) >= 0, "Fragmented inpaint solve");
   for (int i = 0; i < count; i++) {
      const int x = i % width;
      const float expected = x % 4 IS 3 ? 0 : x / 4 % 2 ? -1 : 1;
      CHECK(std::abs(pyramid[0].solution[i] - expected) < 1e-4f, "Incomplete strip fill at %d", i);
   }
   return true;
}

//********************************************************************************************************************

bool test_diffusion_crests(kt::Log &Log)
{
   using namespace filter_diffusion;
   constexpr int width = 17, height = 7, count = width * height;
   std::array<edge_sample, count> samples {};
   std::array<uint8_t, count> flags;
   std::array<int, count> queue;
   std::array<float, count> coverage;
   const edge_field field { width, height, FEM::CLAMP, samples, flags };
   std::vector<diffusion::DiffusionSolverLevel<1>> pyramid(1);
   CHECK(pyramid[0].resize(width, height), "Could not initialise the step");
   for (int i = 0; i < count; i++) pyramid[0].solution[i] = (i % width >= 8) ? 1 : 0;

   field.detect<1>(pyramid[0].solution.data(), 1, {}, 0, 0, nullptr);
   CHECK(field.link(0.9, 0.4, queue), "Unit step not found");
   CHECK(std::ranges::count(flags, 1) IS height, "Suppress the second half of a two-pixel plateau");
   CHECK(field.deposit(pyramid[0], 1.5, false, coverage), "No side constraints");
   CHECK((pyramid[0].rhs[6] IS 0.5f) and (pyramid[0].rhs[8] IS -0.5f), "Signed central divergence");
   CHECK(diffusion::diffusion_solve_multigrid(pyramid) >= 0, "Step reconstruction");
   for (int i = 0; i < count; i++) {
      const int x = i % width;
      const float expected = x < 7 ? 0 : x IS 7 ? 0.5f : 1;
      CHECK(std::abs(pyramid[0].solution[i] - expected) < 1e-4f, "Reconstructed step at %d", i);
   }

   for (int i = 0; i < count; i++) pyramid[0].solution[i] = (i % width IS 8) ? 1 : 0;
   field.detect<1>(pyramid[0].solution.data(), 1, {}, 0, 0, nullptr);
   CHECK(field.link(0.5, 0.4, queue), "Isolated line not found");
   CHECK(field.reach(7, 3, 1, 0, 5) IS 1, "Stop before crossing a thin line");

   samples.fill({ 1, 0, 0 });
   samples[3] = { 1, 0, 1 };
   samples[width + 4] = samples[2 * width + 4] = samples[11] = { 1, 0, 0.4f };
   CHECK(field.link(0.8, 0.4, queue), "Hysteresis needs the strong seed");
   CHECK(flags[2 * width + 4] and not flags[11], "Link weak crests diagonally and discard unconnected ones");
   return true;
}

//********************************************************************************************************************

bool test_diffusion_lab_edges(kt::Log &Log)
{
   using namespace filter_diffusion;
   constexpr int width = 17;
   std::array<edge_sample, width> samples;
   std::array<uint8_t, width> flags;
   std::array<int, width> queue;
   std::array<float, width> coverage;
   const edge_field field { width, 1, FEM::CLAMP, samples, flags };
   const colour_space space { true, true };
   std::vector<diffusion::DiffusionSolverLevel<4>> pyramid(1);
   CHECK(pyramid[0].resize(width, 1), "Could not initialise OKLab strip");
   for (int i = 0; i < width; i++) {
      space.prepare(pyramid[0].solution.data() + 4 * i, i < 8 ? 1 : 0, 0, i < 8 ? 0 : 1, 1);
   }
   const auto &input = pyramid[0].solution;
   const float a = (input[1] + input[4 * 16 + 1]) * 0.5f;
   const float b = (input[2] + input[4 * 16 + 2]) * 0.5f;
   field.detect<4>(input.data(), 1, {}, 0, 0, nullptr);
   CHECK(field.link(0.08, 0.4, queue) and flags[7], "Colour step not found");
   CHECK(field.deposit(pyramid[0], 1.5, false, coverage), "No OKLab side constraints");
   CHECK(diffusion::diffusion_solve_multigrid(pyramid) >= 0, "OKLab reconstruction");
   const auto mid = pyramid[0].solution.data() + 4 * 7;
   CHECK((std::abs(mid[1] - a) < 1e-4f) and (std::abs(mid[2] - b) < 1e-4f) and
      (std::hypot(mid[1], mid[2]) > 0.1f), "Preserve the OKLab midpoint chroma");
   return true;
}

//********************************************************************************************************************

// Compare a decimated RGBA level with a scalar separable convolution.  The odd dimensions exercise
// the last unpaired texel, clamped borders, short strips and wrapping of the vertical ring.

bool test_diffusion_gaussian_level(kt::Log &Log)
{
   constexpr int width = 47, height = 23;
   diffusion::GaussianLevel source { width, height, 1, 1, std::vector<float>(width * height * 4) };
   for (size_t i = 0; i < source.pixels.size(); i++) source.pixels[i] = float((i * 73) % 191) / 190;

   const diffusion::AxisPass x(8, 1, 1), y(8, 0.75, 1);
   const auto wx = diffusion::gaussian_kernel(x), wy = diffusion::gaussian_kernel(y);
   diffusion::GaussianLevel result;
   CHECK(diffusion::filter_level(source, result, x, y), "Gaussian convolution failed");
   CHECK((result.width IS 24) and (result.height IS height), "Only the horizontal axis should decimate");
   for (int row = 0; row < result.height; row++) {
      for (int col = 0; col < result.width; col++) {
         for (int c = 0; c < 4; c++) {
            float sum = 0;
            for (int j = -y.radius; j <= y.radius; j++) {
               const int sy = std::clamp(row + j, 0, height - 1);
               float horizontal = 0;
               for (int i = -x.radius; i <= x.radius; i++) {
                  const int sx = std::clamp(col * 2 + i, 0, width - 1);
                  horizontal += source.pixels[4 * (sy * width + sx) + c] * wx[i + x.radius];
               }
               sum += horizontal * wy[j + y.radius];
            }
            const float actual = result.pixels[4 * (row * result.width + col) + c];
            CHECK(actual IS sum, "Gaussian sample (%d, %d) channel %d", col, row, c);
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Exercise the representable floats immediately around each variance threshold.  A uniform field
// needs no radius array, including at zero, and each output must be written exactly once.

bool test_diffusion_blur_intervals(kt::Log &Log)
{
   constexpr int width = 37, height = 17, count = width * height;
   const diffusion::Grid grid { width, height, 0, 0, 1, 0.625, 8 };
   std::vector<float> values { 0, 1 };
   for (double v = 1; v < 64; v *= 2) {
      const float t = float(std::sqrt(v) / grid.cap);
      values.push_back(std::nextafter(t, 0.0f));
      values.push_back(t);
      values.push_back(std::nextafter(t, 1.0f));
   }

   std::vector<float> input(count), radii(count), result(count);
   for (int i = 0; i < count; i++) {
      input[i] = float(i % 13) / 12;
      radii[i] = values[i % values.size()];
   }
   auto run = [&](std::span<const float> Map, std::optional<float> Uniform, int Passes) {
      std::array<int, count> writes {};
      auto write = [&](size_t I, const float *Pixel) {
         result[I] = *Pixel;
         writes[I]++;
      };
      const int passes = diffusion::reblur<1>({ width, height, 1, 1, input }, Map, grid, write, nullptr,
         DIFFUSION_MAX_AXIS, {}, {}, Uniform);
      return (passes IS Passes) and std::ranges::all_of(writes, [](int N) { return N IS 1; });
   };

   CHECK(run({}, 0.0f, 0) and (result IS input), "Zero uniform blur must copy the sharp field");
   CHECK(run({}, 1.0f, 7), "Uniform blur must only sample the final level");
   const auto blurred = result;
   CHECK(run(radii, {}, 7), "Thresholds must cover every texel exactly once");
   for (int i = 0; i < count; i++) {
      if (radii[i] IS 0) { CHECK(result[i] IS input[i], "Sharp sample %d", i); }
      if (radii[i] IS 1) { CHECK(result[i] IS blurred[i], "Maximum blur sample %d", i); }
   }
   return true;
}

//********************************************************************************************************************

bool test_diffusion_reblur(kt::Log &Log)
{
   using namespace filter_diffusion;
   constexpr int width = 33;
   std::array<float, width> radii {}, result, sharp;
   std::array<uint8_t, width> flags {};
   flags[7] = flags[24] = 1;
   radii[24] = 1;
   blur_field blur {};
   blur.OriginX = 7;
   blur.OriginY = 9;
   auto render = [&]() {
      for (int x = 0; x < width; x++) sharp[x] = ((x >= 8) and (x < 25)) ? 1 : 0;
      std::vector<float> temp(blur.bytes<1>(width, 1, nullptr) / sizeof(float) - width);
      auto write = [&](size_t I, const float *Value) { result[I] = Value[0]; };
      return blur.apply<1>(width, 1, sharp, temp, flags, write, nullptr);
   };
   float previous = 1;
   for (double sigma : { 0.5, 1.0, 2.0, 4.0 }) {
      blur.Sampler.Constant = sigma;
      CHECK(render(), "Uniform reblur");
      const float contrast = result[8] - result[7];
      CHECK((contrast > 0) and (contrast < previous), "Contrast must decrease with sigma %g", sigma);
      previous = contrast;
   }
   blur.Sampler = { .Map = diffusion_test_map(radii), .Max = 3, .Bound = true };
   CHECK(render(), "Direct sigma map");
   CHECK((result[24] < 0.65f) and (result[25] IS 0), "Field blur changes only mapped pixels");
   blur.FromEdges = true;
   CHECK(render(), "Harmonic sigma map");
   CHECK((result[7] IS 0) and (result[25] > 0.3f), "Separate sharp and soft crests");
   return true;
}

//********************************************************************************************************************
// Compare a two-valued map against the sharp input and a uniform blur. The odd width leaves an unpaired
// column during decimation. Poisoned scratch catches any accumulation into a stale destination row.

bool test_diffusion_reblur_parallel(kt::Log &Log)
{
   using namespace filter_diffusion;
   constexpr int width = 257, height = 256, count = width * height;
   BS::thread_pool<> pool(3);
   std::vector<float> input(count), radii(count), uniform(count), result(count);
   std::vector<uint8_t> writes(count);
   for (int i = 0; i < count; i++) {
      input[i] = float((i * 31) % 163) / 162;
      radii[i] = (i % 7) < 3 ? 0 : 1;
   }
   blur_field blur {};
   blur.OriginX = 7;
   blur.OriginY = 9;
   blur.Sampler.Constant = 16;
   auto run = [&](std::vector<float> &Output, BS::thread_pool<> *Pool) {
      auto sharp = input;
      const size_t size = blur.bytes<1>(width, height, Pool) / sizeof(float) - count;
      std::vector<float> temp(size, std::numeric_limits<float>::quiet_NaN());
      std::ranges::fill(writes, 0);
      auto write = [&](size_t I, const float *Pixel) {
         Output[I] = Pixel[0];
         writes[I]++;
      };
      return blur.apply<1>(width, height, sharp, temp, {}, write, Pool) and
         std::ranges::all_of(writes, [](uint8_t N) { return N IS 1; });
   };

   CHECK(run(uniform, nullptr), "Uniform blur must write every pixel once");
   blur.Sampler = { .Map = diffusion_test_map(radii, height), .Max = 16, .Bound = true };
   CHECK(run(result, &pool), "Mapped blur must write every pixel once");
   for (int i = 0; i < count; i++) {
      CHECK(std::isfinite(uniform[i]) and (result[i] IS (radii[i] ? uniform[i] : input[i])), "Blur at pixel %d", i);
   }
   return true;
}

} // namespace

void filter_diffusion_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterDiffusionTests");
   for (auto test : { test_diffusion_screening, test_diffusion_weak_screening, test_diffusion_small_grid,
         test_diffusion_sweeps, test_diffusion_coarse_solve,
         test_diffusion_inpaint, test_diffusion_fragmented, test_diffusion_colour,
         test_diffusion_guide, test_diffusion_transfer, test_diffusion_parallel, test_diffusion_workspace,
         test_diffusion_crests, test_diffusion_lab_edges, test_diffusion_gaussian_level,
         test_diffusion_blur_intervals, test_diffusion_reblur, test_diffusion_reblur_parallel }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
