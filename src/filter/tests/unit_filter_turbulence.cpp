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

// Rotated domains and lattices per octave, which give each lane its own lattice row.

bool test_turbulence_noise_domain(kt::Log &Log)
{
#ifdef KOTUKU_AVX2
   if ((not simd_has_avx2()) or (not filter_simd_lerp_available())) return true;
   extTurbulenceFX effect(nullptr, 0);
   effect.Seed = 1903;
   effect.Octaves = 6;
   build_turbulence_lattice(&effect);
   const double persistence[] = { 0, 0.61, 0.92, 1 };
   const filter_curve_sampler curve{};
   const double fx = 21.0 / 512, fy = 9.0 / 512;

   struct domain_case { double Angle, PeriodX, PeriodY; };
   const domain_case cases[] = {
      { 195, 0, 0 },     // Rotated, unwrapped
      { 195, 21, 9 },    // Tilted lattice per octave
      { 67, 50, 180 },
      { 33, 3000, 2000 }, // Fine octaves exceed SIMD_TILTED_MODULUS and wrap in integers
      { 30, 3, 0 },      // Strip lattice
      { 90, 21, 9 },     // Quarter turn
      { 0, 2.5, 7.25 }   // Fractional periods, axis-aligned
   };

   for (auto type : { TB::NOISE, TB::BILLOW, TB::TURBULENCE }) {
      effect.Type = type;
      for (const auto &test : cases) {
         effect.PeriodX = test.PeriodX;
         effect.PeriodY = test.PeriodY;
         const bool wrapped = (test.PeriodX > 0) or (test.PeriodY > 0);
         std::vector<extTurbulenceFX::periodic_octave> octaves;
         if (wrapped) {
            CHECK(build_periodic_octaves(&effect, fx, fy, test.Angle, effect.Octaves,
               int64_t(std::numeric_limits<int>::max() / 4), octaves) IS ERR::Okay,
               "Periodic octaves for angle %g", test.Angle);
         }
         const auto per_octave = octaves.empty() ? nullptr : octaves.data();

         // An unwrapped domain is rotated before sampling, as in Draw.
         agg::trans_affine domain;
         if (not wrapped) domain.rotate(-test.Angle * agg::pi / 180.0);

         for (int i = -60; i < 60; i++) {
            double x[] = { i - 0.5, i * 1.375 + 200, i * 12.1, i * 0.003 - 3 };
            double y[] = { i * 0.9, 17.5 - i, i * 4.25 + 0.5, 511.5 };
            for (int c = 0; c < 4; c++) domain.transform(&x[c], &y[c]);
            double sum[4], total[4];
            noise_four_domain(&effect, x, y, fx, fy, {}, per_octave, persistence, sum, total);
            for (int c = 0; c < 4; c++) {
               const double expected = wrapped ?
                  effect.noise_sum<true, false, false>(3, x[c], y[c], fx, fy, 0, 0, 0, 0, {}, 0, 0,
                     persistence[c], effect.Lacunarity, curve, 0, 0, per_octave) :
                  effect.noise_sum<false, false, false>(3, x[c], y[c], fx, fy, 0, 0, 0, 0, {}, 0, 0,
                     persistence[c], effect.Lacunarity, curve, 0, 0);
               CHECK(std::bit_cast<uint64_t>(sum[c]) IS std::bit_cast<uint64_t>(expected),
                  "Noise type %d angle %g period %gx%g position %d lane %d", int(type), test.Angle, test.PeriodX,
                  test.PeriodY, i, c);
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
