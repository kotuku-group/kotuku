#include "../cell_structure.h"
#include "../cellular_noise.h"
#include "unit_filter_check.h"

#include <unordered_map>

namespace {

namespace cs = cell_structure;
constexpr std::array tilings{ cs::tiling::REGULAR, cs::tiling::BRICK, cs::tiling::STAGGERED, cs::tiling::IRREGULAR,
   cs::tiling::IRREGULAR_X, cs::tiling::CROSS_2, cs::tiling::CROSS_3, cs::tiling::BISQUARE };

bool test_partition(kt::Log &Log)
{
   for (auto tiling : tilings) {
      const double size = cs::macro_size(tiling);
      for (double subdivision : { 0.0, 0.25, 0.5, 0.75, 1.0 }) {
         cs::parameters p{ .Tiling = tiling, .Subdivision = subdivision, .Jitter = 1 };
         // Clip every contributing tile to a negative macro-cell. Shared irregular edges and tiles crossing
         // either macro-cell seam must account for exactly one copy of every interior point.
         for (int j = -3; j <= 0; ++j) {
            std::vector<cs::rectangle> pieces;
            double area = 0;
            for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
               cs::generate(p, dx - 1, j + dy, [&](const cs::feature &F) {
                  cs::rectangle r{ { std::max(-size, F.Tile.Min.X), std::max(j * size, F.Tile.Min.Y) },
                     { std::min(0.0, F.Tile.Max.X), std::min((j + 1) * size, F.Tile.Max.Y) } };
                  if (r.Max.X <= r.Min.X or r.Max.Y <= r.Min.Y) return;
                  pieces.push_back(r);
                  area += (r.Max.X - r.Min.X) * (r.Max.Y - r.Min.Y);
               });
            }
            CHECK(std::abs(area - size * size) < 1e-9, "Partition area for tiling %d", int(tiling));
            for (size_t i = 0; i < pieces.size(); ++i) for (size_t k = 0; k < i; ++k) {
               const auto a = pieces[i], b = pieces[k];
               CHECK(std::min(a.Max.X, b.Max.X) <= std::max(a.Min.X, b.Min.X) + 1e-14 or
                  std::min(a.Max.Y, b.Max.Y) <= std::max(a.Min.Y, b.Min.Y) + 1e-14, "Disjoint interiors");
            }
         }
      }
   }
   return true;
}

bool test_boundaries(kt::Log &Log)
{
   for (auto tiling : tilings) for (double blend : { 0.0, 0.15, 0.5, 0.85, 1.0 }) {
      cs::parameters p{ .Tiling = tiling, .Subdivision = 0.5, .Jitter = 1, .TileBlend = blend };
      cs::lattice grid;
      CHECK(grid.build(p, { 0, 0 }, { 2, 2 }), "Boundary lattice");
      for (const auto &f : grid.Features) {
         if (f.Seed.X < 0 or f.Seed.Y < 0 or f.Seed.X > 2 or f.Seed.Y > 2) continue;
         CHECK(cs::tile_distance(f, f.Seed) < 0.032, "Smooth maximum at seed");
         for (int k = 0; k < 12; ++k) {
            const double angle = 8 * cs::SECTOR * cellular_hash(f.Key, k);
            const cs::point u{ std::cos(angle), std::sin(angle) };
            const double t = grid.radius(f, u);
            const auto q = f.Seed + u * t;
            CHECK(t > 0, "Positive boundary radius");
            if (blend >= 1) {
               const auto lo = q - f.Tile.Min, hi = f.Tile.Max - q;
               CHECK(std::abs(std::min({ lo.X, lo.Y, hi.X, hi.Y })) < 1e-12, "Ray hits rectangle");
               CHECK(std::abs(cs::tile_distance(f, q) - 1) < 0.032, "Smoothed distance on rectangle");
            }
            else {
               double best = 1e9;
               for (const auto &other : grid.Features) {
                  if (&other != &f) best = std::min(best, cs::metric(other, q, blend));
               }
               CHECK(std::abs(cs::metric(f, q, blend) - best) < (blend > 0 ? 1e-4 : 1e-12), "Boundary residual");
            }
            double previous = 1;
            for (int step = 0; step <= 8; ++step) {
               const auto v = f.Seed + u * (step * t / 8);
               const double w = cs::cellular_window(grid.radial(f, v, nullptr, p.Smoothness));
               CHECK(w >= 0 and w <= previous + 1e-12, "Monotone cellular window");
               if (step IS 0) CHECK(std::abs(w - 1) < 1e-12, "Window peak");
               if (step IS 8) CHECK(w < 1e-12, "Window boundary");
               previous = w;
            }
         }
      }
   }
   return true;
}

bool test_cellular_radius(kt::Log &Log)
{
   cellular_params reference{ .Mode = cellular_mode::CELL_RADIUS, .Seed = -13, .Jitter = 0.9 };
   cellular_sampler sampler(reference);
   cs::parameters p{ .Seed = cellular_octave_seed(-13, 0), .Jitter = 1, .FeatureFalloff = 0 };
   cs::lattice grid;
   CHECK(grid.build(p, { -4, -4 }, { 4, 4 }), "Euclidean lattice");
   for (int i = 0; i < 200; ++i) {
      const cs::point q{ 8 * cellular_hash(14, i) - 4, 8 * cellular_hash(51, i) - 4 };
      const double expected = cs::cellular_window(1 - sampler.sample(q.X, q.Y));
      CHECK(std::abs(expected - grid.sample(q)) < 1e-12, "CellularFX CELL_RADIUS equivalence");
   }
   return true;
}

bool test_hybrid_first_boundary(kt::Log &Log)
{
   const cs::parameters p{ .Tiling = cs::tiling::IRREGULAR, .Subdivision = 1, .Jitter = 1, .TileBlend = 0.5 };
   cs::lattice grid;
   CHECK(grid.build(p, { 0, 0 }, { 10, 10 }, { 0, 0 }, grid.Storage), "Hybrid lattice");
   const auto owner = std::ranges::find_if(grid.Features, [](const cs::feature &F) {
      return std::abs(F.Seed.X - 5.63542) < 1e-5 and std::abs(F.Seed.Y - 0.0161909) < 1e-5;
   });
   CHECK(owner != grid.Features.end(), "Feature with a re-entrant boundary");
   const double angle = 27 * std::numbers::pi / 32;
   const cs::point u{ std::cos(angle), std::sin(angle) };
   const double first = grid.radius(*owner, u);
   CHECK(first > 0.424 and first < 0.425, "First crossing of a re-entrant cell was %g", first);
   const double next = grid.radius(*owner, u, 0.428);
   CHECK(next > 0.430 and next < 0.431, "Crossing after the cell re-enters was %g", next);
   return true;
}

bool test_coordinate_precision(kt::Log &Log)
{
   const cs::parameters p{ .Tiling = cs::tiling::IRREGULAR, .Subdivision = 1, .Jitter = 1 };
   constexpr double far = 0x1p49;
   constexpr double edge = cs::MAX_COORDINATE - 1;
   cs::lattice grid;
   CHECK(not grid.build(p, { far, far }, { far + 2, far + 2 }, { 0, 0 }, grid.Storage),
      "Reject coarse absolute coordinates");
   CHECK(not grid.build(p, { edge - 2, edge - 2 }, { edge, edge }, { -edge, -edge }, grid.Storage),
      "Reject coarse rebased coordinates");
   CHECK(not grid.build(p, { edge - 2, edge - 2 }, { edge, edge }, { 0, 0 }, grid.Storage),
      "Reject padding outside the precision limit");
   CHECK(grid.build(p, { edge - 2, edge - 2 }, { edge, edge }, { edge, edge }, grid.Storage),
      "Accept a narrow region near a distant anchor");
   return true;
}

bool test_merging_and_kernel(kt::Log &Log)
{
   cs::parameters p{ .Tiling = cs::tiling::CROSS_3, .Subdivision = 0.5, .CellularBlend = 0, .MergeRadius = 4,
      .FeatureFalloff = 0.8, .FeatureAnisotropy = 2, .FeatureAngle = 1e308, .FeatureAngleJitter = 40,
      .FeatureJitter = 1 };
   cs::lattice grid;
   CHECK(grid.build(p, { 0, 0 }, { 1, 1 }), "Compact support lattice");
   for (int i = 0; i < 24; ++i) {
      const cs::point q{ cellular_hash(3, i), cellular_hash(9, i) };
      double sum = 0;
      for (const auto &f : grid.Features) {
         const double r = (q - f.Seed).length();
         if (r >= p.MergeRadius) continue;
         const auto d = q - f.Centre;
         const double x = d.X / f.Half.X, y = d.Y / f.Half.Y;
         const double angle = std::atan2(y, x) - std::atan2(f.Rotation.Y, f.Rotation.X);
         const double k = std::hypot(x, y) * std::hypot(std::cos(angle), std::sin(angle) / 4);
         const double w = std::expm1(2 * (p.MergeRadius - r)) / std::expm1(2 * p.MergeRadius);
         sum += w * std::exp(-p.FeatureFalloff * k / p.MergeRadius);
      }
      CHECK(std::abs(sum - grid.sample(q)) < 1e-12, "Full compact support and oriented kernel");
   }
   return true;
}

bool test_sectors_and_periods(kt::Log &Log)
{
   for (auto tiling : tilings) {
      cs::parameters p{ .Tiling = tiling, .PeriodX = 2, .PeriodY = 6, .Subdivision = 0.5,
         .TileBlend = 0.5, .Smoothness = 0.8, .CellularBlend = 0.6, .FeatureAnisotropy = 2,
         .FeatureAngle = 17, .FeatureAngleJitter = 45, .FeatureJitter = 0.75, .WarpAmplitude = 0.3 };
      cs::lattice grid;
      const double scale = cs::macro_size(tiling);
      CHECK(grid.build(p, { -2, -2 }, { 2 + 2 * scale, 2 + 6 * scale }), "Periodic lattice");
      for (int i = 0; i < 40; ++i) {
         const cs::point q{ 4 * cellular_hash(5, i) - 2, 4 * cellular_hash(12, i) - 2 };
         const double value = grid.sample(q);
         for (cs::point shift : { cs::point{ 2 * scale, 0 }, { 0, 6 * scale }, { 2 * scale, 6 * scale } }) {
            CHECK(std::abs(grid.sample(q + shift) - value) < 1e-12, "Independent periodic axes");
         }
      }
      for (size_t i = 0; i < grid.Features.size(); ++i) {
         const auto &f = grid.Features[i];
         if (f.Seed.X < 2 or f.Seed.X > 4 or f.Seed.Y < 2 or f.Seed.Y > 4) continue;
         const auto &ring = grid.Rings[f.RingIndex];
         cs::ring direct;
         for (int k = 0; k < 8; ++k) {
            const double a = (k + 0.5) * cs::SECTOR;
            const cs::point u{ std::cos(a), std::sin(a) };
            direct[k] = u * grid.radius(f, u);
         }
         for (int k = 0; k < 8; ++k) {
            const auto q = f.Seed + direct[k] * 0.3;
            const double cached = grid.radial(f, q, &ring, p.Smoothness);
            CHECK(std::abs(cached - grid.radial(f, q, &direct, p.Smoothness)) < 1e-12, "Cached radial distance");
            for (auto seam : { ring[k], ring[k] + ring[(k+1)&7] }) {
               double a = std::atan2(seam.Y, seam.X);
               auto r = [&](double A) { return cs::rounded_radius(ring, { std::cos(A), std::sin(A) }); };
               CHECK(std::abs(r(a - 1e-10) - r(a + 1e-10)) < 1e-8, "Continuous sector boundary");
            }
         }
      }
   }
   return true;
}

// Lattices that share an anchor must agree exactly, whatever bounds they were built for.

bool test_anchored_bounds(kt::Log &Log)
{
   for (auto tiling : tilings) for (double blend : { 0.0, 0.5, 1.0 }) {
      cs::parameters p{ .Tiling = tiling, .Seed = 77, .Subdivision = 0.5, .Jitter = 0.8, .TileBlend = blend,
         .Smoothness = 0.5, .CellularBlend = 0.5, .WarpAmplitude = 0.2 };
      const cs::point anchor{ -3.25, 1e6 + 0.5 };
      cs::lattice full, part;
      cs::vector_storage full_store, part_store;
      CHECK(full.build(p, anchor, anchor + cs::point{ 4, 3 }, anchor, full_store), "Full lattice");
      CHECK(part.build(p, anchor + cs::point{ 2.5, 1.5 }, anchor + cs::point{ 3.5, 2.5 }, anchor, part_store),
         "Partial lattice");
      full.make_rings(0, full.Rings.size());
      part.make_rings(0, part.Rings.size());
      for (int i = 0; i < 20; ++i) {
         const cs::point q = anchor + cs::point{ 2.5 + cellular_hash(8, i), 1.5 + cellular_hash(4, i) };
         CHECK(full.sample(q) IS part.sample(q), "Identical samples for tiling %d", int(tiling));
      }
   }
   return true;
}

// orient() keeps the seeded angle jitter, and gives every copy of a periodic feature the position of its original.

bool test_orientation(kt::Log &Log)
{
   for (auto tiling : tilings) {
      cs::parameters p{ .Tiling = tiling, .Seed = 21, .PeriodX = 3, .PeriodY = 6, .Subdivision = 0.5,
         .CellularBlend = 0.5, .MergeRadius = 1.5, .FeatureAnisotropy = 2, .FeatureAngle = 30,
         .FeatureAngleJitter = 40, .FeatureJitter = 0.5 };
      const double scale = cs::macro_size(tiling);
      cs::lattice grid;
      CHECK(grid.build(p, { -2, -2 }, { 2 + 3 * scale, 2 + 6 * scale }), "Orientation lattice");

      // A constant base direction reproduces the orientations of generate().

      std::vector<cs::point> generated;
      for (const auto &f : grid.Features) generated.push_back(f.Rotation);
      const double base = p.FeatureAngle * std::numbers::pi / 180;
      grid.orient(0, grid.Height, [&](const cs::feature &, cs::point) {
         return cs::point{ std::cos(base), std::sin(base) };
      });
      for (size_t i = 0; i < generated.size(); ++i) {
         const auto r = grid.Features[i].Rotation;
         CHECK(std::abs(r.X - generated[i].X) < 1e-14 and std::abs(r.Y - generated[i].Y) < 1e-14,
            "Constant orientation for tiling %d", int(tiling));
      }

      // A direction that varies with position is read at the original copy of each feature, whose centre lies in
      // the first period.  Copies therefore share their orientation and the pattern remains periodic.

      int copies = 0;
      bool in_period = true;
      const cs::point origin{ double(grid.OriginX) * scale, double(grid.OriginY) * scale };
      grid.orient(0, grid.Height, [&](const cs::feature &F, cs::point Centre) {
         // Centre is local to the anchor, so the lattice origin is added back before the period is checked.
         const auto global = Centre + origin;
         in_period = in_period and (global.X > -1) and (global.X < 3 * scale + 1) and (global.Y > -1) and
            (global.Y < 6 * scale + 1);
         const auto offset = F.Centre - Centre;
         if ((std::abs(offset.X) > 1e-9) or (std::abs(offset.Y) > 1e-9)) ++copies;
         return cs::point{ Centre.Y + 0.25, 1 - Centre.X };
      });
      CHECK(in_period, "Centres in the first period for tiling %d", int(tiling));
      CHECK(copies > 0, "Lattice holds periodic copies");

      std::unordered_map<uint64_t, cs::point> originals;
      for (const auto &f : grid.Features) {
         const auto [entry, added] = originals.try_emplace(f.Key, f.Rotation);
         CHECK(added or ((entry->second.X IS f.Rotation.X) and (entry->second.Y IS f.Rotation.Y)),
            "Copies share an orientation for tiling %d", int(tiling));
      }
      for (int i = 0; i < 40; ++i) {
         const cs::point q{ 4 * cellular_hash(6, i) - 2, 4 * cellular_hash(13, i) - 2 };
         const double value = grid.sample(q);
         for (cs::point shift : { cs::point{ 3 * scale, 0 }, { 0, 6 * scale } }) {
            CHECK(std::abs(grid.sample(q + shift) - value) < 1e-12, "Periodic steered kernels");
         }
      }
   }
   return true;
}

// CELL_ID and CELL_DISTANCE report the owning cell that the intensity is derived from.

bool test_outputs(kt::Log &Log)
{
   for (auto tiling : tilings) for (double smoothness : { 0.0, 0.6 }) {
      cs::parameters p{ .Tiling = tiling, .Seed = 5, .Subdivision = 0.5, .TileBlend = 0.3, .Smoothness = smoothness,
         .FeatureFalloff = 0 };
      cs::lattice intensity, distance, ids;
      CHECK(intensity.build(p, { 0, 0 }, { 2, 2 }), "Intensity lattice");
      p.Output = cs::output::CELL_DISTANCE;
      CHECK(distance.build(p, { 0, 0 }, { 2, 2 }), "Distance lattice");
      CHECK((smoothness > 0) IS (not distance.Rings.empty()), "Distance rings follow smoothing");
      p.Output = cs::output::CELL_ID;
      CHECK(ids.build(p, { 0, 0 }, { 2, 2 }), "Identity lattice");
      CHECK(ids.Rings.empty(), "Cell identities need no rings");
      for (const auto &f : ids.Features) {
         if (f.Seed.X < 0.5 or f.Seed.Y < 0.5 or f.Seed.X > 1.5 or f.Seed.Y > 1.5) continue;
         const double id = ids.sample(f.Seed);
         CHECK(id IS cellular_hash(f.Key, 5) and id >= 0 and id < 1, "Seeded cell identity");
         CHECK(distance.sample(f.Seed) IS 1, "Unit distance at the seed");
         for (int k = 0; k < 4; ++k) {
            const double angle = 8 * cs::SECTOR * cellular_hash(f.Key, 10 + k);
            const cs::point u{ std::cos(angle), std::sin(angle) };
            const auto q = f.Seed + u * (0.3 * ids.radius(f, u));
            const double d = distance.sample(q);
            CHECK(d > 0 and d < 1, "Interior distance");
            CHECK(std::abs(intensity.sample(q) - cs::cellular_window(d)) < 1e-15, "Window of the distance");
            CHECK(ids.sample(q) IS id, "Constant identity within the cell");
         }
      }
   }
   return true;
}

} // namespace

void filter_cellstructure_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterCellStructureTests");
   for (auto test : { test_partition, test_boundaries, test_hybrid_first_boundary, test_cellular_radius,
         test_merging_and_kernel, test_sectors_and_periods, test_anchored_bounds, test_coordinate_precision,
         test_outputs, test_orientation }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

#undef CHECK
