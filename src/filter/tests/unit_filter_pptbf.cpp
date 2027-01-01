#include "pptbf.h"
#include "unit_filter_check.h"
#include "unit_filter_scene.h"

namespace {

double pptbf_direction(const void *, const pptbf::cell &, pptbf::point P, double Base)
{
   return Base + .25 * std::sin(P.X - P.Y);
}

// Reference means from the original scalar sampler.  Each pair of rows is one tiling, first unbounded and then
// periodic.  Columns follow mixture order.  Each mean covers three tile blends, two norms and 32 warped samples.
constexpr double glPPTBFReference[][7] = {
   { 0.358608877, 0.183633325, 0.053779093, 0.046932916, 0.195690274, 0.350600512, 0.350600512 },
   { 0.407775328, 0.225272018, 0.067930242, 0.066435121, 0.198093622, 0.398668990, 0.398668990 },
   { 0.627820025, 0.318974444, 0.057670237, 0.042393018, 0.177393886, 0.613799702, 0.613799702 },
   { 0.633997204, 0.332340469, 0.068671453, 0.089342166, 0.210447777, 0.619838930, 0.619838930 },
   { 1.007380792, 0.502035184, 0.069319881, 0.032343262, 0.146980061, 0.984884212, 0.984884212 },
   { 1.048221443, 0.513057748, 0.081001196, 0.046183151, 0.165799159, 1.024812812, 1.024812812 },
   { 0.602254940, 0.303061008, 0.046042088, 0.038103241, 0.167472083, 0.588805533, 0.588805533 },
   { 0.660720574, 0.324899376, 0.062981788, 0.035994366, 0.159528071, 0.645965521, 0.645965521 },
   { 0.377877894, 0.189870683, 0.056647863, 0.051744657, 0.174004021, 0.369439218, 0.369439218 },
   { 0.337566382, 0.175933195, 0.042131909, 0.022397647, 0.158642376, 0.330027932, 0.330027932 },
   { 0.390028675, 0.212389660, 0.062132048, 0.058863733, 0.209759543, 0.381318652, 0.381318652 },
   { 0.386335666, 0.207382016, 0.062647281, 0.045927624, 0.206404475, 0.377708111, 0.377708111 },
   { 0.406062592, 0.193679625, 0.070363361, 0.071819686, 0.192419696, 0.396994501, 0.396994501 },
   { 0.411870839, 0.195007961, 0.054309029, 0.044016099, 0.178944891, 0.402673040, 0.402673040 },
   { 0.612497424, 0.312180867, 0.076990976, 0.060501646, 0.169661231, 0.598819281, 0.598819281 },
   { 0.574944898, 0.281664624, 0.054589766, 0.023800219, 0.153238830, 0.562105367, 0.562105367 },
   { 0.374089988, 0.184913560, 0.047558740, 0.040394091, 0.183207481, 0.365735903, 0.365735903 },
   { 0.404682469, 0.207797485, 0.051296399, 0.029792116, 0.165593993, 0.395645202, 0.395645202 },
   { 0.536612467, 0.262068214, 0.057054871, 0.040827580, 0.176800553, 0.524628970, 0.524628970 },
   { 0.638419319, 0.321959968, 0.067916231, 0.024942717, 0.166530853, 0.624162295, 0.624162295 },
   { 0.553004986, 0.279567419, 0.021389243, 0.019060979, 0.037499207, 0.540655411, 0.540655411 },
   { 0.542384212, 0.271715145, 0.026397077, 0.034804369, 0.065691057, 0.530271821, 0.530271821 },
   { 0.757155937, 0.376829003, 0.032197802, 0.015366044, 0.040124691, 0.740247316, 0.740247316 },
   { 0.774583509, 0.388146865, 0.029327561, 0.015245903, 0.047150016, 0.757285699, 0.757285699 },
   { 0.707574543, 0.361628893, 0.039201211, 0.039363077, 0.076376808, 0.691773157, 0.691773157 },
   { 0.733090649, 0.364867362, 0.039844408, 0.041033130, 0.078675935, 0.716719449, 0.716719449 },
   { 1.023444994, 0.527632146, 0.049483673, 0.046209142, 0.081791693, 1.000589668, 1.000589668 },
   { 1.021767735, 0.504182640, 0.052665046, 0.059145481, 0.099228437, 0.998949870, 0.998949870 },
   { 0.710680955, 0.350724652, 0.035987920, 0.005352425, 0.061233741, 0.694810204, 0.694810204 },
   { 0.660179205, 0.331527224, 0.027314749, 0.009122729, 0.045676613, 0.645436247, 0.645436247 },
   { 1.346143108, 0.661462180, 0.057152036, 0.037628850, 0.081095432, 1.316081370, 1.316081370 },
   { 1.213848988, 0.608135700, 0.041748977, 0.009122729, 0.044279516, 1.186741614, 1.186741614 },
   { 0.491642111, 0.248655817, 0.023098390, 0.017181598, 0.038250646, 0.480662878, 0.480662878 },
   { 0.551703631, 0.268302608, 0.031702423, 0.025806855, 0.070754945, 0.539383122, 0.539383122 },
   { 0.773845854, 0.386746563, 0.023530705, 0.001016188, 0.024343021, 0.756564518, 0.756564518 },
   { 0.786656272, 0.390800603, 0.051603178, 0.064582567, 0.108478070, 0.769088858, 0.769088858 },
};

bool test_pptbf_reference(kt::Log &Log)
{
   using namespace pptbf;
   for (int preset = 0; preset < PRESET_COUNT; ++preset) {
      for (int periodic = 0; periodic < 2; ++periodic) {
         for (int mode = 0; mode <= int(mixture::RESERVED_PLACEHOLDER); ++mode) {
            double sum = 0;
            for (const float blend : { 0.f, .5f, 1.f }) {
               for (const bool fractional : { false, true }) {
                  raster_parameters p;
                  p.Points = { preset, .83f, periodic * 4, periodic * 6 };
                  p.Window = { window_shape::EXPONENTIAL, fractional ? 2.17f : 2.f, blend, .63f, 5, 1.45f, 1.1f };
                  p.Transform = { 21, .07f, -.12f, periodic ? 0.f : .4f, .83f, .05f };
                  p.Feature = { mixture(mode), 2, 5, 3.8, fractional ? 1.68 : 2., .45, .64, 1.82, 1.2,
                     1., .15, .7, .39, .12 };
                  raster_sampler sampler;
                  CHECK(sampler.initialise(p, { 0, 0, 110, 92 }, { nullptr, pptbf_direction }), "Invalid sampler");
                  for (int n = 0; n < 32; ++n) {
                     float value;
                     CHECK(sampler.sample_pixel((13 + 31 * n) % 110, (27 + 17 * n) % 92, value), "Invalid sample");
                     sum += value;
                  }
               }
            }
            const auto expected = glPPTBFReference[2 * preset + periodic][mode];
            CHECK(std::abs(sum / 192 - expected) < 2e-6,
               "Tiling %d periodic %d mixture %d: expected %.9f, got %.9f",
               preset, periodic, mode, expected, sum / 192);
         }
      }
   }
   return true;
}

// Changing the mapped controls must neither invalidate the pavement nor reuse incompatible vertices.

bool test_pptbf_controls(kt::Log &Log)
{
   using namespace pptbf;
   auto p = glCellStructureDefaults;
   p.Feature = { mixture::SIGNED_GABOR, 3, 5, 0, 1.7, .5, 2, 0 };
   p.Window.Arity = 8;
   const raster_domain domain{ 0, 0, 80, 64 };
   raster_sampler mapped, fixed;
   CHECK(mapped.initialise(p, domain), "Initialise mapped sampler");
   const position q{ -.375f, .625f };
   float initial, value;
   CHECK(mapped.sample_lattice(q, initial), "Initial sample");
   p.Feature.Frequency = 5;
   p.Feature.Decay = 2;
   p.Feature.Anisotropy = .5;
   for (float arity : { 1.f, 4.f, 8.f, 10.f }) {
      p.Window.Arity = arity;
      p.Window.TileBlend = .5f;
      p.Window.Decay = .001f;
      p.Window.Smoothness = 1.7f;
      sample_controls controls{ p.Window, feature_controls(p.Feature) };
      CHECK(fixed.initialise(p, domain), "Initialise fixed sampler");
      for (auto mode : { diagnostic::NONE, diagnostic::CELL_ID, diagnostic::CELL_DISTANCE }) {
         float expected;
         CHECK(fixed.sample_lattice(q, expected, nullptr, mode), "Fixed sample");
         CHECK(mapped.sample_lattice(q, value, &controls, mode), "Mapped sample");
         CHECK(std::abs(value - expected) < 1e-6f, "Mapped arity %.1f differs from fixed", arity);
      }
   }
   CHECK(mapped.sample_lattice(q, value) and value IS initial, "Mapped controls altered the cached result");
   return true;
}

// One rounded tile ratio changes the winner at a bisection point on this cross-2 subdivision.

bool test_pptbf_tile_boundary(kt::Log &Log)
{
   using namespace pptbf;
   auto p = glCellStructureDefaults;
   p.Points = { 11, 1 };
   p.Window = { window_shape::TRIANGLE, 3, 1, .4f, 5, .8f, 2 };
   raster_sampler sampler;
   CHECK(sampler.initialise(p, { 0, 0, 125, 117 }), "Initialise tile boundary sampler");
   constexpr position q{ 101.143463f, 102.305206f };
   float value;
   CHECK(sampler.sample_lattice(q, value, nullptr, diagnostic::CELL_DISTANCE), "Tile distance");
   CHECK(std::abs(value - .35476625f) < 1e-6f, "Boundary moved to %.9f", value);

   // With fused multiply-add, a scalar owner distance can exceed the same seed's SIMD distance.
   // The boundary march must never stop at the owner itself.
   p = glCellStructureDefaults;
   CHECK(sampler.initialise(p, { 0, 0, 256, 256 }), "Initialise jittered grid");
   CHECK(sampler.sample_lattice({ 100.875f, 100.375f }, value, nullptr, diagnostic::CELL_DISTANCE), "Owner distance");
   CHECK(std::abs(value - .537107408f) < 2e-6f, "Owner blocked its own boundary at %.9f", value);

   // Just to the right of the four-way junction, the rounded Euclidean distances still tie.
   p.Points.Jitter = 0;
   CHECK(sampler.initialise(p, { 0, 0, 16, 16 }), "Initialise regular grid");
   auto id = [&](float X, float &Result) {
      return sampler.sample_lattice({ X, 0 }, Result, nullptr, diagnostic::CELL_ID);
   };
   float tie, right;
   CHECK(id(0, value) and id(2e-8f, tie) and id(4e-8f, right), "Grid junction samples");
   CHECK(tie IS value and right != value, "Euclidean tie lost pavement order");
   return true;
}

// Scalar reference samples across the wrap of the nine-cell grid and the four subdivided periodic motifs.
// Distances use Manhattan, half tile / half Euclidean and pure tile ranking respectively.

bool test_pptbf_periodic_owners(kt::Log &Log)
{
   using namespace pptbf;
   constexpr struct {
      int Preset;
      float ID, Distances[3];
   } cases[] = {
      {  0, .240136474f, { .323584318f, .292978555f, .282315224f } },
      { 11, .624242008f, { .771267831f, .688680053f, .661119103f } },
      { 13, .123567641f, { .792952061f, .708932579f, .708932579f } },
      { 15, .123567641f, { .506452084f, .578971028f, .578971028f } },
      { 17, .886667907f, { .145495534f, .326147825f, .340098709f } }
   };

   for (const auto &item : cases) {
      auto p = glCellStructureDefaults;
      p.Points = { item.Preset, .94f, 4, 6 };
      for (int i = 0; i < 3; ++i) {
         p.Window.Norm = 1.f + i;
         p.Window.TileBlend = .5f * i;
         raster_sampler sampler;
         CHECK(sampler.initialise(p, { 0, 0, 256, 384 }), "Initialise periodic owner sampler");
         for (const auto q : { position{ -.09375f, .28125f }, position{ 3.90625f, 6.28125f } }) {
            float id, distance;
            CHECK(sampler.sample_lattice(q, id, nullptr, diagnostic::CELL_ID) and
               sampler.sample_lattice(q, distance, nullptr, diagnostic::CELL_DISTANCE), "Periodic samples");
            CHECK(std::abs(id - item.ID) < 1e-6f and std::abs(distance - item.Distances[i]) < 2e-6f,
               "Preset %d blend %.1f: owner %.9f, distance %.9f", item.Preset, p.Window.TileBlend, id, distance);
         }
      }
   }
   return true;
}

// Compare packed and double kernels at large lattice offsets, including every possible final lane count.

bool test_pptbf_float_gabor(kt::Log &Log)
{
   using namespace pptbf;
   for (auto mode : { mixture::SIGNED_GABOR, mixture::POSITIVE_GABOR }) {
      for (double norm : { 1., 1.68, 2., 2.17, 3. }) {
         for (int count : { 0, 1, 6, 11, 20 }) {
            raster_parameters p;
            p.Feature = { mode, count, count, 3.8, norm, .45, .64, 1.82, 1.2, 1., .15, .7, .39, .12 };
            const raster_domain domain{ 0, 0, 96, 96 };
            const orientation_field field{ nullptr, pptbf_direction };
            raster_sampler reference, packed;
            CHECK(reference.initialise(p, domain, field), "Initialise double Gabor sampler");
            p.Feature.FloatGabor = true;
            CHECK(packed.initialise(p, domain, field), "Initialise float Gabor sampler");
            const sample_controls flat{ p.Window, feature_controls(0, 1.5, 0) };
            const sample_controls stripes{ p.Window, feature_controls(0, 1.5, 2) };
            const sample_controls steep{ p.Window, feature_controls(128, 1.5, 2) };
            const sample_controls *cases[] = { nullptr, &flat, &stripes, &steep };
            for (int i = 0; i < 16; ++i) {
               const position q{ 7000 + i * .0625f, -6000 + i * .03125f };
               for (const auto controls : cases) {
                  float expected, value;
                  CHECK(reference.sample_lattice(q, expected, controls) and packed.sample_lattice(q, value, controls),
                     "Sample Gabor kernels");
                  CHECK(std::abs(value - expected) < 2e-6f,
                     "Mixture %d norm %.2f count %d: expected %.9f, got %.9f", int(mode), norm, count, expected, value);
               }
            }
         }
      }
   }
   return true;
}

// The straight sides of an unjittered square are exactly half a unit from its seed.  A mapped
// non-Euclidean metric must still use the marcher and leave the cached bisectors untouched.

bool test_pptbf_bisectors(kt::Log &Log)
{
   using namespace pptbf;
   auto p = glCellStructureDefaults;
   p.Points.Jitter = 0;
   p.Window.Arity = 8;
   p.Window.Smoothness = 0;
   const raster_domain domain{ 0, 0, 64, 64 };
   raster_sampler reference, analytic;
   CHECK(reference.initialise(p, domain), "Initialise reference grid");
   p.AnalyticBoundary = true;
   CHECK(analytic.initialise(p, domain), "Initialise analytical grid");
   for (const auto q : { position{ .75f, .5f }, position{ .5f, .125f }, position{ .0625f, .625f } }) {
      const float expected = 1 - 2 * std::max(std::abs(q.X - .5f), std::abs(q.Y - .5f));
      float value, marched;
      CHECK(analytic.sample_lattice(q, value, nullptr, diagnostic::CELL_DISTANCE) and
         std::abs(value - expected) < 1e-6f, "Expected analytical distance %.9f", expected);
      for (bool tile : { false, true }) {
         sample_controls controls{ p.Window, feature_controls(p.Feature) };
         if (tile) controls.Window.TileBlend = .5f;
         else controls.Window.Norm = 1;
         CHECK(reference.sample_lattice(q, marched, &controls, diagnostic::CELL_DISTANCE) and
            analytic.sample_lattice(q, value, &controls, diagnostic::CELL_DISTANCE) and value IS marched,
            "Ineligible window used a bisector");
      }
      CHECK(analytic.sample_lattice(q, value, nullptr, diagnostic::CELL_DISTANCE) and
         std::abs(value - expected) < 1e-6f, "Mapped window changed the cached bisectors");
   }
   return true;
}

bool test_pptbf_cache(kt::Log &Log)
{
   using namespace pptbf;
   auto p = glCellStructureDefaults;
   p.Feature.Mixture = mixture::PRIORITY;
   p.Feature.MinKernels = p.Feature.MaxKernels = 20;
   p.Feature.Frequency = 2;
   struct counter { mutable int Calls = 0; } calls;
   orientation_field field{ &calls, [](const void *Context, const cell &, point, double Angle) {
      ++((const counter *)Context)->Calls;
      return Angle;
   } };
   raster_sampler sampler;
   CHECK(sampler.initialise(p, { 0, 0, 128, 64 }, field), "Initialise priority sampler");
   float first, second, value;
   CHECK(sampler.sample_pixel(19, 10, first) and sampler.sample_pixel(20, 10, second), "Pavement crossing");
   CHECK(calls.Calls IS 360, "Expected two sets of nine cells");
   CHECK(sampler.sample_pixel(19, 10, value) and value IS first and calls.Calls IS 360, "Lost adjacent slot");
   for (int x = -32; x <= 32; ++x) {
      CHECK(sampler.sample_lattice({ float(x), 100.5f }, value), "Cache eviction");
   }
   CHECK(sampler.sample_pixel(20, 10, value) and value IS second, "Incorrect sample after eviction");
   p.Transform.NoiseFrequency = 1e9f;
   p.Transform.Turbulence = .1f;
   p.Points.PeriodX = 4;
   CHECK(sampler.initialise(p, { 0, 0, 128, 64 }), "Initialise excessive noise period");
   CHECK(not sampler.sample_pixel(0, 0, value), "Excessive noise period must fail at sampling");
   return true;
}

// A luminance field needs a double-precision vector per source pixel if it is decoded up front.

bool test_pptbf_angle_storage(kt::Log &Log)
{
   using namespace lookup_tests;
   for (auto [width, resolution] : { std::pair{ 1, 1 }, std::pair{ SIZE, 2048 }, std::pair{ SIZE, 1 } }) {
      lookup_scene scene;
      CHECK(scene.ready(), "Create angle field scene");
      auto source = objFloodFX::create::local(scene.owner());
      auto cells = objCellStructureFX::create::local(scene.owner(), fl::Width(width), fl::Height(width));
      CHECK(source and cells, "Create angle field and cells");
      CHECK(cells->setResolution(resolution) IS ERR::Okay and
         cells->setFeatureMixture(CSF::POSITIVE_GABOR) IS ERR::Okay and
         cells->setFieldFilter(source) IS ERR::Okay and cells->setFieldMode(GBF::ANGLE) IS ERR::Okay and
         cells->setOutputMode(FOM::HEIGHT) IS ERR::Okay, "Configure angle field");

      std::array<float, SIZE * SIZE> samples;
      CHECK(scene.Filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay, "Evaluate steered cells");
      bool decoded = false;
      for (auto slot = scene.Filter->FreeSurfaces; slot; slot = slot->Next) {
         if (slot->Bytes IS SIZE * SIZE * 2 * sizeof(double)) decoded = true;
      }
      CHECK(decoded IS (width IS SIZE and resolution IS 1),
         "Unexpected angle table for width %d, resolution %d", width, resolution);
   }
   return true;
}

} // namespace

void filter_pptbf_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterPPTBFTests");
   for (auto test : { test_pptbf_reference, test_pptbf_controls, test_pptbf_tile_boundary, test_pptbf_periodic_owners,
         test_pptbf_float_gabor, test_pptbf_bisectors, test_pptbf_cache, test_pptbf_angle_storage }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
