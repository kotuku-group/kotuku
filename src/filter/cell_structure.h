// Tile-aware cellular point process texture in lattice coordinates. Build once per region and sample from any thread.
#pragma once

#include "cell_hash.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace cell_structure {

enum class tiling { REGULAR, BRICK, STAGGERED, IRREGULAR, IRREGULAR_X, CROSS_2, CROSS_3, BISQUARE };

// INTENSITY is the C-PPTBF value, CELL_DISTANCE the normalised radial distance d_nrc of the owning cell, and CELL_ID
// a seeded value in [0, 1) that is constant across each cell.

enum class output { INTENSITY, CELL_DISTANCE, CELL_ID };

constexpr size_t MAX_MACRO_CELLS = size_t(1) << 18;
constexpr size_t MAX_FEATURES = size_t(1) << 20;
// Irregular tiles can be 0.2 units wide, subdivision can leave 0.32 of that width, and jitter can leave
// only 5% of the child width between a seed and its edge. Leave several representable steps in that gap.
constexpr double MAX_COORDINATE = 0x1p42;
constexpr double MAX_TILE_DIAGONAL = 1.8 * std::numbers::sqrt2; // Bounds every tile, see lattice

struct parameters {
   tiling Tiling = tiling::REGULAR;
   uint64_t Seed = 0;
   int PeriodX = 0, PeriodY = 0, WarpOctaves = 4;
   double Subdivision = 0, Jitter = 0.5, TileBlend = 0, Smoothness = 0, CellularBlend = 1;
   double MergeRadius = 1, FeatureFalloff = 1, FeatureAnisotropy = 0;
   double FeatureAngle = 0, FeatureAngleJitter = 0, FeatureJitter = 0, WarpAmplitude = 0;
   output Output = output::INTENSITY;
};

struct sample_controls {
   double CellularBlend, Smoothness, FeatureFalloff, Stretch;
};

struct point {
   double X, Y;
   point operator+(point P) const { return { X + P.X, Y + P.Y }; }
   point operator-(point P) const { return { X - P.X, Y - P.Y }; }
   point operator*(double K) const { return { X * K, Y * K }; }
   double dot(point P) const { return X * P.X + Y * P.Y; }
   double cross(point P) const { return X * P.Y - Y * P.X; }
   double length() const { return std::sqrt(dot(*this)); }
};

struct rectangle { point Min, Max; };

constexpr size_t NO_RING = ~size_t(0);

struct feature {
   rectangle Tile;
   point Seed, Centre, Half, Rotation;
   point InvLow, InvHigh;
   uint64_t Key;
   size_t RingIndex = NO_RING;   // Set only for potential owners when smoothing is active
};

inline double macro_size(tiling Tiling)
{
   switch (Tiling) {
      case tiling::CROSS_2: return std::sqrt(8.0);
      case tiling::CROSS_3: return std::sqrt(12.0);
      case tiling::BISQUARE: return std::sqrt(10.0);
      default: return 1;
   }
}

// Store each whole tile in the macro-cell containing its nominal lower corner. Bars and squares can cross seams.
template<class Emit> void generate(const parameters &P, int64_t I, int64_t J, Emit Output,
   int64_t OriginX = 0, int64_t OriginY = 0)
{
   const auto key_at = [&](int64_t X, int64_t Y) {
      return cellular_cell_key(P.Seed, cellular_wrap(X, P.PeriodX), cellular_wrap(Y, P.PeriodY));
   };
   const auto key = key_at(I, J);
   const double base_angle = std::remainder(P.FeatureAngle, 360.0);
   int ordinal = 0;
   auto tile = [&](point Min, point Max) {
      const auto parent = cellular_mix(key + CELLULAR_GOLDEN * ++ordinal);
      int child = 0;
      const bool split = cellular_hash(parent, 0) < P.Subdivision;
      auto emit = [&](point A, point B) {
         const auto id = (split or ordinal > 1) ? cellular_mix(parent + CELLULAR_GOLDEN * ++child) : key;
         auto random = [&](int N) { return 2 * cellular_hash(id, N) - 1; };
         const point half = (B - A) * 0.5, mid = A + half;
         const point seed = mid + point{ half.X * random(0), half.Y * random(1) } * (0.9 * P.Jitter);
         const point offset{ half.X * random(2), half.Y * random(3) };
         const point centre = seed + (mid + offset * 0.99 - seed) * P.FeatureJitter;
         const double angle = (base_angle + random(4) * P.FeatureAngleJitter) * std::numbers::pi / 180;
         const point lo = seed - A, hi = B - seed;
         Output(feature{ { A, B }, seed, centre, half, { std::cos(angle), std::sin(angle) },
            { 1 / lo.X, 1 / lo.Y }, { 1 / hi.X, 1 / hi.Y }, id });
      };
      if (not split) return emit(Min, Max);
      const point size = Max - Min;
      const bool square = std::abs(size.X - size.Y) < 0.1 * std::max(size.X, size.Y);
      const double spread = square ? 0.18 : 0.1;
      const double x = Min.X + size.X * (0.5 + spread * (2 * cellular_hash(parent, 1) - 1));
      const double y = Min.Y + size.Y * (0.5 + spread * (2 * cellular_hash(parent, 2) - 1));
      if (square) {
         emit(Min, { x, y });
         emit({ x, Min.Y }, { Max.X, y });
         emit({ Min.X, y }, { x, Max.Y });
         emit({ x, y }, Max);
      }
      else if (size.X > size.Y) {
         emit(Min, { x, Max.Y });
         emit({ x, Min.Y }, Max);
      }
      else {
         emit(Min, { Max.X, y });
         emit({ Min.X, y }, Max);
      }
   };

   const double scale = macro_size(P.Tiling);
   if (scale > 1) {
      const bool squares = P.Tiling != tiling::CROSS_2 and P.Tiling != tiling::CROSS_3;
      const int n = P.Tiling != tiling::CROSS_3 ? 2 : 3;
      const int grid = squares ? 5 : 2 * n;
      const double unit = scale / grid;
      for (int y = 0; y < grid; ++y) {
         for (int x = 0; x < grid; ++x) {
            // Large squares cover residues 0..3 of x+2y, the small square covers residue 4.
            // Horizontal and vertical bars cover successive halves of the x+y residue cycle.
            const int phase = (x + (squares ? 2 : 1) * y) % grid;
            if (phase and phase != (squares ? 4 : n)) continue;
            const int w = phase ? 1 : n, h = squares ? w : (phase ? n : 1);
            const auto gx = (I - OriginX) * grid + x, gy = (J - OriginY) * grid + y;
            tile({ gx * unit, gy * unit }, { (gx + w) * unit, (gy + h) * unit });
         }
      }
      return;
   }

   double x = double(I - OriginX), y = double(J - OriginY), right = x + 1, top = y + 1;
   switch (P.Tiling) {
      case tiling::BRICK:
      case tiling::STAGGERED: {
         const int cycle = P.Tiling != tiling::BRICK ? 3 : 2;
         const double shift = double(cellular_wrap(J, cycle)) / cycle;
         x += shift;
         right += shift;
         break;
      }
      case tiling::IRREGULAR:
         y += 0.8 * cellular_hash(key_at(0, J), 7) - 0.4;
         top += 0.8 * cellular_hash(key_at(0, J + 1), 7) - 0.4;
         [[fallthrough]];
      case tiling::IRREGULAR_X:
         x += 0.8 * cellular_hash(key, 8) - 0.4;
         right += 0.8 * cellular_hash(key_at(I + 1, J), 8) - 0.4;
         break;
      default: break;
   }
   tile({ x, y }, { right, top });
}

// The nested smooth maximum rounds the tile gauge by at most sqrt(epsilon).
inline double smooth_max(double A, double B)
{
   return 0.5 * (A + B + std::sqrt((A - B) * (A - B) + 0.001));
}

inline double tile_gauge(const feature &F, point D)
{
   return smooth_max(smooth_max(-D.X * F.InvLow.X, D.X * F.InvHigh.X),
      smooth_max(-D.Y * F.InvLow.Y, D.Y * F.InvHigh.Y));
}

inline double tile_distance(const feature &F, point Q)
{
   return tile_gauge(F, Q - F.Seed);
}

inline double metric(const feature &F, point Q, double Blend)
{
   const double r = (Q - F.Seed).length();
   if (Blend <= 0) return r;
   return std::lerp(r, tile_distance(F, Q), Blend);
}

// Value and directional derivative of the hybrid metric. At the Euclidean cusp use the zero subgradient.
inline std::pair<double, double> metric_tangent(const feature &F, point D, point U, double Blend)
{
   auto combine = [](point A, point B) {
      const double delta = A.X - B.X;
      const double length = std::sqrt(delta * delta + 0.001);
      return point{ 0.5 * (A.X + B.X + length), std::lerp(B.Y, A.Y, 0.5 * (1 + delta / length)) };
   };
   const double r = D.length();
   const auto x = combine({ -D.X * F.InvLow.X, -U.X * F.InvLow.X }, { D.X * F.InvHigh.X, U.X * F.InvHigh.X });
   const auto y = combine({ -D.Y * F.InvLow.Y, -U.Y * F.InvLow.Y }, { D.Y * F.InvHigh.Y, U.Y * F.InvHigh.Y });
   const auto tile = combine(x, y);
   return { std::lerp(r, tile.X, Blend), std::lerp(r > 0 ? D.dot(U) / r : 0.0, tile.Y, Blend) };
}

inline double slab(const feature &F, point U)
{
   auto axis = [](double Seed, double Min, double Max, double D) {
      if (D > 0) return (Max - Seed) / D;
      if (D < 0) return (Min - Seed) / D;
      return std::numeric_limits<double>::infinity();
   };
   return std::min(axis(F.Seed.X, F.Tile.Min.X, F.Tile.Max.X, U.X), axis(F.Seed.Y, F.Tile.Min.Y, F.Tile.Max.Y, U.Y));
}

using ring = std::array<point, 8>;
constexpr double SECTOR = std::numbers::pi / 4;

// Ring vertices are relative to the seed. The ray selects the arc between adjacent chord midpoints;
// its intersection with the chord supplies the quadratic Bezier parameter.
inline double rounded_radius(const ring &R, point U)
{
   const int k = int(std::floor(std::atan2(U.Y, U.X) / SECTOR + 7.5)) & 7;
   const point mid = (R[k] + R[(k+1)&7]) * 0.5;
   const int i = U.cross(mid) < 0 ? (k+1)&7 : k;
   const point b = R[i], a = (R[(i+7)&7] + b) * 0.5, c = (R[(i+1)&7] + b) * 0.5;
   const double t = std::clamp(a.cross(U) / U.cross(c - a), 0.0, 1.0);
   return (a * ((1-t)*(1-t)) + b * (2*t*(1-t)) + c * (t*t)).length();
}

inline double cellular_window(double D)
{
   return std::expm1(D) / std::expm1(1.0);
}

inline double noise(uint64_t Key, point Q, int64_t Px, int64_t Py)
{
   const int64_t i = int64_t(std::floor(Q.X)), j = int64_t(std::floor(Q.Y));
   const double x = Q.X - i, y = Q.Y - j;
   auto gradient = [&](int Dx, int Dy) {
      constexpr double s = std::numbers::sqrt2 / 2;
      constexpr std::array<point, 8> dirs{{ {1,0}, {s,s}, {0,1}, {-s,s}, {-1,0}, {-s,-s}, {0,-1}, {s,-s} }};
      const auto id = cellular_cell_key(Key, cellular_wrap(i + Dx, Px), cellular_wrap(j + Dy, Py));
      return dirs[id & 7].dot({ x - Dx, y - Dy });
   };
   auto fade = [](double T) { return T*T*T*(T*(T*6-15)+10); };
   return std::lerp(std::lerp(gradient(0, 0), gradient(1, 0), fade(x)),
      std::lerp(gradient(0, 1), gradient(1, 1), fade(x)), fade(y));
}

inline point deform(const parameters &P, point Q, point Local)
{
   if (P.WarpAmplitude <= 0) return Local;
   const double scale = macro_size(P.Tiling);
   point f{ P.PeriodX ? 1 / scale : 0.5, P.PeriodY ? 1 / scale : 0.5 };
   point result = Local;
   for (int j = 0; j < P.WarpOctaves; ++j) {
      const int octave = 1 << j;
      const point q{ Q.X * f.X * octave, Q.Y * f.Y * octave };
      const int px = P.PeriodX * octave, py = P.PeriodY * octave;
      result = result + point{ noise(P.Seed, q + point{ 17.31, 0 }, px, py),
         noise(P.Seed, q + point{ 0, 31.73 }, px, py) } * (P.WarpAmplitude / octave);
   }
   return result;
}

// Periods must be whole running-bond and staggered row cycles.

inline bool compatible_period(const parameters &P)
{
   switch (P.Tiling) {
      case tiling::BRICK: return not (P.PeriodY % 2);
      case tiling::STAGGERED: return not (P.PeriodY % 3);
      default: return true;
   }
}

// Owns the lattice arrays for standalone builds.  An allocator is called as Allocate(Count, Data) with Count > 0 and
// returns false on failure.

struct vector_storage {
   std::vector<size_t> Starts;
   std::vector<feature> Features;
   std::vector<ring> Rings;
   std::vector<uint32_t> Owners;

   template<class T> auto & select() {
      if constexpr (std::is_same_v<T, size_t>) return Starts;
      else if constexpr (std::is_same_v<T, feature>) return Features;
      else if constexpr (std::is_same_v<T, ring>) return Rings;
      else return Owners;
   }

   template<class T> bool operator()(size_t Count, T *&Data) {
      auto &store = select<T>();
      store.resize(Count);
      Data = store.data();
      return true;
   }
};

// The maximum tile diagonal is bounded by that of a 1.8 by 1.8 irregular rectangle. The containing tile
// bounds the winning metric:
// r <= diagonal, d_Til <= 1 + sqrt(epsilon). Conversely every seed has d_Til >= r / diagonal.
// Thus no seed farther than 2.7 can win, including on a hybrid boundary.
struct lattice {
   static constexpr double REACH = 2.7;
   parameters Params;
   double Scale = 1, MergeEdge = 0;
   sample_controls Controls = {};
   int64_t Left = 0, Bottom = 0;
   int64_t OriginX = 0, OriginY = 0;

   int Width = 0, Height = 0;
   std::span<size_t> Starts;      // One offset per macro-cell, followed by the total feature count
   std::span<feature> Features;
   std::span<ring> Rings;
   std::span<uint32_t> RingOwners; // Index of the feature that owns each ring
   vector_storage Storage;         // Backs the standalone build() only

   lattice() = default;
   lattice(const lattice &) = delete;
   lattice & operator=(const lattice &) = delete;

   point local(point Q) const {
      return { std::fma(-double(OriginX), Scale, Q.X), std::fma(-double(OriginY), Scale, Q.Y) };
   }

   // Parameters must be within the field ranges. Sample only inside the supplied inclusive lattice bounds.
   // Anchor fixes the local origin, so lattices that share an anchor give identical samples for any bounds.
   // Rings are allocated but not computed; call make_rings() for every ring index before sampling. Fails if
   // a coordinate is not finite or reaches MAX_COORDINATE, the period does not suit the tiling, a budget
   // is exceeded or Allocate fails.
   template<class Alloc> bool build(const parameters &P, point Min, point Max, point Anchor, Alloc &Allocate,
      bool MappedBlend = false, bool MappedSmoothness = false)
   {
      Params = P;
      Scale = macro_size(P.Tiling);
      Controls = { P.CellularBlend, P.Smoothness, P.FeatureFalloff, std::exp2(-P.FeatureAnisotropy) };
      MergeEdge = std::exp(-2 * P.MergeRadius);
      Starts = {};
      Features = {};
      Rings = {};
      RingOwners = {};
      if (not compatible_period(P)) return false;

      auto in_range = [](point P) {
         return (std::abs(P.X) < MAX_COORDINATE) and (std::abs(P.Y) < MAX_COORDINATE);
      };
      if ((Min.X > Max.X) or (Min.Y > Max.Y) or (not in_range(Min)) or (not in_range(Max)) or
          (not in_range(Anchor))) return false;

      OriginX = index(Anchor.X);
      OriginY = index(Anchor.Y);
      Min = local(Min);
      Max = local(Max);

      // Include candidate owners, their boundary probes, and the competitors at those probes.
      const double pad = 2 * P.WarpAmplitude + std::max(3 * REACH, P.MergeRadius) + 2 * Scale;
      if (std::max({ std::abs(Min.X), std::abs(Min.Y), std::abs(Max.X), std::abs(Max.Y) }) + pad >= MAX_COORDINATE) {
         return false;
      }
      Left = index(Min.X - pad);
      Bottom = index(Min.Y - pad);
      const auto w = index(Max.X + pad) - Left + 1, h = index(Max.Y + pad) - Bottom + 1;
      if (w > int64_t(MAX_MACRO_CELLS) / h) return false;
      Width = int(w);
      Height = int(h);

      // Count the features of each macro-cell, then generate them into place.
      const size_t cells = size_t(w) * size_t(h);
      size_t *starts;
      if (not Allocate(cells + 1, starts)) return false;
      Starts = { starts, cells + 1 };
      size_t total = 0;
      for (int y = 0; y < Height; ++y) {
         for (int x = 0; x < Width; ++x) {
            Starts[size_t(y) * Width + x] = total;
            generate(P, OriginX + Left + x, OriginY + Bottom + y, [&](const feature &) { ++total; },
               OriginX, OriginY);
            if (total > MAX_FEATURES) return false;
         }
      }
      Starts[cells] = total;

      feature *features;
      if (not Allocate(total, features)) return false;
      Features = { features, total };
      size_t next = 0;
      for (int y = 0; y < Height; ++y) {
         for (int x = 0; x < Width; ++x) {
            generate(P, OriginX + Left + x, OriginY + Bottom + y, [&](const feature &F) { Features[next++] = F; },
               OriginX, OriginY);
         }
      }

      const bool owners = (P.Output != output::INTENSITY) or (P.CellularBlend > 0) or MappedBlend;
      if ((P.Smoothness > 0 or MappedSmoothness) and owners and (P.Output != output::CELL_ID)) {
         const double reach = REACH + 2 * P.WarpAmplitude;
         size_t count = 0;
         for (auto &feature : Features) {
            const auto s = feature.Seed;
            if (s.X >= Min.X - reach and s.X <= Max.X + reach and s.Y >= Min.Y - reach and s.Y <= Max.Y + reach) {
               feature.RingIndex = count++;
            }
         }
         if (count) {
            ring *rings;
            uint32_t *owners;
            if (not Allocate(count, rings) or not Allocate(count, owners)) return false;
            Rings = { rings, count };
            RingOwners = { owners, count };
            for (size_t i = 0; i < Features.size(); ++i) {
               if (Features[i].RingIndex != NO_RING) RingOwners[Features[i].RingIndex] = uint32_t(i);
            }
         }
      }
      return true;
   }

   // Builds with owned storage, anchored at Min, and computes every ring.
   bool build(const parameters &P, point Min, point Max)
   {
      if (not build(P, Min, Max, Min, Storage)) return false;
      make_rings(0, Rings.size());
      return true;
   }

   // Computes the rings from Start up to End. Disjoint ranges may be computed in parallel.
   void make_rings(size_t Start, size_t End)
   {
      for (size_t i = Start; i < End; ++i) Rings[i] = make_ring(Features[RingOwners[i]]);
   }

   // Replaces the base orientation of the kernels in macro-cell rows Start up to End.  Direction(F, Centre) returns
   // the unjittered direction of feature F in kernel coordinates, which are lattice offsets divided by F.Half.
   // Centre is the kernel centre of F's copy in the original period, in local lattice coordinates, and equals
   // F.Centre when the pattern is not periodic.  Copies of a feature therefore receive identical arguments.  The
   // seeded FeatureAngleJitter of generate() is added to the result.  Disjoint ranges may be oriented in parallel.
   template<class Steer> void orient(int Start, int End, Steer Direction)
   {
      const double jitter = Params.FeatureAngleJitter * std::numbers::pi / 180;
      auto apply = [&](feature &F, point Centre) {
         const point u = Direction(std::as_const(F), Centre);
         const double angle = std::atan2(u.Y, u.X) + (2 * cellular_hash(F.Key, 4) - 1) * jitter;
         F.Rotation = { std::cos(angle), std::sin(angle) };
      };

      for (int y = Start; y < End; ++y) {
         const int64_t j = OriginY + Bottom + y;
         const int64_t wrapped_j = cellular_wrap(j, Params.PeriodY);
         for (int x = 0; x < Width; ++x) {
            const int64_t i = OriginX + Left + x;
            const int64_t wrapped_i = cellular_wrap(i, Params.PeriodX);
            const size_t cell = size_t(y) * Width + x;
            size_t n = Starts[cell];
            if ((wrapped_i != i) or (wrapped_j != j)) {
               // Regenerating the original macro-cell gives its features in the same order as this copy.
               generate(Params, wrapped_i, wrapped_j, [&](const feature &Original) {
                  apply(Features[n++], Original.Centre);
               }, OriginX, OriginY);
            }
            else for (; n < Starts[cell + 1]; ++n) apply(Features[n], Features[n].Centre);
         }
      }
   }

   int64_t index(double X) const { return int64_t(std::floor(X / Scale)); }

   template<class Visit> void nearby(point Q, double Radius, Visit Fn) const
   {
      // A seed may lie in the next bin (staggered or protruding tile), or 0.4 before its nominal bin.
      const auto x0 = std::max(Left, index(Q.X - Radius) - 1), y0 = std::max(Bottom, index(Q.Y - Radius) - 1);
      const auto x1 = std::min(Left + Width - 1, index(Q.X + Radius + 0.4));
      const auto y1 = std::min(Bottom + Height - 1, index(Q.Y + Radius + 0.4));
      for (auto y = y0; y <= y1; ++y) {
         const size_t row = size_t(y - Bottom) * Width;
         for (size_t i = Starts[row + (x0 - Left)]; i < Starts[row + (x1 - Left) + 1]; ++i) Fn(Features[i]);
      }
   }

   double hybrid_radius(const feature &F, point U, double Inside) const
   {
      const double blend = Params.TileBlend;
      auto owner_value = [&](double T) { return std::lerp(T, tile_gauge(F, U * T), blend); };
      const double start_value = owner_value(Inside);
      double limit = REACH, end_value = owner_value(limit);
      nearby(F.Seed, 2 * REACH, [&](const feature &Other) {
         if (not ((&Other != &F) and (limit > Inside))) return;
         const point offset = F.Seed - Other.Seed;
         const point nearest = offset + U * std::clamp(-offset.dot(U), Inside, limit);
         const double nearest_squared = nearest.dot(nearest);
         if (nearest_squared > REACH * REACH) return;

         // The minimum Euclidean and rectangular distances bound the competitor for the whole segment.
         const point a = offset + U * Inside, b = offset + U * limit;
         const double tile = std::max({ 0.0, -std::max(a.X, b.X) * Other.InvLow.X,
            std::min(a.X, b.X) * Other.InvHigh.X, -std::max(a.Y, b.Y) * Other.InvLow.Y,
            std::min(a.Y, b.Y) * Other.InvHigh.Y });
         if (std::lerp(std::sqrt(nearest_squared), tile, blend) > std::max(start_value, end_value)) return;

         // Each metric is convex. The owner's chord is an upper bound and the competitor's tangent
         // is a lower bound. Search nearer intervals first wherever the bounds can meet.
         auto first_tie = [&](auto &Search, double Lo, double Hi, double A, double B) -> double {
            const double mid = std::midpoint(Lo, Hi);
            const auto [value, slope] = metric_tangent(Other, offset + U * mid, U, blend);
            const double left_gap = value + slope * (Lo - mid) - A - 1e-14;
            const double right_gap = value + slope * (Hi - mid) - B - 1e-14;
            if ((left_gap > 0) and (right_gap > 0)) {
               return std::numeric_limits<double>::infinity();
            }
            if (Hi - Lo < 4e-15) return Hi;

            // The gap between the two bounds is linear. Skip a prefix or suffix if their intersection
            // rules out more than half the interval.
            if ((left_gap > 0) and (left_gap > -right_gap)) {
               const double start = std::lerp(Lo, Hi, left_gap / (left_gap - right_gap));
               if (start < Hi) return Search(Search, start, Hi, owner_value(start), B);
            }
            else if ((right_gap > 0) and (right_gap > -left_gap)) {
               const double end = std::lerp(Lo, Hi, left_gap / (left_gap - right_gap));
               if (end > Lo) return Search(Search, Lo, end, A, owner_value(end));
            }

            const double centre = owner_value(mid);
            const double left = Search(Search, Lo, mid, A, centre);
            return std::isfinite(left) ? left : Search(Search, mid, Hi, centre, B);
         };
         const double boundary = first_tie(first_tie, Inside, limit, start_value, end_value);
         if (boundary < limit) {
            limit = boundary;
            end_value = owner_value(limit);
         }
      });
      return limit;
   }

   double radius(const feature &F, point U, double Inside = 0) const
   {
      const double blend = Params.TileBlend;
      if (blend >= 1) return slab(F, U);
      if (blend <= 0) {
         double euclidean = REACH;
         nearby(F.Seed, 2 * REACH, [&](const feature &Other) {
            const point v = Other.Seed - F.Seed;
            const double projection = 2 * U.dot(v);
            if (projection > 0) euclidean = std::min(euclidean, v.dot(v) / projection);
         });
         return euclidean;
      }

      return hybrid_radius(F, U, Inside);
   }

   ring make_ring(const feature &F) const
   {
      ring result;
      for (int k = 0; k < 8; ++k) {
         const double angle = (k + 0.5) * SECTOR;
         const point u{ std::cos(angle), std::sin(angle) };
         result[k] = u * radius(F, u);
      }
      return result;
   }

   double radial(const feature &F, point Q, const ring *Ring, double Smoothness) const
   {
      const point v = Q - F.Seed;
      const double r = v.length();
      if (r <= 0) return 1;
      const point u = v * (1 / r);
      double ratio = 0;
      if (Smoothness < 1) ratio += (1 - Smoothness) * r / radius(F, u, r);
      if (Smoothness > 0) ratio += Smoothness * r / (Ring ? rounded_radius(*Ring, u) : rounded_radius(make_ring(F), u));
      return std::clamp(1 - ratio, 0.0, 1.0);
   }

   double kernel(const feature &F, point Q, const sample_controls &C) const
   {
      const point v = Q - F.Centre, d{ v.X / F.Half.X, v.Y / F.Half.Y };
      const point rotated{ d.dot(F.Rotation), F.Rotation.cross(d) * C.Stretch };
      return std::exp(-C.FeatureFalloff / Params.MergeRadius * rotated.length());
   }

   // Samples the selected output at lattice point Q. Every sample depends only on Q and the anchor.
   double sample(point Q) const { return sample(Q, Controls); }

   double sample(point Q, const sample_controls &C) const
   {
      Q = deform(Params, Q, local(Q));
      const bool owners = (Params.Output != output::INTENSITY) or (C.CellularBlend > 0);
      const bool merge = (Params.Output != output::INTENSITY) ? false : (C.CellularBlend < 1);
      double best = std::numeric_limits<double>::infinity(), sum = 0;
      const feature *owner = nullptr;
      nearby(Q, std::max(owners ? REACH : 0.0, merge ? Params.MergeRadius : 0.0), [&](const feature &F) {
         const point d = Q - F.Seed;
         const double r2 = d.dot(d);
         if (merge and r2 < Params.MergeRadius * Params.MergeRadius) {
            sum += (std::exp(-2 * std::sqrt(r2)) - MergeEdge) / (1 - MergeEdge) * kernel(F, Q, C);
         }
         if ((not owners) or r2 > REACH * REACH) return;
         double distance = r2;
         if (Params.TileBlend >= 1) {
            if (Q.X < F.Tile.Min.X or Q.X >= F.Tile.Max.X or Q.Y < F.Tile.Min.Y or Q.Y >= F.Tile.Max.Y) return;
            distance = 0;
         }
         else if (Params.TileBlend > 0) distance = metric(F, Q, Params.TileBlend);
         if (distance < best) { best = distance; owner = &F; }
      });
      if (not owners) return sum;
      if (not owner) return 0; // Unreachable for finite coordinates within the bounds

      const auto *ring_ptr = (owner->RingIndex != NO_RING) ? &Rings[owner->RingIndex] : nullptr;
      switch (Params.Output) {
         case output::CELL_ID: return cellular_hash(owner->Key, 5);
         case output::CELL_DISTANCE: return radial(*owner, Q, ring_ptr, C.Smoothness);
         default: {
            const double window = cellular_window(radial(*owner, Q, ring_ptr, C.Smoothness));
            return std::lerp(sum, window * kernel(*owner, Q, C), C.CellularBlend);
         }
      }
   }
};

} // namespace cell_structure
