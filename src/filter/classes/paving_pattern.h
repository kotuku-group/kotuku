// Procedural paving layouts, as used by PavingFX.
//
// A paving partitions the pattern plane into elements separated by joints.  Every layout maps a pattern
// position to the element that owns it in O(1) time, returning the position local to that element and an integer
// element key.  Joint coverage, the bevelled height field, seeded per-element variation and OKLCH colour adjustment
// are all evaluated from that local position, so results depend only on the sampled position and never on the extent
// of the area being drawn.
//
// All lengths are in pattern units, which are isotropic primitive units after translation by the origin and rotation
// by the pattern angle.  Mapping a filter primitive into pattern units is the caller's responsibility.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <utility>
#include <kotuku/modules/vector.h>
#include "../cellular_noise.h"
#include "../../vector/easing.h"
#include "../../vector/oklab.h"

// Layout values match the public LAY enumeration.

enum class paving_layout : int {
   RUNNING, STACK, BASKET_WEAVE, HERRINGBONE, CHECKER, FLEMISH, HEXAGON, OCTAGON, ASHLAR
};

static_assert(int(paving_layout::RUNNING)      IS int(LAY::RUNNING));
static_assert(int(paving_layout::STACK)        IS int(LAY::STACK));
static_assert(int(paving_layout::BASKET_WEAVE) IS int(LAY::BASKET_WEAVE));
static_assert(int(paving_layout::HERRINGBONE)  IS int(LAY::HERRINGBONE));
static_assert(int(paving_layout::CHECKER)      IS int(LAY::CHECKER));
static_assert(int(paving_layout::FLEMISH)      IS int(LAY::FLEMISH));
static_assert(int(paving_layout::HEXAGON)      IS int(LAY::HEXAGON));
static_assert(int(paving_layout::OCTAGON)      IS int(LAY::OCTAGON));
static_assert(int(paving_layout::ASHLAR)       IS int(LAY::ASHLAR));

constexpr int PAVING_MAX_PERIOD = 1<<20;

// Element indices stay exact while pattern positions, measured in element units, remain below 2^52.

constexpr double PAVING_LATTICE_LIMIT = 4503599627370496.0;

// BASKET_WEAVE and HERRINGBONE require ElementWidth / ElementHeight to lie this close to an integer k >= 2.

constexpr double PAVING_RATIO_TOLERANCE = 1e-4;

// RUNNING with a vertical period requires PeriodY * RowOffset to lie this close to an integer.

constexpr double PAVING_ROW_TOLERANCE = 1e-9;

struct paving_params {
   paving_layout Layout = paving_layout::RUNNING;
   double ElementWidth = 0;       // Resolved, > 0
   double ElementHeight = 0;      // Resolved, > 0
   double JointWidth = 0;         // Resolved, >= 0
   double BevelWidth = 0;         // Resolved, >= 0
   double CornerRadius = 0;       // Resolved, >= 0; clamped to half the interior element size
   double EdgeSoftness = 0;       // Resolved, >= 0; minimum width of the element-to-joint coverage ramp
   double RowOffset = 0.5;        // RUNNING only; fraction of ElementWidth per row
   double Angle = 0;              // Degrees; only checked against the periods here
   double ElementHeightValue = 1.0;
   double JointHeightValue = 0.0;
   double HueVariation = 0;       // Degrees, [0, 180]
   double ChromaVariation = 0;    // OKLCH chroma, [0, 0.4]
   double LightVariation = 0;     // OKLCH lightness, [0, 1]
   double HeightVariation = 0;    // Height units, [0, 100]
   GEZ BevelProfile = GEZ::LINEAR;
   GEZ EdgeProfile = GEZ::LINEAR;   // Shapes the element-to-joint coverage ramp
   int64_t Seed = 0;
   int PeriodX = 0;               // Repeat in layout cells (see paving_sampler); 0 disables
   int PeriodY = 0;

   bool colour_varied() const {
      return (HueVariation != 0.0) or (ChromaVariation != 0.0) or (LightVariation != 0.0);
   }
};

// The element that owns a pattern position.  LX runs along the element's length (U) and LY across its thickness (V);
// both rotate with the element, so for a Vertical element LX follows the pattern Y axis.  The key is the element's
// unwrapped identity; paving_sampler::element_key() wraps and hashes it.

struct paving_sample {
   double QX, QY;     // Position in the pattern plane
   double LX, LY;     // Position relative to the local bounding box
   double Width;      // Local bounding-box width
   double U, V;       // Normalised bounding-box coordinates
   int64_t KeyX, KeyY, KeyZ;
   int Parity;        // Selects the alternate colour in CHECKER and OCTAGON
   bool Vertical;     // True if the element is rotated by 90 degrees relative to the pattern axes
};

// Seeded per-element offsets, each scaled by its variation field.

struct paving_variation {
   double Id;         // [0, 1)
   double Hue;        // Degrees, [-HueVariation, HueVariation]
   double Chroma;     // [-ChromaVariation, ChromaVariation]
   double Light;      // [-LightVariation, LightVariation]
   double Height;     // [-HeightVariation, HeightVariation]
   double HueUnit;    // The unscaled hue variate in [0, 1), used to pick a hue for neutral colours
};

// A colour in polar OKLab (OKLCH).  H is in radians and is meaningless when Neutral is true.

struct paving_lch {
   double L, C, H;
   bool Neutral;
};

//********************************************************************************************************************

inline int64_t paving_floor_div(int64_t A, int64_t B)
{
   const int64_t q = A / B;
   return ((A % B) != 0 and ((A < 0) != (B < 0))) ? q - 1 : q;
}

inline int64_t paving_floor_mod(int64_t A, int64_t B)
{
   const int64_t r = A % B;
   return (r < 0) ? r + B : r;
}

// Hashes an element key with the seed.  Variates are drawn from the result with cellular_hash().

inline uint64_t paving_element_key(int64_t Seed, int64_t X, int64_t Y, int64_t Z)
{
   const uint64_t seeded = cellular_mix(uint64_t(Seed) + CELLULAR_GOLDEN);
   return cellular_mix(cellular_mix(seeded + uint64_t(X) * 0xd1b54a32d192ed03ULL) + uint64_t(Y) * 0xaef17502108ef2d9ULL)
      + uint64_t(Z) * 0xcb24d0a5c88c35b3ULL;
}

inline double paving_ease(GEZ Profile, double Value)
{
   return gez_ease(Profile, Value);
}

// Integer element ratio k = ElementWidth / ElementHeight for BASKET_WEAVE and HERRINGBONE, or 0 if the ratio is not
// within PAVING_RATIO_TOLERANCE of an integer k >= 2.

inline int paving_ratio(double Width, double Height)
{
   if (not ((Width > 0) and (Height > 0))) return 0;
   const double ratio = Width / Height;
   if (not std::isfinite(ratio) or (ratio > double(PAVING_MAX_PERIOD))) return 0;
   const double k = std::round(ratio);
   if ((k < 2) or (std::abs(ratio - k) > PAVING_RATIO_TOLERANCE)) return 0;
   return int(k);
}

//********************************************************************************************************************
// Checks combinations of parameters that individual field setters cannot, as required before drawing.  The caller
// must skip drawing without error if either element dimension is not positive (e.g. a collapsed filter region), and
// is responsible for the Mode and OutputMode combination.

inline ERR paving_check(const paving_params &Params)
{
   if (not (std::isfinite(Params.ElementWidth) and (Params.ElementWidth > 0))) return ERR::InvalidValue;
   if (not (std::isfinite(Params.ElementHeight) and (Params.ElementHeight > 0))) return ERR::InvalidValue;
   if (not (std::isfinite(Params.JointWidth) and (Params.JointWidth >= 0))) return ERR::InvalidValue;
   if (not (std::isfinite(Params.BevelWidth) and (Params.BevelWidth >= 0))) return ERR::InvalidValue;
   if (not (std::isfinite(Params.CornerRadius) and (Params.CornerRadius >= 0))) return ERR::InvalidValue;
   if (not (std::isfinite(Params.EdgeSoftness) and (Params.EdgeSoftness >= 0))) return ERR::InvalidValue;
   if (not std::isfinite(Params.RowOffset)) return ERR::InvalidValue;
   if ((Params.PeriodX < 0) or (Params.PeriodX > PAVING_MAX_PERIOD)) return ERR::OutOfRange;
   if ((Params.PeriodY < 0) or (Params.PeriodY > PAVING_MAX_PERIOD)) return ERR::OutOfRange;

   if ((Params.Layout IS paving_layout::BASKET_WEAVE) or (Params.Layout IS paving_layout::HERRINGBONE)) {
      if (not paving_ratio(Params.ElementWidth, Params.ElementHeight)) return ERR::InvalidValue;
   }

   const bool periodic = (Params.PeriodX > 0) or (Params.PeriodY > 0);
   if (periodic) {
      if (not std::isfinite(Params.Angle) or (std::fmod(Params.Angle, 360.0) != 0.0)) return ERR::InvalidValue;

      if ((Params.Layout IS paving_layout::RUNNING) and (Params.PeriodY > 0)) {
         const double shift = double(Params.PeriodY) * Params.RowOffset;
         if (std::abs(shift - std::round(shift)) > PAVING_ROW_TOLERANCE) return ERR::InvalidValue;
      }

      if ((Params.Layout IS paving_layout::CHECKER) or (Params.Layout IS paving_layout::BASKET_WEAVE)) {
         if ((Params.PeriodX & 1) or (Params.PeriodY & 1)) return ERR::InvalidValue;
      }
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// OKLCH conversion of a straight linear RGB colour.

inline paving_lch paving_lch_from_linear(double R, double G, double B)
{
   const auto lab = oklab::from_linear_rgb(R, G, B);
   const double c = std::hypot(lab.a, lab.b);
   if (c < 1e-6) return { lab.l, 0.0, 0.0, true };
   return { lab.l, c, std::atan2(lab.b, lab.a), false };
}

inline bool paving_in_gamut(const oklab::LinearRGB &Colour)
{
   return (Colour.r >= 0.0) and (Colour.r <= 1.0) and (Colour.g >= 0.0) and (Colour.g <= 1.0) and
      (Colour.b >= 0.0) and (Colour.b <= 1.0);
}

// Applies additive OKLCH offsets to Base and returns straight linear RGB within [0, 1].  Lightness is clamped to
// [0, 1] and chroma to >= 0.  Neutral colours keep zero chroma unless HueVaried, in which case they take the seeded
// hue HueUnit * 2pi so that tinted greys scatter evenly.  Out-of-gamut results reduce chroma at fixed lightness and
// hue by bisection.

inline oklab::LinearRGB paving_adjust_oklch(const paving_lch &Base, double DL, double DC, double DH, double HueUnit,
   bool HueVaried)
{
   constexpr double TWO_PI = 6.283185307179586;
   const double l = std::clamp(Base.L + DL, 0.0, 1.0);
   double c, h;
   if (Base.Neutral) {
      if (HueVaried) {
         c = std::max(0.0, Base.C + DC);
         h = HueUnit * TWO_PI;
      }
      else c = h = 0.0;
   }
   else {
      c = std::max(0.0, Base.C + DC);
      h = Base.H + (DH * (TWO_PI / 360.0));
   }

   const double ca = std::cos(h), sa = std::sin(h);
   auto result = oklab::to_linear_rgb({ l, c * ca, c * sa });
   if (not paving_in_gamut(result)) {
      double lo = 0.0, hi = c;
      for (int i=0; i < 8; i++) {
         const double mid = (lo + hi) * 0.5;
         if (paving_in_gamut(oklab::to_linear_rgb({ l, mid * ca, mid * sa }))) lo = mid;
         else hi = mid;
      }
      result = oklab::to_linear_rgb({ l, lo * ca, lo * sa });
      result.r = std::clamp(result.r, 0.0, 1.0);
      result.g = std::clamp(result.g, 0.0, 1.0);
      result.b = std::clamp(result.b, 0.0, 1.0);
   }
   return result;
}

//********************************************************************************************************************
// Locates the element that owns the pattern position (QX, QY).  Length and Thickness are the element dimensions; for
// BASKET_WEAVE and HERRINGBONE, Thickness must equal Length / K exactly.

inline paving_sample paving_sample_point(paving_layout Layout, double Length, double Thickness, int K, double RowOffset,
   double QX, double QY)
{
   paving_sample s { .QX = QX, .QY = QY, .Width = Length, .Parity = 0, .Vertical = false };

   switch (Layout) {
      case paving_layout::RUNNING: {
         const double fy = std::floor(QY / Thickness);
         const double xs = QX - (fy * RowOffset * Length);
         const double fx = std::floor(xs / Length);
         s.LX = xs - (fx * Length);
         s.LY = QY - (fy * Thickness);
         s.KeyX = int64_t(fx);
         s.KeyY = int64_t(fy);
         s.KeyZ = 0;
         break;
      }

      case paving_layout::BASKET_WEAVE: {
         // Square macro-cells of side Length, alternating between horizontal and vertical packs of K elements.
         const double mx = std::floor(QX / Length), my = std::floor(QY / Length);
         const double fx = QX - (mx * Length), fy = QY - (my * Length);
         s.KeyX = int64_t(mx);
         s.KeyY = int64_t(my);
         s.Vertical = ((s.KeyX + s.KeyY) & 1) != 0;
         const double across = s.Vertical ? fx : fy;
         const int64_t strip = std::clamp(int64_t(std::floor(across / Thickness)), int64_t(0), int64_t(K - 1));
         s.LX = s.Vertical ? fy : fx;
         s.LY = across - (double(strip) * Thickness);
         s.KeyZ = strip;
         break;
      }

      case paving_layout::HERRINGBONE: {
         // A unit grid of spacing Thickness.  Horizontal elements are anchored where (gx - gy) mod 2K is 0, vertical
         // elements where it is 2K - 1.
         const double ux = std::floor(QX / Thickness), uy = std::floor(QY / Thickness);
         const double fx = QX - (ux * Thickness), fy = QY - (uy * Thickness);
         const int64_t gx = int64_t(ux), gy = int64_t(uy);
         const int64_t d = paving_floor_mod(gx - gy, 2 * K);
         if (d < K) {
            s.KeyX = gx - d;
            s.KeyY = gy;
            s.KeyZ = 0;
            s.LX = (double(d) * Thickness) + fx;
            s.LY = fy;
         }
         else {
            const int64_t j = (2 * K) - 1 - d;
            s.KeyX = gx;
            s.KeyY = gy - j;
            s.KeyZ = 1;
            s.LX = (double(j) * Thickness) + fy;
            s.LY = fx;
            s.Vertical = true;
         }
         break;
      }

      case paving_layout::STACK:
      case paving_layout::CHECKER:
      default: {
         const double fx = std::floor(QX / Length), fy = std::floor(QY / Thickness);
         s.LX = QX - (fx * Length);
         s.LY = QY - (fy * Thickness);
         s.KeyX = int64_t(fx);
         s.KeyY = int64_t(fy);
         s.KeyZ = 0;
         if (Layout IS paving_layout::CHECKER) s.Parity = int((s.KeyX + s.KeyY) & 1);
         break;
      }
   }

   // Guard against rounding at the upper cell boundary, e.g. QX = -1e-17 giving LX = Length.

   s.LX = std::clamp(s.LX, 0.0, std::nextafter(Length, 0.0));
   s.LY = std::clamp(s.LY, 0.0, std::nextafter(Thickness, 0.0));
   s.U = std::min(s.LX / Length, std::nextafter(1.0, 0.0));
   s.V = std::min(s.LY / Thickness, std::nextafter(1.0, 0.0));
   return s;
}

// Convex polygon geometry in pattern units, relative to the element centre.  Straight edges are box-filtered
// by clipping the pixel footprint.  Rounded corners use four tangent intervals per corner.

struct paving_point { double X, Y; };

struct paving_plane {
   double X, Y, Offset;

   double distance(paving_point Point) const { return Offset - (X * Point.X + Y * Point.Y); }
};

struct paving_polygon {
   static constexpr int MAX_PLANES = 32;
   using vertices = std::array<paving_point, MAX_PLANES + 4>;
   std::array<paving_plane, MAX_PLANES> Planes {};
   int Count = 0;

   static int clip(vertices &Points, int Count, const paving_plane &Plane) {
      if (not Count) return 0;
      vertices clipped;
      int size = 0;
      auto previous = Points[Count - 1];
      double before = Plane.distance(previous);
      for (int i=0; i < Count; ++i) {
         const auto next = Points[i];
         const double after = Plane.distance(next);
         if (((before < 0.0) and (after > 0.0)) or ((before > 0.0) and (after < 0.0))) {
            const double t = before / (before - after);
            clipped[size++] = { std::lerp(previous.X, next.X, t), std::lerp(previous.Y, next.Y, t) };
         }
         if (after >= 0.0) clipped[size++] = next;
         previous = next;
         before = after;
      }
      std::copy_n(clipped.begin(), size, Points.begin());
      return size;
   }

   void init(std::span<const paving_point> Outline, double Width, double Height, double Inset, double Radius) {
      const int sides = int(Outline.size());
      vertices inner;
      for (int i=0; i < sides; ++i) inner[i] = { Outline[i].X * Width, Outline[i].Y * Height };

      double inradius = std::min(Width, Height);
      for (int i=0; i < sides; ++i) {
         const int next = (i + 1) % sides;
         // Compute the normal from edge deltas before scaling to preserve shallow edges.
         const double dx = (Outline[next].X - Outline[i].X) * Width;
         const double dy = (Outline[next].Y - Outline[i].Y) * Height;
         const double length = std::hypot(dx, dy);
         if (not (length > 0.0)) return;
         const double nx = dy / length, ny = -dx / length;
         const double offset = nx * inner[i].X + ny * inner[i].Y - Inset;
         if (not (offset > 0.0)) return;
         Planes[i] = { nx, ny, offset };
         inradius = std::min(inradius, offset);
      }
      Count = sides;
      const double radius = std::min(Radius, std::nextafter(inradius, 0.0));
      if (radius <= 0.0) return;

      int points = sides;
      for (int i=0; i < sides; ++i) {
         auto plane = Planes[i];
         plane.Offset -= radius;
         points = clip(inner, points, plane);
      }

      for (int i=0; i < sides; ++i) {
         const auto a = Planes[i], b = Planes[(i + 1) % sides];
         const double angle = std::atan2(a.Y, a.X);
         double turn = std::atan2(b.Y, b.X) - angle;
         if (turn < 0.0) turn += 2.0 * std::acos(-1.0);
         for (int j=1; j < 4; ++j) {
            const double t = angle + turn * (double(j) * 0.25);
            const double nx = std::cos(t), ny = std::sin(t);
            double support = 0.0;
            for (int k=0; k < points; ++k) support = std::max(support, nx * inner[k].X + ny * inner[k].Y);
            Planes[Count++] = { nx, ny, support + radius };
         }
      }
   }

   double interior(paving_point Centre) const {
      if (not Count) return -1.0;
      double distance = Planes[0].distance(Centre);
      for (int i=1; i < Count; ++i) distance = std::min(distance, Planes[i].distance(Centre));
      return distance;
   }

   double coverage(paving_point Centre, double RX, double RY) const {
      if (not Count) return 0.0;
      vertices points { { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } } };
      int count = 4;
      for (int i=0; i < Count; ++i) {
         const auto &plane = Planes[i];
         count = clip(points, count, { plane.X * RX, plane.Y * RY, plane.distance(Centre) });
         if (count < 3) return 0.0;
      }

      double twice_area = 0.0;
      for (int i=0, j=count - 1; i < count; j=i++) {
         twice_area += points[j].X * points[i].Y - points[j].Y * points[i].X;
      }
      return std::clamp(twice_area * 0.125, 0.0, 1.0);
   }
};

//********************************************************************************************************************
// Evaluates a validated paving.  AAX and AAY are the pattern-unit lengths of one output pixel along the pattern X and
// Y axes, which control the width of the anti-aliased joint edge.
//
// Periods count layout cells.  period_vector() returns the corresponding pattern-unit translations.

class paving_sampler {
   paving_params m_params;
   double m_length, m_thickness;
   double m_min_size;
   double m_half_joint;
   double m_corner_radius = 0;
   double m_aa_x, m_aa_y;
   int m_ratio = 1;
   int64_t m_row_shift = 0;   // RUNNING: whole elements shifted per vertical period
   int64_t m_wrap_x = 0, m_wrap_y = 0;
   bool m_solid_joint;
   bool m_shaped_edge;        // EdgeProfile is not LINEAR
   bool m_polygonal;
   paving_polygon m_tile, m_dot;
   static constexpr double OCTAGON_CUT = 0.29289321881345248;  // 1 / (2 + sqrt(2))
   static constexpr double OCTAGON_FLAT = 0.5 - OCTAGON_CUT;
   static constexpr std::array<paving_point, 6> HEXAGON_OUTLINE {{
      { 0, -0.5 }, { 0.5, -0.25 }, { 0.5, 0.25 }, { 0, 0.5 }, { -0.5, 0.25 }, { -0.5, -0.25 }
   }};
   static constexpr std::array<paving_point, 8> OCTAGON_OUTLINE {{
      { -OCTAGON_FLAT, -0.5 }, { OCTAGON_FLAT, -0.5 }, { 0.5, -OCTAGON_FLAT }, { 0.5, OCTAGON_FLAT },
      { OCTAGON_FLAT, 0.5 }, { -OCTAGON_FLAT, 0.5 }, { -0.5, OCTAGON_FLAT }, { -0.5, -OCTAGON_FLAT }
   }};
   static constexpr std::array<paving_point, 4> DOT_OUTLINE {{
      { 0, -OCTAGON_CUT }, { OCTAGON_CUT, 0 }, { 0, OCTAGON_CUT }, { -OCTAGON_CUT, 0 }
   }};

   double ashlar_boundary(int64_t X, int64_t Y) const {
      if (m_wrap_x > 0) X = paving_floor_mod(X, m_wrap_x);
      if (m_wrap_y > 0) Y = paving_floor_mod(Y, m_wrap_y);
      return (cellular_hash(paving_element_key(m_params.Seed, X, Y, 0), 5) - 0.5) * 0.5;
   }

   void init_polygons() {
      if (m_params.Layout IS paving_layout::HEXAGON) {
         m_tile.init(HEXAGON_OUTLINE, m_length, m_thickness, m_half_joint, m_params.CornerRadius);
      }
      else {
         m_tile.init(OCTAGON_OUTLINE, m_length, m_thickness, m_half_joint, m_params.CornerRadius);
         m_dot.init(DOT_OUTLINE, m_length, m_thickness, m_half_joint, m_params.CornerRadius);
      }
   }

   paving_polygon polygon_for_joint(int Type, double HalfJoint) const {
      const double half_joint = std::max(HalfJoint, 0.0);
      if (half_joint IS m_half_joint) return Type ? m_dot : m_tile;
      paving_polygon poly;
      if (m_params.Layout IS paving_layout::HEXAGON) {
         poly.init(HEXAGON_OUTLINE, m_length, m_thickness, half_joint, m_params.CornerRadius);
      }
      else if (Type) poly.init(DOT_OUTLINE, m_length, m_thickness, half_joint, m_params.CornerRadius);
      else poly.init(OCTAGON_OUTLINE, m_length, m_thickness, half_joint, m_params.CornerRadius);
      return poly;
   }

   // Tile centres in lattice coordinates, where the nominal element spans one unit on each axis.

   paving_point polygon_centre(int64_t X, int64_t Y, int Type) const {
      if (m_params.Layout IS paving_layout::HEXAGON) return { double(X) + ((Y & 1) ? 0.5 : 0.0), double(Y) * 0.75 };
      const double offset = Type ? 0.0 : 0.5;
      return { double(X) + offset, double(Y) + offset };
   }

   double polygon_scale(int Type) const { return Type ? 2.0 * OCTAGON_CUT : 1.0; }

   paving_point polygon_local(const paving_sample &Sample) const {
      const auto centre = polygon_centre(Sample.KeyX, Sample.KeyY, Sample.Parity);
      return { (Sample.QX / m_length - centre.X) * m_length, (Sample.QY / m_thickness - centre.Y) * m_thickness };
   }

   template<class Visitor>
   double visit_polygon_coverage(const paving_sample &Sample, double RX, double RY, Visitor Visit) const {
      const auto local = polygon_local(Sample);
      const auto &owner = Sample.Parity ? m_dot : m_tile;
      if (owner.interior(local) >= std::hypot(RX, RY)) {
         Visit(Sample, 1.0);
         return 1.0;
      }

      paving_sample elements[18];
      double weights[18];
      int count = 0;
      double total = 0.0;
      const int types = (m_params.Layout IS paving_layout::OCTAGON) ? 2 : 1;
      const auto centre = polygon_centre(Sample.KeyX, Sample.KeyY, Sample.Parity);
      // The footprint is at most one nominal tile wide and high, so only adjacent lattice indices can contribute.
      for (int y=-1; y <= 1; ++y) {
         for (int x=-1; x <= 1; ++x) {
            for (int type=0; type < types; ++type) {
               const auto key_x = Sample.KeyX + x, key_y = Sample.KeyY + y;
               const auto other = polygon_centre(key_x, key_y, type);
               const paving_point point { local.X + (centre.X - other.X) * m_length,
                  local.Y + (centre.Y - other.Y) * m_thickness };
               const double scale = polygon_scale(type);
               const double width = m_length * scale, height = m_thickness * scale;
               if ((std::abs(point.X) >= width * 0.5 + RX) or (std::abs(point.Y) >= height * 0.5 + RY)) continue;
               const double weight = (type ? m_dot : m_tile).coverage(point, RX, RY);
               if (weight <= 0.0) continue;

               auto element = Sample;
               element.KeyX = key_x;
               element.KeyY = key_y;
               element.KeyZ = element.Parity = type;
               element.U = std::clamp(point.X / width + 0.5, 0.0, 1.0);
               element.V = std::clamp(point.Y / height + 0.5, 0.0, 1.0);
               elements[count] = element;
               weights[count++] = weight;
               total += weight;
            }
         }
      }

      const double shaped = shape(std::min(total, 1.0));
      if (total > 0.0) {
         for (int i=0; i < count; ++i) Visit(elements[i], weights[i] * (shaped / total));
      }
      return shaped;
   }

   template<class HalfJointFn, class Visitor>
   double visit_polygon_coverage_mapped(const paving_sample &Sample, double RX, double RY,
      HalfJointFn HalfJointOf, Visitor Visit) const {
      const auto local = polygon_local(Sample);
      const auto owner = polygon_for_joint(Sample.Parity, HalfJointOf(Sample));
      if (owner.interior(local) >= std::hypot(RX, RY)) {
         Visit(Sample, 1.0);
         return 1.0;
      }

      paving_sample elements[18];
      double weights[18];
      int count = 0;
      double total = 0.0;
      const int types = (m_params.Layout IS paving_layout::OCTAGON) ? 2 : 1;
      const auto centre = polygon_centre(Sample.KeyX, Sample.KeyY, Sample.Parity);
      for (int y=-1; y <= 1; ++y) {
         for (int x=-1; x <= 1; ++x) {
            for (int type=0; type < types; ++type) {
               const auto key_x = Sample.KeyX + x, key_y = Sample.KeyY + y;
               const auto other = polygon_centre(key_x, key_y, type);
               const paving_point point { local.X + (centre.X - other.X) * m_length,
                  local.Y + (centre.Y - other.Y) * m_thickness };
               const double scale = polygon_scale(type);
               const double width = m_length * scale, height = m_thickness * scale;
               if ((std::abs(point.X) >= width * 0.5 + RX) or (std::abs(point.Y) >= height * 0.5 + RY)) continue;

               auto element = Sample;
               element.KeyX = key_x;
               element.KeyY = key_y;
               element.KeyZ = element.Parity = type;
               const double weight = polygon_for_joint(type, HalfJointOf(element)).coverage(point, RX, RY);
               if (weight <= 0.0) continue;

               element.U = std::clamp(point.X / width + 0.5, 0.0, 1.0);
               element.V = std::clamp(point.Y / height + 0.5, 0.0, 1.0);
               elements[count] = element;
               weights[count++] = weight;
               total += weight;
            }
         }
      }

      const double shaped = shape(std::min(total, 1.0));
      if (total > 0.0) {
         for (int i=0; i < count; ++i) Visit(elements[i], weights[i] * (shaped / total));
      }
      return shaped;
   }

   // Map linear box-filtered coverage through EdgeProfile.

   double shape(double Coverage) const {
      return m_shaped_edge ? std::clamp(paving_ease(m_params.EdgeProfile, Coverage), 0.0, 1.0) : Coverage;
   }

   double rectangle_radius(double Width) const {
      return std::min(m_corner_radius, std::max(0.0, std::min(Width, m_thickness) * 0.5 - m_half_joint));
   }

   double rectangle_radius_for(double Width, double HalfJoint) const {
      return std::min(m_params.CornerRadius, std::max(0.0, std::min(Width, m_thickness) * 0.5 - HalfJoint));
   }

   double element_coverage_for(double Width, double U, double V, double RU, double RV, double HalfJoint) const {
      const double half_joint = std::max(HalfJoint, 0.0);
      if (half_joint >= std::min(Width, m_thickness) * 0.5) return 0.0;
      auto overlap = [half_joint](double Centre, double Size, double Radius) {
         const double first = std::max((half_joint - Centre) / Radius, -1.0);
         const double last = std::min(((Size - Centre) - half_joint) / Radius, 1.0);
         return std::max(0.0, (last - first) * 0.5);
      };

      const double box = overlap(U, Width, RU) * overlap(V, m_thickness, RV);
      const double radius = rectangle_radius_for(Width, half_joint);
      if ((box <= 0.0) or (radius <= 0.0)) return box;
      const double ex = std::min(U, Width - U) - half_joint;
      const double ey = std::min(V, m_thickness - V) - half_joint;
      if ((ex >= radius) or (ey >= radius)) return box;
      const double cx = radius - ex;
      const double cy = radius - ey;
      const double dist = std::hypot(cx, cy);
      const double aa_u = RU * 2.0, aa_v = RV * 2.0;
      const double aa = (dist > 1e-12) ?
         std::hypot((cx / dist) * aa_u, (cy / dist) * aa_v) : std::min(aa_u, aa_v);
      const double arc = std::clamp(((radius - dist) / aa) + 0.5, 0.0, 1.0);
      return std::min(box, arc);
   }

   double element_coverage(double Width, double U, double V, double RU, double RV) const {
      auto overlap = [this](double Centre, double Size, double Radius) {
         const double first = std::max((m_half_joint - Centre) / Radius, -1.0);
         const double last = std::min(((Size - Centre) - m_half_joint) / Radius, 1.0);
         return std::max(0.0, (last - first) * 0.5);
      };

      const double box = overlap(U, Width, RU) * overlap(V, m_thickness, RV);
      const double radius = rectangle_radius(Width);
      if ((box <= 0.0) or (radius <= 0.0)) return box;
      const double ex = std::min(U, Width - U) - m_half_joint;
      const double ey = std::min(V, m_thickness - V) - m_half_joint;
      if ((ex >= radius) or (ey >= radius)) return box;
      const double cx = radius - ex;
      const double cy = radius - ey;
      const double dist = std::hypot(cx, cy);
      const double aa_u = RU * 2.0, aa_v = RV * 2.0;
      const double aa = (dist > 1e-12) ?
         std::hypot((cx / dist) * aa_u, (cy / dist) * aa_v) : std::min(aa_u, aa_v);
      const double arc = std::clamp(((radius - dist) / aa) + 0.5, 0.0, 1.0);
      return std::min(box, arc);
   }

public:
   paving_sampler(const paving_params &Params, double AAX = 1.0, double AAY = 1.0) : m_params(Params) {
      m_length = Params.ElementWidth;
      m_thickness = Params.ElementHeight;
      // EdgeSoftness widens the coverage footprint so that elements blend into joints across a fringe instead of
      // one output pixel.  The footprint is a box filter, so the fringe is a linear ramp centred on the edge.

      const double soft = std::isfinite(Params.EdgeSoftness) ? std::max(Params.EdgeSoftness, 0.0) : 0.0;
      m_aa_x = std::max({ std::abs(AAX), soft, 1e-12 });
      m_aa_y = std::max({ std::abs(AAY), soft, 1e-12 });

      if ((Params.Layout IS paving_layout::BASKET_WEAVE) or (Params.Layout IS paving_layout::HERRINGBONE)) {
         m_ratio = std::max(paving_ratio(Params.ElementWidth, Params.ElementHeight), 1);
         m_thickness = m_length / double(m_ratio);
      }

      m_shaped_edge = Params.EdgeProfile != GEZ::LINEAR;
      m_half_joint = Params.JointWidth * 0.5;
      m_polygonal = (Params.Layout IS paving_layout::HEXAGON) or (Params.Layout IS paving_layout::OCTAGON);
      double min_width = m_length, max_width = m_length;
      if ((Params.Layout IS paving_layout::FLEMISH) or (Params.Layout IS paving_layout::ASHLAR)) min_width *= 0.5;
      if (Params.Layout IS paving_layout::ASHLAR) max_width += m_length * 0.5;
      m_min_size = std::min(min_width, m_thickness);
      if (m_polygonal) init_polygons();
      m_solid_joint = m_polygonal ? (not m_tile.Count and not m_dot.Count) :
         Params.JointWidth >= std::min(max_width, m_thickness);
      if (not m_solid_joint) {
         const double max_radius = (std::min(max_width, m_thickness) * 0.5) - m_half_joint;
         m_corner_radius = std::clamp(Params.CornerRadius, 0.0, std::max(0.0, max_radius));
      }

      if (Params.Layout IS paving_layout::HERRINGBONE) {
         m_wrap_x = int64_t(Params.PeriodX) * 2 * m_ratio;
         m_wrap_y = int64_t(Params.PeriodY) * 2 * m_ratio;
      }
      else {
         m_wrap_x = Params.PeriodX;
         m_wrap_y = Params.PeriodY;
         if ((Params.Layout IS paving_layout::FLEMISH) or (Params.Layout IS paving_layout::HEXAGON)) m_wrap_y *= 2;
      }

      if ((Params.Layout IS paving_layout::RUNNING) and (Params.PeriodY > 0)) {
         m_row_shift = std::llround(double(Params.PeriodY) * Params.RowOffset);
      }
   }

   const paving_params & params() const { return m_params; }
   double length() const { return m_length; }
   double thickness() const { return m_thickness; }
   double corner_radius() const { return m_corner_radius; }
   int ratio() const { return m_ratio; }

   // The pattern-unit translations over which a periodic paving repeats, or zero on an aperiodic axis.

   void period_vector(double &X, double &Y) const {
      double cell_x, cell_y;
      switch (m_params.Layout) {
         case paving_layout::BASKET_WEAVE: cell_x = cell_y = m_length; break;
         case paving_layout::HERRINGBONE:  cell_x = cell_y = 2.0 * m_length; break;
         case paving_layout::FLEMISH: cell_x = 1.5 * m_length; cell_y = 2.0 * m_thickness; break;
         case paving_layout::HEXAGON: cell_x = m_length; cell_y = 1.5 * m_thickness; break;
         default: cell_x = m_length; cell_y = m_thickness; break;
      }
      X = double(m_params.PeriodX) * cell_x;
      Y = double(m_params.PeriodY) * cell_y;
   }

   // Returns true if every pattern position within the given bounds keeps exact element indices.

   bool lattice_fits(double MinX, double MinY, double MaxX, double MaxY) const {
      const double ex = std::max(std::abs(MinX), std::abs(MaxX));
      const double ey = std::max(std::abs(MinY), std::abs(MaxY));
      const double unit = m_polygonal ? m_min_size * 0.75 : m_min_size;
      double extent = std::max(ex, ey) / unit;
      if (m_params.Layout IS paving_layout::RUNNING) {
         extent = std::max(extent, (ex + ((ey / m_thickness) * std::abs(m_params.RowOffset) * m_length)) / m_length);
      }
      return std::isfinite(extent) and (extent < PAVING_LATTICE_LIMIT);
   }

   paving_sample locate(double QX, double QY) const {
      const auto layout = m_params.Layout;
      if (not m_polygonal and (layout != paving_layout::FLEMISH) and (layout != paving_layout::ASHLAR)) {
         return paving_sample_point(layout, m_length, m_thickness, m_ratio, m_params.RowOffset, QX, QY);
      }

      const double x = QX / m_length, y = QY / m_thickness;
      double lx, ly, width = 1.0, height = 1.0;
      paving_sample s { .QX = QX, .QY = QY };
      if (layout IS paving_layout::HEXAGON) {
         s.KeyY = int64_t(std::floor(y / 0.75 + 0.5));
         auto column = [&](int64_t Row) { return int64_t(std::floor(x + ((Row & 1) ? 0.0 : 0.5))); };
         s.KeyX = column(s.KeyY);
         auto centre = polygon_centre(s.KeyX, s.KeyY, 0);
         // The sloping tips cross into the nominal strip of the neighbouring row.
         if (std::abs(y - centre.Y) > 0.5 - std::abs(x - centre.X) * 0.5) {
            s.KeyY += (y > centre.Y) ? 1 : -1;
            s.KeyX = column(s.KeyY);
            centre = polygon_centre(s.KeyX, s.KeyY, 0);
         }
         lx = x - centre.X + 0.5;
         ly = y - centre.Y + 0.5;
      }
      else {
         s.KeyX = int64_t(std::floor(x));
         s.KeyY = int64_t(std::floor(y));
         lx = x - double(s.KeyX);
         ly = y - double(s.KeyY);
         if (layout IS paving_layout::OCTAGON) {
            if (std::abs(lx - 0.5) + std::abs(ly - 0.5) > 1.0 - OCTAGON_CUT) {
               if (lx >= 0.5) ++s.KeyX;
               if (ly >= 0.5) ++s.KeyY;
               s.KeyZ = s.Parity = 1;
               width = height = polygon_scale(1);
               lx = x - double(s.KeyX) + OCTAGON_CUT;
               ly = y - double(s.KeyY) + OCTAGON_CUT;
            }
         }
         else if (layout IS paving_layout::FLEMISH) {
            const double staggered = x - ((s.KeyY & 1) ? 0.75 : 0.0);
            s.KeyX = int64_t(std::floor(staggered / 1.5));
            lx = staggered - double(s.KeyX) * 1.5;
            if (lx >= 1.0) {
               s.KeyZ = 1;
               lx -= 1.0;
               width = 0.5;
            }
         }
         else {
            // A boundary can move no more than a quarter of a nominal width, so only adjacent cells are needed.
            double left = ashlar_boundary(s.KeyX, s.KeyY);
            double right = 1.0 + ashlar_boundary(s.KeyX + 1, s.KeyY);
            if (lx < left) {
               right = left + 1.0;
               left = ashlar_boundary(--s.KeyX, s.KeyY);
               lx += 1.0;
            }
            else if (lx >= right) {
               left = right - 1.0;
               ++s.KeyX;
               right = 1.0 + ashlar_boundary(s.KeyX + 1, s.KeyY);
               lx -= 1.0;
            }
            lx -= left;
            width = right - left;
         }
      }

      s.Width = width * m_length;
      s.LX = std::clamp(lx, 0.0, width) * m_length;
      s.LY = std::clamp(ly, 0.0, height) * m_thickness;
      s.U = std::clamp(lx / width, 0.0, 1.0);
      s.V = std::clamp(ly / height, 0.0, 1.0);
      return s;
   }

   // The seeded hash of the element, with its key wrapped to the period so that repeats share appearance.

   uint64_t element_key(const paving_sample &Sample) const {
      int64_t x = Sample.KeyX, y = Sample.KeyY;
      if (m_wrap_y > 0) {
         const int64_t turns = paving_floor_div(y, m_wrap_y);
         y -= turns * m_wrap_y;
         x += turns * m_row_shift;
      }
      if (m_wrap_x > 0) x = paving_floor_mod(x, m_wrap_x);
      return paving_element_key(m_params.Seed, x, y, Sample.KeyZ);
   }

   // Centre of the element in pattern units, derived directly from its integer keys so every pixel in the element
   // samples the exact same point.

   paving_point element_centre(const paving_sample &Sample) const {
      switch (m_params.Layout) {
         case paving_layout::RUNNING:
            return {
               (double(Sample.KeyX) + (double(Sample.KeyY) * m_params.RowOffset) + 0.5) * m_length,
               (double(Sample.KeyY) + 0.5) * m_thickness
            };

         case paving_layout::BASKET_WEAVE:
            if (Sample.Vertical) {
               return {
                  (double(Sample.KeyX) * m_length) + ((double(Sample.KeyZ) + 0.5) * m_thickness),
                  (double(Sample.KeyY) + 0.5) * m_length
               };
            }
            return {
               (double(Sample.KeyX) + 0.5) * m_length,
               (double(Sample.KeyY) * m_length) + ((double(Sample.KeyZ) + 0.5) * m_thickness)
            };

         case paving_layout::HERRINGBONE:
            if (Sample.Vertical) {
               return {
                  (double(Sample.KeyX) + 0.5) * m_thickness,
                  (double(Sample.KeyY) * m_thickness) + (0.5 * m_length)
               };
            }
            return {
               (double(Sample.KeyX) * m_thickness) + (0.5 * m_length),
               (double(Sample.KeyY) + 0.5) * m_thickness
            };

         case paving_layout::FLEMISH: {
            const double offset = (Sample.KeyY & 1) ? 0.75 : 0.0;
            const double start = offset + (double(Sample.KeyX) * 1.5) + (Sample.KeyZ ? 1.0 : 0.0);
            const double half_w = Sample.KeyZ ? 0.25 : 0.5;
            return { (start + half_w) * m_length, (double(Sample.KeyY) + 0.5) * m_thickness };
         }

         case paving_layout::ASHLAR: {
            const double left = ashlar_boundary(Sample.KeyX, Sample.KeyY);
            const double right = 1.0 + ashlar_boundary(Sample.KeyX + 1, Sample.KeyY);
            return {
               (double(Sample.KeyX) + ((left + right) * 0.5)) * m_length,
               (double(Sample.KeyY) + 0.5) * m_thickness
            };
         }

         case paving_layout::HEXAGON:
         case paving_layout::OCTAGON: {
            const auto c = polygon_centre(Sample.KeyX, Sample.KeyY, Sample.Parity);
            return { c.X * m_length, c.Y * m_thickness };
         }

         case paving_layout::STACK:
         case paving_layout::CHECKER:
         default:
            return { (double(Sample.KeyX) + 0.5) * m_length, (double(Sample.KeyY) + 0.5) * m_thickness };
      }
   }

   paving_variation variation(uint64_t Key, double HueVar, double ChromaVar, double LightVar, double HeightVar) const {
      const double hue_unit = cellular_hash(Key, 1);
      return {
         .Id      = cellular_hash(Key, 0),
         .Hue     = ((hue_unit * 2.0) - 1.0) * HueVar,
         .Chroma  = ((cellular_hash(Key, 2) * 2.0) - 1.0) * ChromaVar,
         .Light   = ((cellular_hash(Key, 3) * 2.0) - 1.0) * LightVar,
         .Height  = ((cellular_hash(Key, 4) * 2.0) - 1.0) * HeightVar,
         .HueUnit = hue_unit
      };
   }

   paving_variation variation(uint64_t Key) const {
      return variation(Key, m_params.HueVariation, m_params.ChromaVariation, m_params.LightVariation,
         m_params.HeightVariation);
   }

   // Signed distance from the rounded element edge into the interior; zero or less inside the joint or corner pocket.

   double interior(const paving_sample &Sample) const {
      if (m_polygonal) return (Sample.Parity ? m_dot : m_tile).interior(polygon_local(Sample));
      const double ex = std::min(Sample.LX, Sample.Width - Sample.LX) - m_half_joint;
      const double ey = std::min(Sample.LY, m_thickness - Sample.LY) - m_half_joint;
      const double radius = rectangle_radius(Sample.Width);
      if ((radius > 0.0) and (ex < radius) and (ey < radius)) {
         return radius - std::hypot(radius - ex, radius - ey);
      }
      return std::min(ex, ey);
   }

   double interior(const paving_sample &Sample, double HalfJoint) const {
      const double half_joint = std::max(HalfJoint, 0.0);
      if (m_polygonal) return polygon_for_joint(Sample.Parity, half_joint).interior(polygon_local(Sample));
      const double min_half = std::min(Sample.Width, m_thickness) * 0.5;
      if (half_joint >= min_half) return -1.0;
      const double ex = std::min(Sample.LX, Sample.Width - Sample.LX) - half_joint;
      const double ey = std::min(Sample.LY, m_thickness - Sample.LY) - half_joint;
      const double radius = rectangle_radius_for(Sample.Width, half_joint);
      if ((radius > 0.0) and (ex < radius) and (ey < radius)) {
         return radius - std::hypot(radius - ex, radius - ey);
      }
      return std::min(ex, ey);
   }

   std::pair<double, double> mapped_coverage_radius() const {
      return { std::min(m_aa_x, m_min_size) * 0.5, std::min(m_aa_y, m_min_size) * 0.5 };
   }

   // Limit the footprint to one shortest element dimension per axis.  Every rectangle it overlaps then
   // contains at least one footprint corner, even at a staggered joint or where the orientation changes.

   std::pair<double, double> coverage_radius() const {
      const double x = std::min(m_aa_x, m_min_size);
      const double y = std::min(m_aa_y, m_min_size);
      if (m_polygonal) return { x * 0.5, y * 0.5 };
      if (((m_half_joint <= 0) and (m_corner_radius <= 0)) or (m_params.JointWidth >= std::max(x, y))) {
         return { 0, 0 };
      }
      return { x * 0.5, y * 0.5 };
   }

   // Report each contributing element and its coverage.  Wide joints only need the element at the pixel centre.

   template<class Visitor>
   double visit_coverage(const paving_sample &Sample, Visitor Visit) const {
      if ((m_params.JointWidth <= 0) and (m_corner_radius <= 0)) {
         Visit(Sample, 1.0);
         return 1.0;
      }
      if (m_solid_joint) return 0.0;

      const auto [rx, ry] = coverage_radius();
      if (m_polygonal) return visit_polygon_coverage(Sample, rx, ry, Visit);
      const double dx = std::min(Sample.LX, Sample.Width - Sample.LX);
      const double dy = std::min(Sample.LY, m_thickness - Sample.LY);
      const double ru = Sample.Vertical ? ry : rx;
      const double rv = Sample.Vertical ? rx : ry;
      const double radius = rectangle_radius(Sample.Width);
      if (rx > 0) {
         if ((dx - m_half_joint >= ru) and (dy - m_half_joint >= rv) and
             ((radius <= 0) or (dx - m_half_joint - ru >= radius) or (dy - m_half_joint - rv >= radius))) {
            Visit(Sample, 1.0);
            return 1.0;
         }

         if ((dx + m_half_joint >= ru) and (dy + m_half_joint >= rv)) {
            const double coverage = shape(element_coverage(Sample.Width, Sample.LX, Sample.LY, ru, rv));
            if (coverage > 0.0) Visit(Sample, coverage);
            return coverage;
         }

         paving_sample seen[4];
         paving_sample found[4];
         double weights[4];
         int count = 0, contributors = 0;
         double coverage = 0.0;
         for (double y : { -ry, ry }) {
            for (double x : { -rx, rx }) {
               auto element = locate(Sample.QX + x, Sample.QY + y);
               auto same = [&](const paving_sample &Other) {
                  return (Other.KeyX IS element.KeyX) and (Other.KeyY IS element.KeyY) and
                     (Other.KeyZ IS element.KeyZ);
               };
               if (std::any_of(seen, seen + count, same)) continue;
               seen[count++] = element;

               // Move from the corner that found this element to the pixel centre in its local coordinates.

               const double u = element.LX - (element.Vertical ? y : x);
               const double v = element.LY - (element.Vertical ? x : y);
               const double weight = element_coverage(element.Width, u, v,
                  element.Vertical ? ry : rx, element.Vertical ? rx : ry);
               if (weight <= 0.0) continue;
               element.U = std::clamp(u / element.Width, 0.0, 1.0);
               element.V = std::clamp(v / m_thickness, 0.0, 1.0);
               found[contributors] = element;
               weights[contributors++] = weight;
               coverage += weight;
            }
         }

         // EdgeProfile shapes the combined coverage, and each element keeps its linear share of the shaped total.

         const double shaped = shape(std::min(coverage, 1.0));
         const double scale = (m_shaped_edge and (coverage > 0.0)) ? shaped / coverage : 1.0;
         for (int i=0; i < contributors; i++) Visit(found[i], weights[i] * scale);
         return shaped;
      }

      // Use the same coverage as the neighbour path.  Only the set of candidate elements changes at the threshold.

      const double x = std::min(m_aa_x, m_min_size);
      const double y = std::min(m_aa_y, m_min_size);
      const double radius_u = (Sample.Vertical ? y : x) * 0.5;
      const double radius_v = (Sample.Vertical ? x : y) * 0.5;
      const double coverage = shape(element_coverage(Sample.Width, Sample.LX, Sample.LY, radius_u, radius_v));
      if (coverage > 0.0) Visit(Sample, coverage);
      return coverage;
   }

   template<class HalfJointFn, class Visitor>
   double visit_coverage_mapped(const paving_sample &Sample, double MinJointWidth, double MaxJointWidth,
      HalfJointFn HalfJointOf, Visitor Visit) const {
      if ((MaxJointWidth <= 0.0) and (m_params.CornerRadius <= 0.0)) {
         Visit(Sample, 1.0);
         return 1.0;
      }

      const auto [rx, ry] = mapped_coverage_radius();
      if (m_polygonal) return visit_polygon_coverage_mapped(Sample, rx, ry, HalfJointOf, Visit);

      const double sample_hj = std::max(HalfJointOf(Sample), 0.0);
      const double dx = std::min(Sample.LX, Sample.Width - Sample.LX);
      const double dy = std::min(Sample.LY, m_thickness - Sample.LY);
      const double ru = Sample.Vertical ? ry : rx;
      const double rv = Sample.Vertical ? rx : ry;
      const double radius = rectangle_radius_for(Sample.Width, sample_hj);

      if ((sample_hj < std::min(Sample.Width, m_thickness) * 0.5) and
          (dx - sample_hj >= ru) and (dy - sample_hj >= rv) and
          ((radius <= 0.0) or (dx - sample_hj - ru >= radius) or (dy - sample_hj - rv >= radius))) {
         Visit(Sample, 1.0);
         return 1.0;
      }

      if (((dx >= ru) and (dy >= rv)) or ((MinJointWidth > 0.0) and (MinJointWidth >= std::max(rx * 2.0, ry * 2.0)))) {
         const double coverage = shape(element_coverage_for(Sample.Width, Sample.LX, Sample.LY, ru, rv, sample_hj));
         if (coverage > 0.0) Visit(Sample, coverage);
         return coverage;
      }

      paving_sample seen[4];
      paving_sample found[4];
      double weights[4];
      int count = 0, contributors = 0;
      double coverage = 0.0;
      for (double y : { -ry, ry }) {
         for (double x : { -rx, rx }) {
            auto element = locate(Sample.QX + x, Sample.QY + y);
            auto same = [&](const paving_sample &Other) {
               return (Other.KeyX IS element.KeyX) and (Other.KeyY IS element.KeyY) and
                  (Other.KeyZ IS element.KeyZ);
            };
            if (std::any_of(seen, seen + count, same)) continue;
            seen[count++] = element;

            const double u = element.LX - (element.Vertical ? y : x);
            const double v = element.LY - (element.Vertical ? x : y);
            const double weight = element_coverage_for(element.Width, u, v,
               element.Vertical ? ry : rx, element.Vertical ? rx : ry, HalfJointOf(element));
            if (weight <= 0.0) continue;
            element.U = std::clamp(u / element.Width, 0.0, 1.0);
            element.V = std::clamp(v / m_thickness, 0.0, 1.0);
            found[contributors] = element;
            weights[contributors++] = weight;
            coverage += weight;
         }
      }

      const double shaped = shape(std::min(coverage, 1.0));
      const double scale = (m_shaped_edge and (coverage > 0.0)) ? shaped / coverage : 1.0;
      for (int i=0; i < contributors; i++) Visit(found[i], weights[i] * scale);
      return shaped;
   }

   double coverage(const paving_sample &Sample) const {
      return visit_coverage(Sample, [](const paving_sample &, double) {});
   }

   // Bevelled height.  HeightOffset is the element's seeded variation.Height.

   double height(const paving_sample &Sample, double HeightOffset) const {
      const double s = interior(Sample);
      if (s <= 0) return m_params.JointHeightValue;
      const double element = m_params.ElementHeightValue + HeightOffset;
      if (m_params.BevelWidth <= 0) return element;
      const double t = paving_ease(m_params.BevelProfile, std::min(s / m_params.BevelWidth, 1.0));
      return std::lerp(m_params.JointHeightValue, element, t);
   }

   double height_mapped(const paving_sample &Sample, double HalfJoint, double BevelWidth, double ElementHeight,
      double JointHeight, double HeightOffset) const {
      const double s = interior(Sample, HalfJoint);
      if (s <= 0) return JointHeight;
      const double element = ElementHeight + HeightOffset;
      if (BevelWidth <= 0) return element;
      const double t = paving_ease(m_params.BevelProfile, std::min(s / BevelWidth, 1.0));
      return std::lerp(JointHeight, element, t);
   }

   // Discrete element ID: the element hash inside elements, zero in joints.

   double id(const paving_sample &Sample, double ElementId) const {
      if ((m_params.JointWidth > 0) and
          (m_solid_joint or (not m_polygonal and (m_params.JointWidth >= std::min(Sample.Width, m_thickness))))) {
         return 0.0;
      }
      return (interior(Sample) >= 0) ? ElementId : 0.0;
   }

   double id_mapped(const paving_sample &Sample, double ElementId, double HalfJoint) const {
      return (interior(Sample, HalfJoint) >= 0.0) ? ElementId : 0.0;
   }
};
