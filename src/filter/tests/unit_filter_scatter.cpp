/*********************************************************************************************************************

Unit tests for ScatterFX candidate generation: key determinism, the fractional density rule and its expectation and
monotonicity, weighted motif selection, size and aspect variation bounds, stacking order stability, cell range and
lattice limits, analytic edge coverage, layer periods and periodic wrapping, footprint overlap and thinning
invariants, blend modes, mipmap level selection, OKLCH colour variation and random mirroring.
Included by classes/filter_scatter.cpp and run through MODTest() with the option "filter:scatter".

*********************************************************************************************************************/

#include "unit_filter_check.h"

namespace scatter_tests {

struct local_values {
   double Density, Size, Rotation, Opacity, TintAmount;
   double HueJitter, ChromaJitter, LightJitter, SizeJitter, RotationJitter, AspectJitter;
};

static auto test_maps(const auto &Sample)
{
   return scatter_parameters {
      [Sample](double X, double Y) { return Sample(X, Y).Density; },
      [Sample](double X, double Y) -> scatter_local_geometry {
         const auto values = Sample(X, Y);
         return { values.Size, values.Rotation, values.Opacity, values.SizeJitter, values.RotationJitter,
            values.AspectJitter };
      },
      [Sample](double X, double Y) -> scatter_local_appearance {
         const auto values = Sample(X, Y);
         return { values.TintAmount, values.HueJitter, values.ChromaJitter, values.LightJitter };
      }
   };
}

scatter_layer default_layer(int64_t Seed = 1)
{
   return {
      .Seed = scatter_layer_seed(Seed, 0), .OriginX = 0, .OriginY = 0, .CellWidth = 10, .CellHeight = 10,
      .Jitter = 1, .SizeScale = 1,
      .OpacityScale = 1, .Layer = 0
   };
}

std::vector<scatter_candidate> generate(const scatter_layer &Layer, const scatter_weights &Weights,
   std::span<const scatter_extent> Extents, double Density, int64_t I0, int64_t I1, int64_t J0, int64_t J1,
   double HueJitter = 0, double ChromaJitter = 0, double LightJitter = 0)
{
   std::vector<scatter_candidate> result;
   const local_values local = { Density, 5, 0, 1, 0, HueJitter, ChromaJitter, LightJitter, 0.25, 180, 0.5 };
   const auto params = test_maps([&](double, double) { return local; });
   for (int64_t j = J0; j <= J1; j++) {
      for (int64_t i = I0; i <= I1; i++) {
         scatter_cell(Layer, Weights, Extents, i, j, i, j, scatter_max_candidates(Density), params,
            [&](const scatter_candidate &C) { result.push_back(C); });
      }
   }
   return result;
}

bool same_candidate(const scatter_candidate &A, const scatter_candidate &B)
{
   return (A.X IS B.X) and (A.Y IS B.Y) and (A.Width IS B.Width) and (A.Height IS B.Height) and
      (A.Angle IS B.Angle) and (A.ZKey IS B.ZKey) and (A.Motif IS B.Motif) and (A.I IS B.I) and (A.J IS B.J) and
      (A.K IS B.K);
}

//********************************************************************************************************************
// The same seed and cell always give the same candidates, and different seeds and layers give different keys.

bool test_determinism(kt::Log &Log)
{
   scatter_weights weights;
   const double w[] = { 1.0 };
   CHECK(weights.build(w), "Weights failed");
   const scatter_extent extents[] = { { 2, 1 } };

   const auto a = generate(default_layer(), weights, extents, 2.5, -3, 3, -3, 3);
   const auto b = generate(default_layer(), weights, extents, 2.5, -3, 3, -3, 3);
   CHECK(a.size() IS b.size(), "Candidate counts differ: %zu vs %zu", a.size(), b.size());
   for (size_t i = 0; i < a.size(); i++) CHECK(same_candidate(a[i], b[i]), "Candidate %zu differs", i);

   // A cell's candidates are independent of which other cells are enumerated.

   const auto single = generate(default_layer(), weights, extents, 2.5, 1, 1, 2, 2);
   size_t matched = 0;
   for (const auto &c : a) {
      if ((c.I IS 1) and (c.J IS 2)) {
         CHECK(matched < single.size() and same_candidate(c, single[matched]), "Cell (1,2) is not clip invariant");
         matched++;
      }
   }
   CHECK(matched IS single.size(), "Cell (1,2) count differs");

   const auto other = generate(default_layer(2), weights, extents, 2.5, -3, 3, -3, 3);
   CHECK(not ((other.size() IS a.size()) and same_candidate(other[0], a[0])), "A different seed must differ");
   CHECK(scatter_layer_seed(1, 0) != scatter_layer_seed(1, 1), "Layers must have distinct seeds");

   // Centres lie within their own cells when Jitter is 1, and at cell centres when Jitter is 0.

   for (const auto &c : a) {
      CHECK((c.X >= c.I * 10.0) and (c.X <= (c.I + 1) * 10.0) and (c.Y >= c.J * 10.0) and (c.Y <= (c.J + 1) * 10.0),
         "Candidate (%g, %g) is outside cell (%" PRId64 ", %" PRId64 ")", c.X, c.Y, c.I, c.J);
   }

   auto centred = default_layer();
   centred.Jitter = 0;
   for (const auto &c : generate(centred, weights, extents, 1, -2, 2, -2, 2)) {
      CHECK((c.X IS c.I * 10.0 + 5.0) and (c.Y IS c.J * 10.0 + 5.0), "Jitter 0 must centre candidates");
   }
   return true;
}

//********************************************************************************************************************

bool test_density(kt::Log &Log)
{
   CHECK(scatter_max_candidates(0) IS 0, "Density 0 examines no candidates");
   CHECK(scatter_max_candidates(1) IS 1, "Density 1 examines one candidate");
   CHECK(scatter_max_candidates(1.01) IS 2, "Density 1.01 examines two candidates");
   CHECK(scatter_max_candidates(100) IS 16, "Density is limited to 16");
   CHECK(scatter_max_candidates(std::numeric_limits<double>::quiet_NaN()) IS 0, "NaN examines no candidates");

   CHECK(scatter_accept(0, 1, 0.99) and (not scatter_accept(1, 1, 0.0)), "Integer densities are exact");
   CHECK(scatter_accept(1, 1.5, 0.49) and (not scatter_accept(1, 1.5, 0.5)), "Fractional acceptance");
   CHECK(not scatter_accept(0, 0, 0.0), "Density 0 accepts nothing");

   // Integer densities give exactly that many candidates per cell.

   scatter_weights weights;
   const double w[] = { 1.0 };
   CHECK(weights.build(w), "Weights failed");
   const scatter_extent extents[] = { { 1, 1 } };
   const auto three = generate(default_layer(), weights, extents, 3, 0, 9, 0, 9);
   CHECK(three.size() IS 300, "Density 3 over 100 cells gave %zu candidates", three.size());

   // A fractional density has the expected mean, and raising it only adds candidates.

   const auto low = generate(default_layer(), weights, extents, 0.3, 0, 99, 0, 99);
   const double mean = double(low.size()) / 10000.0;
   CHECK(std::abs(mean - 0.3) < 0.02, "Density 0.3 gave a mean of %g", mean);

   const auto high = generate(default_layer(), weights, extents, 0.7, 0, 99, 0, 99);
   CHECK(high.size() >= low.size(), "Raising the density removed candidates");
   size_t h = 0;
   for (const auto &c : low) {
      while ((h < high.size()) and (not ((high[h].I IS c.I) and (high[h].J IS c.J) and (high[h].K IS c.K)))) h++;
      CHECK(h < high.size(), "Candidate (%" PRId64 ", %" PRId64 ", %u) was lost when the density increased",
         c.I, c.J, c.K);
      CHECK(same_candidate(c, high[h]), "A retained candidate moved when the density increased");
   }
   return true;
}

//********************************************************************************************************************

bool test_weights(kt::Log &Log)
{
   scatter_weights weights;
   const double none[] = { 0.0, -1.0, std::numeric_limits<double>::quiet_NaN() };
   CHECK(not weights.build(none), "No positive weight must fail");
   CHECK(weights.empty(), "A failed build is empty");

   const double w[] = { 1.0, 0.0, 3.0 };
   CHECK(weights.build(w), "Weights failed");
   CHECK(weights.select(0.0) IS 0, "Draw 0 selects the first active entry");
   CHECK(weights.select(0.2499) IS 0, "Draw below 1/4 selects entry 0");
   CHECK(weights.select(0.25) IS 2, "Draw at 1/4 selects entry 2");
   CHECK(weights.select(0.9999999) IS 2, "Draw near 1 selects the last entry");
   CHECK(weights.select(1.0) IS 2, "Draw of 1 is clamped to the last entry");

   std::array<int, 3> counts = { 0, 0, 0 };
   for (int i = 0; i < 40000; i++) counts[weights.select(cellular_hash(uint64_t(i), 0))]++;
   CHECK(counts[1] IS 0, "A zero weight was selected");
   const double ratio = double(counts[2]) / double(counts[0]);
   CHECK(std::abs(ratio - 3.0) < 0.2, "Selection ratio %g, expected 3", ratio);
   return true;
}

//********************************************************************************************************************

bool test_dimensions(kt::Log &Log)
{
   double w, h;
   scatter_dimensions(10, 0, 0, { 4, 2 }, 0.5, 0.5, w, h);
   CHECK((w IS 10) and (h IS 5), "The longest side is Size and the aspect is kept: %g x %g", w, h);

   scatter_dimensions(10, 0.5, 0, { 2, 4 }, 1.0, 0.5, w, h);
   CHECK((w IS 7.5) and (h IS 15), "Size variation scales both sides: %g x %g", w, h);

   scatter_dimensions(10, 0, 0.5, { 1, 1 }, 0.5, 1.0, w, h);
   CHECK((w IS 10) and (h IS 5), "Positive aspect variation squeezes the height: %g x %g", w, h);
   scatter_dimensions(10, 0, 0.5, { 1, 1 }, 0.5, 0.0, w, h);
   CHECK((w IS 5) and (h IS 10), "Negative aspect variation squeezes the width: %g x %g", w, h);

   scatter_dimensions(10, 0, 5.0, { 1, 1 }, 0.5, 1.0, w, h);
   CHECK(std::abs(h - 0.5) < 1e-12, "Aspect variation is clamped to 0.95: %g", h);

   scatter_dimensions(10, 0, 0, { 0, 1 }, 0.5, 0.5, w, h);
   CHECK((w IS 0) and (h IS 0), "An empty extent gives an empty particle");

   // The longest side never exceeds the varied size, so the radius bound holds.

   const double radius = scatter_max_radius(10, 0.25);
   for (int i = 0; i < 1000; i++) {
      scatter_dimensions(10, 0.25, 0.95, { 3, 2 }, cellular_hash(i, 0), cellular_hash(i, 1), w, h);
      CHECK(0.5 * std::hypot(w, h) <= radius + 1e-12, "Particle %g x %g exceeds the radius bound %g", w, h, radius);
   }
   return true;
}

//********************************************************************************************************************

bool test_order(kt::Log &Log)
{
   scatter_weights weights;
   const double w[] = { 1.0 };
   CHECK(weights.build(w), "Weights failed");
   const scatter_extent extents[] = { { 1, 1 } };

   // Sorting a subset of the candidates gives the same relative order as sorting all of them.

   auto all = generate(default_layer(), weights, extents, 2, -5, 5, -5, 5);
   std::vector<scatter_candidate> part;
   for (const auto &c : all) if ((c.I >= 0) and (c.J <= 1)) part.push_back(c);
   std::sort(all.begin(), all.end(), scatter_before);
   std::sort(part.begin(), part.end(), scatter_before);

   size_t p = 0;
   for (const auto &c : all) {
      if ((c.I >= 0) and (c.J <= 1)) {
         CHECK(same_candidate(c, part[p]), "Subset order differs at %zu", p);
         p++;
      }
   }
   CHECK(p IS part.size(), "Subset size mismatch");

   // The order is not a scanline order.

   bool scanline = true;
   for (size_t i = 1; i < all.size(); i++) {
      if ((all[i].J < all[i - 1].J) or ((all[i].J IS all[i - 1].J) and (all[i].I < all[i - 1].I))) {
         scanline = false;
         break;
      }
   }
   CHECK(not scanline, "The stacking order must not follow scanlines");

   auto a = all[0], b = all[0];
   b.Layer = 1;
   b.ZKey = 0;
   CHECK(scatter_before(a, b) and (not scatter_before(b, a)), "Lower layers stack first");
   return true;
}

//********************************************************************************************************************

bool test_cells(kt::Log &Log)
{
   auto layer = default_layer();
   scatter_cell_range range;
   CHECK(scatter_cells(layer, 0, 0, 30, 20, 0, range), "Range failed");
   CHECK((range.I0 IS 0) and (range.I1 IS 3) and (range.J0 IS 0) and (range.J1 IS 2), "Plain range %" PRId64
      "..%" PRId64 ", %" PRId64 "..%" PRId64, range.I0, range.I1, range.J0, range.J1);
   CHECK(range.count() IS 12, "Count %g", range.count());

   CHECK(scatter_cells(layer, 0, 0, 30, 20, 4, range), "Range failed");
   CHECK((range.I0 IS -1) and (range.I1 IS 3) and (range.J0 IS -1) and (range.J1 IS 2), "The radius extends the range");

   layer.OriginX = 5;
   CHECK(scatter_cells(layer, 0, 0, 30, 20, 0, range), "Range failed");
   CHECK((range.I0 IS -1) and (range.I1 IS 2), "The origin shifts the range");

   CHECK(not scatter_cells(layer, 0, 0, 1e300, 20, 0, range), "Coordinates beyond the lattice limit must fail");
   CHECK(not scatter_cells(layer, 0, 0, std::numeric_limits<double>::quiet_NaN(), 20, 0, range), "NaN must fail");
   return true;
}

//********************************************************************************************************************

bool test_coverage(kt::Log &Log)
{
   CHECK(scatter_edge_coverage(0.5, 0.1) IS 1.0, "Interior coverage");
   CHECK(scatter_edge_coverage(-0.2, 0.1) IS 0.0, "Exterior coverage");
   CHECK(std::abs(scatter_edge_coverage(0.0, 0.1) - 0.5) < 1e-12, "A centre on the edge is half covered");
   CHECK(std::abs(scatter_edge_coverage(1.0, 0.1) - 0.5) < 1e-12, "A centre on the far edge is half covered");
   CHECK(std::abs(scatter_edge_coverage(0.5, 2.0) - 0.5) < 1e-12, "A footprint twice the motif covers half");
   CHECK((scatter_edge_coverage(0.0, 0) IS 1.0) and (scatter_edge_coverage(1.0, 0) IS 0.0),
      "A zero footprint is a half-open point test");
   return true;
}

//********************************************************************************************************************

bool test_scanline_spans(kt::Log &Log)
{
   constexpr int width = 192, height = 12;
   const agg::trans_affine transforms[] = {
      { 1.0 / 64, 0, 0, 0.125, -0.5 / 64, -0.0625 },
      { -1.0 / 32, 0, 0, -0.125, 4.5, 0.9375 },
      { 0.014, -0.041, 0.41, 0.35, -2.3, 2.0 },
      { 0.019, 0.043, -0.27, 1.15, 0.3, -8.8 }
   };

   for (const auto &transform : transforms) {
      scatter_instance instance = {};
      instance.ToUV = transform;
      instance.ToSample = agg::trans_affine(0.39, -0.25, 0.71, 0.33, -3.2, 9.7);
      instance.FootprintU = std::hypot(transform.sx, transform.shx);
      instance.FootprintV = std::hypot(transform.shy, transform.sy);
      instance.Left = 0;
      instance.Right = width;
      instance.Bottom = height;

      auto check = [&]<bool Nearest>() {
         std::array<float, width * height> coverage = {};
         const scatter_band band = { coverage.data(), 0, height, width, Nearest, false, 0 };
         bool valid_coordinates = true;
         scatter_rasterise<1, Nearest>(band, instance, [&](float *Dest, double, double, double SX, double SY,
             float Coverage) {
            const auto i = Dest - coverage.data();
            double x = filter_pixel_centre(int(i % width)), y = filter_pixel_centre(int(i / width));
            instance.ToSample.transform(&x, &y);
            valid_coordinates = valid_coordinates and (std::abs(SX - x) < 1e-10) and (std::abs(SY - y) < 1e-10);
            *Dest = Coverage;
         });
         CHECK(valid_coordinates, "Scanline sample coordinates differ from the affine transform");

         for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
               double u = filter_pixel_centre(x), v = filter_pixel_centre(y);
               transform.transform(&u, &v);
               const double cu = scatter_edge_coverage(u, Nearest ? 0 : instance.FootprintU);
               const double cv = scatter_edge_coverage(v, Nearest ? 0 : instance.FootprintV);
               CHECK(std::abs(coverage[y * width + x] - cu * cv) < 1e-7, "Coverage mismatch at %d,%d", x, y);
            }
         }
         return true;
      };
      if (not check.template operator()<false>() or not check.template operator()<true>()) return false;
   }
   return true;
}

//********************************************************************************************************************

bool test_premultiplied_sampling(kt::Log &Log)
{
   const uint8_t pixels[] = { 255, 0, 0, 0, 0, 255, 0, 1, 0, 0, 255, 255, 0, 0, 255, 255 };
   scatter_motif motif;
   motif.Sampler = { pixels, 8, 0, 0, 2, 2 };
   motif.Image.G = 1;
   motif.Image.B = 2;
   motif.Image.A = 3;
   for (int i = 0; i < 256; i++) motif.Image.ToWorking[i] = float(i) / 255.0f;

   float sample[4];
   motif.read<false>(sample, 0.5, 0.0);
   const float faint = 0.5f / 255.0f;
   CHECK((sample[0] IS 0) and (sample[2] IS 0), "Transparent red must not tint a green sample");
   CHECK((sample[1] IS faint) and (sample[3] IS faint), "The sample must retain fractional byte alpha");

   float texels[16];
   for (int i = 0; i < 4; i++) motif.decode(pixels + i * 4, texels + i * 4);
   const scatter_mip level = { texels, 2, 2 };
   for (const double u : { 0.1, 0.25, 0.4, 0.5, 0.8 }) {
      motif.read<false>(sample, u * 2 - 0.5, 0.33);
      float mip_sample[4];
      scatter_mip_sample(level, u, (0.33 + 0.5) / 2, mip_sample);
      for (int c = 0; c < 4; c++) {
         CHECK(std::abs(sample[c] - mip_sample[c]) < 1e-7f, "Level 0 and mip sampling disagree on channel %d", c);
      }
   }
   return true;
}

//********************************************************************************************************************
// HEIGHT retains floating-point alpha for each addressing mode, regardless of colour conversion.

bool test_alpha_sampling(kt::Log &Log)
{
   const uint8_t pixels[] = {
      255, 0, 0, 0, 0, 255, 0, 1, 255, 0, 0, 64, 0, 0, 255, 255, 0, 255, 0, 127, 0, 0, 255, 255
   };
   scatter_motif motif;
   motif.Sampler = { pixels, 12, 0, 0, 3, 2 };
   motif.Image.G = 1;
   motif.Image.B = 2;
   motif.Image.A = 3;
   for (int i = 0; i < 256; i++) motif.Image.ToWorking[i] = float(i) / 255.0f;

   for (bool resolved : { false, true }) {
      if (resolved) motif.Resolver.emplace(3.0, 0.6, -0.5, 0.35, 2.0, -0.5, FEM::CLAMP);
      for (double y : { -1.0, 0.0, 0.5, 1.0, 1.125, 2.25 }) {
         for (double x : { -1.75, 0.0, 0.125, 0.5, 1.5, 2.0, 2.5, 4.0 }) {
            motif.ConvertEncoding = false;
            float rgba[4];
            motif.read<true>(rgba, x, y);
            const float nearest = rgba[3];
            motif.read<false>(rgba, x, y);
            for (bool converted : { false, true }) {
               motif.ConvertEncoding = converted;
               CHECK(motif.read_alpha<true>(x, y) IS nearest, "Nearest alpha differs at %g,%g", x, y);
               CHECK(std::abs(motif.read_alpha<false>(x, y) - rgba[3]) < 1e-7f,
                  "Bilinear alpha differs at %g,%g", x, y);
            }
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Layer periods must be whole numbers of the layer's cells.  Wrapped cells repeat their particles exactly one period
// away.

bool test_periods(kt::Log &Log)
{
   int64_t period;
   CHECK(scatter_layer_period(0, 0.5, period) and (period IS 0), "Zero disables wrapping");
   CHECK(scatter_layer_period(3, 1.0, period) and (period IS 3), "Base layer period");
   CHECK(scatter_layer_period(3, 0.25, period) and (period IS 12), "Halved twice: 12 cells");
   CHECK(scatter_layer_period(5, 0.2, period) and (period IS 25), "Within tolerance of 25");
   CHECK(not scatter_layer_period(3, 0.4, period), "7.5 cells is not whole");
   CHECK(not scatter_layer_period(-1, 1.0, period), "Negative periods are rejected");
   CHECK(not scatter_layer_period(SCATTER_MAX_PERIOD, 0.5, period), "Layer periods above the maximum are rejected");
   CHECK(not scatter_layer_period(1, std::numeric_limits<double>::quiet_NaN(), period), "NaN scale");

   CHECK(cellular_wrap(-1, 4) IS 3, "Negative indices wrap upwards");
   CHECK(cellular_wrap(9, 4) IS 1, "Positive indices wrap");
   CHECK(cellular_wrap(-9, 0) IS -9, "A zero period does not wrap");

   scatter_weights weights;
   const double w[] = { 1.0, 1.0 };
   CHECK(weights.build(w), "Weights failed");
   const scatter_extent extents[] = { { 1, 1 }, { 2, 1 } };
   const auto layer = default_layer(3);
   const local_values local = { 2.5, 5, 0, 1, 0, 0, 0, 0, 0.25, 180, 0.5 };
   const auto params = test_maps([&](double, double) { return local; });
   const int64_t P = 4;

   for (int64_t j = -2; j < 3; j++) {
      for (int64_t i = -5; i < 5; i++) {
         std::vector<scatter_candidate> a, b;
         scatter_cell(layer, weights, extents, i, j, cellular_wrap(i, P), cellular_wrap(j, P), 3,
            params, [&](const scatter_candidate &C) { a.push_back(C); });
         scatter_cell(layer, weights, extents, i + P, j - P, cellular_wrap(i + P, P), cellular_wrap(j - P, P), 3,
            params, [&](const scatter_candidate &C) { b.push_back(C); });
         CHECK(a.size() IS b.size(), "Cell %" PRId64 ",%" PRId64 " count differs from its period copy", i, j);
         for (size_t k = 0; k < a.size(); k++) {
            CHECK(std::abs(b[k].X - a[k].X - double(P) * layer.CellWidth) < 1e-9, "X is not shifted by a period");
            CHECK(std::abs(b[k].Y - a[k].Y + double(P) * layer.CellHeight) < 1e-9, "Y is not shifted by a period");
            CHECK((a[k].Width IS b[k].Width) and (a[k].Height IS b[k].Height) and (a[k].Angle IS b[k].Angle) and
               (a[k].Motif IS b[k].Motif) and (a[k].ZKey IS b[k].ZKey), "Period copies must match");
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Footprint geometry allows touching edges and separates disjoint rectangles even when their circles intersect.

scatter_footprint box(double X, double Y, double HalfW, double HalfH, double Degrees)
{
   const double angle = Degrees * agg::pi / 180.0;
   return { X, Y, 0, 0, HalfW, HalfH, std::cos(angle), std::sin(angle), std::hypot(HalfW, HalfH), 0, 0, 0, 0, 0, 0 };
}

bool boxes_overlap(const scatter_footprint &A, const scatter_footprint &B)
{
   return scatter_obb_overlap(A, B, B.X - A.X, B.Y - A.Y);
}

bool test_obb(kt::Log &Log)
{
   const auto square = box(0, 0, 1, 1, 0);
   CHECK(not boxes_overlap(square, box(2, 0, 1, 1, 0)), "Axis-aligned edges may touch");
   CHECK(boxes_overlap(square, box(1.99, 0, 1, 1, 0)), "Axis-aligned interiors overlap");

   const double edge = 1.0 + std::sqrt(2.0);
   CHECK(not boxes_overlap(square, box(edge + 0.01, 0, 1, 1, 45)),
      "A rotated corner just beyond the vertical edge is separated");
   CHECK(boxes_overlap(square, box(edge - 0.01, 0, 1, 1, 45)), "A rotated corner can cross the vertical edge");

   const double corner = 1.0 + std::sqrt(0.5);
   const auto separated = box(corner + 0.01, corner + 0.01, 1, 1, 45);
   CHECK((not boxes_overlap(square, separated)) and (not boxes_overlap(separated, square)),
      "A diagonal axis separates the corners in either argument order");
   CHECK(boxes_overlap(square, box(corner - 0.01, corner - 0.01, 1, 1, 45)), "Diagonal interiors overlap");

   const auto narrow = box(0, 0, 6, 0.25, 45);
   CHECK(not boxes_overlap(narrow, box(-0.4, 0.4, 6, 0.25, 45)),
      "Long thin boxes can pass close to one another");
   CHECK(boxes_overlap(narrow, box(-0.3, 0.3, 6, 0.25, 45)), "Long thin boxes can overlap along their sides");
   return true;
}

//********************************************************************************************************************
// Rejected candidates never sample geometry or appearance.  Halo generation omits appearance reads.

bool test_parameter_sampling_order(kt::Log &Log)
{
   const auto layer = default_layer();
   scatter_weights weights;
   const double w[] = { 1 };
   CHECK(weights.build(w), "Weights failed");
   const scatter_extent extents[] = { { 1, 1 } };
   int density_reads = 0, geometry_reads = 0, appearance_reads = 0;
   const auto params = scatter_parameters {
      [&](double &, double &) { density_reads++; return 1.0; },
      [&](double, double) -> scatter_local_geometry { geometry_reads++; return { 2, 0, 1, 0, 0, 0 }; },
      [&](double, double) -> scatter_local_appearance { appearance_reads++; return { 0, 0, 0, 0 }; }
   };
   constexpr int candidates = int(SCATTER_MAX_DENSITY);
   int drawn = 0;
   scatter_cell(layer, weights, extents, 0, 0, 0, 0, candidates, params,
      [&](const scatter_candidate &) { drawn++; });
   CHECK((density_reads IS candidates) and (geometry_reads IS 1) and (appearance_reads IS 1) and (drawn IS 1),
      "Only accepted candidates may sample geometry and appearance");
   int footprints = 0;
   scatter_cell_footprints(layer, weights, extents, 0, 0, 0, 0, candidates, 1, params,
      [](uint32_t) { return true; }, [&](const scatter_footprint &) { footprints++; });
   CHECK((density_reads IS 2 * candidates) and (geometry_reads IS 2) and (appearance_reads IS 1) and
      (footprints IS 1), "Halo generation must only sample density and accepted geometry");
   return true;
}

//********************************************************************************************************************
// Batches preserve row-major order across worker and batch boundaries, including at large lattice offsets.

bool test_candidate_batches(kt::Log &Log)
{
   constexpr int64_t origin = int64_t(1) << 50;
   const scatter_cell_range range = { origin - 81, origin + 81, -origin - 30, -origin + 30 };
   using item = std::tuple<int64_t, int64_t, int>;
   auto generate = [](int64_t I, int64_t J, const auto &Append) {
      const int count = int((I + J + 128) % 3);
      for (int k = 0; k < count; k++) Append(item { I, J, k });
   };
   auto buffered = scatter_buffered_cells<item>(range, 250000, generate);

   for (int64_t j = range.J0; j <= range.J1; j++) {
      for (int64_t i = range.I0; i <= range.I1; i++) {
         int count = 0;
         bool matches = true;
         buffered(i, j, [&](const item &Item) {
            matches = matches and (Item IS item(i, j, count));
            count++;
         });
         CHECK(matches and (count IS (i + j + 128) % 3), "Buffered candidates differ at %" PRId64 ",%" PRId64, i, j);
      }
   }
   return true;
}

//********************************************************************************************************************
// Footprints share the full generator's draws, scaled dimensions and opacity tests.

bool test_footprints(kt::Log &Log)
{
   auto layer = default_layer();
   layer.SizeScale = 0.5;
   layer.FlipX = layer.FlipY = 0.5;
   scatter_weights weights;
   const double w[] = { 1, 2, 1 };
   CHECK(weights.build(w), "Weights failed");
   const scatter_extent extents[] = { { 2, 1 }, { 1, 3 }, { 1, 0 } };
   const auto params = test_maps([](double X, double Y) -> local_values {
      return { 2.5, 5, 15, Y < 5 ? 0.0 : 1.0, 0.5, 40, 0.1, 0.2, 0.25, X + 180, 0.5 };
   });

   // The second motif has valid dimensions but no pixels.  The third motif has an empty rectangle.

   constexpr double tiny = std::numeric_limits<double>::denorm_min();
   for (double spacing : { 0.0, tiny, 0.75, 1.0, 1.5 }) {
      std::vector<scatter_candidate> expected;
      std::vector<scatter_footprint> footprints;
      int inactive = 0;
      for (int64_t i = -4; i <= 4; i++) {
         const auto wi = cellular_wrap(i, 6);
         scatter_cell(layer, weights, extents, i, 0, wi, 0, 3, params, [&](const scatter_candidate &C) {
            if ((C.Width > 0) and (C.Height > 0) and (C.Opacity > 0) and (C.Motif IS 0)) expected.push_back(C);
            else inactive++;
         });
         scatter_cell_footprints(layer, weights, extents, i, 0, wi, 0, 3, spacing, params,
            [](uint32_t Motif) { return Motif IS 0; },
            [&](const scatter_footprint &Footprint) { footprints.push_back(Footprint); });
      }
      CHECK((not expected.empty()) and (inactive > 0), "The fixture must have active and inactive candidates");
      if (spacing IS 0) {
         CHECK(footprints.empty(), "Zero spacing needs no footprints");
         continue;
      }
      CHECK(footprints.size() IS expected.size(), "Spacing %g produced footprints for the wrong candidates", spacing);
      for (size_t i = 0; i < footprints.size(); i++) {
         const auto &f = footprints[i];
         const auto &c = expected[i];
         scatter_candidate cached;
         f.restore(cached, layer.Layer);
         const auto key = scatter_candidate_key(cellular_cell_key(layer.Seed, f.WI, f.WJ), f.K);
         scatter_complete_candidate(cached, layer, key, params.Appearance(f.X, f.Y));
         CHECK(same_candidate(c, cached) and (cached.WI IS c.WI) and (cached.WJ IS c.WJ) and
            (cached.Layer IS c.Layer) and (cached.Opacity IS c.Opacity), "Footprint %zu changed geometry", i);
         CHECK((cached.TintAmount IS c.TintAmount) and (cached.Hue IS c.Hue) and (cached.Chroma IS c.Chroma) and
            (cached.Light IS c.Light) and (cached.HueUnit IS c.HueUnit) and (cached.HueVaried IS c.HueVaried) and
            (cached.ColourVaried IS c.ColourVaried) and (cached.FlipX IS c.FlipX) and (cached.FlipY IS c.FlipY),
            "Footprint %zu changed appearance", i);
         CHECK((f.HalfW IS std::max((0.5 * c.Width) * spacing, tiny)) and
            (f.HalfH IS std::max((0.5 * c.Height) * spacing, tiny)) and
            (f.Radius IS std::hypot(f.HalfW, f.HalfH)), "Footprint %zu has the wrong scale", i);
         const double angle = c.Angle * agg::pi / 180.0;
         CHECK((f.Cos IS std::cos(angle)) and (f.Sin IS std::sin(angle)), "Footprint %zu changed the rotation", i);
      }

      auto neighbour = footprints[0];
      neighbour.Cos = 1;
      neighbour.Sin = 0;
      auto first = neighbour;
      first.X = 0;
      neighbour.X = expected[0].Width;
      CHECK(boxes_overlap(first, neighbour) IS (spacing > 1.0),
         "Spacing %g gives the wrong result at the original motif edge", spacing);
   }
   return true;
}

//********************************************************************************************************************
// Hash ties follow the wrapped cell and candidate index.  An image blocks its own periodic copies symmetrically.

bool test_priority(kt::Log &Log)
{
   auto a = box(5, 5, 6, 1, 0);
   auto b = a;
   b.I = 1;
   b.X += 10;
   CHECK((not scatter_higher_priority(a, b)) and (not scatter_higher_priority(b, a)),
      "Unwrapped indices cannot break a wrapped priority tie");
   CHECK(scatter_same_wrapped_candidate(a, b), "A periodic copy has the same wrapped identity");

   const auto layer = default_layer();
   scatter_halo_grid grid;
   CHECK(grid.build(layer, { -1, 2, 0, 0 }, [&](int64_t I, int64_t, auto &Append) {
      if (I IS a.I) Append(a);
      if (I IS b.I) Append(b);
   }), "Periodic image grid failed");
   CHECK(grid.cell(-1, 0).empty() and grid.cell(2, 0).empty(), "Empty cells must have empty spans");
   CHECK(grid.blocked(layer, a), "The original conflicts with its image");
   CHECK(grid.blocked(layer, b), "The image conflicts with the original");
   CHECK(grid.build(layer, { 0, 0, 0, 0 }, [&](int64_t, int64_t, auto &Append) { Append(a); }), "Rebuild failed");
   CHECK(not grid.blocked(layer, a), "A candidate cannot block itself");

   b.K = 1;
   CHECK(scatter_higher_priority(b, a) and (not scatter_same_wrapped_candidate(b, a)), "K breaks a hash tie");
   b.WJ = -1;
   CHECK(scatter_higher_priority(a, b), "WJ takes priority over K");
   b.WI = 1;
   CHECK(scatter_higher_priority(b, a), "WI takes priority over WJ");
   a.ZKey = 1;
   CHECK(scatter_higher_priority(a, b), "ZKey takes priority over wrapped indices");

   // Two overlapping neighbours in a chain block the lower priorities even if the middle candidate is blocked.

   CHECK(grid.build(layer, { 0, 0, 0, 0 }, [](int64_t, int64_t, auto &Append) {
      for (uint32_t k = 0; k < 3; k++) {
         auto footprint = box(2.0 + 2.0 * k, 5, 1.5, 1, 0);
         footprint.OffsetX = footprint.X / 10.0 - 0.5;
         footprint.K = k;
         Append(footprint);
      }
   }), "Chain grid failed");
   const auto chain = grid.cell(0, 0);
   CHECK(chain.size() IS 3, "Expected three footprints in the cell");
   CHECK(grid.blocked(layer, chain[0]), "Blocked neighbours still block lower priorities");
   CHECK(grid.blocked(layer, chain[1]), "The middle candidate is blocked");
   CHECK(not grid.blocked(layer, chain[2]), "The highest priority survives");
   CHECK(not grid.build(layer, { 0, SCATTER_MAX_CELLS, 0, 0 }, [](int64_t, int64_t, auto &) {}),
      "A grid exceeding the cell budget must fail");
   CHECK(grid.cell(0, 0).empty(), "A failed build must leave the grid empty");
   return true;
}

//********************************************************************************************************************
// Exercise complete halo generation and thinning with jittered, rotated candidates of several motif aspects.

bool thin(const scatter_layer &Layer, const scatter_cell_range &Visible, double Density,
   std::vector<scatter_footprint> &Survivors, int64_t Period = 0)
{
   const double w[] = { 1, 1, 1 };
   scatter_weights weights;
   if (not weights.build(w)) return false;
   const scatter_extent extents[] = { { 1, 1 }, { 1, 2 }, { 3, 1 } };
   const local_values local = { Density, 9, 20, 1, 0, 0, 0, 0, 0.35, 180, 0.7 };
   const auto params = test_maps([&](double, double) { return local; });
   const double radius = scatter_max_radius(local.Size * Layer.SizeScale, local.SizeJitter);
   const int64_t halo_x = int64_t(std::ceil(2.0 * radius / Layer.CellWidth));
   const int64_t halo_y = int64_t(std::ceil(2.0 * radius / Layer.CellHeight));
   const scatter_cell_range halo = { Visible.I0 - halo_x, Visible.I1 + halo_x,
      Visible.J0 - halo_y, Visible.J1 + halo_y };
   scatter_halo_grid grid;
   if (not grid.build(Layer, halo, [&](int64_t I, int64_t J, auto &Append) {
      scatter_cell_footprints(Layer, weights, extents, I, J, cellular_wrap(I, Period), cellular_wrap(J, Period),
         scatter_max_candidates(Density), 1.0, params,
         [](uint32_t) { return true; }, Append);
   })) return false;

   for (int64_t j = Visible.J0; j <= Visible.J1; j++) {
      for (int64_t i = Visible.I0; i <= Visible.I1; i++) {
         for (const auto &candidate : grid.cell(i, j)) {
            if (not grid.blocked(Layer, candidate)) Survivors.push_back(candidate);
         }
      }
   }
   return true;
}

bool same_footprint(const scatter_footprint &A, const scatter_footprint &B)
{
   return scatter_same_wrapped_candidate(A, B) and (A.ZKey IS B.ZKey) and
      (A.OffsetX IS B.OffsetX) and (A.OffsetY IS B.OffsetY) and
      (A.HalfW IS B.HalfW) and (A.HalfH IS B.HalfH) and (A.Cos IS B.Cos) and (A.Sin IS B.Sin) and
      (A.Radius IS B.Radius);
}

bool test_thinning(kt::Log &Log)
{
   auto layer = default_layer();
   layer.OriginX = 7.25;
   layer.OriginY = -3.5;
   layer.CellHeight = 8;
   std::vector<scatter_footprint> full, partial;
   CHECK(thin(layer, { 0, 10, 0, 10 }, 4, full), "Full field failed");
   CHECK(thin(layer, { 2, 5, 2, 5 }, 4, partial), "Clipped field failed");
   CHECK((full.size() > 30) and (full.size() < 4 * 11 * 11), "A dense field must retain and reject candidates");

   for (size_t i = 0; i < full.size(); i++) {
      for (size_t j = 0; j < i; j++) {
         CHECK(not boxes_overlap(full[i], full[j]), "Surviving footprints %zu and %zu overlap", i, j);
      }
   }

   size_t matched = 0;
   for (const auto &f : full) {
      if ((f.I < 2) or (f.I > 5) or (f.J < 2) or (f.J > 5)) continue;
      CHECK(matched < partial.size(), "A survivor was lost by clipping");
      const auto &p = partial[matched++];
      CHECK(same_footprint(f, p) and (f.I IS p.I) and (f.J IS p.J) and (f.X IS p.X) and (f.Y IS p.Y),
         "Clipping changed survivor %zu", matched - 1);
   }
   CHECK(matched IS partial.size(), "Clipping introduced extra survivors");
   return true;
}

bool test_thinning_bounds(kt::Log &Log)
{
   auto layer = default_layer();
   layer.CellHeight = 3;
   scatter_weights weights;
   const double w[] = { 1 };
   CHECK(weights.build(w), "Weights failed");
   const scatter_extent extents[] = { { 3, 1 } };
   const auto params = test_maps([](double X, double Y) -> local_values {
      return { 2, ((X > 5) and (X < 15)) ? 80.0 : 4.0, X - Y, 1, 0, 0, 0, 0, 0.25, 35, 0.2 };
   });

   std::vector<scatter_footprint> candidates;
   scatter_halo_grid grid;
   CHECK(grid.build(layer, { -8, 9, -3, 8 }, [&](int64_t I, int64_t J, auto &Append) {
      scatter_cell_footprints(layer, weights, extents, I, J, I, J, 2, 1, params, [](uint32_t) { return true; },
         [&](const scatter_footprint &Footprint) {
            candidates.push_back(Footprint);
            Append(Footprint);
         });
   }), "Mixed-size halo failed");

   size_t rejected = 0;
   for (const auto &candidate : candidates) {
      const bool blocked = std::ranges::any_of(candidates, [&](const scatter_footprint &Other) {
         return scatter_higher_priority(Other, candidate) and boxes_overlap(candidate, Other);
      });
      CHECK(grid.blocked(layer, candidate) IS blocked, "Footprint index disagrees with the full overlap scan");
      rejected += blocked;
   }
   CHECK((rejected > 0) and (rejected < candidates.size()), "The fixture must contain blocked and surviving particles");
   return true;
}

bool test_thinning_periods(kt::Log &Log)
{
   const auto layer = default_layer();
   constexpr int64_t period = 6;
   const double tile_w = layer.CellWidth * period, tile_h = layer.CellHeight * period;
   std::vector<scatter_footprint> tile, repeat;
   CHECK(thin(layer, { 0, 5, 0, 5 }, 4, tile, period), "Base tile failed");
   CHECK(thin(layer, { 6, 11, 6, 11 }, 4, repeat, period), "Repeated tile failed");
   CHECK((not tile.empty()) and (tile.size() IS repeat.size()), "Repeats must have the same non-empty survivor set");
   for (size_t i = 0; i < tile.size(); i++) {
      const auto &a = tile[i], &b = repeat[i];
      CHECK(same_footprint(a, b) and (a.I + period IS b.I) and (a.J + period IS b.J),
         "Repeating the tile changed survivor %zu", i);
      CHECK((std::abs(b.X - a.X - tile_w) < 1e-12) and (std::abs(b.Y - a.Y - tile_h) < 1e-12),
         "Tile survivor %zu moved by more than the period", i);
   }

   for (const auto &a : tile) {
      for (auto b : tile) {
         b.X += tile_w;
         CHECK(not boxes_overlap(a, b), "Survivors overlap across the X seam");
         b.Y += tile_h;
         CHECK(not boxes_overlap(a, b), "Survivors overlap diagonally across the seam");
         b.X -= tile_w;
         CHECK(not boxes_overlap(a, b), "Survivors overlap across the Y seam");
         b.X -= tile_w;
         CHECK(not boxes_overlap(a, b), "Survivors overlap across the other diagonal seam");
      }
   }

   // The exact separation of copies one cell apart is their width, even if their absolute centres round differently.

   scatter_weights weights;
   const double w[] = { 1 };
   CHECK(weights.build(w), "Weights failed");
   const scatter_extent extents[] = { { 2, 1 } };
   const local_values local = { 1, layer.CellWidth, 0, 1, 0, 0, 0, 0, 0, 0, 0 };
   const auto params = test_maps([&](double, double) { return local; });
   scatter_halo_grid grid;
   CHECK(grid.build(layer, { -5, 5, 0, 0 }, [&](int64_t I, int64_t J, auto &Append) {
      scatter_cell_footprints(layer, weights, extents, I, J, 0, J, 1, 1.0, params,
         [](uint32_t) { return true; }, Append);
   }), "Touching periodic images grid failed");
   for (int64_t i = -4; i <= 4; i++) {
      const auto cell = grid.cell(i, 0);
      CHECK(cell.size() IS 1, "The cell must contain one periodic image");
      CHECK(not grid.blocked(layer, cell[0]), "A periodic image that touches its neighbour must survive");
   }
   return true;
}

bool test_thinning_density(kt::Log &Log)
{
   // Compare aggregate counts across seeds.  The jittered lattice can dip slightly near saturation.

   size_t peak = 0;
   for (double density : { 0.5, 1.0, 2.0, 4.0, 8.0 }) {
      size_t count = 0;
      for (int64_t seed = 1; seed <= 8; seed++) {
         std::vector<scatter_footprint> survivors;
         CHECK(thin(default_layer(seed), { 0, 31, 0, 31 }, density, survivors), "Density %g grid failed", density);
         count += survivors.size();
      }
      CHECK((count > 0) and (100 * count >= 95 * peak), "Density %g retained %zu candidates, below 95%% of %zu",
         density, count, peak);
      peak = std::max(count, peak);
   }
   return true;
}

//********************************************************************************************************************
// Every blend mode is an identity for a transparent source, and known values follow the W3C formulas.

template<composite_blend::OP MODE> std::array<float, 4> blend(std::array<float, 4> D, std::array<float, 4> S)
{
   scatter_composite<MODE>(D.data(), S.data());
   return D;
}

template<composite_blend::OP MODE> bool identity(kt::Log &Log)
{
   const std::array<float, 4> dest = { 0.2f, 0.3f, 0.1f, 0.6f };
   const auto out = blend<MODE>(dest, { 0, 0, 0, 0 });
   CHECK(out IS dest, "Mode %d must ignore a transparent source", int(MODE));
   const auto empty = blend<MODE>({ 0, 0, 0, 0 }, { 0, 0, 0, 0 });
   CHECK(empty IS (std::array<float, 4> { 0, 0, 0, 0 }), "Mode %d must keep a transparent destination", int(MODE));
   return true;
}

bool close(const std::array<float, 4> &A, const std::array<float, 4> &B)
{
   for (int c = 0; c < 4; c++) if (std::abs(A[c] - B[c]) > 1e-5f) return false;
   return true;
}

template<composite_blend::OP Mode> bool check_colour_blend(kt::Log &Log, const std::array<float, 4> &Expected)
{
   const std::array<float, 4> dest = { 0.25f, 0.5f, 0.75f, 1.0f }, src = { 0.75f, 0.125f, 0.5f, 1.0f };
   CHECK(identity<Mode>(Log), "Mode %d: transparent source", int(Mode));
   CHECK(close(blend<Mode>(dest, src), Expected), "Mode %d: opaque colours", int(Mode));

   // At source alpha 1/4 and backdrop alpha 1/2, each of the source-only and overlap regions covers 1/8.
   // The backdrop-only region covers 3/8.
   const std::array<float, 4> dest_pm = { dest[0] * 0.5f, dest[1] * 0.5f, dest[2] * 0.5f, 0.5f };
   const std::array<float, 4> src_pm = { src[0] * 0.25f, src[1] * 0.25f, src[2] * 0.25f, 0.25f };
   const auto mixed = blend<Mode>(dest_pm, src_pm);
   CHECK(std::abs(mixed[3] - 0.625f) < 1e-5f, "Mode %d: combined alpha", int(Mode));
   for (int c=0; c < 3; c++) {
      const float expected = 0.375f * dest[c] + 0.125f * src[c] + 0.125f * Expected[c];
      CHECK(std::abs(mixed[c] - expected) < 1e-5f, "Mode %d: premultiplied channel %d", int(Mode), c);
   }
   CHECK(blend<Mode>({}, src_pm) IS src_pm, "Mode %d: transparent backdrop", int(Mode));
   return true;
}

bool test_blend(kt::Log &Log)
{
   using enum composite_blend::OP;

   if (not (identity<OVER>(Log) and identity<ATOP>(Log) and identity<MULTIPLY>(Log) and identity<SCREEN>(Log) and
       identity<DARKEN>(Log) and identity<LIGHTEN>(Log) and identity<OVERLAY>(Log) and identity<HARD_LIGHT>(Log) and
       identity<SOFT_LIGHT>(Log) and identity<DODGE>(Log) and identity<BURN>(Log) and identity<DIFFERENCE>(Log) and
       identity<EXCLUSION>(Log) and identity<PLUS>(Log) and identity<MINUS>(Log))) return false;

   const std::array<float, 4> grey = { 0.5f, 0.5f, 0.5f, 1 }, red = { 1, 0, 0, 1 };
   CHECK(close(blend<OVER>(grey, { 0.5f, 0, 0, 0.5f }), { 0.75f, 0.25f, 0.25f, 1 }), "OVER");
   CHECK(close(blend<MULTIPLY>(grey, red), { 0.5f, 0, 0, 1 }), "MULTIPLY");
   CHECK(close(blend<SCREEN>(grey, red), { 1, 0.5f, 0.5f, 1 }), "SCREEN");
   CHECK(close(blend<DARKEN>(grey, red), { 0.5f, 0, 0, 1 }), "DARKEN");
   CHECK(close(blend<LIGHTEN>(grey, red), { 1, 0.5f, 0.5f, 1 }), "LIGHTEN");
   CHECK(close(blend<DIFFERENCE>(grey, red), { 0.5f, 0.5f, 0.5f, 1 }), "DIFFERENCE");
   CHECK(close(blend<EXCLUSION>(grey, red), { 0.5f, 0.5f, 0.5f, 1 }), "EXCLUSION");
   CHECK(close(blend<PLUS>(grey, red), { 1, 0.5f, 0.5f, 1 }), "PLUS");
   CHECK(close(blend<MINUS>(grey, red), { 0, 0.5f, 0.5f, 1 }), "MINUS");
   CHECK(close(blend<HARD_LIGHT>({ 0.25f, 0.25f, 0.25f, 1 }, { 0.25f, 0.75f, 0.5f, 1 }),
      { 0.125f, 0.625f, 0.25f, 1 }), "HARD_LIGHT");
   CHECK(close(blend<OVERLAY>({ 0.25f, 0.75f, 0.5f, 1 }, { 0.25f, 0.25f, 0.25f, 1 }),
      { 0.125f, 0.625f, 0.25f, 1 }), "OVERLAY");
   CHECK(close(blend<SOFT_LIGHT>({ 0.25f, 0.25f, 0.25f, 1 }, { 0.5f, 0.0f, 1.0f, 1 }),
      { 0.25f, 0.0625f, 0.5f, 1 }), "SOFT_LIGHT");
   CHECK(close(blend<DODGE>({ 0.25f, 0, 0.5f, 1 }, { 0.5f, 0.5f, 1, 1 }), { 0.5f, 0, 1, 1 }), "DODGE");
   CHECK(close(blend<BURN>({ 0.75f, 1, 0.5f, 1 }, { 0.5f, 0, 0, 1 }), { 0.5f, 1, 0, 1 }), "BURN");

   // ATOP keeps the destination alpha, so it draws nothing over a transparent destination.

   CHECK(close(blend<ATOP>({ 0, 0, 0, 0 }, red), { 0, 0, 0, 0 }), "ATOP over nothing");
   CHECK(close(blend<ATOP>({ 0, 0, 0.5f, 0.5f }, { 0.5f, 0, 0, 0.5f }), { 0.25f, 0, 0.25f, 0.5f }),
      "ATOP over half alpha");

   // Separable modes over a transparent destination draw the source as is.

   CHECK(close(blend<MULTIPLY>({ 0, 0, 0, 0 }, { 0.5f, 0.25f, 0, 0.5f }), { 0.5f, 0.25f, 0, 0.5f }),
      "MULTIPLY over nothing");

   // MINUS does not reduce alpha.

   CHECK(close(blend<MINUS>({ 0.2f, 0.2f, 0.2f, 0.4f }, { 0.5f, 0, 0, 1 }), { 0, 0.2f, 0.2f, 1 }),
      "MINUS alpha");
   const std::array<float, 4> dest_colour = { 0.25f, 0.5f, 0.75f, 1.0f };
   const std::array<float, 4> src_colour = { 0.75f, 0.125f, 0.5f, 1.0f };
   return check_colour_blend<LINEAR_BURN>(Log, { 0, 0, 0.25f, 1 }) and
      check_colour_blend<LINEAR_DODGE>(Log, { 1, 0.625f, 1, 1 }) and
      check_colour_blend<VIVID_LIGHT>(Log, { 0.5f, 0, 0.75f, 1 }) and
      check_colour_blend<LINEAR_LIGHT>(Log, { 0.75f, 0, 0.75f, 1 }) and
      check_colour_blend<PIN_LIGHT>(Log, { 0.5f, 0.25f, 0.75f, 1 }) and
      check_colour_blend<HARD_MIX>(Log, { 1, 0, 1, 1 }) and
      check_colour_blend<DIVIDE>(Log, { 1.0f / 3, 1, 1, 1 }) and
      check_colour_blend<HUE>(Log, { 0.7695f, 0.2695f, 0.5695f, 1 }) and
      check_colour_blend<SATURATION>(Log, { 0.199375f, 0.511875f, 0.824375f, 1 }) and
      check_colour_blend<COLOUR>(Log, { 0.84875f, 0.22375f, 0.59875f, 1 }) and
      check_colour_blend<LUMINOSITY>(Log, { 0.15125f, 0.40125f, 0.65125f, 1 }) and
      check_colour_blend<DARKER_COLOUR>(Log, src_colour) and check_colour_blend<LIGHTER_COLOUR>(Log, dest_colour);
}

//********************************************************************************************************************

bool test_mips(kt::Log &Log)
{
   int lower, upper;
   float mix;
   CHECK(not scatter_mip_levels(1.0, 8, lower, upper, mix), "1:1 samples directly");
   CHECK(not scatter_mip_levels(1.5, 8, lower, upper, mix), "The threshold samples directly");
   CHECK(not scatter_mip_levels(4.0, 1, lower, upper, mix), "A single level samples directly");
   CHECK(not scatter_mip_levels(std::numeric_limits<double>::quiet_NaN(), 8, lower, upper, mix), "NaN");
   CHECK(scatter_mip_levels(4.0, 8, lower, upper, mix) and (lower IS 2) and (upper IS 3) and (mix IS 0.0f),
      "4x minification uses level 2");
   CHECK(scatter_mip_levels(3.0, 8, lower, upper, mix) and (lower IS 1) and (upper IS 2) and
      (std::abs(mix - float(std::log2(3.0) - 1.0)) < 1e-6f), "3x blends levels 1 and 2");
   CHECK(scatter_mip_levels(1000.0, 4, lower, upper, mix) and (lower IS 3) and (upper IS 3) and (mix IS 0.0f),
      "Extreme minification clamps to the last level");
   return true;
}

//********************************************************************************************************************
// Colour jitter draws its own variates: enabling it leaves every other decision unchanged, offsets stay within their
// bounds, and the precomputed rotation matches a per-pixel OKLCH hue adjustment.

bool test_colour(kt::Log &Log)
{
   scatter_weights weights;
   const double w[] = { 1.0, 2.0 };
   CHECK(weights.build(w), "Weights failed");
   const scatter_extent extents[] = { { 2, 1 }, { 1, 1 } };

   const auto plain = generate(default_layer(), weights, extents, 2.5, -4, 4, -4, 4);
   const auto varied = generate(default_layer(), weights, extents, 2.5, -4, 4, -4, 4, 40, 0.1, 0.2);
   CHECK(plain.size() IS varied.size(), "Colour jitter changed the candidate count");

   double hue_min = 0, hue_max = 0;
   for (size_t i = 0; i < plain.size(); i++) {
      const auto &p = plain[i], &v = varied[i];
      CHECK(same_candidate(p, v) and (p.Opacity IS v.Opacity), "Colour jitter moved candidate %zu", i);
      CHECK((not p.ColourVaried) and (not p.HueVaried) and (p.Hue IS 0) and (p.Chroma IS 0) and (p.Light IS 0),
         "Candidate %zu without jitter must not vary", i);
      CHECK(v.ColourVaried and v.HueVaried, "Candidate %zu must vary", i);
      CHECK((std::abs(v.Hue) <= 40) and (std::abs(v.Chroma) <= 0.1) and (std::abs(v.Light) <= 0.2),
         "Candidate %zu offsets out of range: %g %g %g", i, v.Hue, v.Chroma, v.Light);
      CHECK((v.HueUnit >= 0) and (v.HueUnit < 1) and (std::abs(v.Hue - (2 * v.HueUnit - 1) * 40) < 1e-12),
         "Candidate %zu hue does not follow its unit draw", i);
      hue_min = std::min(hue_min, v.Hue);
      hue_max = std::max(hue_max, v.Hue);
   }
   CHECK((hue_min < -30) and (hue_max > 30), "Hue offsets must span the range, got [%g, %g]", hue_min, hue_max);

   // Lightness alone does not mark the hue as varied, so neutral colours remain neutral.

   const auto light = generate(default_layer(), weights, extents, 1, 0, 0, 0, 0, 0, 0, 0.2);
   CHECK((light.size() IS 1) and light[0].ColourVaried and (not light[0].HueVaried) and (light[0].Hue IS 0),
      "LightJitter alone must not vary the hue");

   // A zero shift is the identity for in-gamut colours, within the precision of the OKLab matrices.

   scatter_candidate none = plain[0];
   none.HueVaried = false;
   none.Hue = none.Chroma = none.Light = 0;
   const auto identity = scatter_prepare_shift(none);
   for (auto [r, g, b] : { std::tuple(0.8, 0.3, 0.1), std::tuple(0.5, 0.5, 0.5), std::tuple(0.0, 1.0, 0.25) }) {
      double sr = r, sg = g, sb = b;
      scatter_shift_colour(identity, sr, sg, sb);
      CHECK((std::abs(sr - r) < 1e-6) and (std::abs(sg - g) < 1e-6) and (std::abs(sb - b) < 1e-6),
         "A zero shift changed %g,%g,%g to %g,%g,%g", r, g, b, sr, sg, sb);
   }

   // Gamut mapping must preserve saturated blue under very small hue shifts.

   auto tiny_rotation = none;
   tiny_rotation.HueVaried = true;
   for (double degrees : { -0.000057, 0.000057 }) {
      tiny_rotation.Hue = degrees;
      double r = 0.0, g = 0.0, b = 1.0;
      scatter_shift_colour(scatter_prepare_shift(tiny_rotation), r, g, b);
      CHECK((r < 1e-5) and (g < 1e-5) and (b > 1.0 - 1e-5),
         "A %g degree hue shift changed blue to %g,%g,%g", degrees, r, g, b);
   }

   // Compare against a polar hue adjustment followed by the same gamut mapping.

   constexpr double turn = 2.0 * std::numbers::pi;
   uint64_t state = 12345;
   auto next = [&]() { state = cellular_mix(state + CELLULAR_GOLDEN); return cellular_unit(state); };
   for (int i = 0; i < 2000; i++) {
      double r = next(), g = next(), b = next();
      if (i % 5 IS 0) g = b = r; // Neutral
      scatter_candidate c = plain[0];
      c.HueUnit = next();
      c.Hue = ((2 * c.HueUnit) - 1) * 180;
      c.Chroma = ((2 * next()) - 1) * 0.4;
      c.Light = ((2 * next()) - 1) * 0.5;
      c.HueVaried = (i % 3) != 0;
      if (not c.HueVaried) c.Hue = 0;

      const auto base = filter_oklch::from_linear(r, g, b);
      const double l = std::clamp(base.L + c.Light, 0.0, 1.0);
      const double chroma = (base.Neutral and not c.HueVaried) ? 0.0 : std::max(0.0, base.C + c.Chroma);
      const double hue = base.Neutral ? c.HueUnit * turn : base.H + c.Hue * (turn / 360.0);
      const auto expected = map_oklab_to_linear_rgb({ l, chroma * std::cos(hue), chroma * std::sin(hue) }, 1.0);
      scatter_shift_colour(scatter_prepare_shift(c), r, g, b);
      CHECK((std::abs(r - expected.r) < 1e-6) and (std::abs(g - expected.g) < 1e-6) and (std::abs(b - expected.b) < 1e-6),
         "Sample %d: %g,%g,%g differs from polar adjustment %g,%g,%g", i, r, g, b, expected.r, expected.g, expected.b);
      CHECK((r >= 0) and (r <= 1) and (g >= 0) and (g <= 1) and (b >= 0) and (b <= 1),
         "Sample %d is out of gamut", i);
   }
   return true;
}

//********************************************************************************************************************

bool test_colour_tables(kt::Log &Log)
{
   for (int i = 0; i <= 8192; i++) {
      const double value = double(i) / 8192.0;
      CHECK(std::abs(glScatterDecodeSRGB(value) - filter_srgb_to_linear(value)) < 2e-7,
         "sRGB decode table differs at %g", value);
      CHECK(std::abs(glScatterEncodeSRGB(value) - filter_linear_to_srgb(value)) < 7.5e-5,
         "sRGB encode table differs at %g", value);
   }
   for (int exponent : { -1022, -600, -81, -9, -2, -1 }) {
      for (int m = 0; m <= 2048; m++) {
         const double value = std::ldexp(1.0 + double(m) / 2048.0, exponent);
         const double exact = std::cbrt(value);
         CHECK(std::abs(glScatterCubeRoot(value) - exact) < exact * 1.1e-7,
            "Cube root table differs at %g", value);
      }
   }
   return true;
}

//********************************************************************************************************************
// Mirroring draws its own variates: enabling it leaves every other decision unchanged, the flip rate follows the
// probability, the two axes are independent, and probabilities of 0 and 1 never and always flip.

bool test_flip(kt::Log &Log)
{
   scatter_weights weights;
   const double w[] = { 1.0, 2.0 };
   CHECK(weights.build(w), "Weights failed");
   const scatter_extent extents[] = { { 2, 1 }, { 1, 1 } };

   const auto plain = generate(default_layer(), weights, extents, 2.5, -20, 20, -20, 20);
   for (size_t i = 0; i < plain.size(); i++) {
      CHECK((not plain[i].FlipX) and (not plain[i].FlipY), "Candidate %zu flipped with zero probability", i);
   }

   auto always = default_layer();
   always.FlipX = always.FlipY = 1.0;
   const auto all = generate(always, weights, extents, 2.5, -20, 20, -20, 20);
   CHECK(all.size() IS plain.size(), "Mirroring changed the candidate count");
   for (size_t i = 0; i < all.size(); i++) {
      CHECK(all[i].FlipX and all[i].FlipY, "Candidate %zu not flipped with probability 1", i);
   }

   auto half = default_layer();
   half.FlipX = 0.5;
   half.FlipY = 0.25;
   const auto varied = generate(half, weights, extents, 2.5, -20, 20, -20, 20, 40, 0.1, 0.2);
   const auto coloured = generate(default_layer(), weights, extents, 2.5, -20, 20, -20, 20, 40, 0.1, 0.2);
   CHECK(varied.size() IS coloured.size(), "Mirroring changed the candidate count");

   size_t flip_x = 0, flip_y = 0, both = 0;
   for (size_t i = 0; i < varied.size(); i++) {
      const auto &p = coloured[i], &v = varied[i];
      CHECK(same_candidate(p, v) and (p.Opacity IS v.Opacity) and (p.Hue IS v.Hue) and (p.Chroma IS v.Chroma) and
         (p.Light IS v.Light), "Mirroring changed candidate %zu", i);
      if (v.FlipX) flip_x++;
      if (v.FlipY) flip_y++;
      if (v.FlipX and v.FlipY) both++;
   }

   // Several thousand candidates keep each rate within a few standard deviations of its probability.

   const double n = double(varied.size());
   CHECK(n > 3000, "Too few candidates: %g", n);
   const double rate_x = double(flip_x) / n, rate_y = double(flip_y) / n, rate_both = double(both) / n;
   CHECK(std::abs(rate_x - 0.5) < 0.03, "FlipX rate %g is not near 0.5", rate_x);
   CHECK(std::abs(rate_y - 0.25) < 0.03, "FlipY rate %g is not near 0.25", rate_y);
   CHECK(std::abs(rate_both - 0.125) < 0.03, "Joint flip rate %g suggests correlated axes", rate_both);

   // Lowering a probability only removes flips, so a particle flipped at 0.25 is also flipped at 0.5.

   auto quarter = default_layer();
   quarter.FlipX = 0.25;
   const auto fewer = generate(quarter, weights, extents, 2.5, -20, 20, -20, 20);
   for (size_t i = 0; i < fewer.size(); i++) {
      CHECK((not fewer[i].FlipX) or varied[i].FlipX, "Candidate %zu flipped at 0.25 but not at 0.5", i);
   }
   return true;
}

#undef CHECK

} // namespace scatter_tests

//********************************************************************************************************************

void filter_scatter_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterScatterTests");
   log.branch("Running ScatterFX unit tests...");

   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "determinism", scatter_tests::test_determinism },
      { "density", scatter_tests::test_density },
      { "weights", scatter_tests::test_weights },
      { "dimensions", scatter_tests::test_dimensions },
      { "order", scatter_tests::test_order },
      { "cells", scatter_tests::test_cells },
      { "coverage", scatter_tests::test_coverage },
      { "scanline spans", scatter_tests::test_scanline_spans },
      { "premultiplied sampling", scatter_tests::test_premultiplied_sampling },
      { "alpha sampling", scatter_tests::test_alpha_sampling },
      { "periods", scatter_tests::test_periods },
      { "obb", scatter_tests::test_obb },
      { "parameter sampling order", scatter_tests::test_parameter_sampling_order },
      { "candidate batches", scatter_tests::test_candidate_batches },
      { "footprints", scatter_tests::test_footprints },
      { "priority", scatter_tests::test_priority },
      { "thinning", scatter_tests::test_thinning },
      { "thinning bounds", scatter_tests::test_thinning_bounds },
      { "thinning periods", scatter_tests::test_thinning_periods },
      { "thinning density", scatter_tests::test_thinning_density },
      { "blend", scatter_tests::test_blend },
      { "mips", scatter_tests::test_mips },
      { "colour", scatter_tests::test_colour },
      { "colour lookup tables", scatter_tests::test_colour_tables },
      { "flip", scatter_tests::test_flip }
   };

   for (const auto &[name, test] : tests) {
      Total++;
      if (test(log)) Passed++;
      else log.error("Test '%s' failed.", name);
   }

   log.msg("Passed %d of %d ScatterFX tests.", Passed, Total);
}
