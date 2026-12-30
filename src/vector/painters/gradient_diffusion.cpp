/*********************************************************************************************************************

-CLASS-
GradientDiffusion: Diffusion curves paint server [BETA].

This class is in beta and is not yet fully supported.  It is available for experimentation and feedback.

GradientDiffusion implements diffusion curves, a vector representation for smooth-shaded images (Orzan et al.,
SIGGRAPH 2008).  The client supplies a sparse set of cubic Bezier curves through #Curves, with an independent colour
assigned to each side of every curve.  The colours diffuse outward from the curves until they meet, producing smooth,
organic shading across the fill region; each curve acts simultaneously as a colour source and as a barrier that
prevents the colours of other curves from bleeding across it.

"Left" and "right" are relative to the direction of travel from the curve's start point to its end point, i.e. the
left side is the side pointed to by the normal `(-dy, dx)`.  Colours are interpolated linearly along the length of
each curve from its start colour to its end colour.  Multi-segment curves are expressed as consecutive records that
share endpoints and colours.

The diffusion is evaluated by solving a Poisson equation over a cached raster grid using a residual multigrid solver.
The grid is re-solved only when the curve set or solve parameters change, so static gradients render at full speed
after the first frame.  The @Gradient.Resolution field scales the solve grid's density relative to the rendered pixel
footprint (from 0.25 texels/px at `0.0` to 1.0 texel/px at `1.0`, clamped to 128–2048 texels on the longest axis).

With @Gradient.Interpolation set to `DEFAULT`, the solver uses @Gradient.ColourSpace (sRGB or linear RGB).
`OKLAB` overrides that setting and diffuses perceptual lightness and the two signed colour components.  Both modes
premultiply the colour channels by alpha.  The non-Cartesian modes `OKLCH` and `PIGMENT` are unsupported.

The inherited colour-ramp fields `Stops`, `ColourMap`, `SpreadMethod` and `Colour` are not supported by this class.
All colour information is supplied through #Curves.

-END-

*********************************************************************************************************************/

#include "../gradient_oklab.h"
#include "gradient_diffusion_colour.h"

static void invalidate_diffusion(extGradientDiffusion *Self) noexcept
{
   Self->Fields.clear();
   if (Self->Curves.empty()) {
      Self->FlattenedCurves.clear();
      Self->GeometryHash = 0;
   }
   if (Self->initialised()) Self->modified();
}

//********************************************************************************************************************
// Drop fields that are irrelevant to diffusion gradients.

static ERR GRADIENTDIFFUSION_SET_Colour(extGradientDiffusion *, const std::span<const float> &)
{
   return kt::Log().warning(ERR::UnsupportedField);
}

static ERR GRADIENTDIFFUSION_SET_ColourMap(extGradientDiffusion *, const std::string_view &)
{
   return kt::Log().warning(ERR::UnsupportedField);
}

static ERR GRADIENTDIFFUSION_SET_SpreadMethod(extGradientDiffusion *, VSPREAD)
{
   return kt::Log().warning(ERR::UnsupportedField);
}

static ERR GRADIENTDIFFUSION_SET_Stops(extGradientDiffusion *, const std::span<const GradientStop> &)
{
   return kt::Log().warning(ERR::UnsupportedField);
}

//********************************************************************************************************************

static bool diffusion_record_is_valid(const DiffusionCurveRecord &Record) noexcept
{
   return std::isfinite(Record.Curve.StartX) and std::isfinite(Record.Curve.StartY) and
      std::isfinite(Record.Curve.X1) and std::isfinite(Record.Curve.Y1) and
      std::isfinite(Record.Curve.X2) and std::isfinite(Record.Curve.Y2) and
      std::isfinite(Record.Curve.EndX) and std::isfinite(Record.Curve.EndY) and
      diffusion::valid_colour(Record.LeftStart) and diffusion::valid_colour(Record.LeftEnd) and
      diffusion::valid_colour(Record.RightStart) and diffusion::valid_colour(Record.RightEnd) and
      diffusion::valid_blur(Record.BlurStart) and diffusion::valid_blur(Record.BlurEnd);
}

static DiffusionCurveRecord diffusion_curve_to_record(const DiffusionCurve &Curve)
{
   DiffusionCurveRecord record = {};

   record.Curve.StartX = Curve.p0.x;  record.Curve.StartY = Curve.p0.y;
   record.Curve.X1     = Curve.c0.x;  record.Curve.Y1     = Curve.c0.y;
   record.Curve.X2     = Curve.c1.x;  record.Curve.Y2     = Curve.c1.y;
   record.Curve.EndX   = Curve.p1.x;  record.Curve.EndY   = Curve.p1.y;

   record.LeftStart  = Curve.left_start;
   record.LeftEnd    = Curve.left_end;
   record.RightStart = Curve.right_start;
   record.RightEnd   = Curve.right_end;
   record.BlurStart  = Curve.blur_start;
   record.BlurEnd    = Curve.blur_end;

   return record;
}

static DiffusionCurve record_to_diffusion_curve(const DiffusionCurveRecord &Record)
{
   DiffusionCurve curve;

   curve.p0 = { Record.Curve.StartX, Record.Curve.StartY };
   curve.c0 = { Record.Curve.X1, Record.Curve.Y1 };
   curve.c1 = { Record.Curve.X2, Record.Curve.Y2 };
   curve.p1 = { Record.Curve.EndX, Record.Curve.EndY };

   curve.left_start  = diffusion::clamp_colour(Record.LeftStart);
   curve.left_end    = diffusion::clamp_colour(Record.LeftEnd);
   curve.right_start = diffusion::clamp_colour(Record.RightStart);
   curve.right_end   = diffusion::clamp_colour(Record.RightEnd);
   curve.blur_start  = Record.BlurStart;
   curve.blur_end    = Record.BlurEnd;

   return curve;
}

/*********************************************************************************************************************

-FIELD-
Curves: Defines the diffusion curves, their per-side colours and endpoint blur.

The Curves array defines one or more diffusion curves.  Each !DiffusionCurveRecord carries the cubic Bezier geometry
of one curve segment in its `Curve` member, plus a start and end colour for each side of the curve: `LeftStart`,
`LeftEnd`, `RightStart` and `RightEnd`.  Colours are interpolated linearly along the curve's arc length, and the left
side is the side pointed to by the normal `(-dy, dx)` when travelling from the curve's start to its end.

The coordinate system for curve positions is determined by @Gradient.Units.  Under `BOUNDING_BOX`, normalised curve
coordinates in the range `0 - 1.0` are scaled into the target path's bounds.  Under `USERSPACE`, positions are taken
in viewport coordinates.  Paths sharing the same user-space gradient and viewport sample a common padded field.
Curves outside an individual path can therefore affect its interior.  The path clips the final paint only.

Colour components are clamped to the range `0 - 1.0` at assignment.  Alpha participates in the diffusion, so
transparent constraints are legal.  Degenerate (zero-length) curve segments are skipped during rendering.

`BlurStart` and `BlurEnd` specify non-negative Gaussian standard deviations at the curve endpoints.  Under
`USERSPACE` they use user-space units.  Under `BOUNDING_BOX` they are fractions of the longest axis of the target
bounds.  Both default to zero for a sharp transition.  A negative or non-finite value rejects the entire assignment
and leaves the previous curves unchanged.

The standard deviation varies linearly with arc length between endpoints.  The renderer diffuses these values
from the curve centres, including explicit zeros, and applies a spatially varying Gaussian blur to the sharp
premultiplied colour field.  At crossings the centre samples are averaged by coverage.  The renderer reduces
grid density to accommodate the filter support within 2048 texels per axis.  At minimum density it limits the
rendered standard deviation to the largest value supported by both axes.  The stored endpoints are unchanged.

-END-
*********************************************************************************************************************/

static ERR GRADIENTDIFFUSION_GET_Curves(extGradientDiffusion *Self, std::span<DiffusionCurveRecord> &Array)
{
   thread_local std::vector<DiffusionCurveRecord> records;
   records.clear();

   records.reserve(Self->Curves.size());
   for (auto &curve : Self->Curves) records.push_back(diffusion_curve_to_record(curve));

   Array = std::span<DiffusionCurveRecord>(records.data(), records.size());
   return ERR::Okay;
}

static ERR GRADIENTDIFFUSION_SET_Curves(extGradientDiffusion *Self, std::span<const DiffusionCurveRecord> &Array)
{
   if ((not Array.data()) and (not Array.empty())) return kt::Log().warning(ERR::InvalidValue);

   // Validate all records before mutating state so malformed input leaves existing curves untouched.
   double maximum = 0;
   for (auto &record : Array) {
      if (not diffusion_record_is_valid(record)) return kt::Log().warning(ERR::InvalidValue);

      // A point cannot constrain the field. A closed cubic can still have non-zero length.
      const auto &c = record.Curve;
      if ((c.StartX IS c.X1) and (c.StartX IS c.X2) and (c.StartX IS c.EndX) and
          (c.StartY IS c.Y1) and (c.StartY IS c.Y2) and (c.StartY IS c.EndY)) continue;
      maximum = std::max({ maximum, record.BlurStart, record.BlurEnd });
   }

   Self->MaximumBlur = maximum;
   Self->Curves.clear();
   Self->Curves.reserve(Array.size());
   for (auto &record : Array) Self->Curves.push_back(record_to_diffusion_curve(record));

   invalidate_diffusion(Self);
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR GRADIENTDIFFUSION_SET_Interpolation(extGradientDiffusion *Self, GCI Value)
{
   if ((Value != GCI::DEFAULT) and (Value != GCI::OKLAB)) return kt::Log().warning(ERR::InvalidValue);
   return GRADIENT_SET_Interpolation(Self, Value);
}

/*********************************************************************************************************************
-FIELD-
XMLDef: Returns an SVG compliant XML string that describes the effect.
-END-
*********************************************************************************************************************/

static ERR GRADIENTDIFFUSION_GET_XMLDef(extGradientDiffusion *, std::string &Value)
{
   Value = "diffusionGradient";
   return ERR::Okay;
}

//********************************************************************************************************************
// Convergent Poisson multigrid solver (Orzan et al. SIGGRAPH 2008, section 4, adapted to a cached CPU solve).
//
// The colour constraints and centre-line normal gradients are rasterised into the finest grid in premultiplied float
// RGB or OKLab with alpha.  The solver then computes the discrete
// divergence of the normal-gradient field as the Poisson right-hand side and solves:
//
//    Laplacian(u) = divergence(gradient)    on unconstrained texels (mask == 0)
//    u            = local_constraint        on constrained texels   (mask == 255)
//
// using full-multigrid (FMG) error initialisation followed by residual W-cycles with in-place red-black Gauss-Seidel
// smoothing and exact Galerkin coarse diagonal penalties.  Coarse levels never overwrite fine Dirichlet values or
// average opposing curve colours, so wide single-colour regions converge without drift regardless of resolution.
//
// All state lives in locals or in the owning gradient object, so concurrent solves on different gradient objects
// are safe.

#include "gradient_diffusion_blur.h"

namespace {

constexpr uint64_t DIFFUSION_GEOMETRY_POLICY_VERSION = 1;
constexpr uint64_t DIFFUSION_RASTER_POLICY_VERSION   = 4;
constexpr uint64_t DIFFUSION_OUTPUT_FORMAT_VERSION   = 2;

// Allow two maximum-size fields (64 MiB total) or several smaller targets sharing the same gradient.
constexpr size_t DIFFUSION_MAX_FIELDS = 8;
constexpr size_t DIFFUSION_CACHE_TEXELS = 2 * DIFFUSION_MAX_AXIS * DIFFUSION_MAX_AXIS;

constexpr double DIFFUSION_FLATNESS_TOL     = 0.15;  // Maximum chord error in solve texels
constexpr double DIFFUSION_COS_MAX_TURN     = 0.965; // ~15 degrees maximum tangent rotation per flattened segment
constexpr double DIFFUSION_MAX_SEG_LENGTH   = 4.0;   // Maximum flattened segment length in solve texels
constexpr int    DIFFUSION_MAX_FLATTEN_DEPTH = 10;   // Caps recursion at 1024 segments per cubic
constexpr double DIFFUSION_JOIN_POS_EPS     = 1e-3;  // Endpoint position tolerance for curve joins (texels)
constexpr float  DIFFUSION_JOIN_COLOUR_EPS  = 1e-3f; // Endpoint colour tolerance for joining consecutive curves
constexpr double DIFFUSION_MITER_LIMIT      = 1.5;   // Clamps normal miter extension at sharp joins
constexpr double DIFFUSION_GRADIENT_RADIUS  = 1.0;   // Integer hat-kernel radius for resolution-invariant gradient sum

// Finest-level rasterised gradient and centre-line data.  Freed as soon as the Poisson RHS is computed so peak
// memory at 2048x2048 does not retain both gradient fields and the multigrid hierarchy simultaneously.

struct DiffusionGradientField {
   int width = 0, height = 0;
   #ifndef NDEBUG
   size_t raster_bytes = 0;
   std::vector<uint8_t> centre_mask; // Centre-line coverage for diagnostic dumps only
   #endif
   std::vector<float> grad_x;        // Signed normal-gradient X field, 4 floats per texel
   std::vector<float> grad_y;        // Signed normal-gradient Y field, 4 floats per texel

   bool resize(int Width, int Height) {
      size_t texels = 0;
      if (not diffusion_checked_texels(Width, Height, texels)) return false;
      if (texels > (std::numeric_limits<size_t>::max() / 4)) return false;
      width  = Width;
      height = Height;
      grad_x.assign(texels * 4, 0.0f);
      grad_y.assign(texels * 4, 0.0f);
      return true;
   }

   void clear() {
      grad_x.clear();      grad_x.shrink_to_fit();
      grad_y.clear();      grad_y.shrink_to_fit();
   }
};

inline double diffusion_dist(const agg::point_d &A, const agg::point_d &B)
{
   return std::hypot(B.x - A.x, B.y - A.y);
}

inline uint64_t diffusion_normalise_double_bits(double Value)
{
   return std::bit_cast<uint64_t>((Value IS 0.0) ? 0.0 : Value);
}

inline uint32_t diffusion_normalise_float_bits(float Value)
{
   return std::bit_cast<uint32_t>((Value IS 0.0f) ? 0.0f : Value);
}

// Adaptive De Casteljau flattening in solve-grid space.  Controls chord error, tangent rotation and segment length.

void diffusion_flatten_cubic(const agg::point_d &P0, const agg::point_d &C0, const agg::point_d &C1,
   const agg::point_d &P1, int Depth, std::vector<agg::point_d> &Out)
{
   const double dx = P1.x - P0.x;
   const double dy = P1.y - P0.y;
   const double chord_len = std::hypot(dx, dy);

   bool flat = (Depth >= DIFFUSION_MAX_FLATTEN_DEPTH);
   if (not flat) {
      double d1 = 0.0, d2 = 0.0;
      if (chord_len > 1e-9) {
         const double inv_chord = 1.0 / chord_len;
         d1 = std::abs(((C0.x - P0.x) * dy) - ((C0.y - P0.y) * dx)) * inv_chord;
         d2 = std::abs(((C1.x - P0.x) * dy) - ((C1.y - P0.y) * dx)) * inv_chord;
      }
      else {
         d1 = diffusion_dist(P0, C0);
         d2 = diffusion_dist(P0, C1);
      }

      if ((d1 <= DIFFUSION_FLATNESS_TOL) and (d2 <= DIFFUSION_FLATNESS_TOL) and
          (chord_len <= DIFFUSION_MAX_SEG_LENGTH)) {
         // Verify tangent rotation across the control polygon legs so tight curves are not undersampled.
         auto check_turn = [](double Ax, double Ay, double Bx, double By) -> bool {
            const double la = std::hypot(Ax, Ay);
            const double lb = std::hypot(Bx, By);
            if ((la < 1e-9) or (lb < 1e-9)) return true;
            return (((Ax * Bx) + (Ay * By)) / (la * lb)) >= DIFFUSION_COS_MAX_TURN;
         };

         const double l0x = C0.x - P0.x, l0y = C0.y - P0.y;
         const double l1x = C1.x - C0.x, l1y = C1.y - C0.y;
         const double l2x = P1.x - C1.x, l2y = P1.y - C1.y;

         if (check_turn(l0x, l0y, l1x, l1y) and check_turn(l1x, l1y, l2x, l2y) and
             check_turn(l0x, l0y, l2x, l2y) and check_turn(l0x, l0y, dx, dy) and
             check_turn(l2x, l2y, dx, dy)) {
            flat = true;
         }
      }
   }

   if (flat) {
      if (Out.empty() or (diffusion_dist(Out.back(), P1) > 1e-6)) Out.push_back(P1);
      return;
   }

   const agg::point_d p01((P0.x + C0.x) * 0.5, (P0.y + C0.y) * 0.5);
   const agg::point_d p12((C0.x + C1.x) * 0.5, (C0.y + C1.y) * 0.5);
   const agg::point_d p23((C1.x + P1.x) * 0.5, (C1.y + P1.y) * 0.5);
   const agg::point_d p012((p01.x + p12.x) * 0.5, (p01.y + p12.y) * 0.5);
   const agg::point_d p123((p12.x + p23.x) * 0.5, (p12.y + p23.y) * 0.5);
   const agg::point_d mid((p012.x + p123.x) * 0.5, (p012.y + p123.y) * 0.5);

   diffusion_flatten_cubic(P0, p01, p012, mid, Depth + 1, Out);
   diffusion_flatten_cubic(mid, p123, p23, P1, Depth + 1, Out);
}

// Flatten all non-degenerate curves once into solve-grid space.  Grid coordinates span [0, GridWidth] x
// [0, GridHeight], where texel (ix, iy) covers [ix, ix + 1) x [iy, iy + 1) with centre (ix + 0.5, iy + 0.5).

void diffusion_flatten_curves(const std::vector<DiffusionCurve> &Curves, const TClipRectangle<double> &Rect,
   int GridWidth, int GridHeight, std::vector<DiffusionFlattenedCurve> &Out)
{
   Out.clear();
   Out.reserve(Curves.size());

   const double scale_x = double(GridWidth) / Rect.width();
   const double scale_y = double(GridHeight) / Rect.height();

   std::vector<agg::point_d> raw_points;

   for (size_t ci = 0; ci < Curves.size(); ci++) {
      const auto &curve = Curves[ci];
      const agg::point_d p0((curve.p0.x - Rect.left) * scale_x, (curve.p0.y - Rect.top) * scale_y);
      const agg::point_d c0((curve.c0.x - Rect.left) * scale_x, (curve.c0.y - Rect.top) * scale_y);
      const agg::point_d c1((curve.c1.x - Rect.left) * scale_x, (curve.c1.y - Rect.top) * scale_y);
      const agg::point_d p1((curve.p1.x - Rect.left) * scale_x, (curve.p1.y - Rect.top) * scale_y);

      const double poly_len = diffusion_dist(p0, c0) + diffusion_dist(c0, c1) + diffusion_dist(c1, p1);
      if ((not std::isfinite(poly_len)) or (poly_len < 1e-6)) continue;

      raw_points.clear();
      raw_points.push_back(p0);
      diffusion_flatten_cubic(p0, c0, c1, p1, 0, raw_points);
      if (raw_points.size() < 2) continue;

      double total_len = 0.0;
      std::vector<double> arc_lengths(raw_points.size(), 0.0);
      for (size_t i = 1; i < raw_points.size(); i++) {
         total_len += diffusion_dist(raw_points[i - 1], raw_points[i]);
         arc_lengths[i] = total_len;
      }
      if ((not std::isfinite(total_len)) or (total_len < 1e-6)) continue;

      DiffusionFlattenedCurve flat;
      flat.source_index = ci;
      flat.vertices.resize(raw_points.size());

      const size_t n = raw_points.size();
      for (size_t i = 0; i < n; i++) {
         auto &v = flat.vertices[i];
         v.pos = raw_points[i];
         v.arc_fraction = arc_lengths[i] / total_len;

         double tx = 0.0, ty = 0.0;
         if (i IS 0) {
            tx = raw_points[1].x - raw_points[0].x;
            ty = raw_points[1].y - raw_points[0].y;
         }
         else if (i IS n - 1) {
            tx = raw_points[n - 1].x - raw_points[n - 2].x;
            ty = raw_points[n - 1].y - raw_points[n - 2].y;
         }
         else {
            const double in_dx = raw_points[i].x - raw_points[i - 1].x;
            const double in_dy = raw_points[i].y - raw_points[i - 1].y;
            const double in_len = std::hypot(in_dx, in_dy);

            const double out_dx = raw_points[i + 1].x - raw_points[i].x;
            const double out_dy = raw_points[i + 1].y - raw_points[i].y;
            const double out_len = std::hypot(out_dx, out_dy);

            if (in_len > 1e-12) { tx += in_dx / in_len; ty += in_dy / in_len; }
            if (out_len > 1e-12) { tx += out_dx / out_len; ty += out_dy / out_len; }
            if (std::hypot(tx, ty) < 1e-9) {
               tx = out_dx;
               ty = out_dy;
            }
         }

         const double tlen = std::hypot(tx, ty);
         if (tlen > 1e-12) {
            v.tangent = { tx / tlen, ty / tlen };
            v.normal  = { -v.tangent.y, v.tangent.x };
         }
      }

      Out.push_back(std::move(flat));
   }
}

// Convert straight sRGB endpoints before premultiplication.  Keep signed a and b through the entire Poisson solve.

inline void diffusion_prepare_colour(FRGB Colour, VCS Space, GCI Interpolation, float (&Out)[4])
{
   if (Interpolation IS GCI::OKLAB) {
      const auto lab = oklab::from_linear_rgb(extended_srgb_to_linear(Colour.Red),
         extended_srgb_to_linear(Colour.Green), extended_srgb_to_linear(Colour.Blue));
      Out[0] = float(lab.l * Colour.Alpha);
      Out[1] = float(lab.a * Colour.Alpha);
      Out[2] = float(lab.b * Colour.Alpha);
      Out[3] = Colour.Alpha;
   }
   else diffusion::prepare_rgb(Colour, Space, Out);
}

inline bool diffusion_colours_match(const FRGB &A, const FRGB &B) noexcept
{
   return (std::abs(A.Red - B.Red) <= DIFFUSION_JOIN_COLOUR_EPS) and
      (std::abs(A.Green - B.Green) <= DIFFUSION_JOIN_COLOUR_EPS) and
      (std::abs(A.Blue - B.Blue) <= DIFFUSION_JOIN_COLOUR_EPS) and
      (std::abs(A.Alpha - B.Alpha) <= DIFFUSION_JOIN_COLOUR_EPS);
}

inline bool diffusion_can_join(const DiffusionFlattenedCurve &A, const DiffusionFlattenedCurve &B,
   const std::vector<DiffusionCurve> &Curves) noexcept
{
   if (diffusion_dist(A.vertices.back().pos, B.vertices.front().pos) > DIFFUSION_JOIN_POS_EPS) return false;

   const auto &ca = Curves[A.source_index];
   const auto &cb = Curves[B.source_index];
   if ((not diffusion_colours_match(ca.left_end, cb.left_start)) or
       (not diffusion_colours_match(ca.right_end, cb.right_start))) return false;

   const auto &ta = A.vertices.back().tangent;
   const auto &tb = B.vertices.front().tangent;
   return ((ta.x * tb.x) + (ta.y * tb.y)) > -0.95;
}

inline agg::point_d diffusion_miter_normal(const agg::point_d &NormalA, const agg::point_d &NormalB)
{
   const double nx = NormalA.x + NormalB.x;
   const double ny = NormalA.y + NormalB.y;
   const double len = std::hypot(nx, ny);
   if (len < 1e-9) return NormalA;

   const agg::point_d unit(nx / len, ny / len);
   const double denom = std::max(1e-3, (unit.x * NormalA.x) + (unit.y * NormalA.y));
   const double miter = std::clamp(1.0 / denom, 1.0, DIFFUSION_MITER_LIMIT);
   return agg::point_d(unit.x * miter, unit.y * miter);
}

// Clip the half-open raster bounds in grid space before narrowing potentially distant coordinates to integers.

inline TClipRectangle<int> diffusion_segment_bounds(const agg::point_d &A, const agg::point_d &B,
   double Radius, int Width, int Height)
{
   return {
      int(std::clamp(std::min(A.x, B.x) - Radius, 0.0, double(Width))),
      int(std::clamp(std::min(A.y, B.y) - Radius, 0.0, double(Height))),
      int(std::ceil(std::clamp(std::max(A.x, B.x) + Radius, 0.0, double(Width)))),
      int(std::ceil(std::clamp(std::max(A.y, B.y) + Radius, 0.0, double(Height))))
   };
}

// Rasterise a single colour-lane segment using coverage-aware strip sampling with deterministic overlap resolution.
// Open endpoints use butt caps and interior vertices use capsule joins so bends never open pinholes.

void diffusion_rasterise_colour_segment(const agg::point_d &S0, const agg::point_d &S1,
   const float (&Col0)[4], const float (&Col1)[4], bool StartOpen, bool EndOpen,
   uint32_t ChainID, uint8_t Side, int Width, int Height,
   std::vector<float> &Accum, std::vector<float> &Weight, std::vector<float> &BestCov,
   std::vector<uint32_t> &BestChain, std::vector<uint8_t> &BestSide)
{
   const double dx = S1.x - S0.x;
   const double dy = S1.y - S0.y;
   const double len = std::hypot(dx, dy);
   if ((len < 1e-9) and StartOpen and EndOpen) return;

   // A standalone lane shorter than a texel diagonal can miss every texel centre between its butt caps.
   // Round both ends in this case so the texel nearest the midpoint always receives a constraint.
   if (StartOpen and EndOpen and (len < std::numbers::sqrt2)) StartOpen = EndOpen = false;

   const double tx = (len > 1e-9) ? (dx / len) : 0.0;
   const double ty = (len > 1e-9) ? (dy / len) : 0.0;
   const double nx = -ty;
   const double ny = tx;

   const double r = DIFFUSION_LANE_RADIUS;
   const auto bounds = diffusion_segment_bounds(S0, S1, r, Width, Height);

   for (int iy = bounds.top; iy < bounds.bottom; iy++) {
      const double py = double(iy) + 0.5;
      for (int ix = bounds.left; ix < bounds.right; ix++) {
         const double px = double(ix) + 0.5;
         const double rx = px - S0.x;
         const double ry = py - S0.y;

         double dist = 0.0;
         double alpha = 0.0;
         if (len > 1e-9) {
            const double u = (rx * tx) + (ry * ty);
            if (StartOpen and (u < 0.0)) continue;
            if (EndOpen and (u > len)) continue;

            const double v = (rx * nx) + (ry * ny);
            const double u_clamped = std::clamp(u, 0.0, len);
            dist = std::hypot(u - u_clamped, v);
            alpha = u_clamped / len;
         }
         else {
            dist = std::hypot(rx, ry);
         }

         if (dist >= r) continue;

         const float cov = float(1.0 - (dist / r));
         if (cov <= 0.0f) continue;

         float col[4];
         for (int c = 0; c < 4; c++) col[c] = float(Col0[c] + ((Col1[c] - Col0[c]) * alpha));

         const size_t idx = (size_t(iy) * size_t(Width)) + size_t(ix);
         if (Weight[idx] <= 0.0f) {
            BestChain[idx] = ChainID;
            BestSide[idx]  = Side;
            BestCov[idx]   = cov;
            for (int c = 0; c < 4; c++) Accum[idx * 4 + c] = col[c] * cov;
            Weight[idx] = cov;
         }
         else if ((BestChain[idx] IS ChainID) and (BestSide[idx] IS Side)) {
            for (int c = 0; c < 4; c++) Accum[idx * 4 + c] += col[c] * cov;
            Weight[idx] += cov;
            if (cov > BestCov[idx]) BestCov[idx] = cov;
         }
         else if (cov > (BestCov[idx] + 1e-5f)) {
            BestChain[idx] = ChainID;
            BestSide[idx]  = Side;
            BestCov[idx]   = cov;
            for (int c = 0; c < 4; c++) Accum[idx * 4 + c] = col[c] * cov;
            Weight[idx] = cov;
         }
      }
   }
}

// The unit-radius hat kernel integrates to one across the centre line independently of sub-texel offset.

template <bool RoundShort = false, typename Sample>
void diffusion_rasterise_centre_segment(const agg::point_d &C0, const agg::point_d &C1, bool StartOpen,
   bool EndOpen, int Width, int Height, const Sample &Deposit)
{
   const double dx = C1.x - C0.x;
   const double dy = C1.y - C0.y;
   const double len = std::hypot(dx, dy);
   if (len < 1e-9) return;

   const double tx = dx / len;
   const double ty = dy / len;
   const double nx = -ty;
   const double ny = tx;

   const double r_grad = DIFFUSION_GRADIENT_RADIUS;
   const auto bounds = diffusion_segment_bounds(C0, C1, r_grad, Width, Height);

   // Match the short colour lanes for scalar coverage without extending the signed normal gradient.
   const bool round_caps = RoundShort and StartOpen and EndOpen and (len < std::numbers::sqrt2);

   for (int iy = bounds.top; iy < bounds.bottom; iy++) {
      const double py = double(iy) + 0.5;
      for (int ix = bounds.left; ix < bounds.right; ix++) {
         const double px = double(ix) + 0.5;
         const double rx = px - C0.x;
         const double ry = py - C0.y;
         const double u  = (rx * tx) + (ry * ty);

         // The outgoing segment owns a shared vertex. Project from C1 to test exact diagonal joins.
         if (not round_caps) {
            const double end_u = ((px - C1.x) * tx) + ((py - C1.y) * ty);
            if ((u < 0.0) or (EndOpen ? end_u > 0.0 : end_u >= 0.0)) continue;
         }

         const double v = (rx * nx) + (ry * ny);
         const double u_clamped = std::clamp(u, 0.0, len);
         const double dist = std::hypot(u - u_clamped, v);
         if (dist >= r_grad) continue;

         const size_t idx = (size_t(iy) * size_t(Width)) + size_t(ix);

         const float cov = float(1.0 - (dist / r_grad));
         if (cov <= 0.0f) continue;

         const double alpha = u_clamped / len;
         Deposit(idx, alpha, cov, nx, ny);
      }
   }
}

// Continue an open curve through the guard band when it exits the unpadded domain.  Keep its endpoint normal and
// arc fraction so both colour lanes reach the outer boundary without stretching the ramp on the original curve.

bool diffusion_extend_endpoint(DiffusionVertex &Tip, double Direction, const diffusion::Grid &Grid)
{
   const double edge_x = Grid.pad_x + DIFFUSION_JOIN_POS_EPS;
   const double edge_y = Grid.pad_y + DIFFUSION_JOIN_POS_EPS;
   double dx = Direction * Tip.tangent.x;
   double dy = Direction * Tip.tangent.y;
   const bool exits_x = ((Tip.pos.x <= edge_x) and (dx < -1e-9)) or
      ((Tip.pos.x >= Grid.padded_width() - edge_x) and (dx > 1e-9));
   const bool exits_y = ((Tip.pos.y <= edge_y) and (dy < -1e-9)) or
      ((Tip.pos.y >= Grid.padded_height() - edge_y) and (dy > 1e-9));
   if (not (exits_x or exits_y)) return false;

   // Limit travel along the edge for grazing tangents. At a corner either exit seals the barrier.
   const double major = std::max(std::abs(dx), std::abs(dy));
   if (exits_x and not exits_y) dx = std::copysign(major, dx);
   if (exits_y and not exits_x) dy = std::copysign(major, dy);
   const double edge = std::max(exits_x ? edge_x : 0.0, exits_y ? edge_y : 0.0);
   const double scale = (edge + DIFFUSION_SOURCE_DISTANCE + DIFFUSION_LANE_RADIUS) / major;
   Tip.pos.x += dx * scale;
   Tip.pos.y += dy * scale;
   return true;
}

// Both passes use the same chain ownership, open tips and guard extensions.  Keep only per-curve
// join metadata across the colour solve.

struct DiffusionJoin {
   uint32_t chain = 0;
   bool joined_start = false, joined_end = false;
   agg::point_d start_normal, end_normal;
};

std::vector<DiffusionJoin> diffusion_joins(const std::vector<DiffusionFlattenedCurve> &FlattenedCurves,
   const std::vector<DiffusionCurve> &Curves)
{
   const size_t num_curves = FlattenedCurves.size();
   std::vector<DiffusionJoin> joins(num_curves);
   for (size_t i = 0; i < num_curves; i++) {
      joins[i].start_normal = FlattenedCurves[i].vertices.front().normal;
      joins[i].end_normal   = FlattenedCurves[i].vertices.back().normal;
   }

   uint32_t current_chain = 0;
   size_t chain_begin = 0;
   for (size_t i = 0; i < num_curves; i++) {
      joins[i].chain = current_chain;
      const bool next_joined = (i + 1 < num_curves) and
         diffusion_can_join(FlattenedCurves[i], FlattenedCurves[i + 1], Curves);

      if (next_joined) {
         joins[i].joined_end = true;
         joins[i + 1].joined_start = true;
         const auto miter = diffusion_miter_normal(FlattenedCurves[i].vertices.back().normal,
            FlattenedCurves[i + 1].vertices.front().normal);
         joins[i].end_normal = miter;
         joins[i + 1].start_normal = miter;
      }
      else {
         // Check whether the chain closes back onto its first curve.
         if (diffusion_can_join(FlattenedCurves[i], FlattenedCurves[chain_begin], Curves)) {
            joins[i].joined_end = true;
            joins[chain_begin].joined_start = true;
            const auto miter = diffusion_miter_normal(FlattenedCurves[i].vertices.back().normal,
               FlattenedCurves[chain_begin].vertices.front().normal);
            joins[i].end_normal = miter;
            joins[chain_begin].start_normal = miter;
         }
         current_chain++;
         chain_begin = i + 1;
      }
   }

   return joins;
}

template <typename Segment>
void diffusion_visit_segments(const DiffusionFlattenedCurve &Flat, const DiffusionJoin &Join,
   const diffusion::Grid &Grid, const Segment &Visit)
{
   // Extra segments exist only during rasterisation. Joined ends and interior tips retain their original caps.
   auto start = Flat.vertices.front();
   auto end = Flat.vertices.back();
   const int last = int(Flat.vertices.size()) - 1;
   const bool extend_start = (not Join.joined_start) and diffusion_extend_endpoint(start, -1.0, Grid);
   const bool extend_end = (not Join.joined_end) and diffusion_extend_endpoint(end, 1.0, Grid);
   const int first_seg = extend_start ? -1 : 0;
   const int last_seg = extend_end ? last : last - 1;
   for (int k = first_seg; k <= last_seg; k++) {
      const auto &v0 = (k < 0) ? start : Flat.vertices[k];
      const auto &v1 = (k IS last) ? end : Flat.vertices[k + 1];

      const agg::point_d n0 = (k IS 0) ? Join.start_normal : v0.normal;
      const agg::point_d n1 = (k + 1 IS last) ? Join.end_normal : v1.normal;

      const bool seg_start_open = (k IS first_seg) and (not Join.joined_start);
      const bool seg_end_open   = (k IS last_seg) and (not Join.joined_end);

      Visit(v0, v1, n0, n1, seg_start_open, seg_end_open);
   }
}

// Rasterise the three colour and normal-gradient lanes.

void diffusion_rasterise_constraints(const std::vector<DiffusionFlattenedCurve> &FlattenedCurves,
   const std::vector<DiffusionCurve> &Curves, VCS Space, GCI Interpolation, const diffusion::Grid &Grid,
   const std::vector<DiffusionJoin> &Joins, DiffusionSolverLevel<4> &Level, DiffusionGradientField &Grad)
{
   const size_t num_curves = FlattenedCurves.size();
   if (num_curves IS 0) return;

   // Accumulate directly in the zeroed solution buffer and normalise it in place before solving.
   const size_t texels = size_t(Level.width) * size_t(Level.height);
   auto &accum = Level.solution;
   std::vector<float> weight(texels, 0.0f);
   std::vector<float> best_cov(texels, 0.0f);
   std::vector<uint32_t> best_chain(texels, 0);
   std::vector<uint8_t> best_side(texels, 0);

   #ifndef NDEBUG
   // The live grid buffers peak here with diagnostic image dumps disabled.
   Grad.raster_bytes = sizeof(float) * (Level.solution.capacity() + Level.rhs.capacity() +
      Level.row_max.capacity() + Grad.grad_x.capacity() + Grad.grad_y.capacity() + weight.capacity() +
      best_cov.capacity()) + sizeof(uint32_t) * best_chain.capacity() + Level.mask.capacity() +
      best_side.capacity() + Grad.centre_mask.capacity();
   #endif

   for (size_t i = 0; i < num_curves; i++) {
      const auto &flat = FlattenedCurves[i];
      const auto &curve = Curves[flat.source_index];

      float left_start[4], left_end[4], right_start[4], right_end[4];
      diffusion_prepare_colour(curve.left_start, Space, Interpolation, left_start);
      diffusion_prepare_colour(curve.left_end, Space, Interpolation, left_end);
      diffusion_prepare_colour(curve.right_start, Space, Interpolation, right_start);
      diffusion_prepare_colour(curve.right_end, Space, Interpolation, right_end);

      diffusion_visit_segments(flat, Joins[i], Grid, [&](const auto &V0, const auto &V1,
         const auto &N0, const auto &N1, bool StartOpen, bool EndOpen) {
         float l0[4], l1[4], r0[4], r1[4];
         diffusion::interpolate(left_start, left_end, V0.arc_fraction, l0);
         diffusion::interpolate(left_start, left_end, V1.arc_fraction, l1);
         diffusion::interpolate(right_start, right_end, V0.arc_fraction, r0);
         diffusion::interpolate(right_start, right_end, V1.arc_fraction, r1);

         const agg::point_d left_p0(V0.pos.x + (N0.x * DIFFUSION_SOURCE_DISTANCE),
            V0.pos.y + (N0.y * DIFFUSION_SOURCE_DISTANCE));
         const agg::point_d left_p1(V1.pos.x + (N1.x * DIFFUSION_SOURCE_DISTANCE),
            V1.pos.y + (N1.y * DIFFUSION_SOURCE_DISTANCE));

         const agg::point_d right_p0(V0.pos.x - (N0.x * DIFFUSION_SOURCE_DISTANCE),
            V0.pos.y - (N0.y * DIFFUSION_SOURCE_DISTANCE));
         const agg::point_d right_p1(V1.pos.x - (N1.x * DIFFUSION_SOURCE_DISTANCE),
            V1.pos.y - (N1.y * DIFFUSION_SOURCE_DISTANCE));

         diffusion_rasterise_colour_segment(left_p0, left_p1, l0, l1, StartOpen, EndOpen,
            Joins[i].chain, 1, Level.width, Level.height, accum, weight, best_cov, best_chain, best_side);
         diffusion_rasterise_colour_segment(right_p0, right_p1, r0, r1, StartOpen, EndOpen,
            Joins[i].chain, 0, Level.width, Level.height, accum, weight, best_cov, best_chain, best_side);
         diffusion_rasterise_centre_segment(V0.pos, V1.pos, StartOpen, EndOpen, Level.width, Level.height,
            [&](size_t Index, double Alpha, float Coverage, double NX, double NY) {
               #ifndef NDEBUG
               if ((not Grad.centre_mask.empty()) and (Coverage > 1.0 - DIFFUSION_LANE_RADIUS)) {
                  Grad.centre_mask[Index] = 1;
               }
               #endif
               for (int c = 0; c < 4; c++) {
                  const float left  = float(l0[c] + ((l1[c] - l0[c]) * Alpha));
                  const float right = float(r0[c] + ((r1[c] - r0[c]) * Alpha));
                  Grad.grad_x[Index * 4 + c] += (left - right) * float(NX) * Coverage;
                  Grad.grad_y[Index * 4 + c] += (left - right) * float(NY) * Coverage;
               }
            });
      });
   }

   for (size_t i = 0; i < texels; i++) {
      if (weight[i] > 0.0f) {
         const float inv = 1.0f / weight[i];
         for (int c = 0; c < 4; c++) accum[i * 4 + c] *= inv;
         Level.mask[i] = 255;
      }
   }
}

// Compute the discrete Poisson right-hand side div(grad) on unconstrained texels using central differences.
// Matches the Laplacian sign convention (u_l + u_r + u_t + u_b - 4*u = div(grad)).

void diffusion_compute_divergence(const DiffusionGradientField &Grad, DiffusionSolverLevel<4> &Level)
{
   const int width  = Level.width;
   const int height = Level.height;

   diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
      for (int y = StartY; y < EndY; y++) {
         const size_t row = size_t(y) * size_t(width);
         const size_t row_prev = (y > 0) ? (size_t(y - 1) * size_t(width)) : 0;
         const size_t row_next = (y + 1 < height) ? (size_t(y + 1) * size_t(width)) : 0;

         for (int x = 0; x < width; x++) {
            const size_t idx = row + size_t(x);
            const size_t out = idx * 4;
            if (Level.mask[idx] IS 255) {
               for (int c = 0; c < 4; c++) Level.rhs[out + c] = 0.0f;
               continue;
            }

            const size_t idx_l = (x > 0) ? ((row + size_t(x - 1)) * 4) : 0;
            const size_t idx_r = (x + 1 < width) ? ((row + size_t(x + 1)) * 4) : 0;
            const size_t idx_t = (y > 0) ? ((row_prev + size_t(x)) * 4) : 0;
            const size_t idx_b = (y + 1 < height) ? ((row_next + size_t(x)) * 4) : 0;

            for (int c = 0; c < 4; c++) {
               const float gx_l = (x > 0) ? Grad.grad_x[idx_l + c] : 0.0f;
               const float gx_r = (x + 1 < width) ? Grad.grad_x[idx_r + c] : 0.0f;
               const float gy_t = (y > 0) ? Grad.grad_y[idx_t + c] : 0.0f;
               const float gy_b = (y + 1 < height) ? Grad.grad_y[idx_b + c] : 0.0f;
               Level.rhs[out + c] = 0.5f * ((gx_r - gx_l) + (gy_b - gy_t));
            }
         }
      }
   });
}

#ifndef NDEBUG
// Debug-only field dump helper.  Active only when KOTUKU_DIFFUSION_DUMP_DIR is set in the environment, so normal
// Debug runs incur zero I/O overhead.

inline bool diffusion_debug_dump_enabled() noexcept
{
   const char *dir = std::getenv("KOTUKU_DIFFUSION_DUMP_DIR");
   return dir and dir[0];
}

void diffusion_dump_pgm(const std::string &Path, const std::vector<uint8_t> &Mask, int Width, int Height)
{
   FILE *fp = std::fopen(Path.c_str(), "wb");
   if (not fp) return;

   std::fprintf(fp, "P5\n%d %d\n255\n", Width, Height);
   std::vector<uint8_t> row(size_t(Width), 0);
   for (int y = 0; y < Height; y++) {
      for (int x = 0; x < Width; x++) {
         row[x] = Mask[(size_t(y) * size_t(Width)) + size_t(x)] ? 255 : 0;
      }
      std::fwrite(row.data(), 1, row.size(), fp);
   }
   std::fclose(fp);
}

void diffusion_dump_ppm(const std::string &Path, const std::vector<float> &Field, int Width, int Height, bool Signed)
{
   FILE *fp = std::fopen(Path.c_str(), "wb");
   if (not fp) return;

   std::fprintf(fp, "P6\n%d %d\n255\n", Width, Height);
   std::vector<uint8_t> row(size_t(Width) * 3);
   for (int y = 0; y < Height; y++) {
      for (int x = 0; x < Width; x++) {
         const size_t idx = ((size_t(y) * size_t(Width)) + size_t(x)) * 4;
         for (int c = 0; c < 3; c++) {
            const float val = Signed ? ((Field[idx + c] * 0.5f) + 0.5f) : Field[idx + c];
            row[(size_t(x) * 3) + size_t(c)] = uint8_t(std::clamp(int(std::lround(val * 255.0f)), 0, 255));
         }
      }
      std::fwrite(row.data(), 1, row.size(), fp);
   }
   std::fclose(fp);
}

void diffusion_maybe_dump_debug(const DiffusionSolverLevel<4> &Finest, const DiffusionGradientField &Grad,
   const std::vector<float> &Constraints)
{
   const char *dir = std::getenv("KOTUKU_DIFFUSION_DUMP_DIR");
   if ((not dir) or (not dir[0])) return;

   std::string base(dir);
   if (base.back() != '/') base.push_back('/');

   diffusion_dump_ppm(base + "diffusion_constraints_colour.ppm", Constraints, Finest.width, Finest.height, false);
   diffusion_dump_pgm(base + "diffusion_constraints_mask.pgm", Finest.mask, Finest.width, Finest.height);
   if (not Grad.centre_mask.empty()) {
      diffusion_dump_pgm(base + "diffusion_centre_mask.pgm", Grad.centre_mask, Finest.width, Finest.height);
   }
   if (not Grad.grad_x.empty()) {
      diffusion_dump_ppm(base + "diffusion_gradient_x.ppm", Grad.grad_x, Finest.width, Finest.height, true);
      diffusion_dump_ppm(base + "diffusion_gradient_y.ppm", Grad.grad_y, Finest.width, Finest.height, true);
   }
   diffusion_dump_ppm(base + "diffusion_solved.ppm", Finest.solution, Finest.width, Finest.height, false);
}

void diffusion_dump_scalar(const char *Name, const std::vector<float> &Values, const diffusion::Grid &Grid)
{
   if (not diffusion_debug_dump_enabled()) return;
   std::string path = std::string(std::getenv("KOTUKU_DIFFUSION_DUMP_DIR")) + "/" + Name;
   FILE *fp = std::fopen(path.c_str(), "wb");
   if (not fp) return;

   std::fprintf(fp, "P5\n# sigma scale %.17g\n%d %d\n255\n", Grid.cap, Grid.padded_width(), Grid.padded_height());
   for (float value : Values) std::fputc(int(std::clamp(value, 0.0f, 1.0f) * 255 + 0.5f), fp);
   std::fclose(fp);
}
#endif

// Constrain the scalar at the centre line only, independently of colour coverage and divergence.

int diffusion_solve_blur(const std::vector<DiffusionFlattenedCurve> &FlattenedCurves,
   const std::vector<DiffusionCurve> &Curves, const std::vector<DiffusionJoin> &Joins,
   const diffusion::Grid &Grid, std::vector<float> &Solution)
{
   std::vector<DiffusionSolverLevel<1>> pyramid(1);
   auto &level = pyramid.front();
   if (not level.resize(Grid.padded_width(), Grid.padded_height())) return -1;

   for (size_t i = 0; i < FlattenedCurves.size(); i++) {
      const auto &flat = FlattenedCurves[i];
      const auto &curve = Curves[flat.source_index];
      diffusion_visit_segments(flat, Joins[i], Grid, [&](const auto &V0, const auto &V1,
         const auto &, const auto &, bool StartOpen, bool EndOpen) {
         diffusion_rasterise_centre_segment<true>(V0.pos, V1.pos, StartOpen, EndOpen, level.width, level.height,
            [&](size_t Index, double Alpha, float Coverage, double, double) {
               const double fraction = std::lerp(V0.arc_fraction, V1.arc_fraction, Alpha);
               diffusion::add_constraint(level, Index, Coverage, curve.blur_start, curve.blur_end, fraction, Grid.cap);
            });
      });
   }

   #ifndef NDEBUG
   diffusion_dump_scalar("diffusion_blur_coverage.pgm", level.rhs, Grid);
   #endif
   float uniform;
   const bool positive = diffusion::fix_constraints(level, &uniform);
   #ifndef NDEBUG
   diffusion_dump_scalar("diffusion_blur_fixed.pgm", level.solution, Grid);
   #endif
   if (not positive) {
      #ifndef NDEBUG
      diffusion_dump_scalar("diffusion_blur_solved.pgm", level.solution, Grid);
      #endif
      return 0;
   }

   int cycles = 0;
   if (uniform > 0) {
      // Constant Dirichlet data and a zero RHS give a constant solution, including at the outer boundary.
      std::fill(level.solution.begin(), level.solution.end(), uniform);
   }
   else {
      cycles = diffusion_solve_multigrid(pyramid);
      if (cycles < 0) return -1;
      for (auto &value : pyramid.front().solution) {
         if (not std::isfinite(value)) return -1;
         value = std::clamp(value, 0.0f, 1.0f);
      }
   }
   Solution = std::move(pyramid.front().solution);
   #ifndef NDEBUG
   diffusion_dump_scalar("diffusion_blur_solved.pgm", Solution, Grid);
   #endif
   return cycles;
}

// Convert straight OKLab to gamut-mapped linear RGB before filtering.  In every space, clamp
// the solved colour to its premultiplied range and discard colour at zero alpha.

inline void diffusion_prepare_output(float *Sample, bool OKLab)
{
   const float alpha = std::clamp(Sample[3], 0.0f, 1.0f);
   if (OKLab and (alpha > 0.0f)) {
      const double scale = (Sample[3] IS 1.0f) ? 1.0 : (1.0 / Sample[3]);
      const auto rgb = map_oklab_to_linear_rgb({ Sample[0] * scale, Sample[1] * scale, Sample[2] * scale }, alpha);
      Sample[0] = float(rgb.r * alpha);
      Sample[1] = float(rgb.g * alpha);
      Sample[2] = float(rgb.b * alpha);
   }
   for (int c = 0; c < 3; c++) Sample[c] = std::clamp(Sample[c], 0.0f, alpha);
   Sample[3] = alpha;
}

// Stage fingerprints: geometry key is independent of endpoint colours and colour space, so palette-only edits
// reuse the cached flattened curve geometry.

uint64_t diffusion_geometry_fingerprint(const std::vector<DiffusionCurve> &Curves, VUNIT Units,
   int GridWidth, int GridHeight, const TClipRectangle<double> &Rect)
{
   uint64_t hash = 0xcbf29ce484222325ULL;
   auto mix = [&hash](uint64_t Value) {
      hash ^= Value;
      hash *= 0x100000001b3ULL;
      // Fold high bits down so pairs of coordinate sign changes cannot cancel in the next XOR.
      hash ^= hash >> 32;
   };

   mix(DIFFUSION_GEOMETRY_POLICY_VERSION);
   mix(uint64_t(int(Units)));
   mix(uint64_t(GridWidth));
   mix(uint64_t(GridHeight));
   mix(diffusion_normalise_double_bits(Rect.left));
   mix(diffusion_normalise_double_bits(Rect.top));
   mix(diffusion_normalise_double_bits(Rect.width()));
   mix(diffusion_normalise_double_bits(Rect.height()));

   mix(Curves.size());
   for (auto &curve : Curves) {
      mix(diffusion_normalise_double_bits(curve.p0.x)); mix(diffusion_normalise_double_bits(curve.p0.y));
      mix(diffusion_normalise_double_bits(curve.c0.x)); mix(diffusion_normalise_double_bits(curve.c0.y));
      mix(diffusion_normalise_double_bits(curve.c1.x)); mix(diffusion_normalise_double_bits(curve.c1.y));
      mix(diffusion_normalise_double_bits(curve.p1.x)); mix(diffusion_normalise_double_bits(curve.p1.y));
   }

   return hash;
}

uint64_t diffusion_colour_fingerprint(uint64_t GeometryHash, const std::vector<DiffusionCurve> &Curves,
   VCS ColourSpace, GCI Interpolation)
{
   uint64_t hash = 0xcbf29ce484222325ULL;
   auto mix = [&hash](uint64_t Value) {
      hash ^= Value;
      hash *= 0x100000001b3ULL;
   };

   mix(DIFFUSION_RASTER_POLICY_VERSION);
   mix(GeometryHash);
   mix(uint64_t(int(ColourSpace)));
   mix(uint64_t(int(Interpolation)));
   mix(Curves.size());

   for (auto &curve : Curves) {
      for (auto colour : { &curve.left_start, &curve.left_end, &curve.right_start, &curve.right_end }) {
         mix(diffusion_normalise_float_bits(colour->Red));
         mix(diffusion_normalise_float_bits(colour->Green));
         mix(diffusion_normalise_float_bits(colour->Blue));
         mix(diffusion_normalise_float_bits(colour->Alpha));
      }
   }

   return hash;
}

uint64_t diffusion_output_fingerprint(uint64_t ColourHash, uint64_t BlurHash)
{
   uint64_t hash = 0xcbf29ce484222325ULL;
   hash ^= DIFFUSION_OUTPUT_FORMAT_VERSION;
   hash *= 0x100000001b3ULL;
   hash ^= BlurHash;
   hash *= 0x100000001b3ULL;
   hash ^= ColourHash;
   hash *= 0x100000001b3ULL;
   return hash;
}

} // namespace

//********************************************************************************************************************
// Reuse exact solves across targets with different pixel footprints or user-space bounds.  Only the most recent
// solve needs flattened geometry, as cache hits go straight to bilinear sampling of the premultiplied rgba16 field.

std::span<agg::rgba16> extGradientDiffusion::get_field(const diffusion::Grid &Grid,
   const TClipRectangle<double> &SolveRect)
{
   const int width = Grid.padded_width(), height = Grid.padded_height();
   size_t texels = 0;
   if (not diffusion_checked_texels(width, height, texels)) return {};

   const double rect_w = SolveRect.width();
   const double rect_h = SolveRect.height();
   if ((not std::isfinite(SolveRect.left)) or (not std::isfinite(SolveRect.top)) or
       (not std::isfinite(rect_w)) or (not std::isfinite(rect_h)) or
       (rect_w <= 0.0) or (rect_h <= 0.0)) return {};

   const uint64_t geom_hash   = diffusion_geometry_fingerprint(Curves, Units, width, height, SolveRect);
   const uint64_t colour_hash = diffusion_colour_fingerprint(geom_hash, Curves, ColourSpace, Interpolation);
   const uint64_t blur_hash   = Grid.cap > 0 ? diffusion::blur_fingerprint(geom_hash, Grid, Curves) : 0;
   const uint64_t output_hash = diffusion_output_fingerprint(colour_hash, blur_hash);

   #ifndef NDEBUG
   const bool profile = std::getenv("KOTUKU_DIFFUSION_PROFILE") != nullptr;
   using Clock = std::chrono::steady_clock;
   auto start = profile ? Clock::now() : Clock::time_point{};
   auto elapsed = [&]() {
      if (not profile) return 0.0;
      const auto now = Clock::now();
      const auto ms = std::chrono::duration<double, std::milli>(now - start).count();
      start = now;
      return ms;
   };
   #endif

   size_t total_texels = texels;
   for (auto it = Fields.begin(); it != Fields.end(); ++it) {
      if ((it->hash IS output_hash) and (it->width IS width) and (it->height IS height)) {
         Fields.splice(Fields.begin(), Fields, it);
         #ifndef NDEBUG
         if (profile) std::fprintf(stderr, "diffusion %dx%d hit fields=%zu\n", width, height, Fields.size());
         #endif
         return it->pixels;
      }
      total_texels += it->pixels.size();
   }

   // Evict before allocating the solver's scratch buffers to keep peak memory down.
   while ((Fields.size() >= DIFFUSION_MAX_FIELDS) or (total_texels > DIFFUSION_CACHE_TEXELS)) {
      total_texels -= Fields.back().pixels.size();
      Fields.pop_back();
   }

   const bool flatten = geom_hash != GeometryHash;
   if (flatten) {
      diffusion_flatten_curves(Curves, SolveRect, width, height, FlattenedCurves);
      GeometryHash = geom_hash;
   }
   const auto joins = diffusion_joins(FlattenedCurves, Curves);

   // Move only the finest solution out of this scope.  The scalar hierarchy never overlaps colour scratch.
   std::vector<float> sharp;
   int colour_cycles = 0;
   #ifndef NDEBUG
   const double geometry_ms = elapsed();
   double raster_ms;
   size_t peak;
   #endif
   {
      std::vector<DiffusionSolverLevel<4>> pyramid(1);
      DiffusionGradientField grad;
      if ((not pyramid[0].resize(width, height)) or (not grad.resize(width, height))) return {};
      #ifndef NDEBUG
      const bool dump = diffusion_debug_dump_enabled();
      if (dump) grad.centre_mask.resize(texels);
      #endif
      diffusion_rasterise_constraints(FlattenedCurves, Curves, ColourSpace, Interpolation, Grid, joins,
         pyramid[0], grad);

      #ifndef NDEBUG
      std::vector<float> constraints;
      if (dump) constraints = pyramid[0].solution;
      #endif
      const auto &mask = pyramid[0].mask;
      const bool constrained = std::find(mask.begin(), mask.end(), 255) != mask.end();
      if (constrained) diffusion_compute_divergence(grad, pyramid[0]);

      #ifndef NDEBUG
      peak = grad.raster_bytes;
      raster_ms = elapsed();
      if (not dump) grad.clear();
      #else
      grad.clear();
      #endif
      if (constrained) {
         colour_cycles = diffusion_solve_multigrid(pyramid);
         if (colour_cycles < 0) return {};
      }
      #ifndef NDEBUG
      if (dump) diffusion_maybe_dump_debug(pyramid[0], grad, constraints);
      #endif
      sharp = std::move(pyramid[0].solution);
   }

   #ifndef NDEBUG
   const double colour_ms = elapsed();
   #endif
   std::vector<float> blur;
   int scalar_cycles = 0;
   if (Grid.cap > 0) {
      scalar_cycles = diffusion_solve_blur(FlattenedCurves, Curves, joins, Grid, blur);
      if (scalar_cycles < 0) return {};
   }

   // Preserve the single conversion and quantisation pass for sharp fields.  For a blurred field,
   // prepare the same floats in place and quantise only after variance interpolation.
   #ifndef NDEBUG
   const double scalar_ms = elapsed();
   #endif
   DiffusionField field { output_hash, width, height, {} };
   field.pixels.resize(texels);
   auto write = [&](size_t Index, const float *Sample) {
      field.pixels[Index] = agg::rgba16(agg::uround(Sample[0] * 65535.0), agg::uround(Sample[1] * 65535.0),
         agg::uround(Sample[2] * 65535.0), agg::uround(Sample[3] * 65535.0));
   };
   const bool oklab = Interpolation IS GCI::OKLAB;
   diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
      for (size_t i = size_t(StartY) * width; i < size_t(EndY) * width; i++) {
         float *sample = sharp.data() + 4 * i;
         diffusion_prepare_output(sample, oklab);
         if (blur.empty()) write(i, sample);
      }
   });

   int passes = 0;
   if (not blur.empty()) {
      passes = diffusion::reblur({ width, height, 1, 1, std::move(sharp) }, blur, Grid, write);
      if (passes < 0) return {};
   }

   Fields.push_front(std::move(field));
   #ifndef NDEBUG
   if (profile) {
      std::fprintf(stderr, "diffusion %dx%d flatten=%d stages(ms)=%.2f/%.2f/%.2f/%.2f/%.2f "
         "cycles=%d/%d scalar=%d passes=%d peak_grid=%zu retained=%zu cap=%.12g\n",
         width, height, int(flatten), geometry_ms, raster_ms, colour_ms, scalar_ms, elapsed(),
         colour_cycles, scalar_cycles, int(Grid.cap > 0), passes, peak, total_texels * sizeof(agg::rgba16), Grid.cap);
   }
   #endif
   return Fields.front().pixels;
}

//********************************************************************************************************************

#include "gradient_diffusion_def.cpp"

static const FieldArray clGradientDiffusionFields[] = {
   // Inherited fields
   { "Colour",        FDF_SYSTEM|FDF_VIRTUAL|FD_FLOAT|FDF_ARRAY|FD_RW|FDF_PURE, nullptr, GRADIENTDIFFUSION_SET_Colour },
   { "ColourMap",     FDF_SYSTEM|FDF_VIRTUAL|FDF_CPPSTRING|FDF_W|FDF_PURE, nullptr, GRADIENTDIFFUSION_SET_ColourMap },
   { "SpreadMethod",  FDF_SYSTEM|FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW, nullptr,
      GRADIENTDIFFUSION_SET_SpreadMethod, &clGradientSpreadMethod },
   { "Stops",         FDF_SYSTEM|FDF_VIRTUAL|FDF_ARRAY|FDF_STRUCT|FDF_RW|FDF_PURE, nullptr,
      GRADIENTDIFFUSION_SET_Stops, "GradientStop" },
   { "Interpolation", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENTDIFFUSION_SET_Interpolation,
      &clGradientInterpolation },
   // Diffusion fields
   { "Curves",        FDF_VIRTUAL|FDF_VECTOR|FDF_STRUCT|FDF_RW|FDF_PURE, GRADIENTDIFFUSION_GET_Curves,
      GRADIENTDIFFUSION_SET_Curves, "DiffusionCurveRecord" },
   { "XMLDef",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, GRADIENTDIFFUSION_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_gradient_diffusion(void)
{
   clGradientDiffusion = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::GRADIENT),
      fl::ClassID(CLASSID::GRADIENTDIFFUSION),
      fl::Name("GradientDiffusion"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clGradientDiffusionActions),
      fl::Fields(clGradientDiffusionFields),
      fl::Size(sizeof(extGradientDiffusion)),
      fl::Path(MOD_PATH));

   return clGradientDiffusion ? ERR::Okay : ERR::AddClass;
}
