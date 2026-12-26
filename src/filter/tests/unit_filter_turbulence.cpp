// Included by filter_turbulence.cpp so the scalar and SIMD kernels use the same seeded tables.

#include "../../link/simd_avx2.h"
#include "unit_filter_check.h"
#include <bit>

#ifdef KOTUKU_AVX2
// Exercise both transfer functions and channel orders, including extended mapping and byte boundaries.

static bool test_rgba_encoding(kt::Log &Log, extTurbulenceFX &Effect)
{
   const double sums[16] = { -1, -0.5, 0, 1, 0.25, 0.5, 0.875, 1.5, 1, 0.125, -0.375, 2, 0, 0.25, 0.5, 1 };
   ColourFormat format = {};
   for (bool linear : { false, true }) {
      for (bool bgra : { false, true }) {
         format.RedPos = bgra ? 16 : 0;
         format.GreenPos = 8;
         format.BluePos = bgra ? 0 : 16;
         format.AlphaPos = 24;
         const int offsets[] = { format.RedPos / 8, 1, format.BluePos / 8, 3 };
         for (bool extended : { false, true }) {
            const turbulence_mapping mapping { extended, Effect.Type != TB::TURBULENCE, 1.75, 2.0, -0.25 };
            uint8_t pixels[16];
            write_noise_rgba(&Effect, sums, mapping, pixels, format, linear);
            for (int c=0; c < 4; ++c) {
               for (int i=0; i < 4; ++i) {
                  auto expected = Effect.image_channel(sums[4 * c + i], mapping);
                  if (linear and (c < 3)) expected = glLinearRGB.invert(expected);
                  CHECK(pixels[4 * i + offsets[c]] IS expected, "RGBA encoding type %d channel %d pixel %d",
                     int(Effect.Type), c, i);
               }
            }
         }
      }
   }
   return true;
}
#endif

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
      if (not test_rgba_encoding(Log, effect)) return false;
      for (int period : { 0, 1, 7 }) {
         const auto lattice = periodic_lattice::axis(period, period * 2);
         for (int i = -80; i <= 80; i++) {
            double x[] = { i - 0.5, i * 1.375, i * 12.1, i * 0.003 };
            // Adjacent pixels at low frequency share a cell, including on the negative side of the origin.
            if (i IS 80) for (int lane=0; lane < 4; ++lane) x[lane] = -2.25 + 0.01 * lane;
            const double y = i * 0.9;
            double sum[4], total[4], rgba[16];
            noise_four(&effect, x, y, 0.17, 0.73, lattice, persistence, sum, total);
            noise_four<4>(&effect, x, y, 0.17, 0.73, lattice, persistence, rgba, nullptr);
            for (int c = 0; c < 4; c++) {
               for (int channel=0; channel < 4; ++channel) {
                  const double expected = effect.noise_sum<true, false, false>(channel, x[c], y, 0.17, 0.73,
                     0, 0, 0, 0, lattice, 0, 0, persistence[c], effect.Lacunarity, curve, 0, 0);
                  CHECK(std::bit_cast<uint64_t>(rgba[4 * channel + c]) IS std::bit_cast<uint64_t>(expected),
                     "RGBA noise type %d period %d position %d lane %d channel %d", int(type), period, i, c, channel);
               }
               CHECK(std::bit_cast<uint64_t>(sum[c]) IS std::bit_cast<uint64_t>(rgba[12 + c]),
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
            double sum[4], total[4], rgba[16];
            noise_four_domain(&effect, x, y, fx, fy, {}, per_octave, persistence, sum, total);
            noise_four_domain<4>(&effect, x, y, fx, fy, {}, per_octave, persistence, rgba, nullptr);
            for (int c = 0; c < 4; c++) {
               for (int channel=0; channel < 4; ++channel) {
                  const double expected = wrapped ?
                     effect.noise_sum<true, false, false>(channel, x[c], y[c], fx, fy, 0, 0, 0, 0, {}, 0, 0,
                        persistence[c], effect.Lacunarity, curve, 0, 0, per_octave) :
                     effect.noise_sum<false, false, false>(channel, x[c], y[c], fx, fy, 0, 0, 0, 0, {}, 0, 0,
                        persistence[c], effect.Lacunarity, curve, 0, 0);
                  CHECK(std::bit_cast<uint64_t>(rgba[4 * channel + c]) IS std::bit_cast<uint64_t>(expected),
                     "RGBA domain type %d angle %g position %d lane %d channel %d",
                     int(type), test.Angle, i, c, channel);
               }
               CHECK(std::bit_cast<uint64_t>(sum[c]) IS std::bit_cast<uint64_t>(rgba[12 + c]),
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
