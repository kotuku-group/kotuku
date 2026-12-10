// Deterministic candidate generation for ScatterFX.  This header has no dependency on the filter pipeline, so that the
// placement, selection and ordering rules can be unit tested in isolation.
//
// Each layer partitions the plane into cells of CellWidth by CellHeight primitive units, anchored at the origin.
// Every cell yields up to ceil(MaxDensity) candidates, each keyed by the layer seed, the cell's (wrapped) indices and
// the candidate index K.  A candidate's random draws depend on nothing else, so clipped, partial and full draws place
// identical particles.

#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>
#include "../cellular_noise.h"
#include "agg_color_rgba.h"
#include "../../vector/gradient_oklab.h"

constexpr size_t SCATTER_MAX_PARTICLES = 128;       // Maximum entries in ScatterFX.Particles
constexpr double SCATTER_MAX_DENSITY = 16.0;        // Maximum candidates per cell per layer
constexpr double SCATTER_MAX_ASPECT = 0.95;         // Maximum AspectJitter
constexpr double SCATTER_MAX_SPACING = 4.0;         // Maximum footprint scale
constexpr int64_t SCATTER_MAX_CELLS = 1000000;      // Maximum cells enumerated in one draw, across all layers
constexpr size_t SCATTER_MAX_INSTANCES = 250000;    // Maximum particles drawn in one draw
constexpr size_t SCATTER_MAX_HALO_CANDIDATES = 1000000; // Maximum active footprints in a layer's halo
constexpr int SCATTER_MAX_LAYERS = 8;               // Maximum ScatterFX.Layers
constexpr int SCATTER_MAX_PERIOD = 1048576;         // Maximum PeriodX and PeriodY, in base cells
constexpr double SCATTER_MIN_LAYER_SCALE = 0.1;     // Minimum LayerScale
constexpr double SCATTER_MIP_THRESHOLD = 1.5;       // Source texels per pixel above which mipmaps are sampled
constexpr double SCATTER_MAX_HUE_JITTER = 180.0;    // Maximum HueJitter, in degrees
constexpr double SCATTER_MAX_CHROMA_JITTER = 0.4;   // Maximum ChromaJitter, in OKLCH chroma
constexpr double SCATTER_MAX_LIGHT_JITTER = 1.0;    // Maximum LightJitter, in OKLCH lightness

// Indices of the uniform draws taken from a candidate key.

enum scatter_draw : int {
   SCATTER_U_X = 1,        // Horizontal jitter
   SCATTER_U_Y = 2,        // Vertical jitter
   SCATTER_U_DENSITY = 3,  // Acceptance of the fractional candidate
   SCATTER_U_MOTIF = 4,    // Motif selection
   SCATTER_U_SIZE = 5,     // Size variation
   SCATTER_U_ASPECT = 6,   // Aspect variation
   SCATTER_U_ROTATION = 7, // Rotation variation
   SCATTER_Z_KEY = 8,      // Stacking order
   SCATTER_U_HUE = 9,      // OKLCH hue variation, also the hue given to neutral colours
   SCATTER_U_CHROMA = 10,  // OKLCH chroma variation
   SCATTER_U_LIGHT = 11,   // OKLCH lightness variation
   SCATTER_U_FLIP_X = 12,  // Horizontal mirroring
   SCATTER_U_FLIP_Y = 13   // Vertical mirroring
};

//********************************************************************************************************************
// Seed of layer L.  Layers are independent of one another so that adding a layer does not move existing particles.

inline uint64_t scatter_layer_seed(int64_t Seed, int Layer)
{
   return cellular_octave_seed(Seed, Layer);
}

// Key of candidate K within a cell.

inline uint64_t scatter_candidate_key(uint64_t CellKey, int K)
{
   return cellular_mix(CellKey + (uint64_t(K) + 1) * CELLULAR_GOLDEN);
}

// Uniform draw N in [0, 1) from a candidate key.

inline double scatter_unit(uint64_t CandidateKey, int N)
{
   return cellular_unit(cellular_mix(CandidateKey + uint64_t(N) * CELLULAR_GOLDEN));
}

inline uint64_t scatter_z_key(uint64_t CandidateKey)
{
   return cellular_mix(CandidateKey + uint64_t(SCATTER_Z_KEY) * CELLULAR_GOLDEN);
}

//********************************************************************************************************************
// Converts a period in base cells to a period in the cells of a layer whose cells are Scale times the base size.  A
// period of zero disables wrapping and gives zero.  Requires a whole layer period in [1, SCATTER_MAX_PERIOD].

inline bool scatter_layer_period(int Period, double Scale, int64_t &Result)
{
   return cellular_layer_period(Period, Scale, SCATTER_MAX_PERIOD, Result);
}

//********************************************************************************************************************
// The number of candidates examined per cell for the largest density that can occur in the draw.

inline int scatter_max_candidates(double MaxDensity)
{
   if (not (MaxDensity > 0)) return 0; // Also rejects NaN
   return int(std::ceil(std::min(MaxDensity, SCATTER_MAX_DENSITY)));
}

// Fractional density rule.  Candidates below floor(Density) are always accepted and the next candidate is accepted
// with probability frac(Density), giving an expected count of Density per cell.  Raising the density only adds
// candidates, and never moves or removes existing ones.

inline bool scatter_accept(int K, double Density, double Draw)
{
   if (not (Density > 0)) return false;
   const double d = std::min(Density, SCATTER_MAX_DENSITY);
   const double whole = std::floor(d);
   if (double(K) < whole) return true;
   if (double(K) IS whole) return Draw < d - whole;
   return false;
}

//********************************************************************************************************************
// Cumulative weight table for motif selection.  Entries with a weight that is not a positive finite number are never
// selected.

class scatter_weights {
   std::vector<double> m_cumulative; // Normalised running totals; the last is exactly 1
   std::vector<uint32_t> m_entries;  // Entry index for each running total

   public:
   bool build(std::span<const double> Weights) {
      m_cumulative.clear();
      m_entries.clear();

      // Scale by the largest weight so the running total stays finite.
      double maximum = 0;
      for (const double weight : Weights) {
         if (std::isfinite(weight)) maximum = std::max(maximum, weight);
      }
      if (maximum IS 0) return false;

      double total = 0;
      for (size_t i = 0; i < Weights.size(); i++) {
         if ((not std::isfinite(Weights[i])) or (Weights[i] <= 0)) continue;
         total += Weights[i] / maximum;
         m_cumulative.push_back(total);
         m_entries.push_back(uint32_t(i));
      }
      for (auto &value : m_cumulative) value /= total;
      m_cumulative.back() = 1.0;
      return true;
   }

   bool empty() const { return m_entries.empty(); }

   // Returns the entry selected by a uniform draw in [0, 1).

   uint32_t select(double Draw) const {
      auto pos = std::upper_bound(m_cumulative.begin(), m_cumulative.end(), Draw);
      if (pos IS m_cumulative.end()) --pos;
      return m_entries[size_t(pos - m_cumulative.begin())];
   }
};

//********************************************************************************************************************
// Constant settings of one layer, with lengths in primitive units.

struct scatter_layer {
   uint64_t Seed;              // From scatter_layer_seed()
   double OriginX, OriginY;    // Lattice origin
   double CellWidth, CellHeight;
   double Jitter;              // [0, 1]
   double SizeScale;           // Multiplies the local size; LayerScale^L
   double FlipX = 0;           // Probability of mirroring a particle horizontally, [0, 1]
   double FlipY = 0;           // Probability of mirroring a particle vertically, [0, 1]
   double OpacityScale;        // Multiplies the local opacity; LayerOpacity^L
   int Layer = 0;
   bool PreciseCentres = false;
};

// The geometry and appearance maps are sampled independently after density accepts a candidate.  The colour
// jitters are OKLCH offsets: hue in degrees, chroma and lightness in OKLCH units.

struct scatter_local_geometry {
   double Size, Rotation, Opacity;
   double SizeJitter;          // [0, 1]
   double RotationJitter;      // Degrees, >= 0
   double AspectJitter;        // [0, SCATTER_MAX_ASPECT]
};

struct scatter_local_appearance {
   double TintAmount;
   double HueJitter, ChromaJitter, LightJitter;
};

template<class DENSITY, class GEOMETRY, class APPEARANCE>
struct scatter_parameters {
   DENSITY Density;            // May map its arguments to the coordinate system of the other samplers
   GEOMETRY Geometry;
   APPEARANCE Appearance;
};

// Width and height of a motif's source rectangle, used for its aspect ratio.

struct scatter_extent {
   double Width, Height;
};

// The stacking keys carried by drawn candidates.  Only these fields are retained for sorting.

struct scatter_sort_key {
   uint64_t ZKey;        // Stacking key
   int64_t I, J;         // Cell indices
   int64_t WI, WJ;       // Wrapped cell indices that keyed the cell
   uint32_t K;           // Candidate index within the cell
   int Layer;
};

struct scatter_candidate : scatter_sort_key {
   double X, Y;          // Centre in primitive units
   double Width, Height; // Drawn dimensions in primitive units, before rotation
   double Angle;         // Clockwise rotation in degrees
   double Opacity;       // [0, 1]
   double TintAmount;    // [0, 1]
   double Hue;           // OKLCH hue offset in degrees, [-HueJitter, HueJitter]
   double Chroma;        // OKLCH chroma offset, [-ChromaJitter, ChromaJitter]
   double Light;         // OKLCH lightness offset, [-LightJitter, LightJitter]
   double HueUnit;       // The unscaled hue draw in [0, 1), which picks the hue of neutral colours
   uint32_t Motif;       // Selected Particles entry
   bool HueVaried;       // True if HueJitter was non-zero, so that neutral colours take the hue HueUnit
   bool ColourVaried;    // True if any colour jitter was non-zero
   bool FlipX, FlipY;    // True if the motif is mirrored about its own vertical or horizontal axis
};

//********************************************************************************************************************
// Applies size and aspect variation to a motif of the given extent.  The longest side of the result never exceeds
// the varied size, so the circumradius is bounded by scatter_max_radius().

inline void scatter_dimensions(double Size, double SizeJitter, double AspectJitter, const scatter_extent &Extent,
   double SizeDraw, double AspectDraw, double &Width, double &Height)
{
   Width = Height = 0;
   const double longest = std::max(Extent.Width, Extent.Height);
   if ((not std::isfinite(longest)) or (not (longest > 0)) or (not (Extent.Width > 0)) or
       (not (Extent.Height > 0))) return;

   const double size = std::max(0.0, Size * (1.0 + (2.0 * SizeDraw - 1.0) * SizeJitter));
   if (not std::isfinite(size)) return;
   Width = size * (Extent.Width / longest);
   Height = size * (Extent.Height / longest);

   const double a = (2.0 * AspectDraw - 1.0) * std::clamp(AspectJitter, 0.0, SCATTER_MAX_ASPECT);
   if (a >= 0) Height *= 1.0 - a;
   else Width *= 1.0 + a;
}

// The largest distance from a particle's centre to any of its corners.

inline double scatter_max_radius(double MaxSize, double SizeJitter)
{
   return 0.5 * std::sqrt(2.0) * std::max(0.0, MaxSize) * (1.0 + std::max(0.0, SizeJitter));
}

// Cancel the lattice origin against the whole-cell displacement before adding the subcell offset.

inline double scatter_centre(double Origin, double Pitch, int64_t Cell, double Offset, bool Precise)
{
   if (Precise) return std::fma(0.5 + Offset, Pitch, std::fma(double(Cell), Pitch, Origin));
   return Origin + (double(Cell) + 0.5 + Offset) * Pitch;
}

//********************************************************************************************************************
// Generates the geometry and identity shared by drawn candidates and halo footprints.  Density maps the sample
// coordinates and evaluates acceptance first.  Visit receives the candidate, its key, the mapped sample position
// and the jitter offsets in cell units.

template<class PARAMETERS, class VISIT>
inline void scatter_cell_geometry(const scatter_layer &Layer, const scatter_weights &Weights,
   std::span<const scatter_extent> Extents, int64_t I, int64_t J, int64_t WI, int64_t WJ, int Candidates,
   const PARAMETERS &Params, VISIT &&Visit)
{
   if (Weights.empty()) return;
   const uint64_t cell_key = cellular_cell_key(Layer.Seed, WI, WJ);
   for (int k = 0; k < Candidates; k++) {
      const uint64_t key = scatter_candidate_key(cell_key, k);
      const double offset_x = (scatter_unit(key, SCATTER_U_X) - 0.5) * Layer.Jitter;
      const double offset_y = (scatter_unit(key, SCATTER_U_Y) - 0.5) * Layer.Jitter;
      scatter_candidate c;
      c.X = scatter_centre(Layer.OriginX, Layer.CellWidth, I, offset_x, Layer.PreciseCentres);
      c.Y = scatter_centre(Layer.OriginY, Layer.CellHeight, J, offset_y, Layer.PreciseCentres);

      double sample_x = c.X, sample_y = c.Y;
      const double density = Params.Density(sample_x, sample_y);
      if (not scatter_accept(k, density, scatter_unit(key, SCATTER_U_DENSITY))) continue;

      const auto local = Params.Geometry(sample_x, sample_y);
      c.Motif = Weights.select(scatter_unit(key, SCATTER_U_MOTIF));
      const scatter_extent extent = (c.Motif < Extents.size()) ? Extents[c.Motif] : scatter_extent { 0, 0 };
      scatter_dimensions(local.Size * Layer.SizeScale, local.SizeJitter, local.AspectJitter, extent,
         scatter_unit(key, SCATTER_U_SIZE), scatter_unit(key, SCATTER_U_ASPECT), c.Width, c.Height);
      c.Angle = local.Rotation + (2.0 * scatter_unit(key, SCATTER_U_ROTATION) - 1.0) * local.RotationJitter;
      c.Opacity = std::clamp(local.Opacity, 0.0, 1.0) * Layer.OpacityScale;
      c.ZKey = scatter_z_key(key);
      c.I = I;
      c.J = J;
      c.WI = WI;
      c.WJ = WJ;
      c.K = uint32_t(k);
      c.Layer = Layer.Layer;
      Visit(c, key, sample_x, sample_y, offset_x, offset_y);
   }
}

// Completes a candidate from its original appearance draws.  The same draws are used for spaced and unspaced
// candidates, independent of how their geometry was obtained.

inline void scatter_complete_candidate(scatter_candidate &Candidate, const scatter_layer &Layer, uint64_t Key,
   const scatter_local_appearance &Values)
{
   Candidate.TintAmount = std::clamp(Values.TintAmount, 0.0, 1.0);
   Candidate.HueVaried = Values.HueJitter != 0.0;
   Candidate.ColourVaried = Candidate.HueVaried or (Values.ChromaJitter != 0.0) or (Values.LightJitter != 0.0);
   if (Candidate.ColourVaried) {
      Candidate.HueUnit = scatter_unit(Key, SCATTER_U_HUE);
      Candidate.Hue = ((2.0 * Candidate.HueUnit) - 1.0) * Values.HueJitter;
      Candidate.Chroma = ((2.0 * scatter_unit(Key, SCATTER_U_CHROMA)) - 1.0) * Values.ChromaJitter;
      Candidate.Light = ((2.0 * scatter_unit(Key, SCATTER_U_LIGHT)) - 1.0) * Values.LightJitter;
   }
   else Candidate.Hue = Candidate.Chroma = Candidate.Light = Candidate.HueUnit = 0.0;

   Candidate.FlipX = scatter_unit(Key, SCATTER_U_FLIP_X) < Layer.FlipX;
   Candidate.FlipY = scatter_unit(Key, SCATTER_U_FLIP_Y) < Layer.FlipY;
}

// Generates the full candidates of cell (I, J).  The caller decides whether their size and opacity allow drawing.

template<class PARAMETERS, class VISIT>
inline void scatter_cell(const scatter_layer &Layer, const scatter_weights &Weights,
   std::span<const scatter_extent> Extents, int64_t I, int64_t J, int64_t WI, int64_t WJ, int Candidates,
   const PARAMETERS &Params, VISIT &&Visit)
{
   scatter_cell_geometry(Layer, Weights, Extents, I, J, WI, WJ, Candidates, Params,
      [&](scatter_candidate &Candidate, uint64_t Key, double X, double Y, double, double) {
         scatter_complete_candidate(Candidate, Layer, Key, Params.Appearance(X, Y));
         Visit(Candidate);
      });
}

//********************************************************************************************************************
// Scaled oriented rectangle of one active candidate, with the unscaled geometry needed to draw a survivor.

struct scatter_footprint {
   double X, Y;
   double OffsetX, OffsetY; // Jitter relative to the cell centre, in cell units
   double HalfW, HalfH;
   double Cos, Sin;
   double Radius;
   uint64_t ZKey;
   int64_t I, J;
   int64_t WI, WJ;
   uint32_t K;
   uint32_t Motif = 0;
   double Width = 0, Height = 0, Angle = 0, Opacity = 0;

   void restore(scatter_candidate &Candidate, int Layer) const {
      scatter_sort_key &key = Candidate;
      key = { ZKey, I, J, WI, WJ, K, Layer };
      Candidate.X = X;
      Candidate.Y = Y;
      Candidate.Width = Width;
      Candidate.Height = Height;
      Candidate.Angle = Angle;
      Candidate.Opacity = Opacity;
      Candidate.Motif = Motif;
   }
};

template<class PARAMETERS, class ACTIVE, class VISIT>
inline void scatter_cell_footprints(const scatter_layer &Layer, const scatter_weights &Weights,
   std::span<const scatter_extent> Extents, int64_t I, int64_t J, int64_t WI, int64_t WJ, int Candidates,
   double Spacing, const PARAMETERS &Params, ACTIVE &&Active, VISIT &&Visit)
{
   if (not (Spacing > 0)) return;
   auto emit = [&](const scatter_candidate &C, uint64_t, double, double, double OffsetX, double OffsetY) {
      if ((not (C.Width > 0)) or (not (C.Height > 0)) or (not (C.Opacity > 0)) or (not Active(C.Motif))) return;

      // Keep active footprints representable even when the spacing factor is subnormal.

      constexpr double minimum = std::numeric_limits<double>::denorm_min();
      const double half_w = std::max((0.5 * C.Width) * Spacing, minimum);
      const double half_h = std::max((0.5 * C.Height) * Spacing, minimum);
      const double angle = C.Angle * agg::pi / 180.0;
      const double radius = std::hypot(half_w, half_h);
      if ((not std::isfinite(radius)) or (not std::isfinite(angle)) or (not std::isfinite(C.X)) or
          (not std::isfinite(C.Y))) return;
      Visit(scatter_footprint { C.X, C.Y, OffsetX, OffsetY, half_w, half_h, std::cos(angle), std::sin(angle), radius,
         C.ZKey, C.I, C.J, C.WI, C.WJ, C.K, C.Motif, C.Width, C.Height, C.Angle, C.Opacity });
   };
   scatter_cell_geometry(Layer, Weights, Extents, I, J, WI, WJ, Candidates, Params, emit);
}

//********************************************************************************************************************
// Inclusive range of cells whose candidates can reach the area [MinX, MaxX] x [MinY, MaxY], given the largest
// particle radius.  With Jitter <= 1 a candidate lies within its own cell.  Returns false if the range exceeds the
// representable lattice.

struct scatter_cell_range {
   int64_t I0, I1, J0, J1;

   double count() const { return (double(I1) - double(I0) + 1.0) * (double(J1) - double(J0) + 1.0); }
};

inline bool scatter_cells(const scatter_layer &Layer, double MinX, double MinY, double MaxX, double MaxY,
   double Radius, scatter_cell_range &Range)
{
   auto locate = [&](double Position, double Origin, double Pitch) {
      const double cell = std::floor((Position - Origin) / Pitch);
      if ((not Layer.PreciseCentres) or (not std::isfinite(cell)) or
          (std::abs(cell) > CELLULAR_LATTICE_LIMIT + 1.0)) return cell;

      // The first division can round onto a cell boundary at large lattice indices.

      return cell + std::floor((Position - std::fma(cell, Pitch, Origin)) / Pitch);
   };
   const double i0 = locate(MinX - Radius, Layer.OriginX, Layer.CellWidth);
   const double i1 = locate(MaxX + Radius, Layer.OriginX, Layer.CellWidth);
   const double j0 = locate(MinY - Radius, Layer.OriginY, Layer.CellHeight);
   const double j1 = locate(MaxY + Radius, Layer.OriginY, Layer.CellHeight);
   for (double v : { i0, i1, j0, j1 }) {
      if ((not std::isfinite(v)) or (std::abs(v) > CELLULAR_LATTICE_LIMIT)) return false;
   }
   if ((i1 < i0) or (j1 < j0)) return false;
   Range = { int64_t(i0), int64_t(i1), int64_t(j0), int64_t(j1) };
   return true;
}

//********************************************************************************************************************
// Higher stacking keys win conflicts.  Only wrapped indices break hash ties, so priority repeats with the lattice.

inline bool scatter_higher_priority(const scatter_footprint &A, const scatter_footprint &B)
{
   if (A.ZKey != B.ZKey) return A.ZKey > B.ZKey;
   if (A.WI != B.WI) return A.WI > B.WI;
   if (A.WJ != B.WJ) return A.WJ > B.WJ;
   return A.K > B.K;
}

inline bool scatter_same_wrapped_candidate(const scatter_footprint &A, const scatter_footprint &B)
{
   return (A.WI IS B.WI) and (A.WJ IS B.WJ) and (A.K IS B.K);
}

//********************************************************************************************************************
// Touching counts as separation.  Reject distant pairs with the circumcircles, then project onto each box's axes.

inline bool scatter_obb_overlap(const scatter_footprint &A, const scatter_footprint &B, double DX, double DY)
{
   const double reach = A.Radius + B.Radius;
   const double reach_sq = reach * reach;
   if ((DX * DX + DY * DY >= reach_sq) and (reach_sq >= std::numeric_limits<double>::min()) and
       std::isfinite(reach_sq)) return false;

   const double cos_delta = std::abs(A.Cos * B.Cos + A.Sin * B.Sin);
   const double sin_delta = std::abs(A.Cos * B.Sin - A.Sin * B.Cos);
   return (std::abs(DX * A.Cos + DY * A.Sin) < A.HalfW + B.HalfW * cos_delta + B.HalfH * sin_delta) and
      (std::abs(DY * A.Cos - DX * A.Sin) < A.HalfH + B.HalfW * sin_delta + B.HalfH * cos_delta) and
      (std::abs(DX * B.Cos + DY * B.Sin) < B.HalfW + A.HalfW * cos_delta + A.HalfH * sin_delta) and
      (std::abs(DY * B.Cos - DX * B.Sin) < B.HalfH + A.HalfW * sin_delta + A.HalfH * cos_delta);
}

//********************************************************************************************************************
// A layer's active footprints, indexed by row-major cell offsets for drawing and by a tree of actual footprint
// bounds for overlap tests.  Neighbours can block candidates even if they are themselves blocked.

class scatter_halo_grid {
   struct bounds {
      double Left = std::numeric_limits<double>::infinity(), Right = -Left;
      double Top = Left, Bottom = Right;

      void include(const bounds &Other) {
         Left = std::min(Left, Other.Left);
         Top = std::min(Top, Other.Top);
         Right = std::max(Right, Other.Right);
         Bottom = std::max(Bottom, Other.Bottom);
      }

      bool intersects(const bounds &Other) const {
         return (Left <= Other.Right) and (Right >= Other.Left) and (Top <= Other.Bottom) and (Bottom >= Other.Top);
      }
   };

   struct node {
      bounds Area;
      uint64_t HighestKey = 0;
      uint32_t RightChild = 0; // The left child immediately follows its parent.
      uint32_t FirstCell = 0;
      uint16_t Columns = 0, Rows = 0;
   };

   scatter_cell_range m_range = { 0, -1, 0, -1 };
   uint32_t m_width = 0;
   std::vector<scatter_footprint> m_footprints;
   std::vector<uint32_t> m_cell_offsets;
   std::vector<node> m_nodes;

   std::span<const scatter_footprint> row(uint32_t First, uint32_t Columns) const {
      const uint32_t start = m_cell_offsets[First];
      return std::span<const scatter_footprint>(m_footprints).subspan(start, m_cell_offsets[First + Columns] - start);
   }

   bounds footprint_bounds(const scatter_layer &Layer, const scatter_footprint &Footprint) const {
      const double x = double(Footprint.I - m_range.I0) + 0.5 + Footprint.OffsetX;
      const double y = double(Footprint.J - m_range.J0) + 0.5 + Footprint.OffsetY;
      const double half_x = (std::abs(Footprint.Cos) * Footprint.HalfW + std::abs(Footprint.Sin) * Footprint.HalfH) /
         Layer.CellWidth;
      const double half_y = (std::abs(Footprint.Sin) * Footprint.HalfW + std::abs(Footprint.Cos) * Footprint.HalfH) /
         Layer.CellHeight;

      // Round the broad-phase bounds outwards in this halo's local cell coordinates.  The narrow phase still
      // uses cell-relative deltas, including when testing images that touch across periodic edges.

      constexpr double epsilon = 8.0 * std::numeric_limits<double>::epsilon();
      const double reach_x = half_x + epsilon * (std::abs(x) + half_x + 1.0);
      const double reach_y = half_y + epsilon * (std::abs(y) + half_y + 1.0);
      return { x - reach_x, x + reach_x, y - reach_y, y + reach_y };
   }

   uint32_t build_node(const scatter_layer &Layer, uint32_t First, uint32_t Columns, uint32_t Rows) {
      const uint32_t index = uint32_t(m_nodes.size());
      m_nodes.emplace_back();
      node branch;
      if (Columns * Rows <= 8) {
         branch.FirstCell = First;
         branch.Columns = uint16_t(Columns);
         branch.Rows = uint16_t(Rows);
         for (uint32_t y = 0; y < Rows; y++) {
            for (const auto &footprint : row(First + y * m_width, Columns)) {
               branch.Area.include(footprint_bounds(Layer, footprint));
               branch.HighestKey = std::max(branch.HighestKey, footprint.ZKey);
            }
         }
      }
      else {
         uint32_t left;
         if ((Columns > 1) and ((Rows IS 1) or (Columns * Layer.CellWidth >= Rows * Layer.CellHeight))) {
            const uint32_t mid = Columns / 2;
            left = build_node(Layer, First, mid, Rows);
            branch.RightChild = build_node(Layer, First + mid, Columns - mid, Rows);
         }
         else {
            const uint32_t mid = Rows / 2;
            left = build_node(Layer, First, Columns, mid);
            branch.RightChild = build_node(Layer, First + mid * m_width, Columns, Rows - mid);
         }
         branch.Area = m_nodes[left].Area;
         branch.Area.include(m_nodes[branch.RightChild].Area);
         branch.HighestKey = std::max(m_nodes[left].HighestKey, m_nodes[branch.RightChild].HighestKey);
      }
      m_nodes[index] = branch;
      return index;
   }

   bool blocked_by_node(uint32_t Index, const scatter_layer &Layer, const scatter_footprint &Candidate,
      const bounds &Area) const {
      const auto &branch = m_nodes[Index];
      if ((branch.HighestKey < Candidate.ZKey) or (not branch.Area.intersects(Area))) return false;
      if (branch.RightChild) {
         const uint32_t left = Index + 1, right = branch.RightChild;
         if (m_nodes[right].HighestKey > m_nodes[left].HighestKey) {
            return blocked_by_node(right, Layer, Candidate, Area) or blocked_by_node(left, Layer, Candidate, Area);
         }
         return blocked_by_node(left, Layer, Candidate, Area) or blocked_by_node(right, Layer, Candidate, Area);
      }

      for (uint32_t y = 0; y < branch.Rows; y++) {
         for (const auto &neighbour : row(branch.FirstCell + y * m_width, branch.Columns)) {
            const int64_t di = neighbour.I - Candidate.I, dj = neighbour.J - Candidate.J;
            if ((di IS 0) and (dj IS 0) and (neighbour.K IS Candidate.K)) continue;
            if ((not scatter_higher_priority(neighbour, Candidate)) and
                (not scatter_same_wrapped_candidate(neighbour, Candidate))) continue;

            const double dx = (double(di) + (neighbour.OffsetX - Candidate.OffsetX)) * Layer.CellWidth;
            const double dy = (double(dj) + (neighbour.OffsetY - Candidate.OffsetY)) * Layer.CellHeight;
            if (scatter_obb_overlap(Candidate, neighbour, dx, dy)) return true;
         }
      }
      return false;
   }

   public:
   // Generate(I, J, Append) emits the footprints of one unwrapped cell.  ExpectedPerCell is a hint for uniform
   // density with active motifs.  For other layers, extrapolate only if the first cells average at least one
   // footprint per cell, and cap the estimate because coverage can vary across the halo.

   template<class GENERATE>
   bool build(const scatter_layer &Layer, const scatter_cell_range &Range, GENERATE &&Generate,
      double ExpectedPerCell = 0.0) {
      const auto range = Range;
      m_range = { 0, -1, 0, -1 };
      m_footprints.clear();
      m_cell_offsets.clear();
      m_nodes.clear();
      constexpr int64_t limit = int64_t(CELLULAR_LATTICE_LIMIT);
      if ((range.I0 < -limit) or (range.I1 > limit) or (range.J0 < -limit) or (range.J1 > limit) or
          (range.I1 < range.I0) or (range.J1 < range.J0) or (range.count() > double(SCATTER_MAX_CELLS))) return false;

      const size_t cells = size_t(range.count());
      m_cell_offsets.reserve(cells + 1);
      constexpr size_t sample_cells = 64, max_sample_reserve = 8192;
      bool overflow = false;
      auto append = [&](const scatter_footprint &Footprint) {
         if (m_footprints.size() < SCATTER_MAX_HALO_CANDIDATES) m_footprints.push_back(Footprint);
         else overflow = true;
      };
      for (int64_t j = range.J0; j <= range.J1; j++) {
         for (int64_t i = range.I0; i <= range.I1; i++) {
            m_cell_offsets.push_back(uint32_t(m_footprints.size()));
            Generate(i, j, append);
            if (overflow) return false;
            if ((m_cell_offsets.size() IS sample_cells) and (not m_footprints.empty()) and
                ((ExpectedPerCell > 0.0) or (m_footprints.size() >= sample_cells))) {
               const double estimate = ExpectedPerCell > 0.0 ?
                  std::min(std::ceil(double(cells) * ExpectedPerCell), double(SCATTER_MAX_HALO_CANDIDATES)) :
                  std::min(std::ceil(double(m_footprints.size()) * double(cells) / sample_cells),
                     double(max_sample_reserve));
               m_footprints.reserve(size_t(estimate));
            }
         }
      }
      m_cell_offsets.push_back(uint32_t(m_footprints.size()));
      m_range = range;
      m_width = uint32_t(range.I1 - range.I0 + 1);
      if (not m_footprints.empty()) {
         m_nodes.reserve(cells / 2 + 1);
         build_node(Layer, 0, m_width, uint32_t(range.J1 - range.J0 + 1));
      }
      return true;
   }

   std::span<const scatter_footprint> cell(int64_t I, int64_t J) const {
      if ((I < m_range.I0) or (I > m_range.I1) or (J < m_range.J0) or (J > m_range.J1)) return {};
      return row(uint32_t(J - m_range.J0) * m_width + uint32_t(I - m_range.I0), 1);
   }

   size_t footprint_count() const { return m_footprints.size(); }

   // An overlapping periodic image blocks both copies.  Its stacking key equals the candidate's key.

   bool blocked(const scatter_layer &Layer, const scatter_footprint &Candidate) const {
      return (not m_nodes.empty()) and blocked_by_node(0, Layer, Candidate, footprint_bounds(Layer, Candidate));
   }
};

//********************************************************************************************************************
// Stacking order within a layer.  The key depends only on the seed, the wrapped cell and the candidate index, so the
// order is the same for every clip.  The unwrapped indices only separate hash ties.

inline bool scatter_before(const scatter_sort_key &A, const scatter_sort_key &B)
{
   if (A.Layer != B.Layer) return A.Layer < B.Layer;
   if (A.ZKey != B.ZKey) return A.ZKey < B.ZKey;
   if (A.WI != B.WI) return A.WI < B.WI;
   if (A.WJ != B.WJ) return A.WJ < B.WJ;
   if (A.K != B.K) return A.K < B.K;
   if (A.J != B.J) return A.J < B.J;
   return A.I < B.I;
}

//********************************************************************************************************************
// Fraction of a pixel footprint of Width units, centred on T, that overlaps [0, 1].  This gives the analytic
// anti-aliased coverage of a motif edge along one texture axis.  A non-positive width is a point sample.

inline double scatter_edge_coverage(double T, double Width)
{
   if (not (Width > 0)) return ((T >= 0) and (T < 1)) ? 1.0 : 0.0;
   const double low = std::max(T - 0.5 * Width, 0.0);
   const double high = std::min(T + 0.5 * Width, 1.0);
   return (high > low) ? std::min(1.0, (high - low) / Width) : 0.0;
}

//********************************************************************************************************************
// Compositing of one premultiplied RGBA source pixel S onto a premultiplied destination D, in place.  Every mode
// leaves D unchanged when the source alpha is zero, so that the transparent parts of a particle's bounds have no
// effect.  The separable modes follow the W3C Compositing and Blending specification, with B(Cb, Cs) evaluated on
// unpremultiplied colours.

enum class scatter_mode : int {
   OVER, ATOP, MULTIPLY, SCREEN, DARKEN, LIGHTEN, OVERLAY, HARD_LIGHT, SOFT_LIGHT, DODGE, BURN, DIFFERENCE,
   EXCLUSION, PLUS, MINUS
};

namespace scatter_blend {

inline float multiply(float Cb, float Cs) { return Cb * Cs; }
inline float screen(float Cb, float Cs) { return Cb + Cs - (Cb * Cs); }

inline float hard_light(float Cb, float Cs)
{
   if (Cs <= 0.5f) return multiply(Cb, 2.0f * Cs);
   return screen(Cb, (2.0f * Cs) - 1.0f);
}

inline float soft_light(float Cb, float Cs)
{
   if (Cs <= 0.5f) return Cb - ((1.0f - (2.0f * Cs)) * Cb * (1.0f - Cb));
   const float d = (Cb <= 0.25f) ? ((((16.0f * Cb) - 12.0f) * Cb) + 4.0f) * Cb : std::sqrt(Cb);
   return Cb + (((2.0f * Cs) - 1.0f) * (d - Cb));
}

inline float dodge(float Cb, float Cs)
{
   if (Cb <= 0) return 0;
   if (Cs >= 1) return 1;
   return std::min(1.0f, Cb / (1.0f - Cs));
}

inline float burn(float Cb, float Cs)
{
   if (Cb >= 1) return 1;
   if (Cs <= 0) return 0;
   return 1.0f - std::min(1.0f, (1.0f - Cb) / Cs);
}

template<scatter_mode MODE> inline float separable(float Cb, float Cs)
{
   if constexpr (MODE IS scatter_mode::MULTIPLY) return multiply(Cb, Cs);
   else if constexpr (MODE IS scatter_mode::SCREEN) return screen(Cb, Cs);
   else if constexpr (MODE IS scatter_mode::DARKEN) return std::min(Cb, Cs);
   else if constexpr (MODE IS scatter_mode::LIGHTEN) return std::max(Cb, Cs);
   else if constexpr (MODE IS scatter_mode::OVERLAY) return hard_light(Cs, Cb);
   else if constexpr (MODE IS scatter_mode::HARD_LIGHT) return hard_light(Cb, Cs);
   else if constexpr (MODE IS scatter_mode::SOFT_LIGHT) return soft_light(Cb, Cs);
   else if constexpr (MODE IS scatter_mode::DODGE) return dodge(Cb, Cs);
   else if constexpr (MODE IS scatter_mode::BURN) return burn(Cb, Cs);
   else if constexpr (MODE IS scatter_mode::DIFFERENCE) return std::abs(Cb - Cs);
   else return Cb + Cs - (2.0f * Cb * Cs); // EXCLUSION
}

} // namespace scatter_blend

template<scatter_mode MODE> inline void scatter_composite(float *D, const float *S)
{
   const float sa = S[3], da = D[3];
   if (sa <= 0) return;

   if constexpr (MODE IS scatter_mode::OVER) {
      const float inverse = 1.0f - sa;
      for (int c = 0; c < 4; c++) D[c] = S[c] + (D[c] * inverse);
   }
   else if constexpr (MODE IS scatter_mode::ATOP) {
      const float inverse = 1.0f - sa;
      for (int c = 0; c < 3; c++) D[c] = (S[c] * da) + (D[c] * inverse);
   }
   else if constexpr (MODE IS scatter_mode::PLUS) {
      for (int c = 0; c < 4; c++) D[c] = std::min(1.0f, S[c] + D[c]);
   }
   else if constexpr (MODE IS scatter_mode::MINUS) {
      for (int c = 0; c < 3; c++) D[c] = std::max(0.0f, D[c] - S[c]);
      D[3] = std::max(da, sa);
   }
   else {
      const float inverse_s = 1.0f - sa, inverse_d = 1.0f - da, both = sa * da;
      // Use wider reciprocals so that even subnormal float alphas can be unpremultiplied.
      const double inv_sa = 1.0 / sa, inv_da = (da > 0) ? 1.0 / da : 0.0;
      for (int c = 0; c < 3; c++) {
         const float cs = std::clamp(float(S[c] * inv_sa), 0.0f, 1.0f);
         const float cb = std::clamp(float(D[c] * inv_da), 0.0f, 1.0f);
         D[c] = (inverse_s * D[c]) + (inverse_d * S[c]) + (both * scatter_blend::separable<MODE>(cb, cs));
      }
      D[3] = sa + da - both;
   }
}

//********************************************************************************************************************
// Selects the mipmap levels for a minification of Rho source texels per pixel.  Level 0 is the full resolution
// motif.  Mix is the weight of Upper relative to Lower.  Returns false if the motif should be sampled directly.

inline bool scatter_mip_levels(double Rho, int Levels, int &Lower, int &Upper, float &Mix)
{
   Lower = Upper = 0;
   Mix = 0;
   if ((Levels < 2) or (not std::isfinite(Rho)) or (not (Rho > SCATTER_MIP_THRESHOLD))) return false;
   const double lod = std::min(std::log2(Rho), double(Levels - 1));
   Lower = int(std::floor(lod));
   Upper = std::min(Lower + 1, Levels - 1);
   Mix = (Upper > Lower) ? float(lod - double(Lower)) : 0.0f;
   return true;
}

//********************************************************************************************************************
// Per-particle OKLCH colour variation, prepared once per particle and applied to each of its pixels.  The hue offset
// is held as a rotation of the OKLab (a, b) plane so that no trigonometry is needed per pixel.  Lightness is clamped
// to [0, 1] and chroma to >= 0.  Neutral colours stay neutral unless the hue varies, in which case they take the
// seeded hue HueUnit * 2pi.

struct scatter_colour_shift {
   double Light = 0, Chroma = 0;           // Additive OKLCH offsets
   double HueCos = 1, HueSin = 0;          // Rotation of the hue of chromatic colours
   double NeutralCos = 1, NeutralSin = 0;  // Hue given to neutral colours if HueVaried
   bool HueVaried = false;
};

inline scatter_colour_shift scatter_prepare_shift(const scatter_candidate &Candidate)
{
   constexpr double TWO_PI = 6.283185307179586;
   const double rotation = Candidate.Hue * (TWO_PI / 360.0);
   const double neutral = Candidate.HueUnit * TWO_PI;
   return {
      .Light      = Candidate.Light,
      .Chroma     = Candidate.Chroma,
      .HueCos     = std::cos(rotation),
      .HueSin     = std::sin(rotation),
      .NeutralCos = std::cos(neutral),
      .NeutralSin = std::sin(neutral),
      .HueVaried  = Candidate.HueVaried
   };
}

//********************************************************************************************************************
// Cube roots for the clipped colours tested during gamut mapping.  Interpolate the normalised mantissa over
// [1, 2] and restore the exponent separately to retain precision down to black.

struct scatter_cube_root_table {
   static_assert(std::numeric_limits<double>::is_iec559 and (std::numeric_limits<double>::digits IS 53));
   static constexpr size_t Steps = 512;
   std::array<double, Steps + 1> Mantissa;
   std::array<double, 1025> Scale = {};

   scatter_cube_root_table() {
      for (size_t i = 0; i <= Steps; i++) Mantissa[i] = std::cbrt(1.0 + double(i) / Steps);
      for (size_t i = 1; i < Scale.size(); i++) Scale[i] = std::exp2((double(i) - 1023.0) / 3.0);
   }

   double operator()(double Value) const {
      const auto bits = std::bit_cast<uint64_t>(Value);
      const auto exponent = bits >> 52;
      if ((bits << 1) IS 0) return Value;
      if ((exponent IS 0) or (exponent >= Scale.size())) return std::cbrt(Value);
      constexpr uint64_t one = std::bit_cast<uint64_t>(1.0);
      constexpr uint64_t mantissa_mask = (uint64_t(1) << 52) - 1;
      const double position = (std::bit_cast<double>((bits & mantissa_mask) | one) - 1.0) * Steps;
      const auto i = size_t(position);
      const double root = Mantissa[i] + (Mantissa[i + 1] - Mantissa[i]) * (position - double(i));
      return root * Scale[exponent];
   }
};

inline const scatter_cube_root_table glScatterCubeRoot;

inline double scatter_gamut_distance(const oklab::Lab &Current, const agg::rgba &Clipped, double JND, double Epsilon)
{
   const auto lab = oklab::from_linear_rgb(Clipped.r, Clipped.g, Clipped.b, glScatterCubeRoot);
   const double dl = Current.l - lab.l, da = Current.a - lab.a, db = Current.b - lab.b;
   const double distance = std::sqrt((dl * dl) + (da * da) + (db * db));

   // The interpolated roots affect Delta E by less than 1e-6.  Resolve close calls using the exact metric so that
   // the accelerated mapper follows the same chroma search as the reference.

   constexpr double error = 1e-6;
   if ((std::abs(distance - JND) <= error) or (std::abs(distance - (JND - Epsilon)) <= error)) {
      const auto exact = oklab::from_linear_rgb(Clipped.r, Clipped.g, Clipped.b);
      return std::hypot(Current.l - exact.l, Current.a - exact.a, Current.b - exact.b);
   }
   return distance;
}

// Shifts a straight linear RGB colour in place.  Input channels are clamped to [0, 1] and so is the result.

inline void scatter_shift_colour(const scatter_colour_shift &Shift, double &R, double &G, double &B)
{
   const auto lab = oklab::from_linear_rgb(std::clamp(R, 0.0, 1.0), std::clamp(G, 0.0, 1.0),
      std::clamp(B, 0.0, 1.0));
   const double l = std::clamp(lab.l + Shift.Light, 0.0, 1.0);
   const double base_c = std::sqrt((lab.a * lab.a) + (lab.b * lab.b));

   double c, ca, sa;
   if (base_c < 1e-6) { // Neutral
      if (Shift.HueVaried) {
         c = std::max(0.0, Shift.Chroma);
         ca = Shift.NeutralCos;
         sa = Shift.NeutralSin;
      }
      else c = ca = sa = 0.0;
   }
   else {
      c = std::max(0.0, base_c + Shift.Chroma);
      const double ua = lab.a / base_c, ub = lab.b / base_c;
      ca = (ua * Shift.HueCos) - (ub * Shift.HueSin);
      sa = (ub * Shift.HueCos) + (ua * Shift.HueSin);
   }

   const auto result = map_oklab_to_linear_rgb({ l, c * ca, c * sa }, 1.0, 0.02, scatter_gamut_distance);
   R = std::clamp(result.r, 0.0, 1.0);
   G = std::clamp(result.g, 0.0, 1.0);
   B = std::clamp(result.b, 0.0, 1.0);
}
