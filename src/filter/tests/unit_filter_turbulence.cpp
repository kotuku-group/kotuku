// Included by filter_turbulence.cpp so the scalar and SIMD kernels use the same seeded tables.

#include "unit_filter_check.h"
#include <bit>

bool test_turbulence_noise(kt::Log &Log)
{
#ifdef KOTUKU_AVX2
   if ((not simd_has_avx2()) or (not filter_simd_lerp_available())) return true;
   extTurbulenceFX effect(nullptr, 0);
   effect.Seed = 724;
   effect.Octaves = 5;
   build_turbulence_lattice(&effect);
   const double persistence[] = { 0, 0.37, 0.8125, 1 };
   const filter_curve_sampler curve{};
   for (auto type : { TB::NOISE, TB::BILLOW, TB::TURBULENCE }) {
      effect.Type = type;
      for (int period : { 0, 1, 7 }) {
         const auto lattice = periodic_lattice::axis(period, period * 2);
         for (int i = -80; i < 80; i++) {
            const double x[] = { i - 0.5, i * 1.375, i * 12.1, i * 0.003 };
            const double y = i * 0.9;
            double sum[4], total[4];
            noise_four(&effect, x, y, 0.17, 0.73, lattice, persistence, sum, total);
            for (int c = 0; c < 4; c++) {
               const double expected = effect.noise_sum<true, false, false>(3, x[c], y, 0.17, 0.73, 0, 0, 0, 0,
                  lattice, 0, 0, persistence[c], effect.Lacunarity, curve, 0, 0);
               CHECK(std::bit_cast<uint64_t>(sum[c]) IS std::bit_cast<uint64_t>(expected),
                  "Noise type %d period %d position %d lane %d", int(type), period, i, c);
               double weights = 0, ratio = 1;
               for (int n = 0; n < effect.Octaves; n++) {
                  weights += ratio;
                  ratio *= persistence[c];
               }
               CHECK(total[c] IS weights, "Normalisation for persistence %g", persistence[c]);
            }
         }
      }
   }
#endif
   return true;
}

#undef CHECK
