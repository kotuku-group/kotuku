// Standalone Release benchmark. Compile with -std=c++20 -O2 -DNDEBUG -march=native.
#include "../gabor_noise.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <string_view>
#include <vector>

template<bool Cached, bool Factored> void measure(bool Phase)
{
   double best = 1e20, checksum = 0;
   for (int repeat = 0; repeat < 5; ++repeat) {
      const auto start = std::chrono::steady_clock::now();
      gabor::lattice lattice{ {}, {}, 42, 19.5, 16, 63, 0.37, 0, 0 };
      if (not lattice.init(0, 0, 512, 512, 0, 0)) std::abort();
      std::vector<uint32_t> offsets;
      std::vector<gabor::impulse> points;
      if constexpr (Cached) {
         offsets.resize(lattice.X.Count * lattice.Y.Count + 1);
         points.resize(lattice.offsets(offsets));
         lattice.populate(offsets, points, Factored);
      }
      checksum = 0;
      for (int y = 0; y < 512; ++y) {
         for (int x = 0; x < 512; ++x) {
            const auto sum = lattice.sample<Factored, Cached>(x + 0.5, y + 0.5, offsets, points);
            checksum += Phase ? std::arg(sum) : sum.real();
         }
      }
      const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - start;
      best = std::min(best, elapsed.count());
      std::printf("checksum %.9f\n", checksum);
   }
   std::printf("cached %d factored %d phase %d best %.1f ms\n", Cached, Factored, Phase, best);
   std::fflush(stdout);
}

// Catmull-Rom interpolation of the demodulated envelope on a domain-anchored grid.
// Compare in output units, since small complex errors near a zero can move a stripe substantially.
using complex_value = std::complex<double>;

static complex_value cubic(complex_value A, complex_value B, complex_value C, complex_value D, double T)
{
   return B + (0.5 * T) * (C - A + T * (2.0 * A - 5.0 * B + 4.0 * C - D + T * (3.0 * (B - C) + D - A)));
}

static void envelope_error()
{
   constexpr int side = 256;
   constexpr double radius = 24, spacing = radius / 4;
   constexpr int nodes = int(side / spacing) + 5;
   gabor::lattice lattice{ {}, {}, 42, radius, 12, 32, 0.37, 0, 0 };
   if (not lattice.init(-spacing, -spacing, nodes * spacing, nodes * spacing, 0, 0)) std::abort();
   std::vector<uint32_t> offsets(lattice.X.Count * lattice.Y.Count + 1);
   std::vector<gabor::impulse> points(lattice.offsets(offsets));
   lattice.populate(offsets, points, true);
   std::vector<complex_value> direct_image(side * side), coarse_image(side * side), grid(nodes * nodes);
   const auto begin = std::chrono::steady_clock::now();
   for (int j = 0; j < side; ++j) {
      for (int i = 0; i < side; ++i) {
         direct_image[j * side + i] = lattice.sample<true>(i + 0.5, j + 0.5, offsets, points);
      }
   }
   const auto grid_start = std::chrono::steady_clock::now();
   auto carrier = [&](double x, double y) { return std::polar(1.0, lattice.Kx * x + lattice.Ky * y); };
   for (int j = 0; j < nodes; ++j) {
      for (int i = 0; i < nodes; ++i) {
         const double x = (i - 1) * spacing, y = (j - 1) * spacing;
         grid[j * nodes + i] = lattice.sample<true>(x, y, offsets, points) * std::conj(carrier(x, y));
      }
   }
   for (int j = 0; j < side; ++j) {
      for (int i = 0; i < side; ++i) {
         const double x = i + 0.5, y = j + 0.5, u = x / spacing, v = y / spacing;
         const int col = int(u), row = int(v);
         complex_value rows[4];
         for (int k = 0; k < 4; ++k) {
            const auto p = &grid[(row + k) * nodes + col];
            rows[k] = cubic(p[0], p[1], p[2], p[3], u - col);
         }
         coarse_image[j * side + i] = cubic(rows[0], rows[1], rows[2], rows[3], v - row) * carrier(x, y);
      }
   }
   const auto end = std::chrono::steady_clock::now();
   using milliseconds = std::chrono::duration<double, std::milli>;
   std::printf("Direct %.2f ms, coarse %.2f ms\n", milliseconds(grid_start - begin).count(),
      milliseconds(end - grid_start).count());
   double peak[2]{}, squares[2]{};
   for (size_t i = 0; i < coarse_image.size(); ++i) {
      const auto approx = coarse_image[i], direct = direct_image[i];
      const double errors[] = {
         255 * std::abs(approx.real() - direct.real()) / (6 * gabor::sigma(lattice.Density)),
         127.5 * std::abs(std::cos(std::arg(approx)) - std::cos(std::arg(direct)))
      };
      for (int mode = 0; mode < 2; ++mode) {
         peak[mode] = std::max(peak[mode], errors[mode]);
         squares[mode] += errors[mode] * errors[mode];
      }
   }
   for (int mode = 0; mode < 2; ++mode) {
      std::printf("%s envelope error (8-bit levels): RMS %.4f, peak %.3f\n", mode ? "phasor" : "Gabor",
         std::sqrt(squares[mode] / (side * side)), peak[mode]);
   }
}

// One fixed-carrier cache and draw for reproducible Callgrind instruction counts.
static void kernel_benchmark(int Side)
{
   gabor::lattice lattice{ {}, {}, 42, 24, 12, 32, 0.37, 0, 0 };
   if (not lattice.init(0, 0, Side, Side, 0, 0)) std::abort();
   std::vector<uint32_t> offsets(lattice.X.Count * lattice.Y.Count + 1);
   std::vector<gabor::impulse> points(lattice.offsets(offsets));
   lattice.populate(offsets, points, true);
   const auto start = std::chrono::steady_clock::now();
   double checksum = 0;
   for (int y = 0; y < Side; ++y) {
      for (int x = 0; x < Side; ++x) checksum += lattice.sample<true>(x + 0.5, y + 0.5, offsets, points).real();
   }
   const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - start;
   std::printf("Fixed carrier %d x %d: %.3f ms, checksum %.9f\n", Side, Side, elapsed.count(), checksum);
}

int main(int argc, char **argv)
{
   if (argc == 2 and std::string_view(argv[1]) == "envelope") {
      envelope_error();
      return 0;
   }
   if (argc == 3 and std::string_view(argv[1]) == "kernel") {
      const int side = std::atoi(argv[2]);
      if (side < 1 or side > 4096) return 1;
      kernel_benchmark(side);
      return 0;
   }
   for (bool phase : { false, true }) {
      measure<true, false>(phase);
      measure<true, true>(phase);
   }
   for (bool phase : { false, true }) {
      measure<false, false>(phase);
      measure<false, true>(phase);
   }
}
