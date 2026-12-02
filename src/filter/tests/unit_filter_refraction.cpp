/*********************************************************************************************************************

Unit tests for the transmitted ray, derivative transforms, length resolution and the required height binding.
Included by filter.cpp and run through MODTest() with the option "filter:refraction".

*********************************************************************************************************************/

namespace refraction_tests {

#define CHECK(Condition, Format, ...) \
   if (not (Condition)) { Log.error("Line %d: " Format, __LINE__ __VA_OPT__(,) __VA_ARGS__); return false; }

//********************************************************************************************************************

bool test_linear_ramp(kt::Log &Log)
{
   constexpr std::pair<double, double> indices[] = { { 1, 1 }, { 1, 1.33 }, { 1, 1.5 }, { 1.33, 2.42 } };
   constexpr double height_scale = 2;
   const filter_derivative ramp { 0.25, 0.3, -0.4, true };
   const double theta = std::atan(std::hypot(ramp.DX, ramp.DY) * height_scale);

   for (const auto &[outside, inside] : indices) {
      const refraction_ray ray(outside, inside);
      const double angle = theta - std::asin((outside / inside) * std::sin(theta));
      for (double thickness : { 0.0, 5.0 }) {
         const double distance = (thickness + height_scale * ramp.Height) * std::tan(angle);
         const auto [dx, dy] = ray.offset(ramp, height_scale, thickness);
         CHECK(std::abs(dx - distance * 0.6) < 1e-12, "Incorrect horizontal refraction at IOR %.2f/%.2f",
            outside, inside);
         CHECK(std::abs(dy + distance * 0.8) < 1e-12, "Incorrect vertical refraction at IOR %.2f/%.2f",
            outside, inside);
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_lens_and_steep_slopes(kt::Log &Log)
{
   const refraction_ray ray(1.0, 1.5);
   // h = 1 - 0.01 (x^2 + y^2), evaluated at (3, 4).
   const filter_derivative dome { 0.75, -0.06, -0.08, true };
   const auto [dx, dy] = ray.offset(dome, 3, 2);
   CHECK(std::hypot(3 + dx, 4 + dy) < 5, "A convex lens must sample closer to its centre");
   const filter_derivative trough { -dome.Height, -dome.DX, -dome.DY, true };
   const auto [tx, ty] = ray.offset(trough, 3, 4);
   CHECK(std::hypot(3 + tx, 4 + ty) > 5, "A concave surface must sample further from its centre");

   const double limit = 4 * std::sqrt(1 - ray.Eta * ray.Eta) / ray.Eta;
   for (double slope : { 1e-8, 1.0, 1e5, 1e308 }) {
      const filter_derivative cliff { 0, slope, -slope, true };
      const auto [cx, cy] = ray.offset(cliff, 1, 4);
      CHECK(std::isfinite(cx) and std::isfinite(cy) and (std::hypot(cx, cy) <= limit + 1e-12),
         "Slope %g must stay within the steep-slope bound", slope);
      if (slope > 1e4) CHECK(std::abs(std::hypot(cx, cy) - limit) < 1e-4, "Steep slopes must approach the bound");
   }

   const refraction_ray close_indices(1.0, std::nextafter(1.0, 2.0));
   const auto [tiny_x, tiny_y] = close_indices.offset({ 0, 1e-6, 0, true }, 1, 1);
   CHECK((tiny_x > 0) and (tiny_y IS 0.0), "Nearly equal indices should still give a positive deflection");
   return true;
}

//********************************************************************************************************************

bool test_identity(kt::Log &Log)
{
   const refraction_ray equal(1.5, 1.5);
   const refraction_ray glass(1, 1.5);
   const std::pair<double, double> zero {};
   CHECK(equal.offset({ 1, -1, 2, true }, 3, 2) IS zero, "Equal indices must be an exact identity");
   CHECK(glass.offset({ 1, -1, 2, true }, 0, 2) IS zero, "Zero HeightScale must be an exact identity");
   CHECK(glass.offset({ 1, 0, 0, true }, 3, 2) IS zero, "A flat surface must be an exact identity");
   CHECK(glass.offset({ -1, -1, 2, true }, 3, 3) IS zero, "Zero depth must be an exact identity");
   CHECK(glass.offset({ -1, -1, 2, true }, 3, 2) IS zero, "Negative depth must be an exact identity");
   CHECK(glass.offset({}, 3, 2) IS zero, "Missing height must be an exact identity");
   return true;
}

//********************************************************************************************************************

bool test_transformed_ramp(kt::Log &Log)
{
   constexpr int size = 16, centre = 8;
   constexpr double default_spacing = std::numeric_limits<double>::quiet_NaN();
   const refraction_ray ray(1, 1.5);
   const auto [expected_x, expected_y] = ray.offset({ 1, 0.25, -0.125, true }, 2, 4);

   agg::trans_affine rotated;
   rotated.rotate(0.5);
   rotated.scale(2.0);
   const agg::trans_affine skewed { 1.2, 0.2, 0.4, 1.5, 0, 0 };

   for (const auto &matrix : { agg::trans_affine(), rotated, skewed }) {
      auto inverse = matrix;
      inverse.invert();
      float field[size][size];
      for (int y = 0; y < size; y++) {
         for (int x = 0; x < size; x++) {
            double u = x - centre, v = y - centre;
            inverse.transform(&u, &v);
            field[y][x] = float(1.0 + 0.25 * u - 0.125 * v);
         }
      }

      filter_scalar_source source;
      source.Pixels = { (const uint8_t *)field, sizeof(field[0]), 1, 0, 0, size, size };
      for (const auto spacing_x : { default_spacing, 1.5 }) {
         for (const auto spacing_y : { default_spacing, 0.75 }) {
            filter_derivatives stencil;
            CHECK(stencil.prepare(matrix, spacing_x, spacing_y) IS ERR::Okay, "Cannot prepare transformed stencil");
            const auto surface = stencil.sample(source, centre, centre, filter_derivative_kernel::SOBEL);
            const auto [dx, dy] = ray.offset(surface, 2, 4);
            CHECK((std::abs(dx - expected_x) < 1e-6) and (std::abs(dy - expected_y) < 1e-6),
               "Refraction in user space changed under transform or spacing (%g, %g)", spacing_x, spacing_y);
         }
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_length_resolution(kt::Log &Log)
{
   extRefractionFX effect(nullptr, 0);
   filter_render_context render = {};
   render.ClientBounds = { 8, 16, 72, 48 };
   render.FilterRegion = { 0, 0, 128, 24 };

   effect.HeightScale = Unit(0.25, FD_SCALED);
   effect.Thickness = Unit(0.5);
   effect.UnitX = Unit(0.25, FD_SCALED);
   effect.UnitY = Unit(0.5, FD_SCALED);

   refraction_lengths lengths;
   render.PrimitiveUnits = VUNIT::USERSPACE;
   const double user_diagonal = std::hypot(128, 24) * INV_SQRT2;
   CHECK(resolve_refraction_lengths(effect, render, lengths) IS ERR::Okay, "Resolve user-space lengths");
   CHECK((std::abs(lengths.Diagonal - user_diagonal) < 1e-12) and (lengths.ScaleZ IS 1.0),
      "User-space diagonal or depth scale mismatch");
   CHECK((std::abs(lengths.HeightScale - 0.25 * user_diagonal) < 1e-12) and
      (lengths.Thickness IS 0.5) and (lengths.UnitX IS 32) and (lengths.UnitY IS 12), "User-space length mismatch");

   render.PrimitiveUnits = VUNIT::BOUNDING_BOX;
   const double box_diagonal = std::hypot(2, 0.75) * INV_SQRT2;
   const double depth_scale = std::hypot(64, 32) * INV_SQRT2;
   CHECK(resolve_refraction_lengths(effect, render, lengths) IS ERR::Okay, "Resolve bounding-box lengths");
   CHECK((std::abs(lengths.Diagonal - box_diagonal) < 1e-12) and (std::abs(lengths.ScaleZ - depth_scale) < 1e-12),
      "Bounding-box diagonal or depth scale mismatch");
   CHECK((std::abs(lengths.HeightScale - 0.25 * box_diagonal) < 1e-12) and (lengths.Thickness IS 0.5),
      "Bounding-box parameter lengths must remain in primitive units for map sampling");
   CHECK((lengths.UnitX IS 32) and (lengths.UnitY IS 12), "Stencil spacing must resolve to user space");
   return true;
}

//********************************************************************************************************************

bool test_input_errors(kt::Log &Log)
{
   lookup_tests::lookup_scene scene;
   CHECK(scene.ready(), "Create a filtered scene");
   const auto vector = extMathFX::create::local(scene.owner(),
      kt::FieldValue("Operator", int(MTH::POSITION)), kt::FieldValue("OutputMode", int(FOM::VECTOR)));
   const auto effect = extRefractionFX::create::local(scene.owner(), kt::FieldValue("SourceType", int(VSF::GRAPHIC)));
   CHECK(vector and effect, "Create the height producer and refraction effect");

   filter_plan plan;
   CHECK(prepare_filter_plan(scene.Filter, plan) IS ERR::FieldNotSet, "HeightMap is required");
   CHECK(REFRACTIONFX_SET_HeightMap(effect, vector) IS ERR::NoSupport, "Vector fields cannot supply height");
   CHECK(effect->HeightInput.Source IS VSF::NONE, "A failed binding must leave the source unset");
   CHECK(REFRACTIONFX_SET_HeightMapType(effect, VSF::ALPHA) IS ERR::Okay, "Bind SourceAlpha as the height field");
   CHECK(prepare_filter_plan(scene.Filter, plan) IS ERR::Okay, "The bound height should pass planning");

   filter_render_context render = {};
   render.Revision = scene.Filter->GraphRevision;
   render.ActiveStep = plan.Final;
   scene.Filter->Render = &render;
   const auto restore = kt::Defer([&]() { scene.Filter->Render = nullptr; });
   effect->OutsideIOR = 2;
   CHECK(acDraw(effect) IS ERR::NoSupport, "InsideIOR below OutsideIOR must fail before sampling");
   return true;
}

#undef CHECK

} // namespace refraction_tests

//********************************************************************************************************************

static void filter_refraction_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterRefractionTests");
   log.branch("Running filter refraction unit tests...");

   using namespace refraction_tests;
   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "linear_ramp", test_linear_ramp },
      { "lens_and_steep_slopes", test_lens_and_steep_slopes },
      { "identity", test_identity },
      { "transformed_ramp", test_transformed_ramp },
      { "length_resolution", test_length_resolution },
      { "input_errors", test_input_errors }
   };

   int passed = 0;
   for (const auto &[name, test] : tests) {
      if (test(log)) passed++;
      else log.error("Test '%s' failed.", name);
   }

   Passed += passed;
   Total += std::size(tests);
   log.msg("Passed %d of %zu filter refraction tests.", passed, std::size(tests));
}
