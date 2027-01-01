/*********************************************************************************************************************

Unit tests for FlowFX math core (flow_field.h): periodic 2D Perlin potential with analytic derivatives, divergence-free
curl, direction-field modes, cross-section profiles and taper, RK2 midpoint streamline integration, fractional-density
seeding determinism, clip-invariant stacking order, external-direction blending, periodic noise validation, and the
LIC grain, kernel normalisation, anti-aliased sampling and convolution, the clearance between strands, flat strand
ends, and the FOLDS stream function and fold shaping.
Included by classes/filter_flow.cpp and run through MODTest() with the option "filter:flow".

*********************************************************************************************************************/

#include "../../link/simd_avx2.h"
#include "unit_filter_check.h"

namespace flow_tests {

//********************************************************************************************************************
// Analytic partial derivatives of the Perlin potential must match central finite differences, and periodic domains
// must repeat both value and derivatives seamlessly.

bool test_perlin_derivatives(kt::Log &Log)
{
   const flow_field_params params = {
      .FieldMode = FLD::CURL,
      .Seed = 42,
      .OriginX = 3.5,
      .OriginY = -2.25,
      .WavelengthX = 12.0,
      .WavelengthY = 7.5,
      .Octaves = 3,
      .Persistence = 0.5,
      .Lacunarity = 2.0
   };
   const flow_field_sampler sampler(params);

   constexpr double h = 1e-5;
   for (int j = -4; j <= 4; j++) {
      for (int i = -4; i <= 4; i++) {
         const double x = double(i) * 2.3 + 0.37;
         const double y = double(j) * 1.9 - 0.61;
         const auto p = sampler.eval_potential(x, y);
         const auto derivative = sampler.eval_derivatives(x, y);
         CHECK((sampler.eval_value(x, y) IS p.Value) and (derivative.X IS p.Dx) and (derivative.Y IS p.Dy),
            "Separate potential and derivative sampling must agree at (%g, %g)", x, y);
         const double num_dx = (sampler.eval_potential(x + h, y).Value - sampler.eval_potential(x - h, y).Value) / (2.0 * h);
         const double num_dy = (sampler.eval_potential(x, y + h).Value - sampler.eval_potential(x, y - h).Value) / (2.0 * h);

         CHECK(std::abs(p.Dx - num_dx) < 1e-6, "Dx mismatch at (%g, %g): analytic=%g numeric=%g", x, y, p.Dx, num_dx);
         CHECK(std::abs(p.Dy - num_dy) < 1e-6, "Dy mismatch at (%g, %g): analytic=%g numeric=%g", x, y, p.Dy, num_dy);
      }
   }

   // Periodic wrapping repeats value and partial derivatives exactly.

   auto periodic = params;
   periodic.NoisePeriodX = 4;
   periodic.NoisePeriodY = 3;
   const flow_field_sampler p_sampler(periodic);
   const double px_span = double(periodic.NoisePeriodX) * periodic.WavelengthX;
   const double py_span = double(periodic.NoisePeriodY) * periodic.WavelengthY;

   for (int k = 0; k < 10; k++) {
      const double x = double(k) * 3.17 - 5.0;
      const double y = double(k) * 2.41 + 1.2;
      const auto a = p_sampler.eval_potential(x, y);
      const auto bx = p_sampler.eval_potential(x + px_span, y);
      const auto by = p_sampler.eval_potential(x, y + py_span);

      CHECK(std::abs(a.Value - bx.Value) < 1e-12 and std::abs(a.Dx - bx.Dx) < 1e-12 and std::abs(a.Dy - bx.Dy) < 1e-12,
         "Horizontal periodicity mismatch at (%g, %g)", x, y);
      CHECK(std::abs(a.Value - by.Value) < 1e-12 and std::abs(a.Dx - by.Dx) < 1e-12 and std::abs(a.Dy - by.Dy) < 1e-12,
         "Vertical periodicity mismatch at (%g, %g)", x, y);
   }

   return true;
}

//********************************************************************************************************************
// The Perlin potential has no contribution where the lattice coordinates cannot be sampled.

bool test_perlin_lattice_bounds(kt::Log &Log)
{
   const flow_field_sampler sampler({ .WavelengthX = 1e-20, .WavelengthY = 1e-20 });
   constexpr double infinity = std::numeric_limits<double>::infinity();
   constexpr double nan = std::numeric_limits<double>::quiet_NaN();

   for (const auto &point : { flow_vec2 { 1.0, 0.0 }, flow_vec2 { 0.0, -1.0 },
         flow_vec2 { infinity, 0.0 }, flow_vec2 { 0.0, nan } }) {
      const auto p = sampler.eval_potential(point.X, point.Y);
      CHECK((p.Value IS 0.0) and (p.Dx IS 0.0) and (p.Dy IS 0.0),
         "Expected a zero potential and derivatives outside the lattice at (%g, %g)", point.X, point.Y);
   }

   return true;
}

//********************************************************************************************************************
// The raw curl vector c = (dP/dy, -dP/dx) must be divergence-free everywhere.

bool test_curl_divergence_free(kt::Log &Log)
{
   const flow_field_params params = {
      .FieldMode = FLD::CURL,
      .Seed = 1337,
      .OriginX = 0.0,
      .OriginY = 0.0,
      .WavelengthX = 16.0,
      .WavelengthY = 10.0,
      .Octaves = 4,
      .Persistence = 0.5,
      .Lacunarity = 2.0
   };
   const flow_field_sampler sampler(params);

   constexpr double h = 1e-4;
   for (int j = -3; j <= 3; j++) {
      for (int i = -3; i <= 3; i++) {
         const double x = double(i) * 3.7 + 0.43;
         const double y = double(j) * 2.9 - 0.19;
         const auto cx_p = sampler.raw_curl(x + h, y).X;
         const auto cx_m = sampler.raw_curl(x - h, y).X;
         const auto cy_p = sampler.raw_curl(x, y + h).Y;
         const auto cy_m = sampler.raw_curl(x, y - h).Y;
         const double div = ((cx_p - cx_m) + (cy_p - cy_m)) / (2.0 * h);
         CHECK(std::abs(div) < 1e-6, "Non-zero curl divergence %g at (%g, %g)", div, x, y);
      }
   }

   return true;
}

//********************************************************************************************************************
// Direction evaluation: FieldStrength=0 gives exact Angle, FieldStrength=1 gives unit vectors.

bool test_direction_modes(kt::Log &Log)
{
   flow_field_params curl_params = {
      .FieldMode = FLD::CURL, .Seed = 7, .WavelengthX = 10.0, .WavelengthY = 10.0, .Octaves = 2
   };
   flow_field_params angle_params = curl_params;
   angle_params.FieldMode = FLD::PERLIN_ANGLE;

   const flow_field_sampler curl_s(curl_params);
   const flow_field_sampler angle_s(angle_params);

   const double rad = 35.0 * FLOW_DEG_TO_RAD;
   const auto v0_c = curl_s.eval_direction(4.2, 7.1, rad, 0.0);
   const auto v0_a = angle_s.eval_direction(4.2, 7.1, rad, 0.0);
   CHECK(std::abs(v0_c.X - std::cos(rad)) < 1e-12 and std::abs(v0_c.Y - std::sin(rad)) < 1e-12,
      "CURL FieldStrength=0 must equal base angle");
   CHECK(std::abs(v0_a.X - std::cos(rad)) < 1e-12 and std::abs(v0_a.Y - std::sin(rad)) < 1e-12,
      "PERLIN_ANGLE FieldStrength=0 must equal base angle");

   int differed = 0;
   for (int i = 0; i < 16; i++) {
      const double x = double(i) * 1.7 + 0.3;
      const double y = double(i) * 2.1 - 0.5;
      const auto vc = curl_s.eval_direction(x, y, rad, 1.0);
      const auto va = angle_s.eval_direction(x, y, rad, 1.0);
      CHECK(std::abs(std::hypot(vc.X, vc.Y) - 1.0) < 1e-12, "CURL direction must be unit length");
      CHECK(std::abs(std::hypot(va.X, va.Y) - 1.0) < 1e-12, "PERLIN_ANGLE direction must be unit length");
      if ((std::abs(vc.X - va.X) > 1e-3) or (std::abs(vc.Y - va.Y) > 1e-3)) differed++;
   }
   CHECK(differed > 0, "CURL and PERLIN_ANGLE should produce distinct directions");

   return true;
}

//********************************************************************************************************************
// Cross-section profiles and linear longitudinal taper.

bool test_profiles_and_taper(kt::Log &Log)
{
   for (const FLP prof : { FLP::CYLINDER, FLP::PARABOLA, FLP::COSINE, FLP::LINEAR, FLP::FLAT }) {
      CHECK(std::abs(flow_profile_height(prof, 0.0) - 1.0) < 1e-12, "Profile centre must be 1.0");
   }

   CHECK(std::abs(flow_profile_height(FLP::CYLINDER, 0.5) - std::sqrt(0.75)) < 1e-12, "CYLINDER at 0.5");
   CHECK(std::abs(flow_profile_height(FLP::PARABOLA, 0.5) - 0.75) < 1e-12, "PARABOLA at 0.5");
   CHECK(std::abs(flow_profile_height(FLP::COSINE, 0.5) - 0.5) < 1e-12, "COSINE at 0.5");
   CHECK(std::abs(flow_profile_height(FLP::LINEAR, 0.5) - 0.5) < 1e-12, "LINEAR at 0.5");
   CHECK(std::abs(flow_profile_height(FLP::FLAT, 0.5) - 1.0) < 1e-12, "FLAT at 0.5");

   CHECK(flow_profile_height(FLP::CYLINDER, 1.0) IS 0.0, "CYLINDER at 1.0");
   CHECK(flow_profile_height(FLP::PARABOLA, 1.0) IS 0.0, "PARABOLA at 1.0");
   CHECK(flow_profile_height(FLP::COSINE, 1.0) IS 0.0, "COSINE at 1.0");
   CHECK(flow_profile_height(FLP::LINEAR, 1.0) IS 0.0, "LINEAR at 1.0");
   CHECK(flow_profile_height(FLP::FLAT, 1.0) IS 1.0, "FLAT at 1.0");

   CHECK(flow_taper(0.0, 1.0) IS 1.0 and flow_taper(1.0, 1.0) IS 1.0, "Taper=1 must stay 1.0");
   CHECK(flow_taper(0.0, 0.0) IS 1.0, "The seed must always be full width");
   CHECK(flow_taper(-1.0, 0.0) IS 0.0, "Taper=0 must end at a point at the backward tip");
   CHECK(std::abs(flow_taper(-0.5, 0.25, GEZ::CUBIC_IN) - flow_taper(0.5, 0.25, GEZ::CUBIC_IN)) < 1e-12,
      "The taper must be symmetric about the seed");
   CHECK(flow_taper(1.0, 0.0) IS 0.0, "Taper=0 must end at a point");
   CHECK(std::abs(flow_taper(0.5, 0.0) - 0.5) < 1e-12, "Taper=0 must be half width at the middle");
   CHECK(std::abs(flow_taper(1.0, 0.25) - 0.25) < 1e-12, "The end width must equal the taper");
   CHECK(std::abs(flow_taper(0.5, 0.25) - 0.625) < 1e-12, "The taper must be linear along the strand");

   for (int e = int(GEZ::LINEAR); e <= int(GEZ::CIRCLE_IN_OUT); e++) {
      CHECK(flow_taper(0.0, 0.25, GEZ(e)) IS 1.0, "Every easing must start at full width");
      CHECK(std::abs(flow_taper(1.0, 0.25, GEZ(e)) - 0.25) < 1e-12, "Every easing must end at the taper");
   }
   CHECK(std::abs(flow_taper(0.5, 0.0, GEZ::CUBIC_IN) - 0.875) < 1e-12, "CUBIC_IN must hold the width late");
   CHECK(std::abs(flow_taper(0.5, 0.0, GEZ::OUT) - 0.25) < 1e-12, "OUT must narrow early");

   return true;
}

//********************************************************************************************************************
// RK2 midpoint streamline integrator: straight lines and circular vortex accuracy.

static flow_vec2 vortex_direction(double X, double Y)
{
   const double r = std::hypot(X, Y);
   return (r > 1e-9) ? flow_vec2 { -Y / r, X / r } : flow_vec2 { 0.0, 1.0 };
}

bool test_rk2_integrator(kt::Log &Log)
{
   std::vector<flow_vertex> poly;
   int samples = 0;
   auto horiz = [&](double, double) -> flow_vec2 {
      samples++;
      return { 1.0, 0.0 };
   };

   flow_trace_streamline(10.0, 5.0, 4, 2.0, true, horiz, poly);
   CHECK(poly.size() IS 5, "Expected 5 vertices, got %zu", poly.size());
   CHECK(samples IS 9, "Straight tracing must share one seed sample and use two samples per step");
   for (size_t i = 0; i < poly.size(); i++) {
      CHECK((poly[i].X IS (6.0 + 2.0 * double(i))) and (poly[i].Y IS 5.0)
         and (poly[i].T IS (0.5 * double(i) - 1.0)), "Bidirectional straight vertex %zu changed", i);
   }

   flow_trace_streamline(10.0, 5.0, 4, 2.0, false, horiz, poly);
   CHECK(poly.size() IS 5, "Forward trace must have 5 vertices");
   for (size_t i = 0; i < poly.size(); i++) {
      CHECK((poly[i].X IS (10.0 + 2.0 * double(i))) and (poly[i].Y IS 5.0)
         and (poly[i].T IS (0.25 * double(i))), "Forward straight vertex %zu changed", i);
   }

   flow_trace_streamline(10.0, 0.0, 20, 0.5, false, vortex_direction, poly);
   CHECK(poly.size() IS 21, "A gently curving vortex must use one segment per step");
   const double end_r = std::hypot(poly.back().X, poly.back().Y);
   CHECK(std::abs(end_r - 10.0) < 0.01, "RK2 vortex radius drift too large: %g", end_r);

   return true;
}

//********************************************************************************************************************
// Tight turns add vertices, preserve overall length and taper, and reduce drift from the circular path.

bool test_adaptive_vortex(kt::Log &Log)
{
   constexpr int STEPS = 9;
   constexpr double RADIUS = 2.0, STEP_LENGTH = 1.5;
   std::vector<flow_vertex> poly;
   flow_trace_streamline(RADIUS, 0.0, STEPS, STEP_LENGTH, true, vortex_direction, poly);
   CHECK((poly.size() > STEPS + 1) and (poly.size() <= STEPS * FLOW_MAX_SUBDIV + 1),
      "Unexpected vertex count for the tight vortex: %zu", poly.size());
   CHECK((poly.front().T IS -1.0) and (poly.back().T IS 1.0), "Taper must span both halves of the vortex");

   double arc_length = 0.0, adaptive_drift = 0.0;
   for (size_t i = 0; i < poly.size(); i++) {
      const auto &vertex = poly[i];
      adaptive_drift = std::max(adaptive_drift, std::abs(std::hypot(vertex.X, vertex.Y) - RADIUS));
      if (i > 0) {
         const auto &prev = poly[i - 1];
         CHECK(vertex.T > prev.T, "Taper must strictly increase at vertex %zu", i);
         arc_length += std::hypot(vertex.X - prev.X, vertex.Y - prev.Y);
      }
   }
   CHECK(std::abs(arc_length - STEPS * STEP_LENGTH) < 1e-12, "Subdivision changed strand length: %g", arc_length);

   flow_vec2 fixed { RADIUS, 0.0 };
   double fixed_drift = 0.0;
   for (int i = 0; i < STEPS - (STEPS / 2); i++) {
      const auto start = vortex_direction(fixed.X, fixed.Y);
      const auto mid = vortex_direction(fixed.X + 0.5 * STEP_LENGTH * start.X, fixed.Y + 0.5 * STEP_LENGTH * start.Y);
      fixed.X += STEP_LENGTH * mid.X;
      fixed.Y += STEP_LENGTH * mid.Y;
      fixed_drift = std::max(fixed_drift, std::abs(std::hypot(fixed.X, fixed.Y) - RADIUS));
   }
   CHECK(adaptive_drift < 0.1 * fixed_drift, "Adaptive radial drift %g exceeds 10%% of fixed-step drift %g",
      adaptive_drift, fixed_drift);
   return true;
}

//********************************************************************************************************************
// The midpoint and end each turn four degrees from the start, in opposite directions.

bool test_adaptive_inflection(kt::Log &Log)
{
   auto inflection = [](double X, double) -> flow_vec2 {
      double angle = 0.0;
      if (X > 0.75) angle = -4.0;
      else if (X > 0.25) angle = 4.0;
      angle *= FLOW_DEG_TO_RAD;
      return { std::cos(angle), std::sin(angle) };
   };
   std::vector<flow_vertex> poly;
   flow_trace_streamline(0.0, 0.0, 1, 1.0, false, inflection, poly);
   CHECK(poly.size() > 2, "The midpoint-to-end turn must trigger subdivision");
   CHECK((poly.front().T IS 0.0) and (poly.back().T IS 1.0), "Forward subdivision must preserve the taper span");
   return true;
}

//********************************************************************************************************************
// Separation checks whole segments, including crossings and endpoints.

bool test_streamline_separation(kt::Log &Log)
{
   flow_separation spacing(2.0);
   const std::vector<flow_vertex> occupied { { 0.0, -4.0, 0.0 }, { 0.0, 4.0, 1.0 } };
   CHECK(spacing.add(occupied), "The first segment must fit in the index");
   CHECK(not spacing.allows({ { -4.0, 0.0 }, { 4.0, 0.0 } }),
      "An interior crossing must be blocked even with distant endpoints");
   CHECK(not spacing.allows({ { -1.0, 0.0 }, { -1.0, 0.0 } }),
      "A seed within the separation distance must be blocked");
   CHECK(spacing.allows({ { 2.0, -4.0 }, { 2.0, 4.0 } }), "Exact minimum spacing must be allowed");
   CHECK(not spacing.allows({ { 1.0, 5.0 }, { 1.0, 7.0 } }), "The end of an earlier strand must block");
   CHECK(spacing.allows({ { 1.5, 5.5 }, { 1.5, 7.0 } }), "Euclidean distance beyond an end must be respected");

   const std::vector<flow_vertex> right { { 10.0, -4.0, 0.0 }, { 10.0, 4.0, 1.0 } };
   CHECK(spacing.add(right), "The second segment must fit in the index");
   std::vector<flow_vertex> poly;
   const auto horizontal = [](double, double) { return flow_vec2 { 1.0, 0.0 }; };
   const auto clear = [&](double AX, double AY, double BX, double BY) {
      return spacing.allows({ { AX, AY }, { BX, BY } });
   };

   flow_trace_streamline(5.0, 0.0, 8, 2.0, true, horizontal, poly, clear);
   CHECK(poly.size() IS 3, "The trace must stop independently at each end");
   CHECK((poly.front().X IS 3.0) and (poly.back().X IS 7.0), "The last clear RK2 vertices must be retained");
   CHECK((poly.front().T IS -1.0) and (poly.back().T IS 1.0), "Taper must span the surviving trace");
   flow_trace_streamline(1.0, 0.0, 8, 2.0, true, horizontal, poly, clear);
   CHECK(poly.empty(), "A seed within the spacing limit must be rejected");
   return true;
}

//********************************************************************************************************************
// Indexed lines stop both halves inside their first macro step, with two surviving substeps on either side.

bool test_adaptive_separation(kt::Log &Log)
{
   flow_separation spacing(0.1);
   for (const double y : { -1.0, 1.0 }) {
      const std::array<flow_vertex, 2> blocker { flow_vertex{ 0.0, y, 0.0 }, flow_vertex{ 4.0, y, 1.0 } };
      CHECK(spacing.add(blocker), "The separating line must fit in the index");
   }

   std::vector<flow_vertex> poly;
   auto clear = [&](double AX, double AY, double BX, double BY) {
      return spacing.allows({ { AX, AY }, { BX, BY } });
   };
   flow_trace_streamline(2.0, 0.0, 9, 1.5, true, vortex_direction, poly, clear);
   CHECK(poly.size() IS 5, "The curved trace must stop after two clear substeps in each direction");
   for (size_t i = 0; i < poly.size(); i++) {
      CHECK(std::abs(poly[i].T - (0.5 * double(i) - 1.0)) < 1e-12, "Wrong taper at surviving vertex %zu", i);
   }
   return true;
}

//********************************************************************************************************************
// Long, densely packed parallel segments must stay searchable after ordered insertion, on either axis.

bool test_dense_streamline_separation(kt::Log &Log)
{
   constexpr int rows = 2048;
   constexpr double pitch = 0.125;
   constexpr double half_length = 256.0;

   for (const bool vertical : { false, true }) {
      flow_separation spacing(0.03125);
      const auto point = [vertical](double Along, double Across) {
         return vertical ? flow_vec2 { Across, Along } : flow_vec2 { Along, Across };
      };

      for (int row = 0; row < rows; row++) {
         const double across = row * pitch;
         const auto a = point(-half_length, across), b = point(half_length, across);
         CHECK(spacing.allows({ a, b }), "A parallel strand at row %d must fit", row);
         const std::array<flow_vertex, 2> vertices { { { a.X, a.Y, 0.0 }, { b.X, b.Y, 1.0 } } };
         CHECK(spacing.add(vertices), "Indexing row %d must succeed", row);
      }

      for (int row = 0; row < rows; row++) {
         const double across = row * pitch;
         const auto a = point(0.0, across - 0.0625), b = point(0.0, across + 0.0625);
         CHECK(not spacing.allows({ a, b }), "A crossing in row %d must be blocked", row);
         CHECK(spacing.allows({ b, b }), "A seed between rows %d and %d must fit", row, row + 1);
      }
   }
   return true;
}

//********************************************************************************************************************
// Clearance is measured between the edges of strands with different widths.  Flat ends allow strands to be placed
// closer end to end than round ones.

bool test_strand_clearance(kt::Log &Log)
{
   const std::vector<flow_vertex> occupied { { -10.0, 0.0, 0.0 }, { 0.0, 0.0, 0.5 }, { 10.0, 0.0, 1.0 } };
   const flow_vec2 along { 1.0, 0.0 };

   for (const bool flat : { false, true }) {
      flow_clearance clearance(1.0);
      CHECK(clearance.allows({ { 0.0, 0.0 }, { 0.0, 0.0 }, along, 1.0, flat }), "An empty index must allow anything");
      CHECK(clearance.add(occupied, 3.0, flat), "The strand must fit in the index");

      // Centre lines must be 3 + Radius + 1 apart.
      for (const double radius : { 0.25, 1.0, 5.0 }) {
         const double y = 4.0 + radius;
         CHECK(clearance.allows({ { -5.0, y }, { 5.0, y }, along, radius, flat }),
            "A strand of radius %g must fit at the exact gap", radius);
         CHECK(not clearance.allows({ { -5.0, y - 0.01 }, { 5.0, y - 0.01 }, along, radius, flat }),
            "A strand of radius %g must be blocked inside the gap", radius);
      }

      // End to end, a round cap needs space for both radii.
      const double end = flat ? 11.0 : 15.0;
      CHECK(clearance.allows({ { end, 0.0 }, { 20.0, 0.0 }, along, 1.0, flat }), "The gap beyond an end must be free");
      CHECK(not clearance.allows({ { end - 0.01, 0.0 }, { 20.0, 0.0 }, along, 1.0, flat }),
         "The gap beyond an end must be kept clear");

      CHECK(not clearance.allows({ { 3.0, -20.0 }, { 3.0, 20.0 }, { 0.0, 1.0 }, 1.0, flat }),
         "A crossing with distant ends must be blocked");
      CHECK(not clearance.allows({ { 5.0, 1.0 }, { 5.0, 1.0 }, along, 1.0, flat }),
         "A seed on a strand must be blocked");
      CHECK(not clearance.allows({ { std::nan(""), 0.0 }, { 0.0, 50.0 }, along, 1.0, flat }),
         "An invalid position must be blocked");
   }

   // At a right angle this probe clears both rectangles by at least three units but lies inside the rounded joint.
   const std::vector<flow_vertex> bend { { 0.0, 0.0 }, { 20.0, 0.0 }, { 20.0, 20.0 } };
   const flow_footprint probe({ 24.0, -4.0 }, { 26.0, -4.0 }, along, 1.0, true);
   const flow_footprint outgoing({ 20.0, 0.0 }, { 20.0, 20.0 }, { 0.0, 1.0 }, 10.0, true);
   flow_clearance clearance(2.0);
   CHECK(clearance.add(bend, 10.0, true), "The bend must fit in the index");
   CHECK(not clearance.allows(probe), "An indexed bend must protect its rounded joint");
   CHECK(not outgoing.within(probe, 2.0) and outgoing.including_joint(along).within(probe, 2.0),
      "A new bend must check its rounded joint against existing strands");
   clearance.release();
   CHECK(clearance.allows(probe), "Releasing the index must discard the bend");
   return true;
}

//********************************************************************************************************************
// The distance between rectangles is compared with a dense sample of their outlines.

bool test_flat_clearance_distance(kt::Log &Log)
{
   constexpr int SAMPLES = 60;
   int near = 0, clear = 0, overlaps = 0;
   for (int i = 0; i < 400; i++) {
      auto unit = [&](int K) { return cellular_unit(cellular_cell_key(K, i, 91)); };
      auto make = [&](int K, double Spread) {
         const double angle = FLOW_TWO_PI * unit(K), length = 12.0 * unit(K + 1);
         const flow_vec2 axis = { std::cos(angle), std::sin(angle) };
         const flow_vec2 a = { Spread * unit(K + 2), Spread * unit(K + 3) };
         return flow_footprint(a, { a.X + (axis.X * length), a.Y + (axis.Y * length) }, axis,
            0.2 + (4.0 * unit(K + 4)), true);
      };
      const auto p = make(1, 0.0), q = make(6, 12.0);

      auto outline = [&](const flow_footprint &Area) {
         const auto c = Area.corners();
         const std::array<flow_vec2, 4> loop { c[0], c[2], c[3], c[1] };
         std::vector<flow_vec2> points;
         for (size_t s = 0; s < 4; s++) {
            const auto &from = loop[s], &to = loop[(s + 1) % 4];
            for (int n = 0; n < SAMPLES; n++) {
               const double t = double(n) / SAMPLES;
               points.push_back({ std::lerp(from.X, to.X, t), std::lerp(from.Y, to.Y, t) });
            }
         }
         return points;
      };
      auto contains = [](const flow_footprint &Area, flow_vec2 Point) {
         const double x = Point.X - Area.Line.A.X, y = Point.Y - Area.Line.A.Y;
         const double u = (x * Area.Axis.X) + (y * Area.Axis.Y), v = (y * Area.Axis.X) - (x * Area.Axis.Y);
         return (u >= 0.0) and (u <= std::sqrt(Area.Line.Length2)) and (std::abs(v) <= Area.Radius);
      };

      double distance = std::numeric_limits<double>::infinity();
      const auto p_points = outline(p), q_points = outline(q);
      for (const auto &a : p_points) {
         if (contains(q, a)) distance = 0.0;
         for (const auto &b : q_points) distance = std::min(distance, std::hypot(a.X - b.X, a.Y - b.Y));
      }
      for (const auto &b : q_points) if (contains(p, b)) distance = 0.0;

      // The sampled distance can exceed the true distance by up to half of the sample spacing.
      constexpr double GAP = 1.5, ERROR_LIMIT = 0.15;
      const bool within = p.within(q, GAP);
      CHECK(within IS q.within(p, GAP), "Clearance of pair %d must be symmetric", i);
      if (distance < GAP) CHECK(within, "Pair %d at distance %g must be blocked", i, distance);
      if (distance > GAP + ERROR_LIMIT) CHECK(not within, "Pair %d at distance %g must be allowed", i, distance);
      if (distance IS 0.0) overlaps++;
      else if (within) near++;
      else clear++;
   }
   CHECK((near > 20) and (clear > 20) and (overlaps > 20), "Poor coverage: %d near, %d clear, %d overlapping", near,
      clear, overlaps);
   return true;
}

//********************************************************************************************************************
// A bounded strand must keep its width and caps within the region.

bool test_footprint_inside(kt::Log &Log)
{
   const TClipRectangle<double> region { 0.0, 0.0, 20.0, 10.0 };
   const flow_vec2 across { 1.0, 0.0 };
   for (const bool flat : { false, true }) {
      const double inset = flat ? 0.0 : 3.0; // Only round caps extend beyond the ends
      CHECK(flow_footprint({ inset, 3.0 }, { 20.0 - inset, 3.0 }, across, 3.0, flat).inside(region),
         "A strand that touches three edges must be inside");
      CHECK(not flow_footprint({ inset - 0.01, 5.0 }, { 10.0, 5.0 }, across, 3.0, flat).inside(region),
         "The start must not cross the left edge");
      CHECK(not flow_footprint({ 10.0, 5.0 }, { 20.01 - inset, 5.0 }, across, 3.0, flat).inside(region),
         "The end must not cross the right edge");
      CHECK(not flow_footprint({ 5.0, 2.99 }, { 15.0, 2.99 }, across, 3.0, flat).inside(region),
         "The side must not cross the top edge");
      CHECK(not flow_footprint({ 5.0, 7.01 }, { 15.0, 7.01 }, across, 3.0, flat).inside(region),
         "The side must not cross the bottom edge");
      CHECK(not flow_footprint({ 10.0, 5.0 }, { std::nan(""), 5.0 }, across, 1.0, flat).inside(region),
         "An invalid position must be outside");
   }

   // The corners of a diagonal strand reach further than its centre line, by .5 * sqrt(2) in each direction.
   const double unit = std::sqrt(0.5);
   CHECK(flow_footprint({ 5.0, 5.0 }, { 9.29, 9.29 }, { unit, unit }, 1.0, true).inside(region),
      "The corners of a diagonal strand must fit");
   CHECK(not flow_footprint({ 5.0, 5.0 }, { 9.3, 9.3 }, { unit, unit }, 1.0, true).inside(region),
      "A corner of a diagonal strand must not cross the edge");

   // Two diagonal rectangles meet at (10, 0.8).  Their corners fit but the arc reaches y = -0.2.
   const flow_footprint bend({ 10.0, 0.8 }, { 15.0, 5.8 }, { unit, unit }, 1.0, true);
   CHECK(bend.inside(region), "The straight segment must fit");
   CHECK(not bend.inside(region, { 1.0, 0.0 }, { 0.0, 1.0 }, { unit, -unit }),
      "The rounded joint must stay within the bounds");
   return true;
}

//********************************************************************************************************************
// Square caps extend the tips in the direction of the end segments and keep their taper positions.

bool test_extend_tips(kt::Log &Log)
{
   std::vector<flow_vertex> poly { { 0.0, 0.0, -1.0 }, { 5.0, 0.0, 0.0 }, { 5.0, 5.0, 1.0 } };
   flow_extend_tips(poly, 2.0, 3.0);
   CHECK(poly.size() IS 5, "Two vertices must be added");
   CHECK((poly[0].X IS -2.0) and (poly[0].Y IS 0.0) and (poly[0].T IS -1.0), "The start must extend backward");
   CHECK((poly[4].X IS 5.0) and (poly[4].Y IS 8.0) and (poly[4].T IS 1.0), "The end must extend forward");

   std::vector<flow_vertex> seed { { 1.0, 1.0, 0.0 } };
   flow_extend_tips(seed, 2.0, 3.0);
   CHECK(seed.size() IS 1, "A strand with no length has no caps");
   return true;
}

//********************************************************************************************************************
// Deterministic seeding, fractional density monotonicity, cell range, and clip-invariant stacking order.

bool test_seeding_and_order(kt::Log &Log)
{
   const flow_seed_config cfg = {
      .SeedBase = flow_seed_base(99),
      .OriginX = 0.0,
      .OriginY = 0.0,
      .CellWidth = 10.0,
      .CellHeight = 10.0,
      .Jitter = 1.0,
      .Steps = 24,
      .StepsJitter = 0.25
   };

   auto gen = [&](double Density, int64_t I0, int64_t I1, int64_t J0, int64_t J1) {
      std::vector<flow_strand_seed> out;
      const flow_local_params local = { Density, 2.0, 0.0, 1.0, 1.0, 1.0, 0.2, 0.15 };
      const int max_c = flow_max_candidates(Density);
      for (int64_t j = J0; j <= J1; j++) {
         for (int64_t i = I0; i <= I1; i++) {
            flow_cell_seeds(cfg, i, j, i, j, max_c,
               [&](double, double) { return local; },
               [&](const flow_strand_seed &S) { out.push_back(S); });
         }
      }
      return out;
   };

   // Integer density gives exact count.
   const auto exact = gen(2.0, 0, 9, 0, 9);
   CHECK(exact.size() IS 200, "Density 2 over 100 cells gave %zu", exact.size());

   // Fractional density monotonicity: raising density only adds seeds.
   const auto low = gen(0.35, 0, 49, 0, 49);
   const double mean = double(low.size()) / 2500.0;
   CHECK(std::abs(mean - 0.35) < 0.03, "Density 0.35 mean was %g", mean);

   const auto high = gen(0.75, 0, 49, 0, 49);
   CHECK(high.size() >= low.size(), "Raising density lost seeds");
   size_t h = 0;
   for (const auto &s : low) {
      while ((h < high.size()) and (not ((high[h].I IS s.I) and (high[h].J IS s.J) and (high[h].K IS s.K)))) h++;
      CHECK(h < high.size(), "Seed (%" PRId64 ", %" PRId64 ", %u) lost when density increased", s.I, s.J, s.K);
      CHECK((high[h].X IS s.X) and (high[h].Y IS s.Y) and (high[h].ZKey IS s.ZKey),
         "Retained seed moved when density increased");
   }

   // Clip-invariant stacking order.
   auto all = gen(2.0, -3, 3, -3, 3);
   std::vector<flow_strand_seed> sub;
   for (const auto &s : all) if ((s.I >= 0) and (s.J <= 1)) sub.push_back(s);
   std::sort(all.begin(), all.end(), flow_before);
   std::sort(sub.begin(), sub.end(), flow_before);

   size_t p = 0;
   for (const auto &s : all) {
      if ((s.I >= 0) and (s.J <= 1)) {
         CHECK((p < sub.size()) and (sub[p].I IS s.I) and (sub[p].J IS s.J) and (sub[p].K IS s.K),
            "Subset order mismatch at %zu", p);
         p++;
      }
   }
   CHECK(p IS sub.size(), "Subset order count mismatch");

   // Stacking along a direction: seeds further along (0, -1), i.e. higher up, come first and so lie beneath.  The
   // order is clip-invariant, and seeds with the same projection fall back to flow_before().
   const auto by_y = gen(2.0, -3, 3, -3, 3);
   std::vector<flow_strand_order> all_order, sub_order;
   flow_sort_along(by_y, 0.0, -1.0, all_order);
   for (size_t i = 1; i < all_order.size(); i++) {
      const auto &a = by_y[all_order[i - 1].Index], &b = by_y[all_order[i].Index];
      CHECK(a.Y <= b.Y, "Seeds further along the direction must be stacked first");
   }
   flow_sort_along(sub, 0.0, -1.0, sub_order);
   p = 0;
   for (const auto &entry : all_order) {
      const auto &a = by_y[entry.Index];
      if ((a.I >= 0) and (a.J <= 1)) {
         CHECK(p < sub_order.size(), "Directional subset order is missing a seed at %zu", p);
         const auto &b = sub[sub_order[p].Index];
         CHECK((a.I IS b.I) and (a.J IS b.J) and (a.K IS b.K), "Directional subset order mismatch at %zu", p);
         p++;
      }
   }
   CHECK(p IS sub_order.size(), "Directional subset order count mismatch");

   const flow_strand_seed ties[] = { { .X = 1.0, .ZKey = 2 }, { .X = -1.0, .ZKey = 1 } };
   flow_sort_along(ties, 0.0, -1.0, sub_order);
   CHECK((sub_order.size() IS 2) and (sub_order[0].Index IS 1) and (sub_order[1].Index IS 0),
      "Equal projections must fall back to the random order");

   // Cell range expansion.
   flow_cell_range range;
   CHECK(flow_cells(0.0, 0.0, 10.0, 10.0, 0.0, 0.0, 30.0, 20.0, 5.0, range), "flow_cells failed");
   CHECK((range.I0 IS -1) and (range.I1 IS 3) and (range.J0 IS -1) and (range.J1 IS 2),
      "Unexpected expanded range %" PRId64 "..%" PRId64 ", %" PRId64 "..%" PRId64,
      range.I0, range.I1, range.J0, range.J1);

   return true;
}

//********************************************************************************************************************
// Direction blending weights the field by its magnitude, falls back to the base direction for degenerate input, and
// is unit length for every strength.

bool test_blend_direction(kt::Log &Log)
{
   const flow_vec2 u0 = { 1.0, 0.0 };

   auto r = flow_blend_direction(u0, { 0.0, 5.0 }, 1.0);
   CHECK((std::abs(r.X) < 1e-12) and (std::abs(r.Y - 1.0) < 1e-12), "Full strength must follow the field");

   r = flow_blend_direction(u0, { 0.0, 5.0 }, 0.0);
   CHECK((r.X IS 1.0) and (r.Y IS 0.0), "Zero strength must return the base direction");

   r = flow_blend_direction(u0, { 0.0, 1e-9 }, 1.0);
   CHECK((r.X IS 1.0) and (r.Y IS 0.0), "A degenerate field must return the base direction");

   r = flow_blend_direction(u0, { std::numeric_limits<double>::quiet_NaN(), 1.0 }, 1.0);
   CHECK((r.X IS 1.0) and (r.Y IS 0.0), "A non-finite field must return the base direction");

   r = flow_blend_direction(u0, { -1.0, 0.0 }, 0.5);
   CHECK((r.X IS 1.0) and (r.Y IS 0.0), "Opposing vectors at half strength must return the base direction");

   for (int k = 1; k < 10; k++) {
      const double s = double(k) / 10.0;
      r = flow_blend_direction(u0, { 0.3, -0.8 }, s);
      CHECK(std::abs(std::hypot(r.X, r.Y) - 1.0) < 1e-12, "Blend at strength %g is not unit length", s);
      CHECK(r.Y < 0.0, "Blend at strength %g must turn towards the field", s);
   }

   // A weaker field pulls less, and full strength follows any field with a positive weight.

   const auto weak = flow_blend_direction(u0, { 0.0, 1.0 }, 0.5, 0.25);
   const auto strong = flow_blend_direction(u0, { 0.0, 1.0 }, 0.5, 2.0);
   CHECK((weak.Y > 0.0) and (weak.Y < strong.Y), "A weaker field must deflect less");
   r = flow_blend_direction(u0, { 0.0, 1.0 }, 1.0, 0.01);
   CHECK(std::abs(r.Y - 1.0) < 1e-12, "Full strength must follow a weak field");
   r = flow_blend_direction(u0, { 0.0, 1.0 }, 1.0, FLOW_CURL_EPSILON * 0.5);
   CHECK((r.X IS 1.0) and (r.Y IS 0.0), "A degenerate weighted field must return the base direction");
   r = flow_blend_vector(u0, { 0.0, 1e200 }, 0.5);
   CHECK(std::abs(r.Y - 1.0) < 1e-12, "A finite external vector must survive squared-length overflow");

   // A field that reverses by shrinking through zero must not flip the blended direction.  Normalising the field
   // alone turns the direction abruptly from one side of U0 to the other at t = 0.

   flow_vec2 prev = u0;
   for (int k = -100; k <= 100; k++) {
      const flow_vec2 v = { 0.0, double(k) / 100.0 };
      r = flow_blend_vector(u0, v, 0.3);
      const double turn = std::acos(std::clamp((r.X * prev.X) + (r.Y * prev.Y), -1.0, 1.0));
      CHECK((k IS -100) or (turn < 0.02), "Blend turned %g rad as the field passed t = %g", turn,
         double(k) / 100.0);
      prev = r;
   }
   return true;
}

//********************************************************************************************************************
// The built-in curl blended at an intermediate strength must turn smoothly everywhere.  Normalising the curl before
// blending kinked strands along every ridge of the potential, where the curl reverses as it passes through zero.

bool test_curl_blend_continuity(kt::Log &Log)
{
   const flow_field_sampler sampler({ .FieldMode = FLD::CURL, .Seed = 9, .Octaves = 2 });
   const double h = 1.0 / 512.0;
   const double rad = 1.4;
   double worst = 0.0;
   for (int j = 0; j < 512; j++) {
      for (int i = 0; i < 512; i++) {
         const double x = double(i) * h;
         const double y = double(j) * h;
         const auto a = sampler.eval_direction(x, y, rad, 0.3);
         const auto b = sampler.eval_direction(x + h, y, rad, 0.3);
         const auto c = sampler.eval_direction(x, y + h, rad, 0.3);
         worst = std::max({ worst, std::acos(std::clamp((a.X * b.X) + (a.Y * b.Y), -1.0, 1.0)),
            std::acos(std::clamp((a.X * c.X) + (a.Y * c.Y), -1.0, 1.0)) });
      }
   }
   CHECK(worst < 0.1, "Curl blend turned %g rad within 1/512 of a wavelength", worst);
   return true;
}

//********************************************************************************************************************
// The built-in noise must repeat over the seeding period: the period length must be a whole number of wavelengths
// and octave stacks need an integer Lacunarity.

bool test_noise_period(kt::Log &Log)
{
   int64_t period;
   CHECK(flow_noise_period(0, 8.0, 12.0, 3, 2.5, period) and (period IS 0), "Period 0 must disable wrapping");
   CHECK(flow_noise_period(4, 8.0, 16.0, 2, 2.0, period) and (period IS 2), "32 / 16 must give 2 noise cells");
   CHECK(flow_noise_period(25, 2.56, 16.0, 1, 2.5, period) and (period IS 4),
      "Floating-point percentages that divide exactly must be accepted");
   CHECK(not flow_noise_period(4, 8.0, 12.0, 1, 2.0, period), "32 / 12 must be rejected");
   CHECK(not flow_noise_period(1, 8.0, 16.0, 1, 2.0, period), "Half a wavelength must be rejected");
   CHECK(not flow_noise_period(4, 8.0, 16.0, 2, 2.5, period), "A fractional Lacunarity must be rejected");
   CHECK(flow_noise_period(4, 8.0, 16.0, 1, 2.5, period), "A single octave ignores Lacunarity");

   // A periodic sampler built from the resolved period repeats its direction field over the seeding period.

   flow_field_params params = { .FieldMode = FLD::CURL, .Seed = 77, .OriginX = 1.25, .OriginY = -3.0,
      .WavelengthX = 16.0, .WavelengthY = 32.0, .Octaves = 3, .Persistence = 0.6, .Lacunarity = 3.0 };
   CHECK(flow_noise_period(6, 8.0, 16.0, 3, 3.0, params.NoisePeriodX), "X period failed");
   CHECK(flow_noise_period(8, 8.0, 32.0, 3, 3.0, params.NoisePeriodY), "Y period failed");
   const flow_field_sampler sampler(params);
   for (int k = 0; k < 12; k++) {
      const double x = (double(k) * 3.7) - 9.0, y = (double(k) * 2.3) + 4.0;
      const auto a = sampler.eval_direction(x, y, 0.3, 0.8);
      const auto b = sampler.eval_direction(x + 48.0, y - 64.0, 0.3, 0.8);
      CHECK((std::abs(a.X - b.X) < 1e-9) and (std::abs(a.Y - b.Y) < 1e-9),
         "Periodic direction differs at (%g, %g)", x, y);
   }
   return true;
}

//********************************************************************************************************************
// Grain noise is bounded, periodic when requested, and its variance matches FLOW_GRAIN_SIGMA.  The axis resolver
// rounds the grain to a whole number of lattice cells per period.

bool test_grain_noise(kt::Log &Log)
{
   double spacing;
   int64_t period;
   flow_grain_axis(2.0, 0, 8.0, spacing, period);
   CHECK((spacing IS 2.0) and (period IS 0), "A non-periodic axis must keep the grain scale");
   flow_grain_axis(3.0, 4, 8.0, spacing, period);
   CHECK((period IS 11) and (std::abs(spacing - (32.0 / 11.0)) < 1e-12), "32 / 3 must round to 11 cells");
   flow_grain_axis(100.0, 1, 8.0, spacing, period);
   CHECK((period IS 1) and (spacing IS 8.0), "A grain larger than the period must use one cell");

   flow_grain_noise grain = { .Seed = flow_seed_base(5), .OriginX = 0.5, .OriginY = -1.5, .InvSpacingX = 0.5,
      .InvSpacingY = 0.25, .PeriodX = 7, .PeriodY = 3 };

   double sum = 0.0, sum_sq = 0.0;
   int n = 0;
   for (int j = 0; j < 400; j++) {
      for (int i = 0; i < 400; i++) {
         const double x = (double(i) * 0.731) + 0.1, y = (double(j) * 1.379) - 0.2;
         const double v = grain.eval(x, y);
         CHECK((v >= -1.0) and (v <= 1.0), "Grain %g out of range at (%g, %g)", v, x, y);
         if ((i < 20) and (j < 20)) {
            const double w = grain.eval(x + 14.0, y - 12.0); // One period: 7 cells of 2 and 3 cells of 4
            CHECK(std::abs(v - w) < 1e-12, "Grain does not repeat at (%g, %g)", x, y);
         }
         sum += v;
         sum_sq += v * v;
         n++;
      }
   }

   // The periodic lattice has only 21 values, so check the variance on an aperiodic grain.

   grain.PeriodX = grain.PeriodY = 0;
   sum = sum_sq = 0.0;
   n = 0;
   for (int j = 0; j < 600; j++) {
      for (int i = 0; i < 600; i++) {
         const double v = grain.eval((double(i) * 0.731) + 0.1, (double(j) * 1.379) - 0.2);
         sum += v;
         sum_sq += v * v;
         n++;
      }
   }
   const double mean = sum / double(n);
   const double sd = std::sqrt((sum_sq / double(n)) - (mean * mean));
   CHECK(std::abs(mean) < 0.02, "Grain mean %g should be near zero", mean);
   CHECK(std::abs(sd - FLOW_GRAIN_SIGMA) < 0.02, "Grain deviation %g should be near %g", sd, FLOW_GRAIN_SIGMA);
   return true;
}

//********************************************************************************************************************
// The kernel's analytic normalisation gives the convolved grain unit variance whether the taps are independent or
// strongly correlated.  A straight horizontal field makes the trace exact.

bool test_lic_normalisation(kt::Log &Log)
{
   CHECK(std::abs(flow_grain_correlation(0.0) - 1.0) < 1e-6, "Correlation at lag 0 must be 1");
   CHECK(flow_grain_correlation(2.0) IS 0.0, "Correlation at lag 2 must be 0");
   CHECK((flow_grain_correlation(0.5) < 1.0) and (flow_grain_correlation(0.5) > flow_grain_correlation(1.0)),
      "Correlation must decrease with lag");
   CHECK(std::abs(flow_grain_correlation(1.0) - 25.0 / 181.0) < 1e-12,
      "Correlation at lag 1 must match the integral of the overlapping tails");

   const flow_grain_noise grain = { .Seed = flow_seed_base(11), .InvSpacingX = 1.0, .InvSpacingY = 1.0 };
   auto horizontal = [](double, double) { return flow_vec2 { 1.0, 0.0 }; };

   for (const auto &[steps, step] : { std::pair { 8, 0.25 }, std::pair { 24, 0.5 }, std::pair { 16, 1.0 },
        std::pair { 32, 2.0 } }) {
      flow_lic_kernel kernel(steps);
      kernel.set_grain(1.0 / step, 1.0 / step);
      CHECK(kernel.Steps IS steps, "Kernel has %d steps, expected %d", kernel.Steps, steps);
      CHECK(kernel.Weight[0] IS 1.0, "The centre weight must be 1");
      CHECK(kernel.TapStep * step <= FLOW_LIC_MAX_SAMPLE + 1e-12,
         "Taps are %g grain cells apart (steps %d, step %g)", kernel.TapStep * step, steps, step);

      double sum = 0.0, sum_sq = 0.0;
      int n = 0;
      for (int j = 0; j < 300; j++) {
         for (int i = 0; i < 40; i++) {
            // Rows four grain cells apart and columns spaced beyond the kernel length are independent.
            // Fractional lattice offsets vary from sample to sample so that the variance is averaged over the
            // cell, as it is across an image.
            const double fx = cellular_unit(cellular_cell_key(1, i, j));
            const double fy = cellular_unit(cellular_cell_key(2, i, j));
            const double v = flow_lic_sample((double(i) * ((2.0 * steps * step) + 3.0)) + fx,
               (double(j) * 4.0) + fy, step, kernel, grain, horizontal);
            sum += v;
            sum_sq += v * v;
            n++;
         }
      }
      const double mean = sum / double(n);
      const double sd = std::sqrt((sum_sq / double(n)) - (mean * mean));
      CHECK(std::abs(mean) < 0.15, "LIC mean %g should be near zero (steps %d, step %g)", mean, steps, step);
      CHECK(std::abs(sd - 1.0) < 0.15, "LIC deviation %g should be near 1 (steps %d, step %g)", sd, steps, step);
   }

   CHECK(flow_lic_height(0.0, 2.0) IS 1.0, "A zero sample must map to PeakHeight / 2");
   CHECK(flow_lic_height(100.0, 2.0) IS 2.0, "Large samples must clamp to PeakHeight");
   CHECK(flow_lic_height(-100.0, 2.0) IS 0.0, "Small samples must clamp to 0");
   CHECK(std::abs(flow_lic_height(FLOW_LIC_RANGE * 0.5, 1.0) - 0.75) < 1e-12, "Half the range must map to 0.75");
   return true;
}

//********************************************************************************************************************
// A field step longer than the grain must not alias.  Undersampled taps made the output repeat at the step length,
// so that a half-step shift decorrelated the output while a whole-step shift did not, which drew strands as twisted
// cords.  Properly sampled, the output varies smoothly along the streamline at the scale of the kernel.

bool test_lic_step_aliasing(kt::Log &Log)
{
   const flow_grain_noise grain = { .Seed = flow_seed_base(5), .InvSpacingX = 1.0, .InvSpacingY = 1.0 };
   auto horizontal = [](double, double) { return flow_vec2 { 1.0, 0.0 }; };

   for (const auto &[steps, step] : { std::pair { 40, 1.43 }, std::pair { 16, 3.0 } }) {
      flow_lic_kernel kernel(steps);
      kernel.set_grain(1.0 / step, 1.0 / step);
      CHECK(kernel.TapStep < 1.0, "Grain finer than the step must be sampled between field steps");

      auto correlation = [&](double Shift) {
         double sa = 0.0, sb = 0.0, saa = 0.0, sbb = 0.0, sab = 0.0;
         const int n = 2000;
         for (int i = 0; i < n; i++) {
            const double x = cellular_unit(cellular_cell_key(3, i, 0)) * 1000.0;
            const double y = double(i) * 4.0;
            const double a = flow_lic_sample(x, y, step, kernel, grain, horizontal);
            const double b = flow_lic_sample(x + Shift, y, step, kernel, grain, horizontal);
            sa += a; sb += b; saa += a * a; sbb += b * b; sab += a * b;
         }
         const double cov = (sab / n) - ((sa / n) * (sb / n));
         return cov / std::sqrt(((saa / n) - ((sa / n) * (sa / n))) * ((sbb / n) - ((sb / n) * (sb / n))));
      };

      const double half = correlation(0.5 * step);
      const double whole = correlation(step);
      CHECK(half > 0.95, "Half-step correlation %g must be high (steps %d, step %g)", half, steps, step);
      CHECK(half >= whole, "Half-step correlation %g must not fall below whole-step correlation %g", half,
         whole);
   }
   return true;
}

// The taps, weights and normalisation vary continuously with the grain width, so a smoothly mapped StrandWidth
// cannot produce seams.  Taps on the field steps reproduce the step kernel exactly.

bool test_lic_width_continuity(kt::Log &Log)
{
   auto horizontal = [](double, double) { return flow_vec2 { 0.8, 0.6 }; };
   const int steps = 24;
   const double step = 1.0;
   flow_lic_kernel kernel(steps);

   kernel.set_grain(4.0, 4.0);
   CHECK(kernel.TapStep IS 1.0, "Coarse grain must keep taps on the field steps");
   CHECK(int(kernel.Weight.size()) IS steps + 1, "Coarse grain must use %d taps per side", steps);

   // The grain is held fixed so that only the kernel's response to the width is measured.

   const flow_grain_noise grain = { .Seed = flow_seed_base(9), .InvSpacingX = 1.0, .InvSpacingY = 1.0 };
   double max_jump = 0.0, max_norm_jump = 0.0, previous = 0.0, previous_norm = 0.0;
   for (int i = 0; i <= 400; i++) {
      const double spacing = 0.5 + (double(i) * 0.005); // Crosses TapStep = 1 at spacing 2
      kernel.set_grain(spacing, spacing);
      const double v = flow_lic_sample(7.25, -3.5, step, kernel, grain, horizontal);
      if (i > 0) {
         max_jump = std::max(max_jump, std::abs(v - previous));
         max_norm_jump = std::max(max_norm_jump, std::abs(kernel.Norm / previous_norm - 1.0));
      }
      previous = v;
      previous_norm = kernel.Norm;
   }
   CHECK(max_jump < 0.05, "A 0.005 change in grain width changed the output by %g", max_jump);
   CHECK(max_norm_jump < 0.01, "A 0.005 change in grain width changed the normalisation by %g",
      max_norm_jump);
   CHECK(FLOW_LIC_MAX_SAMPLES >= 4 * FLOW_MAX_STEPS, "The tap cap must allow four taps per maximum step");
   return true;
}

// The row spans of a wide capsule must contain every pixel within its outer radius, including near-horizontal,
// near-vertical, very short and very thick capsules, and must narrow the rows of long diagonal capsules.

bool test_capsule_row_span(kt::Log &Log)
{
   constexpr int SIZE = 400;
   int capsules = 0, narrowed = 0;
   for (int i = 0; i < 3000; i++) {
      auto unit = [&](int K) { return cellular_unit(cellular_cell_key(K, i, 17)); };
      const double radius = 0.2 + (12.0 * unit(1) * unit(1));
      const double length = ((i % 5) IS 0) ? 2.0 * unit(2) : 150.0 * unit(2);
      double angle = FLOW_TWO_PI * unit(3);
      if ((i % 7) IS 0) angle = 1e-3 * (unit(3) - 0.5);
      else if ((i % 11) IS 0) angle = (0.5 * FLOW_PI) + (1e-3 * (unit(3) - 0.5));
      const double ax = 50.0 + (300.0 * unit(4)), ay = 50.0 + (300.0 * unit(5));

      flow_segment seg = { };
      seg.AX = float(ax);
      seg.AY = float(ay);
      seg.BX = float(ax + (length * std::cos(angle)));
      seg.BY = float(ay + (length * std::sin(angle)));
      seg.Radius = float(radius);
      const double pad = std::max(0.5, radius) + 1.0;
      seg.Left = int(std::clamp(std::floor(std::min(seg.AX, seg.BX) - pad), 0.0, double(SIZE)));
      seg.Right = int(std::clamp(std::ceil(std::max(seg.AX, seg.BX) + pad), 0.0, double(SIZE)));
      seg.Top = int(std::clamp(std::floor(std::min(seg.AY, seg.BY) - pad), 0.0, double(SIZE)));
      seg.Bottom = int(std::clamp(std::ceil(std::max(seg.AY, seg.BY) + pad), 0.0, double(SIZE)));

      const auto dx = double(seg.BX) - seg.AX, dy = double(seg.BY) - seg.AY;
      const double len2 = (dx * dx) + (dy * dy);
      const double max_radius = std::max(0.5, double(seg.Radius));
      const double outer = max_radius + 0.5;
      const flow_capsule_prep prep { dx, dy, (len2 > 1e-12) ? 1.0 / len2 : 0.0, 0.0, max_radius, 1.0 / max_radius,
         1.0, 1.0, outer * outer };
      const flow_capsule_rows rows(seg, prep, outer);
      if (not rows.Active) continue;
      capsules++;

      for (int y = seg.Top; y < seg.Bottom; y++) {
         const double qy = (double(y) + 0.5) - seg.AY;
         int left = seg.Left, right = seg.Right;
         rows.span(seg, qy, left, right);
         if ((right - left) < (seg.Right - seg.Left) - 2) narrowed++;
         for (int x = seg.Left; x < seg.Right; x++) {
            const double qx = (double(x) + 0.5) - seg.AX;
            const double u = std::clamp(((qx * dx) + (qy * dy)) * prep.InvLen2, 0.0, 1.0);
            const double px = qx - (u * dx), py = qy - (u * dy);
            const double d2 = (px * px) + (py * py);
            CHECK((not (d2 < prep.Outer2 * (1.0 + 1e-9))) or ((x >= left) and (x < right)),
               "Capsule %d excludes pixel (%d, %d) at distance %g of %g from row span [%d, %d)", i, x, y,
               std::sqrt(d2), outer, left, right);
         }
      }
   }
   CHECK(capsules > 1000, "Only %d capsules used row spans", capsules);
   CHECK(narrowed > 10000, "Only %d rows were narrowed", narrowed);
   return true;
}

// Flat strands must cover the area of a rectangle exactly along the pixel grid, with no seam or bulge at interior
// joints, and leave no hole on the outside of a bend.

bool test_flat_caps(kt::Log &Log)
{
   constexpr int SIZE = 64;
   auto render = [&](const std::vector<flow_vertex> &Poly, double Radius, double Taper = 1.0) {
      std::vector<flow_segment> segments;
      for (size_t i = 1; i < Poly.size(); i++) {
         flow_segment seg = { };
         seg.AX = float(Poly[i - 1].X);
         seg.AY = float(Poly[i - 1].Y);
         seg.BX = float(Poly[i].X);
         seg.BY = float(Poly[i].Y);
         seg.TA = float(Poly[i - 1].T);
         seg.TB = float(Poly[i].T);
         seg.Radius = float(Radius);
         seg.Peak = 1.0f;
         seg.Taper = Taper;
         seg.Right = seg.Bottom = SIZE;
         segments.push_back(seg);
      }
      std::vector<float> pixels(SIZE * SIZE);
      flow_prepare_caps(segments);
      for (size_t i = 0; i < segments.size(); i++) {
         flow_scan_capsule<true, FLP::FLAT, true>(segments[i], 0, SIZE, SIZE, 0, flow_easing(GEZ::LINEAR),
            [&](int32_t Index, float, float Alpha) { pixels[Index] = std::max(pixels[Index], Alpha); }, {}, 0, 1,
            flow_next_axis(segments, i));
      }
      return pixels;
   };
   auto total = [](const std::vector<float> &Pixels) { return std::accumulate(Pixels.begin(), Pixels.end(), 0.0); };

   // The ends lie at fractions of a pixel, and one joint falls on a pixel centre.  A segment without length is ignored.
   const auto whole = render({ { 10.25, 32.0, 0.0 }, { 40.75, 32.0, 0.0 } }, 4.0);
   const auto split = render({ { 10.25, 32.0, 0.0 }, { 20.5, 32.0, 0.0 }, { 20.5, 32.0, 0.0 }, { 31.3, 32.0, 0.0 },
      { 40.75, 32.0, 0.0 } }, 4.0);
   CHECK(std::abs(total(whole) - (30.5 * 8.0)) < 1e-3, "A flat strand must cover 244 pixels, not %g", total(whole));
   for (size_t i = 0; i < whole.size(); i++) {
      CHECK(std::abs(whole[i] - split[i]) < 1e-4, "Joints changed pixel %d,%d from %g to %g", int(i) % SIZE,
         int(i) / SIZE, whole[i], split[i]);
   }

   const auto dot = render({ { 20.5, 32.0, 0.0 }, { 20.75, 32.0, 0.0 } }, 4.0);
   CHECK(std::abs(total(dot) - 2.0) < 1e-3, "A strand shorter than a pixel must cover 2 pixels, not %g", total(dot));

   // A right angle.  Its outside is rounded and its inside is the overlap of the two rectangles.
   const auto bend = render({ { 10.0, 20.0, 0.0 }, { 40.0, 20.0, 0.0 }, { 40.0, 50.0, 0.0 } }, 6.0);
   for (int y = 0; y < SIZE; y++) {
      for (int x = 0; x < SIZE; x++) {
         const double px = x + 0.5, py = y + 0.5;
         const bool inside = ((px > 10.0) and (px <= 40.0) and (std::abs(py - 20.0) < 5.0)) or
            ((py >= 20.0) and (py < 50.0) and (std::abs(px - 40.0) < 5.0)) or
            (std::hypot(px - 40.0, py - 20.0) < 5.0);
         const bool outside = (px < 9.0) or (py > 51.0) or (py < 13.0) or (px > 47.0) or
            ((px > 40.0) and (py < 20.0) and (std::hypot(px - 40.0, py - 20.0) > 7.0)) or
            ((px < 33.0) and (py > 27.0));
         const float alpha = bend[(y * SIZE) + x];
         if (inside) CHECK(alpha > 0.999f, "Hole at %d,%d in a bend: %g", x, y, alpha);
         if (outside) CHECK(alpha IS 0.0f, "Pixel %d,%d lies outside of a bend: %g", x, y, alpha);
      }
   }

   // The outside of a tight curve must follow the taper from one segment to the next.  The width is constant across the
   // wedge at each joint, so it can differ from a smooth taper by half of the change over a segment.
   constexpr double RADIUS = 16.0, TAPER = 0.2, CURVE = 6.0, SWEEP = 1.5 * FLOW_PI;
   std::vector<flow_vertex> arc;
   for (int i = 0; i <= 12; i++) {
      const double t = double(i) / 12.0;
      arc.push_back({ 32.0 + (CURVE * std::cos(t * SWEEP)), 32.0 + (CURVE * std::sin(t * SWEEP)), t });
   }
   const auto curl = render(arc, RADIUS, TAPER);
   for (int y = 0; y < SIZE; y++) {
      for (int x = 0; x < SIZE; x++) {
         const double px = x + 0.5 - 32.0, py = y + 0.5 - 32.0;
         double angle = std::atan2(py, px);
         if (angle < 0.0) angle += FLOW_TWO_PI;
         const double t = angle / SWEEP, height = std::hypot(px, py) - CURVE;
         if ((height < 0.0) or (t < 0.1) or (t > 0.9)) continue;
         const double radius = RADIUS * (1.0 + ((TAPER - 1.0) * t));
         const float alpha = curl[(y * SIZE) + x];
         if (height < radius - 1.3) CHECK(alpha > 0.999f, "Notch at %d,%d in a tapered curve: %g", x, y, alpha);
         if (height > radius + 1.3) CHECK(alpha IS 0.0f, "Bulge at %d,%d in a tapered curve: %g", x, y, alpha);
      }
   }
   return true;
}

// set_grain() generates the fine tap weights by rotation and sums the weight products of each lag from running
// totals.  Both must match a direct evaluation of the window and the correlation sums, including anisotropic grain
// with lags beyond the half kernel and the finest tap spacing.

bool test_lic_grain_kernel(kt::Log &Log)
{
   struct grain_case { int Steps; double Sample, Norm; };
   const grain_case cases[] = {
      { 24, 0.8, 0.8 }, { 24, 0.03, 0.03 }, { 8, 0.25, 1.7 }, { 40, 0.05, 2.5 }, { 3, 0.4, 0.4 },
      { FLOW_MAX_STEPS, 1e-6, 1e-6 }, { FLOW_MAX_STEPS, 0.01, 20.0 }, { 16, 1.99, 1.99 }, { 4, 0.5, 10.0 }
   };

   for (const auto &test : cases) {
      flow_lic_kernel kernel(test.Steps);
      kernel.set_grain(test.Sample, test.Norm);
      CHECK(kernel.TapStep < 1.0, "Case %d/%g must use fine taps", test.Steps, test.Sample);
      CHECK(kernel.Weight[0] IS 1.0, "The centre weight must be 1");

      const int half = kernel.taps();
      double max_weight_error = 0.0;
      for (int k = 0; k <= half; k++) {
         const double expected = kernel.window(double(k) * kernel.TapStep);
         max_weight_error = std::max(max_weight_error, std::abs(kernel.Weight[k] - expected));
      }
      CHECK(max_weight_error < 1e-12, "Weights differ from the window by %g (case %d/%g)", max_weight_error,
         test.Steps, test.Sample);

      const double ratio = kernel.TapStep / test.Norm;
      double variance = 0.0;
      for (int lag = 0; lag <= 2 * half; lag++) {
         const double distance = double(lag) * ratio;
         if (distance >= 2.0) break;
         double products = 0.0;
         for (int i = -half; i + lag <= half; i++) {
            products += kernel.window(double(std::abs(i)) * kernel.TapStep) *
               kernel.window(double(std::abs(i + lag)) * kernel.TapStep);
         }
         variance += ((lag IS 0) ? 1.0 : 2.0) * products * flow_grain_correlation(distance);
      }
      const double expected_norm = 1.0 / (FLOW_GRAIN_SIGMA * std::sqrt(variance));
      CHECK(std::abs(kernel.Norm / expected_norm - 1.0) < 1e-12,
         "Norm %.17g differs from %.17g (case %d/%g/%g)", kernel.Norm, expected_norm, test.Steps, test.Sample,
         test.Norm);
   }
   return true;
}

//********************************************************************************************************************
// The FOLDS stream function has exact derivatives, and with equal wavelengths its contours are the streamlines that
// eval_direction() traces: the CURL direction is the normalised rotated gradient (dS/dy, -dS/dx) at every strength.

bool test_fold_stream(kt::Log &Log)
{
   const flow_field_sampler sampler({ .FieldMode = FLD::CURL, .Seed = 31, .OriginX = 2.0, .OriginY = -1.0,
      .WavelengthX = 24.0, .WavelengthY = 24.0, .Octaves = 3, .Persistence = 0.5, .Lacunarity = 2.0 });

   constexpr double h = 1e-5;
   for (const double strength : { 0.0, 0.3, 0.68, 1.0 }) {
      for (const double angle : { 0.0, 0.7, 2.9 }) {
         for (int k = 0; k < 40; k++) {
            const double x = (double(k) * 7.31) - 60.0;
            const double y = (double(k % 7) * 11.7) - 30.0;
            const auto s = sampler.eval_stream(x, y, angle, strength);
            const double num_dx = (sampler.eval_stream(x + h, y, angle, strength).Value -
               sampler.eval_stream(x - h, y, angle, strength).Value) / (2.0 * h);
            const double num_dy = (sampler.eval_stream(x, y + h, angle, strength).Value -
               sampler.eval_stream(x, y - h, angle, strength).Value) / (2.0 * h);
            CHECK(std::abs(s.Dx - num_dx) < 1e-5, "Stream Dx mismatch at (%g, %g): %g vs %g", x, y, s.Dx, num_dx);
            CHECK(std::abs(s.Dy - num_dy) < 1e-5, "Stream Dy mismatch at (%g, %g): %g vs %g", x, y, s.Dy, num_dy);

            const double speed = std::hypot(s.Dx, s.Dy);
            if (speed < 1e-3) continue; // Near a stagnation point the direction is ill-conditioned
            const auto d = sampler.eval_direction(x, y, angle, strength);
            const double tx = s.Dy / speed, ty = -s.Dx / speed;
            CHECK(std::abs(d.X - tx) < 1e-9 and std::abs(d.Y - ty) < 1e-9,
               "Stream contour (%g, %g) must follow the CURL direction (%g, %g) at strength %g, angle %g",
               tx, ty, d.X, d.Y, strength, angle);
         }
      }
   }

   // At zero strength the stream function is the base flow's alone, and contours are parallel at unit spacing.

   const auto base = sampler.eval_stream(5.0, 9.0, 0.0, 0.0);
   CHECK((base.Value IS 9.0) and (base.Dx IS 0.0) and (base.Dy IS 1.0),
      "Zero strength along +X must give S = y, got %g (%g, %g)", base.Value, base.Dx, base.Dy);
   return true;
}

//********************************************************************************************************************
// Fold cross-sections peak at whole phases, their means are exact, and the shaped height is continuous across crests
// and troughs while every fold varies independently.  The result stays in [0, 1], subsides to the mean where folds
// are absent or blurred away, and folds deepen where they spread out.

bool test_fold_shaper(kt::Log &Log)
{
   CHECK(flow_fold_ridge(FLP::COSINE, 3.0) IS 1.0, "Crests must lie at whole phases");
   CHECK(std::abs(flow_fold_ridge(FLP::COSINE, 3.5)) < 1e-12, "Troughs must lie at half phases");
   CHECK(std::abs(flow_fold_mean(FLP::COSINE) - 0.5) < 1e-6, "COSINE mean must be 0.5");
   CHECK(std::abs(flow_fold_mean(FLP::LINEAR) - 0.5) < 1e-6, "LINEAR mean must be 0.5");
   CHECK(std::abs(flow_fold_mean(FLP::CYLINDER) - (FLOW_PI / 4.0)) < 1e-3, "CYLINDER mean must be pi / 4");

   const flow_field_sampler envelope({ .FieldMode = FLD::CURL, .Seed = 12, .WavelengthX = 40.0, .WavelengthY = 40.0,
      .Octaves = 1 });

   for (const auto profile : { FLP::COSINE, FLP::LINEAR, FLP::CYLINDER, FLP::PARABOLA }) {
      const flow_fold_shaper shaper = { .Envelope = &envelope, .SeedBase = flow_seed_base(5), .FoldLength = 40.0,
         .HeightJitter = 0.6, .Profile = profile, .Mean = flow_fold_mean(profile) };

      // Sweep the phase across many folds at a fixed point.  Steps of 1e-4 phase change a smooth result by little,
      // except within the steep trough of a CYLINDER cross-section.

      const double tolerance = (profile IS FLP::CYLINDER) ? 0.05 : 0.002;
      double previous = shaper.height(17.0, -4.0, -6.0, 1.0, 0.5, 0.0);
      bool varied = false;
      for (int i = 1; i <= 120000; i++) {
         const double phase = -6.0 + (double(i) * 1e-4);
         const double v = shaper.height(17.0, -4.0, phase, 1.0, 0.5, 0.0);
         CHECK((v >= 0.0) and (v <= 1.0), "Height %g at phase %g must lie in [0, 1]", v, phase);
         CHECK(std::abs(v - previous) < tolerance, "Height jumped %g -> %g at phase %g (profile %d)", previous,
            v, phase, int(profile));
         if (std::abs(v - shaper.Mean) > 0.05) varied = true;
         previous = v;
      }
      CHECK(varied, "Folds must rise above the mean somewhere");

      // Crests differ from one another, and the result is deterministic.

      double lo = 1.0, hi = 0.0;
      for (int n = 0; n < 32; n++) {
         const double crest = shaper.height(17.0, -4.0, double(n), 1.0, 1.0, 0.0);
         CHECK(crest IS shaper.height(17.0, -4.0, double(n), 1.0, 1.0, 0.0), "Folds must be deterministic");
         lo = std::min(lo, crest);
         hi = std::max(hi, crest);
      }
      CHECK(hi - lo > 0.05, "HeightJitter must vary crest heights, range %g", hi - lo);

      CHECK(shaper.height(3.0, 2.0, 0.0, 1.0, 0.0, 0.0) IS shaper.Mean, "Zero coverage must leave flat cloth");
      CHECK(std::abs(shaper.height(3.0, 2.0, 0.0, 1.0, 1.0, 1.0) - shaper.Mean) < 1e-12,
         "Fully faded folds must rest at the mean");
      const double narrow = std::abs(shaper.height(3.0, 2.0, 0.0, 0.5, 1.0, 0.0) - shaper.Mean);
      const double wide = std::abs(shaper.height(3.0, 2.0, 0.0, 1.5, 1.0, 0.0) - shaper.Mean);
      CHECK(wide > narrow * 2.9, "Widely spaced folds must be deeper (%g vs %g)", wide, narrow);
   }

   const flow_fold_shaper coverage_shaper = { .Envelope = &envelope, .SeedBase = flow_seed_base(5),
      .FoldLength = 40.0 };
   for (int n = 0; n < 32; n++) {
      for (int x = 0; x < 80; x++) {
         const double near_empty = coverage_shaper.crest_amplitude(n, x, 12.0, 1e-6);
         const double near_full = coverage_shaper.crest_amplitude(n, x, 12.0, 1.0 - 1e-6);
         CHECK(near_empty < 1e-8, "Fold amplitude must approach zero as density falls to zero: %g", near_empty);
         CHECK(1.0 - near_full < 1e-8, "Fold amplitude must approach one as density rises to one: %g", near_full);
      }
   }
   return true;
}

//********************************************************************************************************************
// Clipped sample rows must use the same half-open bounds and the same samples as a full draw.

bool test_region_clip(kt::Log &Log)
{
   constexpr int scene_x = -23, scene_y = -8, width = 83, height = 26;
   constexpr int crop_x = 13, crop_y = 5, crop_width = 47, crop_height = 13;
   constexpr double translation = 0x1p52;
   const TClipRectangle<double> region { -18.5, -3.5, 32.5, 14.5 };
   const TClipRectangle<double> translated_region { translation + 1.0, 0.0, translation + 4.0, 32.0 };
   const std::array cases {
      std::pair{ agg::trans_affine(), region },
      std::pair{ agg::trans_affine(-1.0, 0.0, 0.0, -1.0, 16.0, 10.0), region },
      std::pair{ agg::trans_affine(0.7, -0.3, -0.25, 0.8, 2.75, -1.5), region },
      std::pair{ agg::trans_affine(0.0, 1.0, -1.0, 0.0, 6.0, 1.0), region },
      std::pair{ agg::trans_affine(0.25, 1.0, 0.0, 1.0, translation, 0.0), translated_region }
   };
   for (const auto &[transform, bounds] : cases) {
      const filter_region_clip full(transform, bounds, width, height, scene_x, scene_y);
      const filter_region_clip crop(transform, bounds, crop_width, crop_height, scene_x + crop_x, scene_y + crop_y);
      for (int y = 0; y < height; y++) {
         const auto span = full.span(y);
         std::array<flow_vec2, width> points;
         full.sample_row(y, span, [&](int X, double PX, double PY) { points[X] = { PX, PY }; });
         for (int x = 0; x < width; x++) {
            double px = scene_x + x + 0.5, py = scene_y + y + 0.5;
            transform.transform(&px, &py);
            const bool inside = (px >= bounds.left) and (px < bounds.right) and
               (py >= bounds.top) and (py < bounds.bottom);
            CHECK((inside IS ((x >= span.Left) and (x < span.Right))),
               "Clipped span disagrees with pixel membership at (%d, %d)", x, y);
            if (inside) {
               CHECK((std::abs(points[x].X - px) < 1e-12) and (std::abs(points[x].Y - py) < 1e-12),
                  "Clipped sample disagrees with direct projection at (%d, %d)", x, y);
            }
         }
         if ((y >= crop_y) and (y < crop_y + crop_height)) {
            const auto cropped = crop.span(y - crop_y);
            bool same_samples = true;
            crop.sample_row(y - crop_y, cropped, [&](int X, double PX, double PY) {
               const auto &p = points[X + crop_x];
               same_samples = same_samples and (PX IS p.X) and (PY IS p.Y);
            });
            for (int x = 0; x < crop_width; x++) {
               const bool inside = (x + crop_x >= span.Left) and (x + crop_x < span.Right);
               CHECK((inside IS ((x >= cropped.Left) and (x < cropped.Right))),
                  "Crop changed clip membership at (%d, %d)", x + crop_x, y);
            }
            CHECK(same_samples, "Crop changed the primitive coordinates sampled in row %d", y);
         }
      }
   }
   return true;
}

#ifdef KOTUKU_AVX2
//********************************************************************************************************************
// Compare the eight seeded streamlines with the scalar RK2 sampler, including clamped source borders, rotations,
// periodic grain on one axis, a uniform field and both the full-step and sub-step Hann kernels.

bool test_lic_simd(kt::Log &Log)
{
   if (not simd_has_avx2()) return true;
   using namespace flow_lic_simd;
   constexpr int width = 11, height = 7;
   std::array<flow_angle_pixel, width * height> pixels;
   filter_map_view map;
   map.Source = { .Data = (const uint8_t *)pixels.data(), .Width = width, .Height = height,
      .Stride = int(width * sizeof(flow_angle_pixel)), .OriginX = -3, .OriginY = -2,
      .Valid = { 0, 0, width, height }, .Format = filter_surface_format::VECTOR_F32 };
   set_flow_field_contract(map.Contract, false, MCH::BLUE);
   const flow_angle_table angles { .Pixels = pixels.data(), .Valid = map.Source.Valid, .OriginX = -3, .OriginY = -2 };
   flow_direction_field field { .Map = &map, .Angles = &angles, .ToScene = { 0.7, 0.1, -0.1, 0.7, 1, -1 } };
   auto inverse = field.ToScene;
   inverse.invert();
   const filter_region_clip clip(inverse, { -100, -100, 100, 100 }, width, height, -4, 0);
   const flow_base_direction base(0.72);
   const flow_grain_noise grain { .Seed = flow_seed_base(-7305), .OriginX = -1.75, .OriginY = 2,
      .InvSpacingX = 0.75, .InvSpacingY = 0.9, .PeriodX = 11 };
   constexpr double step = 1.3;
   tile cache;
   for (bool uniform : { false, true }) {
      for (int i = 0; i < width * height; i++) {
         const auto v = flow_angle_unit(uniform ? 0.4 : double(i) / (width * height * 2));
         pixels[i] = { float(v.X), float(v.Y) };
      }
      for (const auto &[angle, encoded] : { std::pair{ true, false }, { false, true }, { false, false } }) {
         field.Angle = angle;
         field.Encoded = encoded;
         for (double spacing : { 0.65, 2.25 }) {
            flow_lic_kernel kernel(6);
            kernel.set_grain(spacing, spacing);
            const double reach = step * std::ceil(kernel.taps() * kernel.TapStep);
            CHECK(not cache.prepare(clip, 0, 0, width, height, grain, field, FLOW_LATTICE_LIMIT),
               "Extreme streamline reach must use scalar sampling");
            CHECK(cache.prepare(clip, 0, 0, width, height, grain, field, reach), "Small LIC tile must fit");
            CHECK(cache.Uniform IS uniform, "Uniform field detection");
            seeds g, f;
            std::array<flow_vec2, 8> starts;
            bool valid = true;
            clip.sample_row(1, { 0, 8 }, [&](int Lane, double X, double Y) {
               starts[Lane] = { X, Y };
               valid = valid and g.set(Lane, (X - grain.OriginX) * grain.InvSpacingX,
                  (Y - grain.OriginY) * grain.InvSpacingY, cache.Grain);
               field.ToScene.transform(&X, &Y);
               valid = valid and f.set(Lane, X - 0.5, Y - 0.5, cache.Field);
            });
            CHECK(valid, "All seeds must lie within the prepared lattice");
            g.fill_tail(5);
            f.fill_tail(5);
            for (double strength : { 0.35, 1.0 }) {
               float values[8];
               sample(cache, g, f, grain, kernel, field, base.Unit, strength, step, values);
               for (int i = 0; i < 8; i++) {
                  const auto p = starts[(i < 5) ? i : 0];
                  const double expected = flow_lic_sample(p.X, p.Y, step, kernel, grain,
                     [&](double X, double Y) { return field(X, Y, base, strength); });
                  CHECK(std::abs(values[i] - expected) < 2.e-5, "LIC lane %d: expected %g, got %g", i,
                     expected, double(values[i]));
               }
            }
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// A 36-pixel reach exceeds the float tile budget.  Its replacement must reproduce every scalar tap's rounding,
// including negative origins, clamped borders and partial field strength.

bool test_lic_wide(kt::Log &Log)
{
   if (not simd_has_avx2() or not filter_simd_lerp_available()) return true;
   using namespace flow_lic_simd;
   std::array<flow_angle_pixel, TILE_WIDTH * TILE_HEIGHT> pixels;
   for (size_t i = 0; i < pixels.size(); i++) {
      const auto v = flow_angle_unit(double(i) / 91.0);
      pixels[i] = { float(v.X), float(v.Y) };
   }
   filter_map_view map;
   map.Source = { .Data = (const uint8_t *)pixels.data(), .Width = TILE_WIDTH, .Height = TILE_HEIGHT,
      .Stride = int(TILE_WIDTH * sizeof(flow_angle_pixel)), .OriginX = -17, .OriginY = 9,
      .Valid = { 0, 0, TILE_WIDTH, TILE_HEIGHT }, .Format = filter_surface_format::VECTOR_F32 };
   set_flow_field_contract(map.Contract, false, MCH::BLUE);
   flow_direction_field field { .Map = &map, .ToScene = { 4, 0, 0, 4, -3, 7 } };
   auto inverse = field.ToScene;
   inverse.invert();
   const filter_region_clip clip(inverse, { -100, -100, 100, 100 }, TILE_WIDTH, TILE_HEIGHT, -17, 9);
   const flow_base_direction base(0.72);
   const flow_grain_noise grain { .Seed = flow_seed_base(38), .InvSpacingX = 0.5, .InvSpacingY = 0.5,
      .PeriodX = 320, .PeriodY = 320 };
   constexpr double step = 1.8;
   flow_lic_kernel kernel(4);
   kernel.set_grain(2.0 / step, 2.0 / step);
   const double reach = step * std::ceil(kernel.taps() * kernel.TapStep);
   auto cache = std::make_unique<wide_tile>();
   CHECK(cache->prepare(clip, 0, 0, TILE_WIDTH, TILE_HEIGHT, grain, field, reach), "Long LIC tile must fit");
   CHECK(cache->Field.Width * cache->Field.Height > MAX_VERTICES, "Expected to exceed the short LIC tile budget");
   for (double strength : { 0.35, 1.0 }) {
      wide_batch batch { *cache, grain, field, base.Unit, strength };
      for (int x = 0; x < TILE_WIDTH; x += 4) {
         double px[4], py[4], result[4];
         clip.sample_row(1, { x, x + 4 }, [&](int X, double PX, double PY) {
            px[X - x] = PX;
            py[X - x] = PY;
         });
         CHECK(batch.sample(px, py, kernel, step, result), "Long LIC trace escaped its tile");
         for (int i = 0; i < 4; i++) {
            const double expected = flow_lic_sample(px[i], py[i], step, kernel, grain,
               [&](double X, double Y) { return field(X, Y, base, strength); });
            CHECK(result[i] IS expected, "Long LIC pixel %d: expected %.17g, got %.17g", x + i, expected, result[i]);
         }
      }
   }
   return true;
}
#endif

#undef CHECK

} // namespace flow_tests

//********************************************************************************************************************

void filter_flow_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterFlowTests");
   log.branch("Running FlowFX unit tests...");

   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "perlin_derivatives", flow_tests::test_perlin_derivatives },
      { "perlin_lattice_bounds", flow_tests::test_perlin_lattice_bounds },
      { "curl_divergence_free", flow_tests::test_curl_divergence_free },
      { "direction_modes", flow_tests::test_direction_modes },
      { "profiles_and_taper", flow_tests::test_profiles_and_taper },
      { "rk2_integrator", flow_tests::test_rk2_integrator },
      { "adaptive_vortex", flow_tests::test_adaptive_vortex },
      { "adaptive_inflection", flow_tests::test_adaptive_inflection },
      { "streamline_separation", flow_tests::test_streamline_separation },
      { "adaptive_separation", flow_tests::test_adaptive_separation },
      { "dense_streamline_separation", flow_tests::test_dense_streamline_separation },
      { "strand_clearance", flow_tests::test_strand_clearance },
      { "flat_clearance_distance", flow_tests::test_flat_clearance_distance },
      { "footprint_inside", flow_tests::test_footprint_inside },
      { "extend_tips", flow_tests::test_extend_tips },
      { "seeding_and_order", flow_tests::test_seeding_and_order },
      { "blend_direction", flow_tests::test_blend_direction },
      { "curl_blend_continuity", flow_tests::test_curl_blend_continuity },
      { "noise_period", flow_tests::test_noise_period },
      { "grain_noise", flow_tests::test_grain_noise },
      { "lic_normalisation", flow_tests::test_lic_normalisation },
      { "lic_step_aliasing", flow_tests::test_lic_step_aliasing },
      { "lic_width_continuity", flow_tests::test_lic_width_continuity },
      { "lic_grain_kernel", flow_tests::test_lic_grain_kernel },
#ifdef KOTUKU_AVX2
      { "lic_simd", flow_tests::test_lic_simd },
      { "lic_wide", flow_tests::test_lic_wide },
#endif
      { "capsule_row_span", flow_tests::test_capsule_row_span },
      { "flat_caps", flow_tests::test_flat_caps },
      { "fold_stream", flow_tests::test_fold_stream },
      { "fold_shaper", flow_tests::test_fold_shaper },
      { "region_clip", flow_tests::test_region_clip }
   };

   for (const auto &[name, test] : tests) {
      Total++;
      if (test(log)) Passed++;
      else log.error("Test '%s' failed.", name);
   }

   log.msg("Passed %d of %d FlowFX tests.", Passed, Total);
}
