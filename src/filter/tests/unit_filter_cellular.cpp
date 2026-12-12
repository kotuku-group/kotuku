#include "cellular_noise.h"
#include "unit_filter_check.h"

#include <array>

namespace {

constexpr int REFERENCE_RADIUS = 20;
constexpr int REFERENCE_DIAMETER = 2 * REFERENCE_RADIUS + 1;

struct feature {
   double X, Y, Height, Value, Angle;
};

feature feature_at(const cellular_params &Params, int64_t I, int64_t J, int X, int Y, int Octave)
{
   const auto seed = cellular_octave_seed(Params.Seed, Octave);
   const auto scale = int64_t(std::pow(Params.Lacunarity, Octave));
   const auto key = cellular_cell_key(seed, cellular_wrap(I + X, Params.PeriodX * scale),
      cellular_wrap(J + Y, Params.PeriodY * scale));
   const auto [low, high] = std::minmax(Params.HeightMin, Params.HeightMax);
   return {
      X + std::lerp(0.5, cellular_hash(key, 0), Params.Jitter),
      Y + std::lerp(0.5, cellular_hash(key, 1), Params.Jitter),
      std::lerp(low, high, cellular_hash(key, 2)),
      cellular_hash(key, 3),
      std::numbers::pi * cellular_hash(key, 4)
   };
}

double reference_distance(WLM Metric, double Dx, double Dy)
{
   const double x = std::abs(Dx), y = std::abs(Dy);
   switch (Metric) {
      case WLM::MANHATTAN: return x + y;
      case WLM::CHEBYSHEV: return std::max(x, y);
      case WLM::OCTAGONAL: return std::max({ x, y, (x + y) * std::sqrt(0.5) });
      default: return std::hypot(x, y);
   }
}

// Exhaustively visit the lattice in row order.  The oracle shares the feature hashes and applies no search pruning.

double reference_sample(const cellular_params &Params, double X, double Y, int Octave = 0, bool Reverse = false)
{
   const auto i0 = int64_t(std::floor(X)), j0 = int64_t(std::floor(Y));
   const double x = X - double(i0), y = Y - double(j0);
   const double stretch = std::pow(2.0, Params.Anisotropy);
   const bool weighted = (Params.Mode IS cellular_mode::WEIGHTED) or (Params.Mode IS cellular_mode::PEAKS);
   const bool smooth = (Params.Smoothness > 0) and (Params.Mode != cellular_mode::F2) and
      (Params.Mode != cellular_mode::F2_F1) and (Params.Mode != cellular_mode::EDGE);
   std::array<std::pair<double, double>, REFERENCE_DIAMETER * REFERENCE_DIAMETER> candidates;
   size_t count = 0;
   double first = INFINITY, second = INFINITY;
   feature nearest{};
   for (int j = -REFERENCE_RADIUS; j <= REFERENCE_RADIUS; ++j) {
      for (int i = -REFERENCE_RADIUS; i <= REFERENCE_RADIUS; ++i) {
         const auto point = feature_at(Params, i0, j0, Reverse ? -i : i, Reverse ? -j : j, Octave);
         double dx = x - point.X, dy = y - point.Y;
         if (Params.Anisotropy > 0) {
            const double c = std::cos(point.Angle), s = std::sin(point.Angle);
            const double xx = c * c / stretch + s * s * stretch;
            const double yy = s * s / stretch + c * c * stretch;
            const double xy = c * s * (1.0 / stretch - stretch);
            const double scaled_x = xx * dx + xy * dy;
            dy = xy * dx + yy * dy;
            dx = scaled_x;
         }
         const double value = reference_distance(Params.Metric, dx, dy) - (weighted ? point.Height : 0.0);
         if (smooth) candidates[count++] = { value, point.Value };
         if (value < first) {
            second = first;
            first = value;
            nearest = point;
         }
         else second = std::min(second, value);
      }
   }

   if (Params.Mode IS cellular_mode::EDGE) {
      double edge = INFINITY;
      for (int j = -REFERENCE_RADIUS; j <= REFERENCE_RADIUS; ++j) {
         for (int i = -REFERENCE_RADIUS; i <= REFERENCE_RADIUS; ++i) {
            const auto point = feature_at(Params, i0, j0, i, j, Octave);
            const double vx = point.X - nearest.X, vy = point.Y - nearest.Y;
            const double length = std::hypot(vx, vy);
            if (length > 0.0) {
               const double mx = (point.X + nearest.X) * 0.5, my = (point.Y + nearest.Y) * 0.5;
               edge = std::min(edge, ((mx - x) * vx + (my - y) * vy) / length);
            }
         }
      }
      return std::max(0.0, edge);
   }

   if (smooth) {
      const double scale = 0.25 * Params.Smoothness;
      double sum = 0, values = 0;
      for (size_t i = 0; i < count; ++i) {
         const auto [distance, value] = candidates[i];
         const auto weight = std::exp((first - distance) / scale);
         sum += weight;
         values += weight * value;
      }
      if (Params.Mode IS cellular_mode::CELL) return values / sum;
      first -= scale * std::log(sum);
   }

   switch (Params.Mode) {
      case cellular_mode::F2: return second;
      case cellular_mode::F2_F1: return second - first;
      case cellular_mode::CELL: return nearest.Value;
      case cellular_mode::PEAKS: return -first;
      default: return first;
   }
}

bool test_lattice_oracle(kt::Log &Log)
{
   for (auto metric : { WLM::EUCLIDEAN, WLM::MANHATTAN, WLM::CHEBYSHEV, WLM::OCTAGONAL }) {
      for (auto mode : { cellular_mode::F1, cellular_mode::F2, cellular_mode::F2_F1,
            cellular_mode::WEIGHTED, cellular_mode::PEAKS, cellular_mode::CELL }) {
         for (double smooth : { 0.0, 0.5, 1.0 }) {
            for (double anisotropy : { 0.0, 0.5, 1.0 }) {
               for (int i = 0; i < 12; ++i) {
                  const cellular_params params{ .Mode = mode, .Metric = metric, .Seed = i - 7, .Jitter = i % 3 * 0.5,
                     .HeightMin = (i % 2) ? -4.0 : 4.0, .HeightMax = (i % 2) ? 4.0 : -4.0,
                     .PeriodX = i % 5, .PeriodY = i % 7, .Smoothness = smooth, .Anisotropy = anisotropy };
                  const cellular_sampler sampler(params);
                  const double x = (i - 6) * 1.375 + (i + 0.25) / 256.0;
                  const double y = (4 - i) * 1.625 + (i + 0.75) / 128.0;
                  const double expected = reference_sample(params, x, y);
                  const double actual = sampler.sample(x, y);
                  CHECK(std::abs(actual - expected) < 1e-6,
                     "Oracle differs for mode %d, metric %d, smoothness %g, anisotropy %g, sample %d: %g vs %g",
                     int(mode), int(metric), smooth, anisotropy, i, actual, expected);
                  CHECK(actual IS sampler.sample(x, y, params.Jitter, 4, -4, params.Persistence, smooth, anisotropy),
                     "The mapped evaluator must agree with the constant evaluator");
                  if ((smooth > 0) and (mode != cellular_mode::F2) and (mode != cellular_mode::F2_F1)) {
                     CHECK(std::abs(expected - reference_sample(params, x, y, 0, true)) < 1e-12,
                        "Smooth reference must agree in reverse lattice order");
                  }
               }
            }
         }
      }
   }
   return true;
}

bool test_edge_distance(kt::Log &Log)
{
   cellular_params params{ .Mode = cellular_mode::EDGE, .Jitter = 0.0 };
   const cellular_sampler grid(params);
   for (int j = -4; j <= 4; ++j) {
      for (int i = -4; i <= 4; ++i) {
         const double x = i / 8.0, y = j / 8.0;
         const double expected = std::min(std::abs(x), std::abs(y));
         CHECK(grid.sample(x, y) IS expected, "Regular grid must give the exact square edge distance");
      }
   }

   params.Jitter = 1;
   params.Seed = 7;
   const auto a = feature_at(params, 0, 0, 0, 0, 0);
   const auto b = feature_at(params, 0, 0, 1, 0, 0);
   const double x = (a.X + b.X) * 0.5, y = (a.Y + b.Y) * 0.5;
   const double length = std::hypot(b.X - a.X, b.Y - a.Y);
   const double nx = (b.X - a.X) / length, ny = (b.Y - a.Y) / length;
   const cellular_sampler jittered(params);
   CHECK(jittered.sample(x, y) < 1e-12, "Distance must vanish on a jittered bisector");
   for (double step : { -0.001, 0.001 }) {
      CHECK(std::abs(jittered.sample(x + nx * step, y + ny * step) - std::abs(step)) < 1e-12,
         "Distance must have unit slope perpendicular to a jittered edge");
   }

   for (int i = 0; i < 16; ++i) {
      params.Seed = i;
      params.Jitter = 0.4 + 0.6 * (i % 2);
      params.PeriodX = i % 5;
      params.PeriodY = i % 7;
      const cellular_sampler sampler(params);
      for (double origin : { 0.0, 1e9, -1e9 }) {
         const double px = origin + i / 16.0, py = -origin - i / 32.0;
         CHECK(std::abs(sampler.sample(px, py) - reference_sample(params, px, py)) < 1e-12,
            "Jittered edge distance must match every bisector, including at large coordinates");
      }
   }
   return true;
}

bool test_anisotropy_limit(kt::Log &Log)
{
   constexpr double tiny = 1e-12;
   for (auto metric : { WLM::EUCLIDEAN, WLM::MANHATTAN, WLM::CHEBYSHEV, WLM::OCTAGONAL }) {
      cellular_params params{ .Metric = metric, .Seed = 7 };
      const cellular_sampler unstretched(params);
      params.Anisotropy = tiny;
      const cellular_sampler stretched(params);
      for (double origin : { 0.0, 1e15 }) {
         for (auto [x, y] : { std::pair(0.0, 0.125), std::pair(0.875, 0.125), std::pair(0.125, 0.875) }) {
            x += origin;
            y -= origin;
            const double expected = unstretched.sample(x, y);
            CHECK(std::abs(stretched.sample(x, y) - expected) < 1e-10,
               "Small anisotropy must approach the unstretched metric %d", int(metric));
            CHECK(std::abs(unstretched.sample(x, y, 1, 0, 1, 0.5, 0, tiny) - expected) < 1e-10,
               "A mapped anisotropy must also approach the unstretched metric %d", int(metric));
         }
      }
   }
   return true;
}

bool test_smooth_joins(kt::Log &Log)
{
   constexpr double step = 1e-6;
   const cellular_params base{ .Seed = 7, .HeightMin = 0, .HeightMax = 0 };
   const auto a = feature_at(base, 0, 0, 0, 0, 0);
   const auto b = feature_at(base, 0, 0, 1, 0, 0);
   const double x = (a.X + b.X) * 0.5, y = (a.Y + b.Y) * 0.5;

   // The two sites share a bisector and meet a third site at its circumcentre.
   const auto c = feature_at(base, 0, 0, 0, -1, 0);
   const double ux = b.X - a.X, uy = b.Y - a.Y, vx = c.X - a.X, vy = c.Y - a.Y;
   const double determinant = 2.0 * (ux * vy - uy * vx);
   const double uu = ux * ux + uy * uy, vv = vx * vx + vy * vy;
   const double jx = a.X + (uu * vy - vv * uy) / determinant;
   const double jy = a.Y + (ux * vv - vx * uu) / determinant;
   CHECK(std::abs(cellular_sampler(base).sample(jx, jy) - std::hypot(jx - a.X, jy - a.Y)) < 1e-12,
      "The circumcentre must be on the nearest three cells");

   for (auto mode : { cellular_mode::F1, cellular_mode::WEIGHTED, cellular_mode::PEAKS,
         cellular_mode::CELL, cellular_mode::EDGE }) {
      auto params = base;
      params.Mode = mode;
      params.Smoothness = 0.8;
      const cellular_sampler smooth(params);

      for (double t : { -4 * step, -step, step, 4 * step }) {
         const double sample = smooth.sample(x + t, y);
         CHECK(std::abs(sample - smooth.sample(x, y)) < 16 * std::abs(t),
            "Smooth mode %d must have a bounded gradient across a jittered bisector", int(mode));
         if (mode IS cellular_mode::EDGE) {
            CHECK(sample < t * t / 0.2 + 1e-15, "Smooth EDGE must approach zero with a flat slope");
         }
      }

      const double px = x + 0.15, py = y + 0.07;
      params.Smoothness = 0;
      const double sharp = cellular_sampler(params).sample(px, py);
      const double original_error = std::abs(smooth.sample(px, py) - sharp);
      params.Smoothness = 1e-5;
      const double limit_error = std::abs(cellular_sampler(params).sample(px, py) - sharp);
      CHECK((limit_error < 3e-6) and (limit_error <= original_error + 1e-12), "Smooth mode must converge to sharp");

      for (auto [dx, dy] : { std::pair(step, 0.0), std::pair(0.0, step), std::pair(-step, -step) }) {
         CHECK(std::abs(smooth.sample(jx + dx, jy + dy) - smooth.sample(jx, jy)) < 32 * step,
            "Smooth mode %d must have a bounded gradient at the triple junction", int(mode));
      }
   }

   const cellular_sampler sharp({ .Mode = cellular_mode::EDGE, .Jitter = 0 });
   const cellular_sampler smooth({ .Mode = cellular_mode::EDGE, .Jitter = 0, .Smoothness = 0.8 });
   const double crease = sharp.sample(0.2, 0.2) - sharp.sample(0.2 + step, 0.2 - step);
   const double rounded = smooth.sample(0.2, 0.2) - smooth.sample(0.2 + step, 0.2 - step);
   CHECK((crease > 0.9 * step) and (std::abs(rounded) < step * step * 16), "Smooth EDGE rounds the corner ridge");

   const cellular_sampler tiny_jitter({ .Mode = cellular_mode::EDGE, .Jitter = 1e-12, .Smoothness = 0.8 });
   for (auto [x, y] : { std::pair(0.2, 0.2), std::pair(0.5, 0.5), std::pair(0.0, 0.5) }) {
      const double expected = smooth.sample(x, y);
      CHECK(std::abs(tiny_jitter.sample(x, y) - expected) < 1e-10, "Smooth EDGE must be continuous at zero jitter");
      CHECK(std::abs(smooth.sample(x, y, 1e-12, 0, 1, 0.5, 0.8, 0) - expected) < 1e-10,
         "Smooth EDGE must also be continuous at zero mapped jitter");
   }
   return true;
}

bool test_cell_octaves(kt::Log &Log)
{
   for (double persistence : { 0.0, 0.35, 1.0 }) {
      const cellular_params params{ .Mode = cellular_mode::CELL, .Metric = WLM::OCTAGONAL, .Seed = 7,
         .Octaves = 4, .Persistence = persistence, .Lacunarity = 3, .PeriodX = 7, .PeriodY = 5, .Smoothness = 0.6,
         .Anisotropy = 0.75 };
      const cellular_sampler sampler(params);
      const auto profile = [](double Value) { return Value * Value; };
      for (int i = 0; i < 8; ++i) {
         const double x = i / 8.0, y = -i / 16.0;
         double total = 0, shaped_total = 0, weight = 0, amplitude = 1, frequency = 1;
         for (int octave = 0; octave < params.Octaves; ++octave) {
            const double value = reference_sample(params, x * frequency, y * frequency, octave);
            total += amplitude * value;
            shaped_total += amplitude * profile(value);
            weight += amplitude;
            amplitude *= persistence;
            frequency *= params.Lacunarity;
         }
         const double actual = sampler.sample(x, y);
         CHECK((actual >= 0) and (actual < 1), "Fractal CELL values must stay in [0, 1)");
         CHECK(std::abs(actual - total / weight) < 1e-6, "Fractal CELL must use the weighted octave mean");
         const double shaped = sampler.sample(x, y, 1, 0, 1, persistence, profile);
         CHECK(std::abs(shaped - shaped_total / weight) < 1e-6, "The profile must be applied before accumulation");
         CHECK(std::abs(actual - sampler.sample(x + params.PeriodX, y)) < 1e-12, "Repeat along X");
         CHECK(std::abs(actual - sampler.sample(x, y + params.PeriodY)) < 1e-12, "Repeat along Y");
      }
   }
   return true;
}

bool test_rotated_periods(kt::Log &Log)
{
   for (const auto &[px, py] : { std::pair(4, 6), std::pair(4, 0), std::pair(0, 6) }) {
      periodic_lattice lattice;
      periodic_domain_matrix matrix;
      CHECK(build_periodic_lattice(px, py, 1, 2, 132, 1000, lattice, matrix) IS ERR::Okay,
         "The rotated cellular lattice must build");
      const auto ax = std::round(matrix.M00 * px), ay = std::round(matrix.M10 * px);
      const auto bx = std::round(matrix.M01 * py / 2), by = std::round(matrix.M11 * py / 2);
      for (const auto mode : { cellular_mode::F1, cellular_mode::F2, cellular_mode::F2_F1, cellular_mode::WEIGHTED,
            cellular_mode::PEAKS, cellular_mode::CELL, cellular_mode::CELL_RADIUS, cellular_mode::EDGE }) {
         const bool bisector = (mode IS cellular_mode::CELL_RADIUS) or (mode IS cellular_mode::EDGE);
         for (const auto metric : { WLM::EUCLIDEAN, WLM::MANHATTAN, WLM::CHEBYSHEV, WLM::OCTAGONAL }) {
            if (bisector and (metric != WLM::EUCLIDEAN)) continue;
            const cellular_params params { .Mode = mode, .Metric = metric, .Seed = 12, .Octaves = 3,
               .Lacunarity = 3, .Smoothness = 0.5, .Anisotropy = bisector ? 0.0 : 0.75, .Lattice = lattice };
            const cellular_sampler sampler(params);
            for (int i = 0; i < 12; ++i) {
               const double x = i / 8.0 - 1.25, y = i / 16.0 + 0.125;
               const double value = sampler.sample(x, y);
               CHECK(std::abs(value - sampler.sample(x - ax, y - ay)) < 1e-12, "Repeat along the first basis vector");
               CHECK(std::abs(value - sampler.sample(x + bx, y + by)) < 1e-12, "Repeat along the second basis vector");
            }
         }
      }
   }
   return true;
}

} // namespace

void filter_cellular_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterCellularTests");
   for (auto test : { test_lattice_oracle, test_edge_distance, test_anisotropy_limit, test_smooth_joins,
         test_cell_octaves, test_rotated_periods }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
