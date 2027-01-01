// Included by scene.cpp to compare diffusion scanlines with the original AGG sampler and integer divisions.

void diffusion_span_unit_tests(int &Passed, int &Total)
{
   constexpr int width = 41, height = 19, length = 37;
   std::array<agg::rgba16, width * height> field;
   agg::rendering_buffer buffer((agg::int8u *)field.data(), width, height, width * sizeof(agg::rgba16));
   agg::pixfmt_rgba64 pixels(buffer);
   DiffusionSource source(pixels);

   auto check = [&](const agg::trans_affine &Transform, unsigned Length) {
      for (bool linear : { false, true }) {
         agg::rgba8 expected[length], actual[length];
         agg::span_interpolator_linear<> interpolator(Transform);
         DiffusionBilinear(source, interpolator).generate(expected, 0, 0, Length,
            [linear](uint16_t Red, uint16_t Green, uint16_t Blue, uint16_t Alpha) {
               const unsigned alpha = gradient_byte(Alpha);
               if (not alpha) return agg::rgba8(0, 0, 0, 0);
               auto rgb = [&](uint16_t Value) {
                  const auto straight = uint16_t((uint32_t(Value) * 65535 + Alpha / 2) / Alpha);
                  return linear ? glLinearRGB.invert16(straight) : gradient_byte(straight);
               };
               return agg::rgba8(rgb(Red), rgb(Green), rgb(Blue), alpha);
            });

         DiffusionSpan(pixels, Transform, linear).generate(actual, 0, 0, Length);
         Total++;
         if (std::memcmp(expected, actual, Length * sizeof(agg::rgba8)) IS 0) Passed++;
      }
   };

   for (bool opaque : { true, false }) {
      constexpr unsigned alphas[] = { 0, 128, 129, 254, 256, 32768, 65407, 65534, 65535 };
      for (unsigned i = 0; i < field.size(); i++) {
         const unsigned a = opaque ? 65535 : alphas[i % std::size(alphas)];
         field[i] = agg::rgba16((i * 7919) % (a + 1), a / 2, a - (i * 3571) % (a + 1), a);
      }

      // Aligned texels, fractional steps in both directions, a single pixel and clamped edges.
      check({}, length);
      check({ 0.937, 0, 0, 1, 0.375, 3.125 }, length - 1);
      check({ 0.823, 0.417, 0, 1, 1.125, 0.875 }, length);
      check({ -0.917, -0.351, 0, 1, 38.75, 16.25 }, length);
      check({ 1, 0, 0, 1, 0.5, 0.5 }, 1);
      check({ 1, 0, 0, 1, -1.25, -0.5 }, length);
      check({ 1, 0, 0, 1, 5.25, 17.5 }, length);
   }
}
