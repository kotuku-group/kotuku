// Included by painters.cpp to exercise the same conversion and flattening paths used by the paint server.

void diffusion_output_unit_tests(int &Passed, int &Total)
{
   auto check = [&](bool Condition) {
      Total++;
      if (Condition) Passed++;
   };

   // Test the nearest float and its neighbours at every rounding boundary, including exactly 0.5.
   bool exact = true;
   for (int i = 0; i < 65535; i++) {
      const float mid = float((i + 0.5) / 65535.0);
      const float sample[] = { std::nextafter(mid, 0.0f), mid, std::nextafter(mid, 1.0f), 1.0f };
      const auto pixel = diffusion_quantise(sample);
      if ((pixel.r != agg::uround(sample[0] * 65535.0)) or (pixel.g != agg::uround(sample[1] * 65535.0)) or
          (pixel.b != agg::uround(sample[2] * 65535.0)) or (pixel.a != 65535)) {
         exact = false;
         break;
      }
   }
   check(exact);

   using Sample = std::array<float, 4>;
   const Sample transparent { 0.8f, -0.2f, 0.3f, -0.1f };
   const Sample translucent { 0.7f, -0.2f, 0.3f, 0.5f };
   check(diffusion_prepare_output(transparent.data(), true) IS Sample {});
   check(diffusion_prepare_output(translucent.data(), false) IS Sample { 0.5f, 0.0f, 0.3f, 0.5f });

   // Neutral OKLab L = 0.5 gives linear RGB = 0.125 before premultiplication.
   const Sample neutral { 0.25f, 0, 0, 0.5f };
   check(diffusion_prepare_output(neutral.data(), true) IS Sample { 0.0625f, 0.0625f, 0.0625f, 0.5f });
   check(oklab::in_srgb_gamut({ -1e-7, 0, 1.0 + 1e-7 }));
   check(not oklab::in_srgb_gamut({ 0, 0, 1.0 + 2e-7 }));

   // Collinear control legs can point in opposite directions. A closed chord can also enclose a loop.
   std::vector<agg::point_d> points { { 0, 0 } };
   diffusion_flatten_cubic({ 0, 0 }, { 0, 0 }, { 1, 0 }, { 1, 0 }, 0, points);
   check(points.size() IS 2);
   points.resize(1);
   diffusion_flatten_cubic({ 0, 0 }, { 2, 0 }, { -1, 0 }, { 1, 0 }, 0, points);
   check(points.size() > 2);
   points.resize(1);
   diffusion_flatten_cubic({ 0, 0 }, { 2, 0 }, { 0, 2 }, { 0, 0 }, 0, points);
   check((points.size() > 2) and (points.back().x IS 0) and (points.back().y IS 0));
}
