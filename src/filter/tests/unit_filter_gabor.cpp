#include "../gabor_noise.h"
#include "../classes/gabor_profile.h"
#include "unit_filter_check.h"

namespace {

bool test_pixel_filter(kt::Log &Log)
{
   constexpr double radius = 6, x = 1.2, y = -0.8, kx = 0.7, ky = 1.1;
   gabor::pixel_filter filter;
   CHECK(filter.init(radius, 1.8, -0.4, 0.6, 0.75), "Sheared Gaussian pixel");
   double fx = kx, fy = ky;
   const double gain = filter.filter_carrier(fx, fy);
   const auto analytic = gain * std::exp(-gabor::LOG20 * filter.squared_distance(x / radius, y / radius)) *
      std::polar(1.0, fx * x + fy * y);
   std::complex<double> reference{};
   double weight = 0;
   for (int j = -64; j <= 64; ++j) {
      for (int i = -64; i <= 64; ++i) {
         const double u = i / 16.0, v = j / 16.0;
         const double w = std::exp(-2 * (u * u + v * v));
         const double px = x + 1.8 * u + 0.6 * v, py = y - 0.4 * u + 0.75 * v;
         reference += w * std::exp(-gabor::LOG20 * (px * px + py * py) / (radius * radius)) *
            std::polar(1.0, kx * px + ky * py);
         weight += w;
      }
   }
   CHECK(std::abs(analytic - reference / weight) < 1e-12, "Analytic Gaussian convolution agrees with quadrature");

   gabor::lattice lattice{ {}, {}, 123, radius, 3, 32, 0.5, 0, 0 };
   lattice.Pixel = filter;
   CHECK(lattice.init(-4, -5, 16, 20, 7.5, 9), "Filtered periodic lattice");
   std::vector<uint32_t> starts(lattice.X.Count * lattice.Y.Count + 1);
   std::vector<gabor::impulse> points(lattice.offsets(starts));
   lattice.populate(starts, points, true);
   for (int i = -4; i < 8; ++i) {
      const auto fixed = lattice.sample<true>(i, y, starts, points);
      const auto direct = lattice.sample<false, false>(i, y, {}, {});
      CHECK(std::abs(fixed - direct) < 1e-11, "Filtered general and fixed carriers agree");
      CHECK(std::abs(lattice.sample<true>(i + 7.5, y + 9, starts, points) - direct) < 1e-10, "Filtered periods");
   }

   CHECK(filter.init(12, 12, 0, 0, 0.1), "Anisotropic minification");
   fx = 3; fy = 0;
   const double rejected = filter.filter_carrier(fx, fy);
   fx = 0; fy = 3;
   CHECK(rejected < 1e-12 and filter.filter_carrier(fx, fy) > 0.5, "Suppress only the minified wave direction");
   for (auto profile : { FLP::FLAT, FLP::COSINE, FLP::CYLINDER, FLP::LINEAR, FLP::PARABOLA }) {
      const double mean = 0.4 * gabor::profile_integral(profile, 1);
      CHECK(gabor::filtered_stripe_height(profile, 0.4, 0.1, 0.25) IS gabor::stripe_height(profile, 0.4, 0.1, 0.25),
         "Resolved stripes retain their box integral");
      for (double t : { 0.0, 0.13, 0.5 }) {
         CHECK(gabor::filtered_stripe_height(profile, 0.4, t, 0.5) IS mean and
            gabor::filtered_stripe_height(profile, 0.4, t, 2.5) IS mean, "Unresolved stripes reach the profile mean");
      }
   }
   return true;
}

bool test_carrier_selection(kt::Log &Log)
{
   CHECK(gabor::can_factor(0, 0, false, false), "Fixed carriers allow factoring, including pixel phase maps");
   CHECK(not gabor::can_factor(1, 0, false, false) and not gabor::can_factor(0, 1, false, false) and
      not gabor::can_factor(0, 0, true, false) and not gabor::can_factor(0, 0, false, true),
      "Either jitter, an orientation field or a point map disables factoring");
   return true;
}

bool test_statistics(kt::Log &Log)
{
   for (double density : { 8, 32, 128 }) {
      gabor::lattice lattice{ {}, {}, 4267, 4, 2, density, 0.39, 0, 0 };
      CHECK(lattice.init(0, 0, 384, 384, 0, 0), "Build statistical sample grid");
      std::vector<uint32_t> starts(lattice.X.Count * lattice.Y.Count + 1);
      std::vector<gabor::impulse> points(lattice.offsets(starts));
      lattice.populate(starts, points, true);
      const double mean = double(points.size()) / (starts.size() - 1);
      CHECK(std::abs(mean * std::numbers::pi / density - 1) < 0.03, "Poisson mean per cell");
      double count_variance = 0;
      for (size_t cell = 0; cell + 1 < starts.size(); ++cell) {
         const double deviation = (starts[cell + 1] - starts[cell]) - mean;
         count_variance += deviation * deviation;
      }
      CHECK(std::abs(count_variance / (starts.size() - 1) / mean - 1) < 0.06, "Poisson variance per cell");
      double sum = 0, squares = 0;
      for (int j = 0; j < 384; j += 2) {
         for (int i = 0; i < 384; i += 2) {
            const double value = lattice.sample<true>(i + 0.5, j + 0.5, starts, points).real();
            sum += value;
            squares += value * value;
         }
      }
      constexpr int samples = 192 * 192;
      const double variance = squares / samples - std::pow(sum / samples, 2);
      CHECK(std::abs(std::sqrt(variance) / gabor::sigma(density) - 1) < 0.05, "Measured standard deviation");
   }
   return true;
}

bool test_periods_and_paths(kt::Log &Log)
{
   CHECK(std::abs(gabor::window(std::nextafter(1.0, 0.0))) < 1e-15 and gabor::window(1) IS 0,
      "Window joins zero continuously at the disc boundary");
   for (double jitter : { 0.0, 0.8 }) {
      gabor::lattice lattice{ {}, {}, 17, 10, 7, 32, 0.37, jitter, jitter };
      CHECK(lattice.init(-27, -20, 45, 50, 7.5, 17), "Build a short and a non-integral period");
      std::vector<uint32_t> starts(lattice.X.Count * lattice.Y.Count + 1);
      std::vector<gabor::impulse> points(lattice.offsets(starts));
      lattice.populate(starts, points, not jitter);
      // Compare the analytic footprint with the phase change in the actual interfering wave field.
      constexpr double x0 = 1.21, y0 = 2.43, h = 1e-5;
      std::array<double, 2> gradient;
      if (jitter) lattice.sample<false>(x0, y0, starts, points, &gradient);
      else lattice.sample<true>(x0, y0, starts, points, &gradient);
      auto phase_change = [&](double dx, double dy) {
         const auto a = lattice.sample<false>(x0 - dx, y0 - dy, starts, points);
         const auto b = lattice.sample<false>(x0 + dx, y0 + dy, starts, points);
         return std::arg(b * std::conj(a)) / (2 * h * gabor::TAU);
      };
      CHECK(std::abs(gradient[0] - phase_change(h, 0)) < 1e-7 and
         std::abs(gradient[1] - phase_change(0, h)) < 1e-7, "Local phase derivatives agree with finite differences");
      for (int y = -19; y < 25; y += 3) {
         for (int x = -26; x < 30; x += 2) {
            const auto general = lattice.sample<false>(x, y, starts, points);
            CHECK(std::abs(general - lattice.sample<false, false>(x, y, {}, {})) < 1e-12,
               "Regenerating hashed impulses agrees with the cache");
            CHECK(std::abs(general - lattice.sample<false>(x + 7.5, y, starts, points)) < 1e-9 and
               std::abs(general - lattice.sample<false>(x, y + 17, starts, points)) < 1e-9, "Independent periods");
            if (not jitter) {
               CHECK(std::abs(general - lattice.sample<true>(x, y, starts, points)) < 1e-9, "Factored complex sum");
            }
         }
      }
   }
   return true;
}

bool test_stripe_profiles(kt::Log &Log)
{
   constexpr double width = 0.375;
   for (auto profile : { FLP::FLAT, FLP::LINEAR, FLP::COSINE, FLP::PARABOLA, FLP::CYLINDER }) {
      CHECK(gabor::stripe_height(profile, width, -2, 0) IS 1, "Whole turns are crests");
      for (double t : { -width / 2, width / 2, 0.5 }) {
         CHECK(gabor::stripe_height(profile, width, t, 0) IS 0, "Edges and troughs are zero");
      }
      for (double footprint : { 0.03, 0.35, 1.0, 1.7, 3.25 }) {
         for (double centre : { -0.99, -0.5, 0.0, 0.1875, 0.38 }) {
            double reference = 0;
            constexpr int taps = 8192;
            for (int i = 0; i < taps; ++i) {
               const double t = centre + footprint * ((i + 0.5) / taps - 0.5);
               const double q = 2 * std::abs(t - std::round(t)) / width;
               if (q < 1) reference += flow_profile_height(profile, q);
            }
            CHECK(std::abs(gabor::stripe_height(profile, width, centre, footprint) - reference / taps) < 0.0004,
               "Box integral agrees with densely sampled FlowFX profile");
         }
      }
   }
   return true;
}

bool test_rotated_stripe_edges(kt::Log &Log)
{
   // One real impulse gives a known linear phase even with a varying Gaussian envelope.
   for (double angle : { 0.0, std::numbers::pi / 6, std::numbers::pi / 2 }) {
      gabor::lattice lattice{ {}, {}, 0, 32, 16, 32, angle, 0, 0 };
      CHECK(lattice.init(-8, -8, 8, 8, 0, 0), "Initialise rotated plane wave");
      const auto cell = lattice.index(0, 0);
      std::vector<uint32_t> starts(lattice.X.Count * lattice.Y.Count + 1, 0);
      std::fill(starts.begin() + cell + 1, starts.end(), 1);
      const std::array points{ gabor::impulse{ 0, 0, lattice.Kx, lattice.Ky, 0, 1, 0 } };
      for (double offset : { -0.51, -0.25, 0.0, 0.25, 0.51 }) {
         const double distance = 4 + offset;
         const double x = -std::sin(angle) * distance, y = std::cos(angle) * distance;
         for (bool factored : { false, true }) {
            std::array<double, 2> gradient;
            const auto sum = factored ? lattice.sample<true>(x, y, starts, points, &gradient) :
               lattice.sample<false>(x, y, starts, points, &gradient);
            const double footprint = std::hypot(gradient[0], gradient[1]);
            const double height = gabor::stripe_height(FLP::FLAT, 0.5, std::arg(sum) / gabor::TAU, footprint);
            CHECK(std::abs(height - std::clamp(0.5 - offset, 0.0, 1.0)) < 1e-12, "One-pixel rotated flat edge");
         }
      }
   }
   return true;
}

} // namespace

void filter_gabor_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterGaborTests");
   for (auto test : { test_pixel_filter, test_carrier_selection, test_statistics, test_periods_and_paths, test_stripe_profiles,
         test_rotated_stripe_edges }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
