#include "../../link/simd_avx2.h"
#include "signed_distance.h"
#include "filter_derivatives.h"
#include "unit_filter_check.h"
#include <bs_thread_pool.h>

#include <cstring>
#include <numbers>
#include <utility>

namespace {

namespace sd = signed_distance;

bool test_exact_edt(kt::Log &Log)
{
   constexpr int width = 37, height = 35;
   std::vector<float> mask(width * height), input(mask.size()), squared(mask.size()), distance(mask.size());
   std::vector<sd::nearest_seed> seeds(mask.size());
   for (int shape = 0; shape < 5; ++shape) {
      for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
         const int r2 = (x - 16) * (x - 16) + (y - 16) * (y - 16);
         bool inside = false;
         switch (shape) {
            case 0: inside = x >= 4 and x < 16 and y >= 7 and y < 20; break;
            case 1: inside = r2 >= 16 and r2 <= 100; break;
            case 2: inside = x IS y and y < 15; break;
            case 3: inside = (x < 6 and y < 18) or (y < 4 and x < 20); break;
            case 4: inside = (x > 24 and y > 20) or (x < 6 and y > 11) or r2 < 9; break;
         }
         mask[y * width + x] = float(inside);
      }

      for (float seed_side : { 0.0f, 1.0f }) {
         for (size_t i = 0; i < mask.size(); ++i) input[i] = mask[i] IS seed_side ? 0 : sd::INF_SENTINEL;
         CHECK(sd::edt_squared_2d(input, width, height, squared), "Squared EDT");
         CHECK(sd::edt_2d_argmin(input, width, height, distance, seeds), "Argmin EDT");
         CHECK(distance IS squared, "Argmin and distance-only transforms agree");
         CHECK(sd::compute_signed_distance(mask, width, height, 0.5f, 100, sd::mode::SIGNED,
            sd::precision::BINARY, distance), "Binary signed EDT");
         for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
            const int i = y * width + x;
            int best = width * width + height * height, nearest = -1;
            bool tied = false;
            for (int qy = 0; qy < height; ++qy) for (int qx = 0; qx < width; ++qx) {
               const int q = qy * width + qx;
               if (mask[q] != seed_side) continue;
               const int dx = x - qx, dy = y - qy;
               const int d = dx * dx + dy * dy;
               if (d IS best) tied = true;
               if (d < best) {
                  best = d;
                  nearest = q;
                  tied = false;
               }
            }
            CHECK(std::abs(squared[i] - float(best)) < 1e-5f, "Squared distance at (%d,%d) for shape %d", x, y, shape);
            CHECK(seeds[i].X IS nearest % width and seeds[i].Y IS nearest / width and seeds[i].Tied IS tied,
               "Nearest seed or tie at (%d,%d) for shape %d", x, y, shape);
            if (mask[i] != seed_side) {
               const float expected = (std::sqrt(float(best)) - 0.5f) * (mask[i] > 0 ? -1.0f : 1.0f);
               CHECK(std::abs(distance[i] - expected) < 1e-5f, "Signed distance at (%d,%d) for shape %d", x, y, shape);
            }
         }
      }
   }

   // A sub-ULP cost in the horizontal pass can still decide the winner in the vertical pass.
   std::fill(input.begin(), input.end(), sd::INF_SENTINEL);
   input[0] = 0.00001f;
   input[2 * width] = 0;
   CHECK(sd::edt_2d_argmin(input, width, height, squared, seeds), "Weighted 2D EDT");
   CHECK(seeds[2 * width - 1].Y IS 2 and not seeds[2 * width - 1].Tied, "Preserve the first pass's fractional cost");
   return true;
}

bool test_half_pixel(kt::Log &Log)
{
   constexpr int width = 13, height = 22;
   std::vector<float> mask(width * height), rotated(mask.size()), flipped(mask.size());
   std::vector<float> normal(mask.size()), turn(mask.size()), flip(mask.size());

   for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
      const float value = x < 7 ? 1 : 0;
      mask[y * width + x] = value;
      rotated[x * height + (height - 1 - y)] = value;
      flipped[y * width + (width - 1 - x)] = value;
   }

   for (auto precision : { sd::precision::BINARY, sd::precision::ANTI_ALIASED }) {
      CHECK(sd::compute_signed_distance(mask, width, height, 0.5f, 100, sd::mode::SIGNED, precision, normal),
         "Vertical edge");
      CHECK(sd::compute_signed_distance(rotated, height, width, 0.5f, 100, sd::mode::SIGNED, precision, turn),
         "Horizontal edge");
      CHECK(sd::compute_signed_distance(flipped, width, height, 0.5f, 100, sd::mode::SIGNED, precision, flip),
         "Flipped edge");
      for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
         const float expected = float(x) - 6.5f;
         CHECK(normal[y * width + x] IS expected and turn[x * height + (height - 1 - y)] IS expected and
            flip[y * width + (width - 1 - x)] IS expected, "Half-pixel edge centring and symmetry");
      }
   }
   return true;
}

// Integrate the circle/pixel intersection analytically. Splitting at the horizontal pixel sides makes the
// clipped upper and lower bounds each a constant or a semicircle on every interval.

double circle_coverage(double X, double Y, double Radius)
{
   const double left = std::max(-Radius, X - 0.5), right = std::min(Radius, X + 0.5);
   const double lo = Y - 0.5, hi = Y + 0.5;
   if (left >= right or lo >= Radius or hi <= -Radius) return 0;
   std::array<double, 6> stops{ left, right, right, right, right, right };
   int count = 2;
   const double radius2 = Radius * Radius;
   for (double y : { lo, hi }) {
      if (std::abs(y) >= Radius) continue;
      const double x = std::sqrt(radius2 - y * y);
      for (double stop : { -x, x }) if (stop > left and stop < right) stops[count++] = stop;
   }
   std::sort(stops.begin(), stops.end());
   const auto integral = [&](double X) {
      return 0.5 * (X * std::sqrt(std::max(0.0, radius2 - X * X)) + radius2 * std::asin(X / Radius));
   };
   double area = 0;
   for (int i = 1; i < count; ++i) {
      const double a = stops[i - 1], b = stops[i], m = (a + b) * 0.5;
      const double y = std::sqrt(radius2 - m * m);
      if (std::min(y, hi) <= std::max(-y, lo)) continue;
      const double segment = integral(b) - integral(a);
      area += (y < hi ? segment : hi * (b - a)) - (-y > lo ? -segment : lo * (b - a));
   }
   return std::clamp(area, 0.0, 1.0);
}

// Clip the pixel square to the inside half-plane and calculate its area using the shoelace formula.

double half_plane_coverage(double Distance, double NX, double NY)
{
   using point = std::pair<double, double>;
   constexpr std::array<point, 4> square{ point{ -0.5, -0.5 }, { 0.5, -0.5 }, { 0.5, 0.5 }, { -0.5, 0.5 } };
   std::array<point, 5> clipped;
   int count = 0;
   for (int i = 0; i < 4; ++i) {
      const auto [x, y] = square[i];
      const auto [qx, qy] = square[(i + 1) % 4];
      const double a = Distance + x * NX + y * NY, b = Distance + qx * NX + qy * NY;
      if (a <= 0) clipped[count++] = { x, y };
      if ((a < 0 and b > 0) or (a > 0 and b < 0)) {
         const double t = a / (a - b);
         clipped[count++] = { x + t * (qx - x), y + t * (qy - y) };
      }
   }
   double area = 0;
   for (int i = 0; i < count; ++i) {
      const auto [x, y] = clipped[i];
      const auto [qx, qy] = clipped[(i + 1) % count];
      area += x * qy - y * qx;
   }
   return area * 0.5;
}

bool test_coverage_inversion(kt::Log &Log)
{
   for (int angle = 0; angle <= 90; ++angle) {
      const double nx = std::cos(angle * std::numbers::pi / 180), ny = std::sin(angle * std::numbers::pi / 180);
      for (int k = -9; k <= 9; ++k) {
         const double expected = k * (nx + ny) / 20;
         const double alpha = half_plane_coverage(expected, nx, ny);
         CHECK(std::abs(sd::gustavson_edge_df(nx, ny, alpha) - expected) < 1e-12,
            "Unit-square inversion at %d°", angle);
      }
   }
   return true;
}

bool test_half_planes(kt::Log &Log)
{
   constexpr int size = 160;
   std::vector<float> mask(size * size), distance(mask.size());
   for (int angle : { 0, 15, 30, 45 }) for (double phase : { 0.0, 0.13, 0.37, 0.5, 0.81 }) {
      const double nx = std::cos(angle * std::numbers::pi / 180), ny = std::sin(angle * std::numbers::pi / 180);
      const auto analytic = [&](int X, int Y) { return (X - 79.0) * nx + (Y - 79.0) * ny - phase; };
      for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
         mask[y * size + x] = float(half_plane_coverage(analytic(x, y), nx, ny));
      }
      CHECK(sd::compute_signed_distance(mask, size, size, 0.5f, 40, sd::mode::SIGNED,
         sd::precision::ANTI_ALIASED, distance), "Anti-aliased half-plane");
      // Keep the perpendicular foot and its reconstruction stencil clear of the image bounds.
      for (int y = 44; y < size - 44; ++y) for (int x = 44; x < size - 44; ++x) {
         const double expected = analytic(x, y);
         if (std::abs(expected) > 32) continue;
         const float actual = distance[y * size + x];
         const double tolerance = std::abs(expected) <= 2 ? 0.05 : 0.08;
         CHECK(std::abs(actual - expected) < tolerance, "Half-plane %d° phase %.2f at (%d,%d): %.6f vs %.6f",
            angle, phase, x, y, actual, expected);
      }
   }
   return true;
}

bool test_circles(kt::Log &Log)
{
   constexpr int size = 176;
   std::vector<float> mask(size * size), distance(mask.size());
   std::vector<sd::gradient> gradient(mask.size());
   for (double radius : { 11.65, 23.45, 39.35, 43.80 }) for (double phase : { 0.17, 0.63 }) {
      const double cx = 86 + phase, cy = 89 - phase * 0.81;
      for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
         mask[y * size + x] = float(circle_coverage(x - cx, y - cy, radius));
      }
      CHECK(sd::compute_signed_distance(mask, size, size, 0.5f, 40, sd::mode::SIGNED,
         sd::precision::ANTI_ALIASED, distance, gradient), "Anti-aliased circle");
      for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
         const double radial = std::hypot(x - cx, y - cy);
         const double expected = radial - radius;
         if (std::abs(expected) > 32 or radial < 2) continue;
         const int i = y * size + x;
         const double tolerance = std::abs(expected) <= 2 ? 0.05 : 0.08;
         CHECK(std::abs(distance[i] - expected) < tolerance, "Circle r=%.2f phase %.2f (%d,%d): %.6f vs %.6f",
            radius, phase, x, y, distance[i], expected);
         if (radial < radius * 0.4) continue;
         const auto [gx, gy] = gradient[i];
         CHECK(std::abs(std::hypot(gx, gy) - 1) < 1e-6, "Unit gradient length at (%d,%d)", x, y);
         const double angle = std::atan2(std::abs(gx * (y - cy) - gy * (x - cx)), gx * (x - cx) + gy * (y - cy));
         CHECK(angle < std::numbers::pi / 180, "Circle gradient r=%.2f at (%d,%d) with distance %.2f: %.2f°",
            radius, x, y, expected, angle * 180 / std::numbers::pi);
      }
   }
   return true;
}

bool test_scalar_crossings(kt::Log &Log)
{
   constexpr int size = 96;
   std::vector<float> mask(size * size), distance(mask.size());

   for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
      const double r = std::hypot(x - 46.7, y - 48.2) / 15;
      mask[y * size + x] = float(std::exp(-0.5 * r * r));
   }
   for (float threshold : { 0.3f, 0.5f, 0.7f }) {
      CHECK(sd::compute_signed_distance(mask, size, size, threshold, 32, sd::mode::SIGNED,
         sd::precision::ANTI_ALIASED, distance), "Gaussian iso-contour");
      const double radius = 15 * std::sqrt(-2 * std::log(double(threshold)));
      for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
         const double expected = std::hypot(x - 46.7, y - 48.2) - radius;
         if (std::abs(expected) > 1) continue;
         CHECK(std::abs(distance[y * size + x] - expected) < 0.05,
            "Gaussian threshold %.1f at (%d,%d): %.5f vs %.5f", threshold, x, y, distance[y * size + x], expected);
      }

      // On an axial sampled ramp, the bracketing interpolation is the exact iso-crossing.
      const std::array<float, 5> ramp{ 0, 0.2f, 0.4f, 0.6f, 0.8f };
      std::array<float, 5> strip;
      CHECK(sd::compute_signed_distance(ramp, 5, 1, threshold, 4, sd::mode::SIGNED,
         sd::precision::ANTI_ALIASED, strip), "Ramp crossing");
      for (int x = 0; x < 5; ++x) {
         CHECK(std::abs(strip[x] - (threshold * 5 - x)) < 1e-6f, "Linear crossing at threshold %.1f", threshold);
      }
   }
   return true;
}

bool test_edge_cases(kt::Log &Log)
{
   constexpr float range = 1.25f;
   constexpr auto nan = std::numeric_limits<float>::quiet_NaN();
   constexpr auto inf = std::numeric_limits<float>::infinity();
   for (auto precision : { sd::precision::BINARY, sd::precision::ANTI_ALIASED }) {
      for (auto [width, height] : { std::pair{ 1, 1 }, { 1, 9 }, { 9, 1 }, { 5, 7 } }) {
         std::vector<float> mask(width * height), distance(mask.size()), signed_dist(mask.size());
         std::vector<sd::gradient> gradient(mask.size());
         for (float pixel : { 0.0f, 1.0f, nan, inf, -inf }) {
            std::fill(mask.begin(), mask.end(), pixel);
            for (auto mode : { sd::mode::SIGNED, sd::mode::INSIDE, sd::mode::OUTSIDE, sd::mode::UNSIGNED }) {
               CHECK(sd::compute_signed_distance(mask, width, height, 0.5f, range, mode, precision, distance, gradient),
                  "Uniform mask");
               const float expected = pixel IS 1 ? (mode IS sd::mode::SIGNED ? -range :
                  (mode IS sd::mode::OUTSIDE ? 0 : range)) : (mode IS sd::mode::INSIDE ? 0 : range);
               for (size_t i = 0; i < mask.size(); ++i) {
                  CHECK(distance[i] IS expected and gradient[i].X IS 0 and gradient[i].Y IS 0, "Uniform distance");
               }
            }
         }
         if (mask.size() IS 1) continue;
         std::fill(mask.begin(), mask.end(), 1);
         mask[0] = nan;
         mask[1] = 0;
         CHECK(sd::compute_signed_distance(mask, width, height, 0.5f, range, sd::mode::SIGNED,
            precision, signed_dist, gradient), "Mixed non-finite mask");
         CHECK(signed_dist[1] IS 0.5f and signed_dist.back() IS -range, "Boundary and range clamp");
         CHECK(gradient.back().X IS 0 and gradient.back().Y IS 0, "Clamped gradient");
         for (auto mode : { sd::mode::INSIDE, sd::mode::OUTSIDE, sd::mode::UNSIGNED }) {
            CHECK(sd::compute_signed_distance(mask, width, height, 0.5f, range, mode, precision, distance),
               "Single-sided and unsigned distances");
            for (size_t i = 0; i < mask.size(); ++i) {
               const float d = signed_dist[i];
               const float expected = mode IS sd::mode::INSIDE ? std::max(0.0f, -d) :
                  (mode IS sd::mode::OUTSIDE ? std::max(0.0f, d) : std::abs(d));
               CHECK(distance[i] IS expected, "Distance mode consistency");
            }
         }
      }
   }

   std::array<float, 3> mask{ 0, 1, 0 }, distance;
   std::array<sd::gradient, 3> gradient;
   for (auto precision : { sd::precision::BINARY, sd::precision::ANTI_ALIASED }) {
      CHECK(sd::compute_signed_distance(mask, 3, 1, 0.5f, 4, sd::mode::SIGNED, precision, distance, gradient),
         "A symmetric medial-axis tie");
      CHECK(gradient[1].X IS 0 and gradient[1].Y IS 0, "Medial-axis gradient");
      CHECK(sd::compute_signed_distance(mask, 3, 1, 0.5f, 0, sd::mode::SIGNED, precision, distance, gradient),
         "Zero range");
      CHECK(std::all_of(distance.begin(), distance.end(), [](float D) { return D IS 0; }), "Zero-clamped distance");
      CHECK(not sd::compute_signed_distance(mask, 3, 1, nan, 4, sd::mode::SIGNED, precision, distance),
         "Reject non-finite threshold");
      CHECK(not sd::compute_signed_distance(mask, 3, 1, 0.5f, inf, sd::mode::SIGNED, precision, distance),
         "Reject non-finite range");
   }
   const std::array<float, 7> wide_strip{ 0, 1, 1, 1, 1, 1, 0 };
   std::array<float, 7> wide_distance;
   std::array<sd::gradient, 7> wide_gradient;
   CHECK(sd::compute_signed_distance(wide_strip, 7, 1, 0.5f, 4, sd::mode::SIGNED,
      sd::precision::ANTI_ALIASED, wide_distance, wide_gradient), "A tie between non-adjacent edges");
   CHECK(wide_distance[3] IS -2.5f and wide_gradient[3].X IS 0 and wide_gradient[3].Y IS 0, "Wide-strip medial axis");

   const std::array<float, 4> ramp{ 1, 0.75f, 0.5f, 0 };
   std::array<float, 4> field;
   std::array<sd::gradient, 4> directions;
   CHECK(sd::compute_signed_distance(ramp, 4, 1, 0.5f, 4, sd::mode::SIGNED,
      sd::precision::ANTI_ALIASED, field, directions), "Exact zero-crossing");
   CHECK(field[2] IS 0 and directions[2].X IS 1 and directions[2].Y IS 0, "Outward normal at the zero-contour");
   CHECK(sd::compute_signed_distance(ramp, 4, 1, 0.5f, 4, sd::mode::INSIDE,
      sd::precision::ANTI_ALIASED, field, directions), "Inward-distance gradient");
   CHECK(directions[1].X IS -1 and directions[1].Y IS 0 and directions[3].X IS 0, "One-sided gradient");
   return true;
}

bool test_workspace_budget(kt::Log &Log)
{
   constexpr int side = 32;
   std::vector<float> mask(side * side), distance(mask.size());
   for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
      mask[size_t(y) * side + x] = (x < side / 2) ? 0.25f : 0.75f;
   }

   const auto render = [&](sd::workspace_budget &Budget) {
      return sd::compute_signed_distance(mask, side, side, 0.5, 4, sd::mode::SIGNED, sd::precision::ANTI_ALIASED,
         distance, {}, sd::serial_dispatch{}, &Budget);
   };
   constexpr size_t budget_bytes = 48 * 1024;
   sd::workspace_budget sparse{ budget_bytes, 1 };
   CHECK(render(sparse) and not sparse.Exhausted, "The budget fits a sparse edge table");

   for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
      mask[size_t(y) * side + x] = (x + y) & 1;
   }
   sd::workspace_budget dense{ budget_bytes, 1 };
   CHECK(not render(dense) and dense.Exhausted, "Dense edge storage is charged against the budget");
   return true;
}

bool test_long_lines(kt::Log &Log)
{
   constexpr int length = 65535;
   std::vector<float> data(length, sd::INF_SENTINEL), squared(length);
   std::vector<int> indices(length);
   data[1] = 4.75f;
   data[193] = 13.5f;
   data[4097] = 0.125f;
   data[65004] = 0;
   for (int x = 50001; x < 50100; x += 3) data[x] = float(x % 11) * 0.125f;
   data[59939] = std::numeric_limits<float>::quiet_NaN();

   CHECK(sd::edt_1d_argmin(data, squared, indices), "Large weighted line");
   std::vector<int> seeds;
   for (int x = 0; x < length; ++x) if (std::isfinite(data[x]) and data[x] < sd::INF_SENTINEL) seeds.push_back(x);
   for (int p = 0; p < length; ++p) {
      double best = sd::INF_SENTINEL;
      int index = -1;
      for (const int q : seeds) {
         const double dx = double(p) - q, cost = dx * dx + data[q];
         if (cost < best) {
            best = cost;
            index = q;
         }
      }
      CHECK(squared[p] IS float(best) and indices[p] IS index, "Large weighted line at %d", p);
   }
   CHECK(sd::edt_1d(data, data) and data IS squared, "In-place distances");
   std::fill(data.begin(), data.end(), sd::INF_SENTINEL);
   CHECK(sd::edt_1d_argmin(data, squared, indices), "Seedless line");
   for (int p = 0; p < length; ++p) {
      CHECK(squared[p] IS sd::INF_SENTINEL and indices[p] IS -1, "Seedless sentinel at %d", p);
   }
   return true;
}

bool test_determinism(kt::Log &Log)
{
   constexpr int width = 131, height = 99;
   std::vector<float> mask(width * height), serial(mask.size()), parallel(mask.size());
   std::vector<sd::gradient> gs(mask.size()), gp(mask.size());
   for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
      mask[y * width + x] = float(circle_coverage(x - 51.7, y - 42.3, 28.6));
   }
   BS::thread_pool pool(4);
   const auto dispatch = [&](int Count, const auto &Work) {
      pool.detach_blocks(0, Count, Work);
      pool.wait();
   };
   for (auto precision : { sd::precision::BINARY, sd::precision::ANTI_ALIASED }) {
      for (auto mode : { sd::mode::SIGNED, sd::mode::INSIDE, sd::mode::OUTSIDE, sd::mode::UNSIGNED }) {
         CHECK(sd::compute_signed_distance(mask, width, height, 0.5f, 32, mode, precision, serial, gs), "Serial");
         CHECK(sd::compute_signed_distance(mask, width, height, 0.5f, 32, mode, precision, parallel, gp, dispatch),
            "Thread pool");
         CHECK(std::memcmp(serial.data(), parallel.data(), serial.size() * sizeof(float)) IS 0,
            "Serial and parallel distances differ");
         for (size_t i = 0; i < gs.size(); ++i) {
            CHECK(std::memcmp(&gs[i].X, &gp[i].X, sizeof(float)) IS 0 and
               std::memcmp(&gs[i].Y, &gp[i].Y, sizeof(float)) IS 0, "Serial and parallel gradients differ");
         }
      }
   }
   return true;
}

bool test_simd_kernels(kt::Log &Log)
{
   // 1. Blocked 32 x 32 float and double transpose across aligned and unaligned tile dimensions.
   for (auto [w, h] : { std::pair{ 1, 1 }, { 1, 7 }, { 7, 1 }, { 3, 5 }, { 4, 4 }, { 8, 8 },
         { 13, 17 }, { 29, 31 }, { 32, 32 } }) {
      const int src_stride = w + 5, dst_stride = h + 3;
      std::vector<float> fsrc(size_t(h) * src_stride, -1.0f);
      std::vector<double> dsrc(size_t(h) * src_stride, -1.0);
      for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
         const float fv = float(y * 100 + x) + 0.25f;
         fsrc[size_t(y) * src_stride + x] = fv;
         dsrc[size_t(y) * src_stride + x] = double(fv);
      }

      std::vector<float> fref(size_t(w) * dst_stride, -9.0f), fgot(fref);
      std::vector<double> dref(size_t(w) * dst_stride, -9.0), dgot(dref);
      sd::detail::transpose_tile_scalar(fsrc.data(), src_stride, fref.data(), dst_stride, w, h);
      sd::detail::transpose_tile_scalar(dsrc.data(), src_stride, dref.data(), dst_stride, w, h);

#ifdef KOTUKU_SSE2
      std::fill(fgot.begin(), fgot.end(), -9.0f);
      sd::detail::transpose_tile_f32_sse2(fsrc.data(), src_stride, fgot.data(), dst_stride, w, h);
      CHECK(fgot IS fref, "SSE2 float transpose %dx%d", w, h);
      std::fill(dgot.begin(), dgot.end(), -9.0);
      sd::detail::transpose_tile_f64_sse2(dsrc.data(), src_stride, dgot.data(), dst_stride, w, h);
      CHECK(dgot IS dref, "SSE2 double transpose %dx%d", w, h);
#endif
#ifdef KOTUKU_AVX2
      if (simd_has_avx2()) {
         std::fill(fgot.begin(), fgot.end(), -9.0f);
         sd::detail::transpose_tile_f32_avx2(fsrc.data(), src_stride, fgot.data(), dst_stride, w, h);
         CHECK(fgot IS fref, "AVX2 float transpose %dx%d", w, h);
         std::fill(dgot.begin(), dgot.end(), -9.0);
         sd::detail::transpose_tile_f64_avx2(dsrc.data(), src_stride, dgot.data(), dst_stride, w, h);
         CHECK(dgot IS dref, "AVX2 double transpose %dx%d", w, h);
      }
#endif
#ifdef KOTUKU_NEON
      std::fill(fgot.begin(), fgot.end(), -9.0f);
      sd::detail::transpose_tile_f32_neon(fsrc.data(), src_stride, fgot.data(), dst_stride, w, h);
      CHECK(fgot IS fref, "NEON float transpose %dx%d", w, h);
#endif
#ifdef KOTUKU_NEON64
      std::fill(dgot.begin(), dgot.end(), -9.0);
      sd::detail::transpose_tile_f64_neon(dsrc.data(), src_stride, dgot.data(), dst_stride, w, h);
      CHECK(dgot IS dref, "NEON64 double transpose %dx%d", w, h);
#endif
   }

   // 2. Mask classification including NaN, +/-Inf, -0.0f and threshold boundaries.
   constexpr float nan = std::numeric_limits<float>::quiet_NaN();
   constexpr float inf = std::numeric_limits<float>::infinity();
   const std::array<float, 11> pattern{ -inf, -1.0f, -0.0f, 0.0f, 0.499999f, 0.5f, 0.500001f, 1.0f, inf, nan, -nan };
   for (int n : { 1, 7, 15, 16, 17, 31, 32, 33, 67 }) {
      std::vector<float> mask(n);
      for (int i = 0; i < n; ++i) mask[i] = pattern[size_t(i) % pattern.size()];
      for (float threshold : { -0.5f, 0.0f, 0.5f }) {
         std::vector<uint8_t> ref(n), got(n);
         sd::detail::classify_mask_row_scalar(mask.data(), n, threshold, ref.data());
#ifdef KOTUKU_SSE2
         sd::detail::classify_mask_row_sse2(mask.data(), n, threshold, got.data());
         CHECK(got IS ref, "SSE2 classify_mask_row n=%d", n);
#endif
#ifdef KOTUKU_AVX2
         if (simd_has_avx2()) {
            sd::detail::classify_mask_row_avx2(mask.data(), n, threshold, got.data());
            CHECK(got IS ref, "AVX2 classify_mask_row n=%d", n);
         }
#endif
#ifdef KOTUKU_NEON
         sd::detail::classify_mask_row_neon(mask.data(), n, threshold, got.data());
         CHECK(got IS ref, "NEON classify_mask_row n=%d", n);
#endif
      }
   }

   // 3. Final binary sqrt/clamp/sign pass across aligned and unaligned widths.
   for (int n : { 1, 3, 4, 7, 8, 9, 37 }) {
      std::vector<float> sq(n), init(n);
      std::vector<uint8_t> sides(n);
      for (int i = 0; i < n; ++i) {
         sides[i] = (i % 3) ? sd::detail::INSIDE : 0;
         sq[i] = (i % 3) ? float((i % 19) * (i % 19) + 1) : 0.0f;
         init[i] = float(i) * 0.125f;
      }
      for (bool negate : { false, true }) {
         for (uint8_t target : { uint8_t(0), sd::detail::INSIDE }) {
            std::vector<float> ref = init, got = init;
            sd::detail::binary_finish_row_scalar(sq.data(), sides.data(), ref.data(), n, 12.5f, target, negate);
#ifdef KOTUKU_SSE2
            got = init;
            sd::detail::binary_finish_row_sse2(sq.data(), sides.data(), got.data(), n, 12.5f, target, negate);
            CHECK(std::memcmp(got.data(), ref.data(), size_t(n) * sizeof(float)) IS 0,
               "SSE2 binary_finish_row n=%d", n);
#endif
#ifdef KOTUKU_AVX2
            if (simd_has_avx2()) {
               got = init;
               sd::detail::binary_finish_row_avx2(sq.data(), sides.data(), got.data(), n, 12.5f, target, negate);
               CHECK(std::memcmp(got.data(), ref.data(), size_t(n) * sizeof(float)) IS 0,
                  "AVX2 binary_finish_row n=%d", n);
            }
#endif
#ifdef KOTUKU_NEON64
            got = init;
            sd::detail::binary_finish_row_neon(sq.data(), sides.data(), got.data(), n, 12.5f, target, negate);
            CHECK(std::memcmp(got.data(), ref.data(), size_t(n) * sizeof(float)) IS 0,
               "NEON64 binary_finish_row n=%d", n);
#endif
         }
      }
   }

   // 4. RGBA8 mask extraction kernels (alpha, straight/premultiplied channel, linear/LUT luminance).
   std::array<float, 256> lut;
   for (size_t i = 0; i < lut.size(); ++i) lut[i] = float(i * i) / (255.0f * 255.0f);
   for (int n : { 1, 3, 4, 7, 8, 9, 25 }) {
      std::vector<uint8_t> rgba(size_t(n) * 4);
      for (int i = 0; i < n; ++i) {
         rgba[size_t(i) * 4 + 0] = uint8_t((i * 37) & 0xff);
         rgba[size_t(i) * 4 + 1] = uint8_t((i * 73 + 11) & 0xff);
         rgba[size_t(i) * 4 + 2] = uint8_t((i * 113 + 29) & 0xff);
         rgba[size_t(i) * 4 + 3] = (i % 5 IS 0) ? 0 : uint8_t((i * 53 + 17) & 0xff);
      }
      std::vector<float> ref(n), got(n);
      constexpr int r_pos = 16, g_pos = 8, b_pos = 0, a_pos = 24;

      filter_mask_simd::extract_alpha_scalar(rgba.data(), ref.data(), n, a_pos >> 3);
#ifdef KOTUKU_SSE2
      filter_mask_simd::extract_alpha_sse2(rgba.data(), got.data(), n, a_pos);
      CHECK(got IS ref, "SSE2 extract_alpha n=%d", n);
#endif
#ifdef KOTUKU_AVX2
      if (simd_has_avx2()) {
         filter_mask_simd::extract_alpha_avx2(rgba.data(), got.data(), n, a_pos);
         CHECK(got IS ref, "AVX2 extract_alpha n=%d", n);
      }
#endif
#ifdef KOTUKU_NEON64
      filter_mask_simd::extract_alpha_neon(rgba.data(), got.data(), n, a_pos);
      CHECK(got IS ref, "NEON64 extract_alpha n=%d", n);
#endif

      filter_mask_simd::extract_channel_straight_scalar(rgba.data(), ref.data(), n, r_pos >> 3, a_pos >> 3);
#ifdef KOTUKU_SSE2
      filter_mask_simd::extract_channel_straight_sse2(rgba.data(), got.data(), n, r_pos, a_pos);
      CHECK(got IS ref, "SSE2 extract_channel_straight n=%d", n);
#endif
#ifdef KOTUKU_AVX2
      if (simd_has_avx2()) {
         filter_mask_simd::extract_channel_straight_avx2(rgba.data(), got.data(), n, r_pos, a_pos);
         CHECK(got IS ref, "AVX2 extract_channel_straight n=%d", n);
      }
#endif
#ifdef KOTUKU_NEON64
      filter_mask_simd::extract_channel_straight_neon(rgba.data(), got.data(), n, r_pos, a_pos);
      CHECK(got IS ref, "NEON64 extract_channel_straight n=%d", n);
#endif

      filter_mask_simd::extract_channel_premul_scalar(rgba.data(), ref.data(), n, r_pos >> 3, a_pos >> 3);
#ifdef KOTUKU_SSE2
      filter_mask_simd::extract_channel_premul_sse2(rgba.data(), got.data(), n, r_pos, a_pos);
      CHECK(got IS ref, "SSE2 extract_channel_premul n=%d", n);
#endif
#ifdef KOTUKU_AVX2
      if (simd_has_avx2()) {
         filter_mask_simd::extract_channel_premul_avx2(rgba.data(), got.data(), n, r_pos, a_pos);
         CHECK(got IS ref, "AVX2 extract_channel_premul n=%d", n);
      }
#endif
#ifdef KOTUKU_NEON64
      filter_mask_simd::extract_channel_premul_neon(rgba.data(), got.data(), n, r_pos, a_pos);
      CHECK(got IS ref, "NEON64 extract_channel_premul n=%d", n);
#endif

      filter_mask_simd::extract_luma_linear_scalar(rgba.data(), ref.data(), n,
         r_pos >> 3, g_pos >> 3, b_pos >> 3, a_pos >> 3);
      auto near_equal = [&](const std::vector<float> &A, const std::vector<float> &B) {
         for (int i = 0; i < n; ++i) if (std::abs(A[i] - B[i]) > 1e-6f) return false;
         return true;
      };
#ifdef KOTUKU_SSE2
      filter_mask_simd::extract_luma_linear_sse2(rgba.data(), got.data(), n, r_pos, g_pos, b_pos, a_pos);
      CHECK(near_equal(got, ref), "SSE2 extract_luma_linear n=%d", n);
#endif
#ifdef KOTUKU_AVX2
      if (simd_has_avx2()) {
         filter_mask_simd::extract_luma_linear_avx2(rgba.data(), got.data(), n, r_pos, g_pos, b_pos, a_pos);
         CHECK(near_equal(got, ref), "AVX2 extract_luma_linear n=%d", n);
      }
#endif
#ifdef KOTUKU_NEON
      filter_mask_simd::extract_luma_linear_neon(rgba.data(), got.data(), n, r_pos, g_pos, b_pos, a_pos);
      CHECK(near_equal(got, ref), "NEON extract_luma_linear n=%d", n);
#endif

      filter_mask_simd::extract_luma_lut_scalar(rgba.data(), ref.data(), n,
         r_pos >> 3, g_pos >> 3, b_pos >> 3, a_pos >> 3, lut.data());
#ifdef KOTUKU_AVX2
      if (simd_has_avx2()) {
         filter_mask_simd::extract_luma_lut_avx2(rgba.data(), got.data(), n, r_pos, g_pos, b_pos, a_pos, lut.data());
         CHECK(near_equal(got, ref), "AVX2 extract_luma_lut n=%d", n);
      }
#endif
   }

   return true;
}

} // namespace

void filter_contour_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterContourTests");
   for (auto test : { test_exact_edt, test_half_pixel, test_coverage_inversion, test_half_planes, test_circles,
         test_scalar_crossings, test_edge_cases, test_workspace_budget, test_long_lines, test_determinism,
         test_simd_kernels }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
