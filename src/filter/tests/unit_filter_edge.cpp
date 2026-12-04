/*********************************************************************************************************************

Unit tests for EdgeFX field validation, output formats, normal encoding, overflow handling and sampling reach.
Included by classes/filter_edge.cpp and run through MODTest() with the option "filter:edge".

*********************************************************************************************************************/

namespace edge_tests {

#define CHECK(Condition, Format, ...) \
   if (not (Condition)) { Log.error("Line %d: " Format, __LINE__ __VA_OPT__(,) __VA_ARGS__); return false; }

bool near(double A, double B, double Tolerance = 1e-12)
{
   return std::abs(A - B) <= Tolerance;
}

//********************************************************************************************************************

bool test_defaults(kt::Log &Log)
{
   extEdgeFX effect(nullptr, 0);
   CHECK((effect.Channel IS MCH::LUMINANCE) and (effect.Method IS FDM::SOBEL) and
      (effect.OutputMode IS EOM::MAGNITUDE) and (effect.EdgeMode IS FEM::CLAMP), "Enumerated defaults");
   CHECK((effect.Strength IS 1.0) and (effect.Angle IS 0.0), "Numeric defaults");
   CHECK((effect.HeightScale.Value IS 1.0) and (not effect.HeightScale.scaled()), "HeightScale defaults to 1");
   CHECK((not effect.UnitX.defined()) and (not effect.UnitY.defined()), "Sample spacing is undefined by default");
   CHECK((effect.FilterExtension IS &effect.Extension) and
      (effect.Extension.Format IS filter_surface_format::SCALAR_F32) and (effect.Extension.Params.size() IS 3),
      "The extension declares a scalar result and three parameter maps");
   return true;
}

//********************************************************************************************************************

bool test_setters(kt::Log &Log)
{
   extEdgeFX effect(nullptr, 0);
   constexpr double nan = std::numeric_limits<double>::quiet_NaN();
   constexpr double inf = std::numeric_limits<double>::infinity();

   CHECK(EDGEFX_SET_Strength(&effect, 2.5) IS ERR::Okay and (effect.Strength IS 2.5), "Set Strength");
   CHECK(EDGEFX_SET_Strength(&effect, 0) IS ERR::Okay, "Zero Strength is valid");
   CHECK(EDGEFX_SET_Strength(&effect, -1) IS ERR::OutOfRange, "Negative Strength");
   CHECK(EDGEFX_SET_Strength(&effect, nan) IS ERR::InvalidValue, "NaN Strength");
   CHECK(EDGEFX_SET_Strength(&effect, inf) IS ERR::InvalidValue, "Infinite Strength");
   CHECK(effect.Strength IS 0, "Rejected values must not change Strength");

   CHECK(EDGEFX_SET_Angle(&effect, -405) IS ERR::Okay and (effect.Angle IS -405), "Negative angles are valid");
   CHECK(EDGEFX_SET_Angle(&effect, nan) IS ERR::InvalidValue, "NaN Angle");
   CHECK(EDGEFX_SET_Angle(&effect, -inf) IS ERR::InvalidValue, "Infinite Angle");

   auto set_height = [&](Unit &Value) { return EDGEFX_SET_Length<&extEdgeFX::HeightScale>(&effect, Value); };
   auto set_unit_x = [&](Unit &Value) { return EDGEFX_SET_Length<&extEdgeFX::UnitX, true>(&effect, Value); };
   auto set_unit_y = [&](Unit &Value) { return EDGEFX_SET_Length<&extEdgeFX::UnitY, true>(&effect, Value); };

   Unit length(0.5, FD_SCALED);
   CHECK(set_height(length) IS ERR::Okay and
      effect.HeightScale.scaled(), "Set a percentage HeightScale");
   length = Unit(-1);
   CHECK(set_height(length) IS ERR::OutOfRange, "Negative HeightScale");
   length = Unit(inf);
   CHECK(set_height(length) IS ERR::InvalidValue, "Infinite HeightScale");

   length = Unit(2);
   CHECK(set_unit_x(length) IS ERR::Okay and effect.UnitX.defined(),
      "Set UnitX");
   for (double invalid : { 0.0, -1.0, inf }) {
      length = Unit(invalid);
      CHECK(set_unit_y(length) IS ERR::OutOfRange,
         "UnitY of %g must be rejected", invalid);
   }
   length = Unit(nan);
   CHECK(set_unit_x(length) IS ERR::Okay and (not effect.UnitX.defined()),
      "NaN restores the default UnitX");

   CHECK(EDGEFX_SET_Channel(&effect, MCH::ALPHA) IS ERR::Okay and (effect.Channel IS MCH::ALPHA), "Set Channel");
   CHECK(EDGEFX_SET_Channel(&effect, MCH(5)) IS ERR::OutOfRange, "Channel above range");
   CHECK(EDGEFX_SET_Channel(&effect, MCH(-1)) IS ERR::OutOfRange, "Channel below range");
   CHECK(EDGEFX_SET_Method(&effect, FDM::CENTRAL) IS ERR::Okay and (effect.Method IS FDM::CENTRAL), "Set Method");
   CHECK(EDGEFX_SET_Method(&effect, FDM(3)) IS ERR::OutOfRange, "Method above range");
   CHECK(EDGEFX_SET_EdgeMode(&effect, FEM::MIRROR) IS ERR::Okay and (effect.EdgeMode IS FEM::MIRROR), "Set EdgeMode");
   CHECK(EDGEFX_SET_EdgeMode(&effect, FEM(4)) IS ERR::OutOfRange, "EdgeMode above range");
   CHECK(EDGEFX_SET_OutputMode(&effect, EOM(4)) IS ERR::OutOfRange, "OutputMode above range");
   CHECK(EDGEFX_SET_OutputMode(&effect, EOM(-1)) IS ERR::OutOfRange, "OutputMode below range");
   return true;
}

//********************************************************************************************************************

bool test_output_formats(kt::Log &Log)
{
   extEdgeFX effect(nullptr, 0);
   constexpr std::pair<EOM, filter_surface_format> formats[] = {
      { EOM::DIRECTIONAL, filter_surface_format::SCALAR_F32 },
      { EOM::GRADIENT, filter_surface_format::VECTOR_F32 },
      { EOM::NORMAL, filter_surface_format::RGBA8 },
      { EOM::MAGNITUDE, filter_surface_format::SCALAR_F32 }
   };
   for (const auto &[mode, format] : formats) {
      CHECK(EDGEFX_SET_OutputMode(&effect, mode) IS ERR::Okay, "Set OutputMode %d", int(mode));
      CHECK((effect.Extension.Format IS format) and (edge_output_format(mode) IS format),
         "OutputMode %d must produce format %d", int(mode), int(format));
   }

   lookup_tests::lookup_scene scene;
   CHECK(scene.ready(), "Create a filtered scene");
   const auto edge = extEdgeFX::create::local(scene.owner(), kt::FieldValue("SourceType", int(VSF::GRAPHIC)));
   CHECK(edge, "Create an EdgeFX");
   const auto revision = scene.Filter->GraphRevision.load();
   CHECK(EDGEFX_SET_OutputMode(edge, EOM::GRADIENT) IS ERR::Okay, "Select the gradient output");
   CHECK(scene.Filter->GraphRevision != revision, "A format change must invalidate the planned graph");
   CHECK(describe_filter_operation(edge).Format IS filter_surface_format::VECTOR_F32,
      "The operation must report the vector format");
   CHECK(describe_filter_operation(edge).Primary IS filter_input_kind::SCALAR_MAP, "The input must be a scalar map");
   const auto unchanged = scene.Filter->GraphRevision.load();
   CHECK(EDGEFX_SET_OutputMode(edge, EOM::GRADIENT) IS ERR::Okay, "Repeat the gradient output");
   CHECK(scene.Filter->GraphRevision IS unchanged, "An unchanged mode must not invalidate the graph");
   return true;
}

//********************************************************************************************************************

bool test_normal_encoding(kt::Log &Log)
{
   const auto flat = edge_normal(0, 0, 1);
   CHECK((flat[0] IS 0) and (flat[1] IS 0) and (flat[2] IS 1), "A level surface faces the viewer");
   CHECK((edge_normal_channel(flat[0]) IS 128) and (edge_normal_channel(flat[2]) IS 255),
      "A flat normal encodes as (128, 128, 255)");
   CHECK((edge_normal_channel(-1) IS 1) and (edge_normal_channel(-2) IS 1) and (edge_normal_channel(2) IS 255),
      "Components are clamped to the encodable range");
   CHECK(edge_normal(5, -3, 0)[2] IS 1, "Zero height scale gives a flat normal");

   // A 45 degree slope up to the right tilts the normal towards -X.
   const auto slope = edge_normal(2, 0, 0.5);
   CHECK(near(slope[0], -INV_SQRT2) and (slope[1] IS 0) and near(slope[2], INV_SQRT2), "45 degree slope (%g, %g)",
      slope[0], slope[2]);
   const auto down = edge_normal(0, 3, 1);
   CHECK(near(down[1], -3 / std::sqrt(10.0)) and near(down[2], 1 / std::sqrt(10.0)),
      "A slope rising downwards tilts the normal upwards");

   constexpr double tiny = std::numeric_limits<double>::denorm_min();
   const std::array<double, 3> extremes[] = {
      { 1e200, 0, 1e200 }, { 1e200, -1e200, 1e-300 }, { 1e-300, 0, 1e-300 }, { 1e-300, 1e-300, 1e300 },
      { std::numeric_limits<double>::max(), std::numeric_limits<double>::max(), std::numeric_limits<double>::max() },
      { 1, 1, std::numeric_limits<double>::infinity() }, { 1e300, 0, tiny }, { 1, 0, tiny }
   };
   for (const auto &[dx, dy, k] : extremes) {
      const auto n = edge_normal(dx, dy, k);
      const double length = std::hypot(n[0], n[1], n[2]);
      CHECK(std::isfinite(length) and near(length, 1.0, 1e-12) and (n[2] >= 0) and (n[0] <= 0),
         "Normal for (%g, %g) with k = %g must be finite and unit length: (%g, %g, %g)", dx, dy, k, n[0], n[1], n[2]);
   }

   const auto vertical = edge_normal(1e200, 0, 1e200);
   CHECK(near(vertical[0], -1) and near(vertical[2], 0), "Steep slopes approach a horizontal normal");
   const auto shallow = edge_normal(1e-300, 0, 1e-300);
   CHECK((shallow[0] IS -0.0) and (shallow[2] IS 1), "Negligible slopes remain flat");
   const auto cliff = edge_normal(1, -1, std::numeric_limits<double>::infinity());
   CHECK(near(cliff[0], -INV_SQRT2) and near(cliff[1], INV_SQRT2) and (cliff[2] IS 0),
      "An infinite height scale gives a horizontal normal");
   return true;
}

//********************************************************************************************************************

bool test_numeric_overflow(kt::Log &Log)
{
   constexpr double max_float = std::numeric_limits<float>::max();
   CHECK(edge_sample(1.5) IS 1.5f, "Finite results are stored");
   CHECK(std::signbit(edge_sample(-0.0)) IS false, "Negative zero is stored as zero");
   CHECK(std::signbit(edge_sample(-1e-60)) IS false, "Underflow to negative zero is stored as zero");
   CHECK(edge_sample(-max_float) IS -std::numeric_limits<float>::max(), "The largest float is stored");
   for (double value : { max_float * 2, -max_float * 2, std::numeric_limits<double>::infinity(),
      std::numeric_limits<double>::quiet_NaN() }) {
      CHECK(std::isnan(edge_sample(value)), "%g must be stored as an invalid sample", value);
   }

   const auto [c0, s0] = edge_direction(0);
   const auto [c90, s90] = edge_direction(90);
   const auto [c270, s270] = edge_direction(-90);
   const auto [c180, s180] = edge_direction(540);
   CHECK((c0 IS 1) and (s0 IS 0) and (c90 IS 0) and (s90 IS 1) and (c270 IS 0) and (s270 IS -1) and
      (c180 IS -1) and (s180 IS 0), "Right angles must be exact");
   const auto [c45, s45] = edge_direction(45);
   CHECK(near(c45, INV_SQRT2) and near(s45, INV_SQRT2), "45 degrees");
   return true;
}

//********************************************************************************************************************

bool test_sampling(kt::Log &Log)
{
   lookup_tests::lookup_scene scene;
   CHECK(scene.ready(), "Create a filtered scene");
   const auto edge = extEdgeFX::create::local(scene.owner(), kt::FieldValue("SourceType", int(VSF::GRAPHIC)));
   CHECK(edge, "Create an EdgeFX");

   filter_render_context render = {};
   render.PrimitiveUnits = VUNIT::USERSPACE;
   render.FilterRegion = { 0, 0, 32, 32 };
   render.ClientBounds = { 0, 0, 32, 32 };
   scene.Filter->Render = &render;
   const auto restore = kt::Defer([&]() { scene.Filter->Render = nullptr; });

   auto reach_is = [&](filter_access Access, double X, double Y) {
      const auto sampling = edge->sampling();
      return (sampling.Access IS Access) and (sampling.X IS X) and (sampling.Y IS Y);
   };

   for (const auto method : { FDM::SOBEL, FDM::SCHARR, FDM::CENTRAL }) {
      edge->Method = method;
      for (const auto mode : { FEM::TRANSPARENT, FEM::CLAMP }) {
         edge->EdgeMode = mode;
         CHECK(reach_is(filter_access::BOUNDED, 1, 1), "The default stencil reads one pixel in each direction");
      }
      for (const auto mode : { FEM::REPEAT, FEM::MIRROR }) {
         edge->EdgeMode = mode;
         const auto sampling = edge->sampling();
         CHECK((sampling.Access IS filter_access::FULL_INPUT) and sampling.EntireRegion,
            "Wrapping edge mode %d must read the whole input", int(mode));
      }
   }

   edge->EdgeMode = FEM::CLAMP;
   edge->UnitX = Unit(3);
   edge->UnitY = Unit(0.5);
   edge->Method = FDM::SOBEL;
   CHECK(reach_is(filter_access::BOUNDED, 4, 2), "Explicit spacing extends the reach");

   render.ToScene.rotate(std::numbers::pi / 2);
   CHECK(reach_is(filter_access::BOUNDED, 2, 4), "A rotated client exchanges the axes of the reach");
   render.ToScene = agg::trans_affine(2, 0, 1, 1, 0, 0);
   edge->Method = FDM::CENTRAL;
   CHECK(reach_is(filter_access::BOUNDED, 7, 2), "A sheared central stencil reaches the furthest single tap");
   edge->Method = FDM::SOBEL;
   CHECK(reach_is(filter_access::BOUNDED, 8, 2), "A sheared Sobel stencil adds the diagonal taps");

   render.ToScene = {};
   render.PrimitiveUnits = VUNIT::BOUNDING_BOX;
   render.ClientBounds = { 0, 0, 8, 4 };
   edge->UnitX = Unit(0.25);
   edge->UnitY = Unit(0.5, FD_SCALED);
   render.FilterRegion = { 0, 0, 8, 8 };
   CHECK(reach_is(filter_access::BOUNDED, 3, 5), "Bounding box spacing is scaled by the client bounds");

   render.ClientBounds = { 0, 0, 0, 4 };
   CHECK(reach_is(filter_access::POINTWISE, 0, 0), "An empty bounding box draws nothing and reads nothing");

   render.PrimitiveUnits = VUNIT::USERSPACE;
   render.ClientBounds = { 0, 0, 32, 32 };
   edge->UnitX = Unit(1e308);
   const auto overflow = edge->sampling();
   CHECK((overflow.Access IS filter_access::BOUNDED) and std::isnan(overflow.X),
      "Unaddressable spacing must report an invalid reach");

   edge->UnitX = Unit();
   edge->UnitY = Unit();
   edge->Strength = 0;
   CHECK(reach_is(filter_access::POINTWISE, 0, 0), "Zero strength is pointwise");
   edge->Strength = 1;
   edge->OutputMode = EOM::NORMAL;
   edge->HeightScale = Unit(0);
   CHECK(reach_is(filter_access::POINTWISE, 0, 0), "A flat normal map is pointwise");
   edge->OutputMode = EOM::MAGNITUDE;
   CHECK(reach_is(filter_access::BOUNDED, 1, 1), "HeightScale does not apply to the magnitude");

   edge->Strength = 0;
   scene.Filter->Render = nullptr;
   const auto mapped = set_filter_param(edge, "Strength", "SourceAlpha 0 1");
   scene.Filter->Render = &render;
   CHECK(mapped IS ERR::Okay, "Map the strength");
   CHECK(reach_is(filter_access::BOUNDED, 1, 1), "A mapped strength needs the full stencil");
   return true;
}

#undef CHECK

} // namespace edge_tests

//********************************************************************************************************************

void filter_edge_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterEdgeTests");
   log.branch("Running filter edge unit tests...");

   using namespace edge_tests;
   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "defaults", test_defaults },
      { "setters", test_setters },
      { "output_formats", test_output_formats },
      { "normal_encoding", test_normal_encoding },
      { "numeric_overflow", test_numeric_overflow },
      { "sampling", test_sampling }
   };

   int passed = 0;
   for (const auto &[name, test] : tests) {
      if (test(log)) passed++;
      else log.error("Test '%s' failed.", name);
   }

   Passed += passed;
   Total += std::size(tests);
   log.msg("Passed %d of %zu filter edge tests.", passed, std::size(tests));
}
