/*********************************************************************************************************************

-CLASS-
GradientDiffusion: Diffusion curves paint server.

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

#include "../../link/simd.h"
#include "../gradient_oklab.h"
#include "gradient_diffusion_blur.h"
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

static bool diffusion_record_is_valid(const DiffusionCurveRecord &Record) noexcept
{
   return diffusion::valid_curve(Record.Curve) and
      diffusion::valid_colour(Record.LeftStart) and diffusion::valid_colour(Record.LeftEnd) and
      diffusion::valid_colour(Record.RightStart) and diffusion::valid_colour(Record.RightEnd) and
      diffusion::valid_blur(Record.BlurStart) and diffusion::valid_blur(Record.BlurEnd);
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

The C++ getter returns a read-only view of the curve records.  Keep the gradient locked while using the view.
Assigning #Curves invalidates the view.

-END-
*********************************************************************************************************************/

static ERR GRADIENTDIFFUSION_GET_Curves(extGradientDiffusion *Self, std::span<const DiffusionCurveRecord> &Array)
{
   Array = Self->Curves;
   return ERR::Okay;
}

static ERR GRADIENTDIFFUSION_SET_Curves(extGradientDiffusion *Self, std::span<const DiffusionCurveRecord> &Array)
{
   if ((not Array.data()) and (not Array.empty())) return kt::Log().warning(ERR::InvalidValue);

   // Validate all records before mutating state so malformed input leaves existing curves untouched.
   double maximum = 0;
   for (auto &record : Array) {
      if (not diffusion_record_is_valid(record)) return kt::Log().warning(ERR::InvalidValue);

      if (diffusion::is_zero_curve(record.Curve)) continue;
      maximum = std::max({ maximum, record.BlurStart, record.BlurEnd });
   }

   // Hash the stored records once.  Keep geometry independent of palette and blur edits.
   diffusion::FieldFingerprint geometry, colour, blur;
   geometry.mix(Array.size());
   colour.mix(Array.size());
   blur.mix(Array.size());
   assign_gradient_records(Self->Curves, Array);
   for (auto &record : Self->Curves) {
      record.LeftStart  = diffusion::clamp_colour(record.LeftStart);
      record.LeftEnd    = diffusion::clamp_colour(record.LeftEnd);
      record.RightStart = diffusion::clamp_colour(record.RightStart);
      record.RightEnd   = diffusion::clamp_colour(record.RightEnd);

      const auto &curve = record.Curve;
      geometry.number(curve.StartX); geometry.number(curve.StartY);
      geometry.number(curve.X1); geometry.number(curve.Y1);
      geometry.number(curve.X2); geometry.number(curve.Y2);
      geometry.number(curve.EndX); geometry.number(curve.EndY);

      for (auto stop : { &record.LeftStart, &record.LeftEnd, &record.RightStart, &record.RightEnd }) {
         colour.number(stop->Red);
         colour.number(stop->Green);
         colour.number(stop->Blue);
         colour.number(stop->Alpha);
      }
      blur.number(record.BlurStart);
      blur.number(record.BlurEnd);
   }

   Self->CurveGeomHash   = geometry.value;
   Self->CurveColourHash = colour.value;
   Self->CurveBlurHash   = blur.value;
   Self->MaximumBlur     = maximum;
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
XMLDef: Returns the `diffusionGradient` element name without attributes.

The string omits angle brackets, common gradient attributes and child elements.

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
// Rasterise colour constraints and the divergence of the centre-line normal gradient directly into the
// finest grid in premultiplied RGB or OKLab with alpha. The solver computes:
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

namespace {

constexpr uint64_t DIFFUSION_GEOMETRY_POLICY_VERSION = 1;
constexpr uint64_t DIFFUSION_RASTER_POLICY_VERSION   = 4;
constexpr uint64_t DIFFUSION_OUTPUT_FORMAT_VERSION   = 2;

// Allow two maximum-size fields (64 MiB total) or several smaller targets sharing the same gradient.
constexpr size_t DIFFUSION_MAX_FIELDS = 8;
constexpr size_t DIFFUSION_CACHE_TEXELS = 2 * DIFFUSION_MAX_AXIS * DIFFUSION_MAX_AXIS;

constexpr double DIFFUSION_SOURCE_DISTANCE = 1.5;  // Solve-texel offset from centre line to left/right lanes
constexpr double DIFFUSION_LANE_RADIUS     = 0.75; // Half-width of each lane (> 0.5 prevents 4-connected leaks)

constexpr double DIFFUSION_FLATNESS_TOL     = 0.15;  // Maximum chord error in solve texels
constexpr double DIFFUSION_COS_MAX_TURN     = 0.965; // ~15 degrees maximum tangent rotation per flattened segment
constexpr double DIFFUSION_MAX_SEG_LENGTH   = 4.0;   // Maximum flattened segment length in solve texels
constexpr int    DIFFUSION_MAX_FLATTEN_DEPTH = 10;   // Caps recursion at 1024 segments per cubic
constexpr double DIFFUSION_JOIN_POS_EPS     = 1e-3;  // Endpoint position tolerance for curve joins (texels)
constexpr float  DIFFUSION_JOIN_COLOUR_EPS  = 1e-3f; // Endpoint colour tolerance for joining consecutive curves
constexpr double DIFFUSION_MITER_LIMIT      = 1.5;   // Clamps normal miter extension at sharp joins
constexpr double DIFFUSION_GRADIENT_RADIUS  = 1.0;   // Integer hat-kernel radius for resolution-invariant gradient sum

struct DiffusionProfile {
   #ifndef NDEBUG
   using Clock = std::chrono::steady_clock;
   bool enabled = std::getenv("KOTUKU_DIFFUSION_PROFILE") != nullptr;
   Clock::time_point start = enabled ? Clock::now() : Clock::time_point{};
   size_t peak = 0;
   double raster_ms = 0;

   static size_t level_bytes(const diffusion::DiffusionSolverLevel<4> &Level) {
      const size_t floats = Level.solution.capacity() + Level.rhs.capacity() + Level.row_max.capacity() +
         Level.wx.capacity() + Level.wy.capacity() + Level.wdir.capacity() + Level.inv_diag.capacity();
      return sizeof(float) * floats + Level.mask.capacity() + Level.row_has_rhs.capacity();
   }

   double elapsed() {
      if (not enabled) return 0.0;
      const auto now = Clock::now();
      const auto ms = std::chrono::duration<double, std::milli>(now - start).count();
      start = now;
      return ms;
   }
   #endif
};

inline double diffusion_dist(const agg::point_d &A, const agg::point_d &B)
{
   return std::hypot(B.x - A.x, B.y - A.y);
}

// Adaptive De Casteljau flattening in solve-grid space.  Controls chord error, tangent rotation and segment length.

void diffusion_flatten_cubic(const agg::point_d &P0, const agg::point_d &C0, const agg::point_d &C1,
   const agg::point_d &P1, int Depth, std::vector<agg::point_d> &Out)
{
   const double dx = P1.x - P0.x;
   const double dy = P1.y - P0.y;
   constexpr double tolerance_sq = DIFFUSION_FLATNESS_TOL * DIFFUSION_FLATNESS_TOL;
   constexpr double max_length_sq = DIFFUSION_MAX_SEG_LENGTH * DIFFUSION_MAX_SEG_LENGTH;
   const double chord_sq = dx * dx + dy * dy;

   auto close_to_chord = [&](const agg::point_d &Control) {
      const double x = Control.x - P0.x, y = Control.y - P0.y;
      if (chord_sq <= 1e-18) return x * x + y * y <= tolerance_sq;
      const double cross = x * dy - y * dx;
      return cross * cross <= tolerance_sq * chord_sq;
   };

   // A squared cosine alone would also accept a reversal. Ignore zero-length legs at repeated controls.
   auto check_turn = [](double Ax, double Ay, double Bx, double By) {
      constexpr double cos_sq = DIFFUSION_COS_MAX_TURN * DIFFUSION_COS_MAX_TURN;
      const double a_sq = Ax * Ax + Ay * Ay, b_sq = Bx * Bx + By * By;
      if ((a_sq < 1e-18) or (b_sq < 1e-18)) return true;
      const double dot = Ax * Bx + Ay * By;
      return (dot >= 0.0) and (dot * dot >= cos_sq * a_sq * b_sq);
   };

   bool flat = Depth >= DIFFUSION_MAX_FLATTEN_DEPTH;
   if ((not flat) and (chord_sq <= max_length_sq) and close_to_chord(C0) and close_to_chord(C1)) {
      const double l0x = C0.x - P0.x, l0y = C0.y - P0.y;
      const double l1x = C1.x - C0.x, l1y = C1.y - C0.y;
      const double l2x = P1.x - C1.x, l2y = P1.y - C1.y;
      flat = check_turn(l0x, l0y, l1x, l1y) and check_turn(l1x, l1y, l2x, l2y) and
         check_turn(l0x, l0y, l2x, l2y) and check_turn(l0x, l0y, dx, dy) and check_turn(l2x, l2y, dx, dy);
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

void diffusion_flatten_curves(std::span<const DiffusionCurveRecord> Curves, const TClipRectangle<double> &Rect,
   int GridWidth, int GridHeight, std::vector<DiffusionFlattenedCurve> &Out)
{
   Out.clear();
   Out.reserve(Curves.size());

   const double scale_x = double(GridWidth) / Rect.width();
   const double scale_y = double(GridHeight) / Rect.height();

   std::vector<agg::point_d> raw_points;

   for (size_t ci = 0; ci < Curves.size(); ci++) {
      const auto &curve = Curves[ci].Curve;
      const agg::point_d p0((curve.StartX - Rect.left) * scale_x, (curve.StartY - Rect.top) * scale_y);
      const agg::point_d c0((curve.X1 - Rect.left) * scale_x, (curve.Y1 - Rect.top) * scale_y);
      const agg::point_d c1((curve.X2 - Rect.left) * scale_x, (curve.Y2 - Rect.top) * scale_y);
      const agg::point_d p1((curve.EndX - Rect.left) * scale_x, (curve.EndY - Rect.top) * scale_y);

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

inline bool diffusion_colours_match(const FRGB &A, const FRGB &B) noexcept
{
   return (std::abs(A.Red - B.Red) <= DIFFUSION_JOIN_COLOUR_EPS) and
      (std::abs(A.Green - B.Green) <= DIFFUSION_JOIN_COLOUR_EPS) and
      (std::abs(A.Blue - B.Blue) <= DIFFUSION_JOIN_COLOUR_EPS) and
      (std::abs(A.Alpha - B.Alpha) <= DIFFUSION_JOIN_COLOUR_EPS);
}

inline bool diffusion_can_join(const DiffusionFlattenedCurve &A, const DiffusionFlattenedCurve &B,
   std::span<const DiffusionCurveRecord> Curves) noexcept
{
   if (diffusion_dist(A.vertices.back().pos, B.vertices.front().pos) > DIFFUSION_JOIN_POS_EPS) return false;

   const auto &ca = Curves[A.source_index];
   const auto &cb = Curves[B.source_index];
   if ((not diffusion_colours_match(ca.LeftEnd, cb.LeftStart)) or
       (not diffusion_colours_match(ca.RightEnd, cb.RightStart))) return false;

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
   uint32_t Owner, int Width, int Height,
   std::vector<float> &Accum, std::vector<float> &Weight, std::vector<float> &BestCov,
   std::vector<uint32_t> &BestOwner)
{
   const double dx = S1.x - S0.x;
   const double dy = S1.y - S0.y;
   const double len = std::hypot(dx, dy);
   if ((len < 1e-9) and StartOpen and EndOpen) return;

   // A standalone lane shorter than a texel diagonal can miss every texel centre between its butt caps.
   // Round both ends in this case so the texel nearest the midpoint always receives a constraint.
   if (StartOpen and EndOpen and (len < std::numbers::sqrt2)) StartOpen = EndOpen = false;

   const double inv_len = (len > 1e-9) ? 1.0 / len : 0.0;
   const double tx = (len > 1e-9) ? (dx / len) : 0.0;
   const double ty = (len > 1e-9) ? (dy / len) : 0.0;
   const double nx = -ty;
   const double ny = tx;

   constexpr double r = DIFFUSION_LANE_RADIUS;
   constexpr double inv_r = 1.0 / r;
   const auto bounds = diffusion_segment_bounds(S0, S1, r, Width, Height);

   for (int iy = bounds.top; iy < bounds.bottom; iy++) {
      const double py = double(iy) + 0.5;
      for (int ix = bounds.left; ix < bounds.right; ix++) {
         const double px = double(ix) + 0.5;
         const double rx = px - S0.x;
         const double ry = py - S0.y;

         double dist_sq;
         double alpha = 0.0;
         if (len > 1e-9) {
            const double u = (rx * tx) + (ry * ty);
            if (StartOpen and (u < 0.0)) continue;
            if (EndOpen and (u > len)) continue;

            const double v = (rx * nx) + (ry * ny);
            const double u_clamped = std::clamp(u, 0.0, len);
            const double du = u - u_clamped;
            dist_sq = du * du + v * v;
            alpha = u_clamped * inv_len;
         }
         else dist_sq = rx * rx + ry * ry;

         if (dist_sq >= r * r) continue;
         const float cov = float(1.0 - std::sqrt(dist_sq) * inv_r);
         if (cov <= 0.0f) continue;

         float col[4];
         diffusion::interpolate(Col0, Col1, alpha, col);

         const size_t idx = (size_t(iy) * size_t(Width)) + size_t(ix);
         if ((Weight[idx] > 0.0f) and (BestOwner[idx] IS Owner)) {
            for (int c = 0; c < 4; c++) Accum[idx * 4 + c] += col[c] * cov;
            Weight[idx] += cov;
            if (cov > BestCov[idx]) BestCov[idx] = cov;
         }
         else if ((Weight[idx] <= 0.0f) or (cov > BestCov[idx] + 1e-5f)) {
            BestOwner[idx] = Owner;
            BestCov[idx] = cov;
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

   const double inv_len = 1.0 / len;
   constexpr double r_grad = DIFFUSION_GRADIENT_RADIUS;
   constexpr double inv_r = 1.0 / r_grad;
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
         const double du = u - u_clamped;
         const double dist_sq = du * du + v * v;
         if (dist_sq >= r_grad * r_grad) continue;

         const float cov = float(1.0 - std::sqrt(dist_sq) * inv_r);
         if (cov <= 0.0f) continue;

         Deposit(ix, iy, u_clamped * inv_len, cov, nx, ny);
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
   std::span<const DiffusionCurveRecord> Curves)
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

#ifndef NDEBUG
// Debug-only field dump helper.  Active only when KOTUKU_DIFFUSION_DUMP_DIR is set in the environment, so normal
// Debug runs incur zero I/O overhead.

std::string diffusion_dump_directory()
{
   const char *dir = std::getenv("KOTUKU_DIFFUSION_DUMP_DIR");
   if (not dir or not dir[0]) return {};
   std::string base(dir);
   if (base.back() != '/') base.push_back('/');
   return base;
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

void diffusion_dump_scalar(const char *Name, const std::vector<float> &Values, const diffusion::Grid &Grid)
{
   auto path = diffusion_dump_directory();
   if (path.empty()) return;
   path += Name;
   FILE *fp = std::fopen(path.c_str(), "wb");
   if (not fp) return;

   std::fprintf(fp, "P5\n# sigma scale %.17g\n%d %d\n255\n", Grid.cap, Grid.padded_width(), Grid.padded_height());
   for (float value : Values) std::fputc(int(std::clamp(value, 0.0f, 1.0f) * 255 + 0.5f), fp);
   std::fclose(fp);
}
#endif

// Accumulate overlapping centre samples before differencing. Scattering individual samples in
// curve order changes rounding at crossings and can move the final colour by several levels.
// The fine RHS holds gx and the solution holds gy until the colour lanes are rasterised.
// Only visit stencils touching a centre sample. Keep gx on the left before overwriting it.

void diffusion_finish_rhs(diffusion::DiffusionSolverLevel<4> &Level, const std::vector<uint32_t> &Touched,
   int Words, BS::thread_pool<> *Pool)
{
   const int width = Level.width, height = Level.height;
   const size_t pitch = size_t(width) * 4;
   diffusion::diffusion_parallel_rows(height, width, [&](int Start, int End) {
      for (int y = Start; y < End; y++) {
         const size_t row = size_t(y) * width;
         float left[4] = {};
         bool active = false;
         for (int word = 0; word < Words; word++) {
            uint32_t bits = Touched[y * Words + word];
            while (bits) {
               const int x = word * 32 + std::countr_zero(bits);
               bits &= bits - 1;
               const size_t out = (row + x) * 4;
               for (int c = 0; c < 4; c++) {
                  const size_t k = out + c;
                  const float right = x + 1 < width ? Level.rhs[k + 4] : 0;
                  const float top = y ? Level.solution[k - pitch] : 0;
                  const float bottom = y + 1 < height ? Level.solution[k + pitch] : 0;
                  const float dx = right - left[c];
                  left[c] = Level.rhs[k];
                  Level.rhs[k] = 0.5f * (dx + (bottom - top));
                  active |= Level.rhs[k] != 0;
               }
            }
         }
         Level.row_has_rhs[y] = active;
      }
   }, Pool);
}

// Rasterise the three colour and normal-gradient lanes.

void diffusion_rasterise_constraints(const std::vector<DiffusionFlattenedCurve> &FlattenedCurves,
   std::span<const DiffusionCurveRecord> Curves, VCS Space, GCI Interpolation, const diffusion::Grid &Grid,
   const std::vector<DiffusionJoin> &Joins, diffusion::DiffusionSolverLevel<4> &Level, DiffusionProfile &Profile,
   BS::thread_pool<> *Pool)
{
   const size_t num_curves = FlattenedCurves.size();
   if (num_curves IS 0) return;

   const size_t texels = size_t(Level.width) * size_t(Level.height);
   auto &accum = Level.solution;
   std::vector<float> weight(texels, 0.0f);
   std::vector<float> best_cov(texels, 0.0f);
   std::vector<uint32_t> best_owner(texels);
   Level.row_has_rhs.resize(Level.height);

   #ifndef NDEBUG
   const auto base = diffusion_dump_directory();
   std::vector<uint8_t> centre_mask;
   if (not base.empty()) centre_mask.resize(texels);
   if (Profile.enabled) {
      Profile.peak = DiffusionProfile::level_bytes(Level) + sizeof(float) * (weight.capacity() + best_cov.capacity()) +
         sizeof(uint32_t) * best_owner.capacity() + centre_mask.capacity();
   }
   #endif

   // The owner plane is unused until the first colour lane hits a texel. Borrow its first
   // words as a bit set of affected stencils, with each row starting on a word boundary.
   const int words = (Level.width + 31) / 32;
   auto touch = [&](int X, int Y) {
      best_owner[Y * words + X / 32] |= uint32_t(1) << (X % 32);
   };

   auto rasterise = [&](auto Centre) {
      for (size_t i = 0; i < num_curves; i++) {
         const auto &flat = FlattenedCurves[i];
         const auto &curve = Curves[flat.source_index];

         float left_start[4], left_end[4], right_start[4], right_end[4];
         diffusion::prepare_colour(curve.LeftStart, Space, Interpolation, left_start);
         diffusion::prepare_colour(curve.LeftEnd, Space, Interpolation, left_end);
         diffusion::prepare_colour(curve.RightStart, Space, Interpolation, right_start);
         diffusion::prepare_colour(curve.RightEnd, Space, Interpolation, right_end);

         diffusion_visit_segments(flat, Joins[i], Grid, [&](const auto &V0, const auto &V1,
            const auto &N0, const auto &N1, bool StartOpen, bool EndOpen) {
            float l0[4], l1[4], r0[4], r1[4];
            diffusion::interpolate(left_start, left_end, V0.arc_fraction, l0);
            diffusion::interpolate(left_start, left_end, V1.arc_fraction, l1);
            diffusion::interpolate(right_start, right_end, V0.arc_fraction, r0);
            diffusion::interpolate(right_start, right_end, V1.arc_fraction, r1);

            if constexpr (Centre) {
               diffusion_rasterise_centre_segment(V0.pos, V1.pos, StartOpen, EndOpen, Level.width, Level.height,
                  [&](int X, int Y, double Alpha, float Coverage, double NX, double NY) {
                     const size_t index = size_t(Y) * Level.width + X;
                     #ifndef NDEBUG
                     if (not centre_mask.empty() and (Coverage > 1.0 - DIFFUSION_LANE_RADIUS)) {
                        centre_mask[index] = 1;
                     }
                     #endif

                     float left[4], right[4];
                     diffusion::interpolate(l0, l1, Alpha, left);
                     diffusion::interpolate(r0, r1, Alpha, right);
                     for (int c = 0; c < 4; c++) {
                        const float delta = left[c] - right[c];
                        Level.rhs[index * 4 + c] += delta * float(NX) * Coverage;
                        Level.solution[index * 4 + c] += delta * float(NY) * Coverage;
                     }

                     // Include the centre to consume its temporary gx. Mark both horizontal
                     // neighbours so the running left value is always zero across a gap.
                     Level.mask[index] = 1;
                     touch(X, Y);
                     if (X) touch(X - 1, Y);
                     if (X + 1 < Level.width) touch(X + 1, Y);
                     if (Y) touch(X, Y - 1);
                     if (Y + 1 < Level.height) touch(X, Y + 1);
                  });
            }
            else {
               const agg::point_d left_p0(V0.pos.x + (N0.x * DIFFUSION_SOURCE_DISTANCE),
                  V0.pos.y + (N0.y * DIFFUSION_SOURCE_DISTANCE));
               const agg::point_d left_p1(V1.pos.x + (N1.x * DIFFUSION_SOURCE_DISTANCE),
                  V1.pos.y + (N1.y * DIFFUSION_SOURCE_DISTANCE));

               const agg::point_d right_p0(V0.pos.x - (N0.x * DIFFUSION_SOURCE_DISTANCE),
                  V0.pos.y - (N0.y * DIFFUSION_SOURCE_DISTANCE));
               const agg::point_d right_p1(V1.pos.x - (N1.x * DIFFUSION_SOURCE_DISTANCE),
                  V1.pos.y - (N1.y * DIFFUSION_SOURCE_DISTANCE));

               const uint32_t owner = Joins[i].chain << 1;
               diffusion_rasterise_colour_segment(left_p0, left_p1, l0, l1, StartOpen, EndOpen,
                  owner | 1, Level.width, Level.height, accum, weight, best_cov, best_owner);
               diffusion_rasterise_colour_segment(right_p0, right_p1, r0, r1, StartOpen, EndOpen,
                  owner, Level.width, Level.height, accum, weight, best_cov, best_owner);
            }
         });
      }
   };

   rasterise(std::true_type {});

   #ifndef NDEBUG
   if (not base.empty()) {
      diffusion_dump_pgm(base + "diffusion_centre_mask.pgm", centre_mask, Level.width, Level.height);
      diffusion_dump_ppm(base + "diffusion_gradient_x.ppm", Level.rhs, Level.width, Level.height, true);
      diffusion_dump_ppm(base + "diffusion_gradient_y.ppm", Level.solution, Level.width, Level.height, true);
   }
   #endif

   diffusion_finish_rhs(Level, best_owner, words, Pool);

   // The first colour sample overwrites gy and the temporary owner bits. Clear remaining
   // centre samples during normalisation to leave a zero initial solution at free sites.

   rasterise(std::false_type {});

   for (size_t i = 0; i < texels; i++) {
      if (weight[i] > 0.0f) {
         const float inv = 1.0f / weight[i];
         for (int c = 0; c < 4; c++) {
            accum[i * 4 + c] *= inv;
            Level.rhs[i * 4 + c] = 0.0f;
         }
         Level.mask[i] = 255;
      }
      else if (Level.mask[i]) {
         std::fill_n(accum.data() + i * 4, 4, 0.0f);
         Level.mask[i] = 0;
      }
   }
}

// Retain only the finest solution so the scalar hierarchy never overlaps the colour scratch buffers.

int diffusion_solve_colour(const extGradientDiffusion &Gradient, const std::vector<DiffusionJoin> &Joins,
   const diffusion::Grid &Grid, std::vector<float> &Solution, DiffusionProfile &Profile, BS::thread_pool<> *Pool)
{
   const int width = Grid.padded_width(), height = Grid.padded_height();
   std::vector<diffusion::DiffusionSolverLevel<4>> pyramid(1);
   if (not pyramid[0].resize(width, height)) return -1;
   diffusion_rasterise_constraints(Gradient.FlattenedCurves, Gradient.Curves, Gradient.ColourSpace,
      Gradient.Interpolation, Grid, Joins, pyramid[0], Profile, Pool);

   #ifndef NDEBUG
   const auto base = diffusion_dump_directory();
   if (not base.empty()) {
      diffusion_dump_ppm(base + "diffusion_constraints_colour.ppm", pyramid[0].solution, width, height, false);
      diffusion_dump_pgm(base + "diffusion_constraints_mask.pgm", pyramid[0].mask, width, height);
   }
   Profile.raster_ms = Profile.elapsed();
   #endif
   const auto &mask = pyramid[0].mask;
   const bool constrained = std::find(mask.begin(), mask.end(), 255) != mask.end();
   const int cycles = constrained ? diffusion::diffusion_solve_multigrid(pyramid, Pool) : 0;
   if (cycles < 0) return -1;

   #ifndef NDEBUG
   // Raster scratch has been released.  Count the live hierarchy before moving out the fine solution.
   if (Profile.enabled) {
      size_t bytes = 0;
      for (const auto &level : pyramid) bytes += DiffusionProfile::level_bytes(level);
      Profile.peak = std::max(Profile.peak, bytes);
   }
   if (not base.empty()) diffusion_dump_ppm(base + "diffusion_solved.ppm", pyramid[0].solution, width, height, false);
   #endif
   Solution = std::move(pyramid[0].solution);
   return cycles;
}

struct DiffusionBlur {
   std::vector<float> values;
   std::optional<float> uniform;

   bool empty() const { return not uniform and values.empty(); }
};

// Constrain the scalar at the centre line only, independently of colour coverage and divergence.

int diffusion_solve_blur(const extGradientDiffusion &Gradient, const std::vector<DiffusionJoin> &Joins,
   const diffusion::Grid &Grid, DiffusionBlur &Blur, BS::thread_pool<> *Pool)
{
   // When every endpoint reaches the cap, every covered texel has exactly unit normalised blur.
   // Check for actual coverage before accepting it, since a curve may lie outside the solve domain.
   const int width = Grid.padded_width(), height = Grid.padded_height();
   bool constant = std::ranges::all_of(Gradient.FlattenedCurves, [&](const auto &Flat) {
      const auto &curve = Gradient.Curves[Flat.source_index];
      return (curve.BlurStart >= Grid.cap) and (curve.BlurEnd >= Grid.cap);
   });
   #ifndef NDEBUG
   if (not diffusion_dump_directory().empty()) constant = false;
   #endif
   std::vector<diffusion::DiffusionSolverLevel<1>> pyramid(1);
   auto &level = pyramid.front();
   if (not constant and not level.resize(width, height)) return -1;

   for (size_t i = 0; i < Gradient.FlattenedCurves.size(); i++) {
      const auto &flat = Gradient.FlattenedCurves[i];
      const auto &curve = Gradient.Curves[flat.source_index];
      diffusion_visit_segments(flat, Joins[i], Grid, [&](const auto &V0, const auto &V1,
         const auto &, const auto &, bool StartOpen, bool EndOpen) {
         if (Blur.uniform) return;
         diffusion_rasterise_centre_segment<true>(V0.pos, V1.pos, StartOpen, EndOpen, width, height,
            [&](int X, int Y, double Alpha, float Coverage, double, double) {
               if (constant) {
                  Blur.uniform = 1.0f;
                  return;
               }
               const double fraction = std::lerp(V0.arc_fraction, V1.arc_fraction, Alpha);
               const size_t index = size_t(Y) * width + X;
               diffusion::add_constraint(level, index, Coverage, curve.BlurStart, curve.BlurEnd, fraction, Grid.cap);
            });
      });
      if (Blur.uniform) return 0;
   }
   if (constant) return 0;

   #ifndef NDEBUG
   diffusion_dump_scalar("diffusion_blur_coverage.pgm", level.rhs, Grid);
   #endif
   float uniform;
   const bool positive = diffusion::fix_constraints(level, &uniform);
   #ifndef NDEBUG
   diffusion_dump_scalar("diffusion_blur_fixed.pgm", level.solution, Grid);
   #endif
   if (not positive or (uniform > 0)) {
      if (positive) Blur.uniform = uniform;
      #ifndef NDEBUG
      if (not diffusion_dump_directory().empty()) {
         if (positive) std::ranges::fill(level.solution, uniform);
         diffusion_dump_scalar("diffusion_blur_solved.pgm", level.solution, Grid);
      }
      #endif
      return 0;
   }

   // fix_constraints has cleared the coverage scratch, leaving a homogeneous Laplace problem.
   level.row_has_rhs.resize(level.height);
   const int cycles = diffusion::diffusion_solve_multigrid(pyramid, Pool);
   if (cycles < 0) return -1;
   Blur.values = std::move(pyramid.front().solution);
   for (auto &value : Blur.values) {
      if (not std::isfinite(value)) return -1;
      value = std::clamp(value, 0.0f, 1.0f);
   }
   #ifndef NDEBUG
   diffusion_dump_scalar("diffusion_blur_solved.pgm", Blur.values, Grid);
   #endif
   return cycles;
}

// Convert straight OKLab to gamut-mapped linear RGB before filtering.  In every space, clamp
// the solved colour to its premultiplied range and discard colour at zero alpha.

inline std::array<float, 4> diffusion_prepare_output(const float *Sample, bool OKLab)
{
   const float alpha = std::clamp(Sample[3], 0.0f, 1.0f);
   std::array<float, 4> colour;
   if (OKLab and (alpha > 0.0f)) {
      const double scale = (Sample[3] IS 1.0f) ? 1.0 : (1.0 / Sample[3]);
      const auto rgb = map_oklab_to_linear_rgb({ Sample[0] * scale, Sample[1] * scale, Sample[2] * scale }, alpha);
      colour = { float(rgb.r * alpha), float(rgb.g * alpha), float(rgb.b * alpha), alpha };
   }
   else std::copy_n(Sample, 4, colour.data());

   #ifdef KOTUKU_SSE42
   const auto limited = _mm_min_ps(_mm_loadu_ps(colour.data()), _mm_set1_ps(alpha));
   _mm_storeu_ps(colour.data(), _mm_max_ps(_mm_setzero_ps(), limited));
   #else
   for (int c = 0; c < 3; c++) colour[c] = std::clamp(colour[c], 0.0f, alpha);
   colour[3] = alpha;
   #endif
   return colour;
}

// Match agg::uround at half steps. Scaling in float can round a nearby value onto a tie,
// and the default packed float-to-integer conversion rounds ties to even.

inline agg::rgba16 diffusion_quantise(const float *Sample)
{
   #ifdef KOTUKU_SSE42
   auto quantise = [](__m128 Pair) {
      const auto scaled = _mm_mul_pd(_mm_cvtps_pd(Pair), _mm_set1_pd(65535.0));
      return _mm_cvttpd_epi32(_mm_add_pd(scaled, _mm_set1_pd(0.5)));
   };
   const auto rgba = _mm_loadu_ps(Sample);
   const auto values = _mm_unpacklo_epi64(quantise(rgba), quantise(_mm_movehl_ps(rgba, rgba)));
   return std::bit_cast<agg::rgba16>(_mm_cvtsi128_si64(_mm_packus_epi32(values, values)));
   #else
   return agg::rgba16(agg::uround(Sample[0] * 65535.0), agg::uround(Sample[1] * 65535.0),
      agg::uround(Sample[2] * 65535.0), agg::uround(Sample[3] * 65535.0));
   #endif
}

// Quantise sharp fields in a single pass. For blurred fields, prepare the same floats in place
// and quantise only after variance interpolation.

int diffusion_finalise_field(DiffusionField &Field, std::vector<float> Sharp, const DiffusionBlur &Blur,
   const diffusion::Grid &Grid, GCI Interpolation, BS::thread_pool<> *Pool)
{
   const int width = Field.width, height = Field.height;
   Field.pixels.resize(size_t(width) * height);
   auto write = [&](size_t Index, const float *Sample) {
      Field.pixels[Index] = diffusion_quantise(Sample);
   };

   const bool oklab = Interpolation IS GCI::OKLAB;
   diffusion::diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
      for (size_t i = size_t(StartY) * width; i < size_t(EndY) * width; i++) {
         float *sample = Sharp.data() + 4 * i;
         const auto colour = diffusion_prepare_output(sample, oklab);
         if (Blur.empty()) write(i, colour.data());
         else std::copy_n(colour.data(), 4, sample);
      }
   }, Pool);

   if (Blur.empty()) return 0;
   return diffusion::reblur({ width, height, 1, 1, std::move(Sharp) }, Blur.values, Grid, write, Pool,
      DIFFUSION_MAX_AXIS, {}, {}, Blur.uniform);
}

// Stage fingerprints: geometry key is independent of endpoint colours and colour space, so palette-only edits
// reuse the cached flattened curve geometry.

uint64_t diffusion_geometry_fingerprint(uint64_t CurveGeomHash, VUNIT Units,
   int GridWidth, int GridHeight, const TClipRectangle<double> &Rect)
{
   diffusion::FieldFingerprint hash;
   hash.mix(DIFFUSION_GEOMETRY_POLICY_VERSION);
   hash.mix(uint64_t(int(Units)));
   hash.mix(uint64_t(GridWidth));
   hash.mix(uint64_t(GridHeight));
   hash.number(Rect.left);
   hash.number(Rect.top);
   hash.number(Rect.width());
   hash.number(Rect.height());
   hash.mix(CurveGeomHash);
   return hash.value;
}

uint64_t diffusion_colour_fingerprint(uint64_t GeometryHash, uint64_t CurveColourHash,
   VCS ColourSpace, GCI Interpolation)
{
   diffusion::FieldFingerprint hash;
   hash.mix(DIFFUSION_RASTER_POLICY_VERSION);
   hash.mix(GeometryHash);
   hash.mix(uint64_t(int(ColourSpace)));
   hash.mix(uint64_t(int(Interpolation)));
   hash.mix(CurveColourHash);
   return hash.value;
}

uint64_t diffusion_output_fingerprint(uint64_t ColourHash, uint64_t BlurHash)
{
   diffusion::FieldFingerprint hash;
   hash.mix(DIFFUSION_OUTPUT_FORMAT_VERSION);
   hash.mix(BlurHash);
   hash.mix(ColourHash);
   return hash.value;
}

} // namespace

//********************************************************************************************************************
// Reuse exact solves across targets with different pixel footprints or user-space bounds.  Only the most recent
// solve needs flattened geometry, as cache hits go straight to bilinear sampling of the premultiplied rgba16 field.

std::span<agg::rgba16> extGradientDiffusion::get_field(const diffusion::Grid &Grid,
   const TClipRectangle<double> &SolveRect, BS::thread_pool<> *(*GetPool)())
{
   const int width = Grid.padded_width(), height = Grid.padded_height();
   size_t texels = 0;
   if (not diffusion::diffusion_checked_texels(width, height, texels)) return {};

   const double rect_w = SolveRect.width();
   const double rect_h = SolveRect.height();
   if ((not std::isfinite(SolveRect.left)) or (not std::isfinite(SolveRect.top)) or
       (not std::isfinite(rect_w)) or (not std::isfinite(rect_h)) or
       (rect_w <= 0.0) or (rect_h <= 0.0)) return {};

   const uint64_t geom_hash   = diffusion_geometry_fingerprint(CurveGeomHash, Units, width, height, SolveRect);
   const uint64_t colour_hash = diffusion_colour_fingerprint(geom_hash, CurveColourHash, ColourSpace, Interpolation);
   const uint64_t blur_hash   = Grid.cap > 0 ? diffusion::blur_fingerprint(geom_hash, Grid, CurveBlurHash) : 0;
   const uint64_t output_hash = diffusion_output_fingerprint(colour_hash, blur_hash);

   DiffusionProfile profile;
   size_t total_texels = texels;
   for (auto it = Fields.begin(); it != Fields.end(); ++it) {
      if ((it->hash IS output_hash) and (it->width IS width) and (it->height IS height)) {
         Fields.splice(Fields.begin(), Fields, it);
         #ifndef NDEBUG
         if (profile.enabled) std::fprintf(stderr, "diffusion %dx%d hit fields=%zu\n", width, height, Fields.size());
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

   #ifndef NDEBUG
   const double geometry_ms = profile.elapsed();
   #endif
   auto pool = (GetPool and diffusion::parallel_grid(width, height)) ? GetPool() : nullptr;
   std::vector<float> sharp;
   const int colour_cycles = diffusion_solve_colour(*this, joins, Grid, sharp, profile, pool);
   if (colour_cycles < 0) return {};

   #ifndef NDEBUG
   const double colour_ms = profile.elapsed();
   #endif
   DiffusionBlur blur;
   const int scalar_cycles = Grid.cap > 0 ? diffusion_solve_blur(*this, joins, Grid, blur, pool) : 0;
   if (scalar_cycles < 0) return {};

   #ifndef NDEBUG
   const double scalar_ms = profile.elapsed();
   #endif
   DiffusionField field { output_hash, width, height, {} };
   const int passes = diffusion_finalise_field(field, std::move(sharp), blur, Grid, Interpolation, pool);
   if (passes < 0) return {};

   Fields.push_front(std::move(field));
   #ifndef NDEBUG
   if (profile.enabled) {
      std::fprintf(stderr, "diffusion %dx%d flatten=%d stages(ms)=%.2f/%.2f/%.2f/%.2f/%.2f "
         "cycles=%d/%d scalar=%d passes=%d peak_grid=%zu retained=%zu cap=%.12g\n",
         width, height, int(flatten), geometry_ms, profile.raster_ms, colour_ms, scalar_ms, profile.elapsed(),
         colour_cycles, scalar_cycles, int(Grid.cap > 0), passes, profile.peak,
         total_texels * sizeof(agg::rgba16), Grid.cap);
   }
   #endif
   return Fields.front().pixels;
}

//********************************************************************************************************************

#include "gradient_diffusion_def.cpp"

static const FieldArray clGradientDiffusionFields[] = {
   glUnsupportedColour,
   glUnsupportedColourMap,
   glUnsupportedSpreadMethod,
   glUnsupportedStops,
   { "Interpolation", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENTDIFFUSION_SET_Interpolation,
      &clGradientInterpolation },
   // Diffusion fields
   { "Curves",        FDF_VIRTUAL|FDF_VECTOR|FDF_STRUCT|FDF_RW|FDF_PURE|FDF_CONST_SPAN,
      GRADIENTDIFFUSION_GET_Curves, GRADIENTDIFFUSION_SET_Curves, "DiffusionCurveRecord" },
   { "XMLDef",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, GRADIENTDIFFUSION_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_gradient_diffusion(void)
{
   return register_gradient_class<extGradientDiffusion>(clGradientDiffusion, clGradientDiffusionActions,
      clGradientDiffusionFields);
}
