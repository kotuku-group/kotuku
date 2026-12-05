#include <array>
#include <limits>
#include <numbers>
#include "../radial_blur.h"
#include "unit_filter_check.h"

namespace {

using namespace radial_blur;

constexpr int GRID_MIN = -32, GRID_MAX = 32, GRID_SIZE = GRID_MAX - GRID_MIN;
const TClipRectangle<double> glRegion{ -12.0, -12.0, 12.0, 12.0 };
const agg::point_d glCentre{ 0.5, 0.5 };

template<class Channel, size_t N>
struct grid {
   std::array<Channel, GRID_SIZE * GRID_SIZE * N> Pixels{};

   Channel * at(int X, int Y) { return Pixels.data() + index(X, Y); }

   static size_t index(int X, int Y) { return ((Y - GRID_MIN) * GRID_SIZE + (X - GRID_MIN)) * N; }

   filter_blur::source<Channel, N> view(FEM Edge = FEM::TRANSPARENT) const {
      return { Pixels.data(), GRID_SIZE * N, GRID_MIN, GRID_MIN, { GRID_MIN, GRID_MIN, GRID_MAX, GRID_MAX }, Edge };
   }
};

// Reference positions are computed in client space without the evaluator's conjugated displacement matrices.

agg::point_d reference_position(mode Mode, double Strength, const agg::point_d &Centre,
   const agg::trans_affine &ToScene, double X, double Y, double T)
{
   const double sx = X + 0.5 - ToScene.tx, sy = Y + 0.5 - ToScene.ty;
   const double determinant = ToScene.sx * ToScene.sy - ToScene.shy * ToScene.shx;
   const double ux = (ToScene.sy * sx - ToScene.shx * sy) / determinant - Centre.x;
   const double uy = (ToScene.sx * sy - ToScene.shy * sx) / determinant - Centre.y;
   double qx, qy;
   if (Mode IS mode::ZOOM) {
      qx = Centre.x + ux * (1 + T * Strength);
      qy = Centre.y + uy * (1 + T * Strength);
   }
   else {
      const double radians = T * Strength * std::numbers::pi / 180.0;
      qx = Centre.x + ux * std::cos(radians) - uy * std::sin(radians);
      qy = Centre.y + ux * std::sin(radians) + uy * std::cos(radians);
   }
   ToScene.transform(&qx, &qy);
   return { qx - 0.5, qy - 0.5 };
}

template<class Channel, size_t N>
std::array<double, N> dense_reference(const grid<Channel, N> &Grid, mode Mode, double Strength,
   const agg::point_d &Centre, const agg::trans_affine &ToScene, int X, int Y)
{
   std::array<double, N> result{};
   constexpr int samples = 8192;
   for (int i = 0; i < samples; ++i) {
      const auto q = reference_position(Mode, Strength, Centre, ToScene, X, Y, (i + 0.5) / samples - 0.5);
      const int left = int(std::floor(q.x)), top = int(std::floor(q.y));
      for (int row : { top, top + 1 }) {
         for (int col : { left, left + 1 }) {
            if ((col < GRID_MIN) or (col >= GRID_MAX) or (row < GRID_MIN) or (row >= GRID_MAX)) continue;
            const double weight = (1 - std::abs(col - q.x)) * (1 - std::abs(row - q.y)) / samples;
            const auto pixel = Grid.Pixels.data() + Grid.index(col, row);
            for (size_t c = 0; c < N; ++c) result[c] += pixel[c] * weight;
         }
      }
   }
   return result;
}

bool test_ramp_and_identity(kt::Log &Log)
{
   grid<float, 1> ramp;
   for (int y = GRID_MIN; y < GRID_MAX; ++y) {
      for (int x = GRID_MIN; x < GRID_MAX; ++x) *ramp.at(x, y) = float(2 * x - 3 * y + 7);
   }
   kernel k;
   for (auto blur_mode : { mode::ZOOM, mode::SPIN }) {
      CHECK(build_kernel(k, blur_mode, 0, glCentre, glRegion, {}) IS ERR::Okay, "Build zero-strength kernel");
      CHECK((k.Count IS 1) and (k.ReachX IS 0) and (k.ReachY IS 0), "Zero strength has pointwise reach");
      CHECK(evaluate(k, ramp.view(), -5, 2)[0] IS *ramp.at(-5, 2), "Zero strength copies a signed sample exactly");
      CHECK(evaluate(k, ramp.view(FEM::CLAMP), GRID_MIN - 1, 0)[0] IS *ramp.at(GRID_MIN, 0),
         "Zero strength applies the edge mode");
      CHECK(evaluate(k, ramp.view(), GRID_MIN - 1, 0)[0] IS 0.0f, "Zero strength preserves transparent edges");
      const double strength = blur_mode IS mode::ZOOM ? 1.0 : 180.0;
      CHECK(build_kernel(k, blur_mode, strength, glCentre, glRegion, {}) IS ERR::Okay, "Build active kernel");
      CHECK(evaluate(k, ramp.view(), 0, 0)[0] IS 7.0f, "The centre stays stationary");
   }
   CHECK(build_kernel(k, mode::ZOOM, 0.7, glCentre, glRegion, {}) IS ERR::Okay, "Build zoom ramp kernel");
   CHECK(evaluate(k, ramp.view(), -5, 2)[0] IS -9.0f, "Symmetric zoom preserves a linear ramp");
   return true;
}

bool test_isolated_feature(kt::Log &Log)
{
   grid<float, 1> impulse;
   *impulse.at(8, 0) = 1;
   kernel k;
   CHECK(build_kernel(k, mode::ZOOM, 1, glCentre, glRegion, {}) IS ERR::Okay, "Build radial streak");
   CHECK(evaluate(k, impulse.view(), 11, 0)[0] > 0.05f, "Zoom spreads along the ray");
   CHECK(evaluate(k, impulse.view(), 0, 8)[0] IS 0.0f, "Zoom cannot change the ray angle");
   CHECK(build_kernel(k, mode::SPIN, 240, glCentre, glRegion, {}) IS ERR::Okay, "Build tangential streak");
   CHECK(evaluate(k, impulse.view(), 0, 8)[0] > 0.01f, "Spin follows the arc to 90 degrees");
   CHECK(evaluate(k, impulse.view(), 11, 0)[0] IS 0.0f, "Spin preserves radius beyond the bilinear footprint");
   return true;
}

bool test_full_turn_and_limits(kt::Log &Log)
{
   kernel k;
   CHECK(build_kernel(k, mode::SPIN, 360, glCentre, glRegion, {}) IS ERR::Okay, "Build a full turn");
   const int count = k.Count;
   const double spacing = 2 * std::numbers::pi / count;
   CHECK((count >= 3) and ((count % 2) IS 1), "A full turn has odd midpoint sampling");
   for (int i = 0; i < count; ++i) {
      const auto tap = k.Taps[i].at(1, 0);
      CHECK(std::abs(std::atan2(tap.y, tap.x + 1) - spacing * (i - count / 2)) < 1e-12,
         "Full turn uses distinct, evenly spaced angles including the interval across the seam");
   }
   CHECK(build_kernel(k, mode::SPIN, 360, glCentre, { -500.0, -500.0, 500.0, 500.0 }, {}) IS ERR::Okay,
      "Build a full turn over a large region");
   CHECK(k.Count IS MAX_SAMPLES, "Cap large sweeps");
   CHECK(build_kernel(k, mode::ZOOM, 1e-12, glCentre, glRegion, {}) IS ERR::Okay and (k.Count IS 3),
      "A tiny active sweep uses three samples");
   CHECK(build_kernel(k, mode::SPIN, 361, glCentre, glRegion, {}) IS ERR::OutOfRange and (k.Count IS 0),
      "Reject angles above a full turn without leaving a usable kernel");
   CHECK(build_kernel(k, mode::ZOOM, std::numeric_limits<double>::infinity(), glCentre, glRegion, {}) IS
      ERR::InvalidValue, "Reject non-finite strengths");
   CHECK(build_kernel(k, mode::SPIN, 10, glCentre, glRegion, { 0, 0, 0, 1, 0, 0 }) IS ERR::InvalidValue,
      "Reject singular transforms");
   CHECK(build_kernel(k, mode::ZOOM, 1, { 3 * FILTER_SAMPLE_LIMIT, 0 }, glRegion, {}) IS ERR::OutOfRange,
      "Reject taps outside addressable coordinates");
   return true;
}

bool test_affine_reference_and_reach(kt::Log &Log)
{
   grid<float, 2> field;
   grid<uint8_t, 4> colour;
   for (int y = GRID_MIN; y < GRID_MAX; ++y) {
      for (int x = GRID_MIN; x < GRID_MAX; ++x) {
         const double signal = std::sin(x * 0.29) * std::cos(y * 0.34);
         auto v = field.at(x, y);
         v[0] = float(signal);
         v[1] = float(std::sin((x + y) * 0.15));
         auto rgba = colour.at(x, y);
         rgba[0] = uint8_t(std::lround(50 + 35 * signal));
         rgba[1] = 15;
         rgba[2] = 0;
         rgba[3] = uint8_t(std::lround(130 + 40 * std::sin(y * 0.2)));
      }
   }

   const agg::trans_affine transforms[] = {
      { 0, 1, -1, 0, 4, -2 }, { 1.5, 0.4, 0.6, 0.75, -2.25, 3.5 }, { -1.2, 0.5, -0.25, 0.85, 3, 2 }
   };
   const agg::point_d centre{ -1.25, 3.5 };
   kernel k;
   for (const auto &transform : transforms) {
      for (auto blur_mode : { mode::ZOOM, mode::SPIN }) {
         const double strength = blur_mode IS mode::ZOOM ? 0.8 : 165.0;
         CHECK(build_kernel(k, blur_mode, strength, centre, glRegion, transform) IS ERR::Okay, "Build affine kernel");
         for (const auto pixel : { agg::point_i{ 0, 0 }, agg::point_i{ 4, -3 }, agg::point_i{ -7, 6 } }) {
            const auto vector = evaluate(k, field.view(), pixel.x, pixel.y);
            const auto rgba = evaluate(k, colour.view(), pixel.x, pixel.y);
            const auto expect_vector = dense_reference(field, blur_mode, strength, centre, transform, pixel.x, pixel.y);
            const auto expect_rgba = dense_reference(colour, blur_mode, strength, centre, transform, pixel.x, pixel.y);
            for (size_t c = 0; c < vector.size(); ++c) {
               CHECK(std::abs(vector[c] - expect_vector[c]) < 0.003,
                  "Float channel %zu differs from dense reference", c);
            }
            for (size_t c = 0; c < rgba.size(); ++c) {
               CHECK(std::abs(rgba[c] - expect_rgba[c]) < 0.2, "Byte channel %zu differs from dense reference", c);
            }
         }

         for (double x : { glRegion.left, 0.25, glRegion.right }) {
            for (double y : { glRegion.top, -0.75, glRegion.bottom }) {
               double sx = x, sy = y;
               transform.transform(&sx, &sy);
               sx -= 0.5;
               sy -= 0.5;
               for (int i = 0; i < k.Count; ++i) {
                  const double t = (i + 0.5) / k.Count - 0.5;
                  const auto q = reference_position(blur_mode, strength, centre, transform, sx, sy, t);
                  const auto delta = k.Taps[i].at(sx - k.CentreX, sy - k.CentreY);
                  CHECK((std::abs(sx + delta.x - q.x) < 1e-11) and (std::abs(sy + delta.y - q.y) < 1e-11),
                     "Tap positions must map through the affine transform");
                  CHECK((std::abs(std::floor(q.x) - sx) <= k.ReachX) and
                     (std::abs(std::ceil(q.x) - sx) <= k.ReachX) and (std::abs(std::floor(q.y) - sy) <= k.ReachY) and
                     (std::abs(std::ceil(q.y) - sy) <= k.ReachY), "Declared reach contains the bilinear footprint");
               }
            }
         }
      }
   }
   return true;
}

bool test_edge_and_invalid_weights(kt::Log &Log)
{
   const float scalar = 12;
   filter_blur::source<float, 1> source{ &scalar, 1, 0, 0, { 0, 0, 1, 1 }, FEM::TRANSPARENT };
   kernel k;
   CHECK(build_kernel(k, mode::ZOOM, 1, { 1.5, 0.5 }, { 0.0, 0.0, 1.0, 1.0 }, {}) IS ERR::Okay,
      "Build edge kernel");
   CHECK(std::abs(evaluate(k, source, 0, 0)[0] - 28.0 / 3) < 1e-6, "Transparent corners contribute weighted zero");
   for (auto edge : { FEM::CLAMP, FEM::REPEAT, FEM::MIRROR }) {
      source.Edge = edge;
      CHECK(evaluate(k, source, 0, 0)[0] IS 12.0f, "Extending edges preserve a constant");
   }

   const float vectors[] = { -6, 12, INVALID_FILTER_SAMPLE, 60, 6, 20 };
   const filter_blur::source<float, 2> field{ vectors, 6, 0, 0, { 0, 0, 3, 1 }, FEM::CLAMP };
   CHECK(build_kernel(k, mode::ZOOM, 1, glCentre, { 0.0, 0.0, 3.0, 1.0 }, {}) IS ERR::Okay,
      "Build vector edge kernel");
   const auto vector = evaluate(k, field, 1, 0);
   CHECK((std::abs(vector[0]) < 1e-6) and (vector[1] IS 16.0f), "Invalid vector corners are excluded as whole taps");
   return true;
}

} // namespace

void filter_radialblur_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterRadialBlurTests");
   for (auto test : { test_ramp_and_identity, test_isolated_feature, test_full_turn_and_limits,
         test_affine_reference_and_reach, test_edge_and_invalid_weights }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
