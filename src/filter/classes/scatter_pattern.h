// Deterministic candidate generation for ScatterFX.  This header has no dependency on the filter pipeline, so that the
// placement, selection and ordering rules can be unit tested in isolation.
//
// Each layer partitions the plane into cells of CellWidth by CellHeight primitive units, anchored at the origin.
// Every cell yields up to ceil(MaxDensity) candidates, each keyed by the layer seed, the cell's (wrapped) indices and
// the candidate index K.  A candidate's random draws depend on nothing else, so clipped, partial and full draws place
// identical particles.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>
#include "../cellular_noise.h"
#include "agg_color_rgba.h"
#include "../../vector/gradient_oklab.h"

constexpr size_t SCATTER_MAX_PARTICLES = 128;       // Maximum entries in ScatterFX.Particles
constexpr double SCATTER_MAX_DENSITY = 16.0;        // Maximum candidates per cell per layer
constexpr double SCATTER_MAX_ASPECT = 0.95;         // Maximum AspectJitter
constexpr int64_t SCATTER_MAX_CELLS = 1000000;      // Maximum cells enumerated in one draw, across all layers
constexpr size_t SCATTER_MAX_INSTANCES = 250000;    // Maximum particles drawn in one draw
constexpr int SCATTER_MAX_LAYERS = 8;               // Maximum ScatterFX.Layers
constexpr int SCATTER_MAX_PERIOD = 1048576;         // Maximum PeriodX and PeriodY, in base cells
constexpr double SCATTER_MIN_LAYER_SCALE = 0.1;     // Minimum LayerScale
constexpr double SCATTER_PERIOD_TOLERANCE = 1e-6;   // Allowed distance of a layer period from an integer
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
   return cellular_mix(uint64_t(Seed) + (uint64_t(Layer) + 1) * CELLULAR_GOLDEN);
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
// period of zero disables wrapping and gives zero.  Returns false if the layer period is not within
// SCATTER_PERIOD_TOLERANCE of an integer in [1, SCATTER_MAX_PERIOD], which would leave a seam at the period edge.

inline bool scatter_layer_period(int Period, double Scale, int64_t &Result)
{
   Result = 0;
   if (Period IS 0) return true;
   if ((Period < 0) or (not (Scale > 0)) or (not std::isfinite(Scale))) return false;
   const double cells = double(Period) / Scale;
   const double whole = std::round(cells);
   if ((not std::isfinite(cells)) or (std::abs(cells - whole) > SCATTER_PERIOD_TOLERANCE)) return false;
   if ((whole < 1) or (whole > double(SCATTER_MAX_PERIOD))) return false;
   Result = int64_t(whole);
   return true;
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
   double SizeJitter;          // [0, 1]
   double RotationJitter;      // Degrees, >= 0
   double AspectJitter;        // [0, SCATTER_MAX_ASPECT]
   double FlipX = 0;           // Probability of mirroring a particle horizontally, [0, 1]
   double FlipY = 0;           // Probability of mirroring a particle vertically, [0, 1]
   double OpacityScale;        // Multiplies the local opacity; LayerOpacity^L
   int Layer = 0;
};

// Values that can vary across the plane, evaluated once at each candidate's centre.  The colour jitters are OKLCH
// offsets: hue in degrees, chroma and lightness in OKLCH units.

struct scatter_local {
   double Density, Size, Rotation, Opacity, TintAmount;
   double HueJitter = 0, ChromaJitter = 0, LightJitter = 0;
};

// Width and height of a motif's source rectangle, used for its aspect ratio.

struct scatter_extent {
   double Width, Height;
};

// An accepted candidate.

struct scatter_candidate {
   double X, Y;          // Centre in primitive units
   double Width, Height; // Drawn dimensions in primitive units, before rotation
   double Angle;         // Clockwise rotation in degrees
   double Opacity;       // [0, 1]
   double TintAmount;    // [0, 1]
   double Hue;           // OKLCH hue offset in degrees, [-HueJitter, HueJitter]
   double Chroma;        // OKLCH chroma offset, [-ChromaJitter, ChromaJitter]
   double Light;         // OKLCH lightness offset, [-LightJitter, LightJitter]
   double HueUnit;       // The unscaled hue draw in [0, 1), which picks the hue of neutral colours
   uint64_t ZKey;        // Stacking key
   int64_t I, J;         // Cell indices
   int64_t WI, WJ;       // Wrapped cell indices that keyed the cell
   uint32_t K;           // Candidate index within the cell
   uint32_t Motif;       // Selected Particles entry
   int Layer;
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

//********************************************************************************************************************
// Generates the accepted candidates of cell (I, J), keyed by the wrapped indices (WI, WJ).  Local(X, Y) returns the
// scatter_local values at a candidate centre, and Visit receives each accepted candidate.  Candidates with an empty
// size or no opacity are still accepted, so the caller decides whether to draw them.

template<class LOCAL, class VISIT>
inline void scatter_cell(const scatter_layer &Layer, const scatter_weights &Weights,
   std::span<const scatter_extent> Extents, int64_t I, int64_t J, int64_t WI, int64_t WJ, int Candidates,
   LOCAL &&Local, VISIT &&Visit)
{
   if (Weights.empty()) return;
   const uint64_t cell_key = cellular_cell_key(Layer.Seed, WI, WJ);
   for (int k = 0; k < Candidates; k++) {
      const uint64_t key = scatter_candidate_key(cell_key, k);
      scatter_candidate c;
      c.X = Layer.OriginX + (double(I) + 0.5 + (scatter_unit(key, SCATTER_U_X) - 0.5) * Layer.Jitter) *
         Layer.CellWidth;
      c.Y = Layer.OriginY + (double(J) + 0.5 + (scatter_unit(key, SCATTER_U_Y) - 0.5) * Layer.Jitter) *
         Layer.CellHeight;

      const scatter_local local = Local(c.X, c.Y);
      if (not scatter_accept(k, local.Density, scatter_unit(key, SCATTER_U_DENSITY))) continue;

      c.Motif = Weights.select(scatter_unit(key, SCATTER_U_MOTIF));
      const scatter_extent extent = (c.Motif < Extents.size()) ? Extents[c.Motif] : scatter_extent { 0, 0 };
      scatter_dimensions(local.Size * Layer.SizeScale, Layer.SizeJitter, Layer.AspectJitter, extent,
         scatter_unit(key, SCATTER_U_SIZE), scatter_unit(key, SCATTER_U_ASPECT), c.Width, c.Height);
      c.Angle = local.Rotation + (2.0 * scatter_unit(key, SCATTER_U_ROTATION) - 1.0) * Layer.RotationJitter;
      c.Opacity = std::clamp(local.Opacity, 0.0, 1.0) * Layer.OpacityScale;
      c.TintAmount = std::clamp(local.TintAmount, 0.0, 1.0);

      // Colour draws use their own indices, so enabling colour variation leaves every other decision unchanged.

      c.HueVaried = local.HueJitter != 0.0;
      c.ColourVaried = c.HueVaried or (local.ChromaJitter != 0.0) or (local.LightJitter != 0.0);
      if (c.ColourVaried) {
         c.HueUnit = scatter_unit(key, SCATTER_U_HUE);
         c.Hue = ((2.0 * c.HueUnit) - 1.0) * local.HueJitter;
         c.Chroma = ((2.0 * scatter_unit(key, SCATTER_U_CHROMA)) - 1.0) * local.ChromaJitter;
         c.Light = ((2.0 * scatter_unit(key, SCATTER_U_LIGHT)) - 1.0) * local.LightJitter;
      }
      else c.Hue = c.Chroma = c.Light = c.HueUnit = 0.0;

      // Mirroring draws also use their own indices.  A draw below the probability flips the motif, so a probability
      // of 0 never flips and 1 always flips.

      c.FlipX = scatter_unit(key, SCATTER_U_FLIP_X) < Layer.FlipX;
      c.FlipY = scatter_unit(key, SCATTER_U_FLIP_Y) < Layer.FlipY;

      c.ZKey = scatter_z_key(key);
      c.I = I;
      c.J = J;
      c.WI = WI;
      c.WJ = WJ;
      c.K = uint32_t(k);
      c.Layer = Layer.Layer;
      Visit(c);
   }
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
   const double i0 = std::floor((MinX - Radius - Layer.OriginX) / Layer.CellWidth);
   const double i1 = std::floor((MaxX + Radius - Layer.OriginX) / Layer.CellWidth);
   const double j0 = std::floor((MinY - Radius - Layer.OriginY) / Layer.CellHeight);
   const double j1 = std::floor((MaxY + Radius - Layer.OriginY) / Layer.CellHeight);
   for (double v : { i0, i1, j0, j1 }) {
      if ((not std::isfinite(v)) or (std::abs(v) > CELLULAR_LATTICE_LIMIT)) return false;
   }
   if ((i1 < i0) or (j1 < j0)) return false;
   Range = { int64_t(i0), int64_t(i1), int64_t(j0), int64_t(j1) };
   return true;
}

//********************************************************************************************************************
// Stacking order within a layer.  The key depends only on the seed, the wrapped cell and the candidate index, so the
// order is the same for every clip.  The unwrapped indices only separate hash ties.

inline bool scatter_before(const scatter_candidate &A, const scatter_candidate &B)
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
      for (int c = 0; c < 3; c++) {
         const float cs = std::clamp(S[c] / sa, 0.0f, 1.0f);
         const float cb = (da > 0) ? std::clamp(D[c] / da, 0.0f, 1.0f) : 0.0f;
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

// Shifts a straight linear RGB colour in place.  Input channels are clamped to [0, 1] and so is the result.

inline void scatter_shift_colour(const scatter_colour_shift &Shift, double &R, double &G, double &B)
{
   const auto lab = oklab::from_linear_rgb(std::clamp(R, 0.0, 1.0), std::clamp(G, 0.0, 1.0),
      std::clamp(B, 0.0, 1.0));
   const double l = std::clamp(lab.l + Shift.Light, 0.0, 1.0);
   const double base_c = std::hypot(lab.a, lab.b);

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

   const auto result = map_oklab_to_linear_rgb({ l, c * ca, c * sa }, 1.0);
   R = std::clamp(result.r, 0.0, 1.0);
   G = std::clamp(result.g, 0.0, 1.0);
   B = std::clamp(result.b, 0.0, 1.0);
}
