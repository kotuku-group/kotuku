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
and leaves the previous curves unchanged.  This beta version stores blur values but still renders sharp transitions.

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
   for (auto &record : Array) {
      if (not diffusion_record_is_valid(record)) return kt::Log().warning(ERR::InvalidValue);
   }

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
// using full-multigrid (FMG) error initialisation followed by residual V-cycles with in-place red-black Gauss-Seidel
// smoothing and exact Galerkin coarse diagonal penalties.  Coarse levels never overwrite fine Dirichlet values or
// average opposing curve colours, so wide single-colour regions converge without drift regardless of resolution.
//
// All state lives in locals or in the owning gradient object, so concurrent solves on different gradient objects
// are safe.

BS::thread_pool<> * vector_worker_pool();

namespace {

constexpr uint64_t DIFFUSION_GEOMETRY_POLICY_VERSION = 1;
constexpr uint64_t DIFFUSION_RASTER_POLICY_VERSION   = 4;
constexpr uint64_t DIFFUSION_OUTPUT_FORMAT_VERSION   = 1;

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

constexpr size_t DIFFUSION_PARALLEL_MIN_TEXELS = 65536; // Dispatch row-parallel sweeps at >= 256x256 texels
constexpr int    DIFFUSION_PRE_SMOOTH          = 2;     // Red-black Gauss-Seidel pre-smoothing sweeps per W-cycle
constexpr int    DIFFUSION_POST_SMOOTH         = 2;     // Red-black Gauss-Seidel post-smoothing sweeps per W-cycle
constexpr int    DIFFUSION_COARSE_SMOOTH       = 32;    // Red-black Gauss-Seidel sweeps on the coarsest level (<= 4x4)
constexpr float  DIFFUSION_PROLONG_OVERRELAX   = 1.5f;  // Braess over-relaxation (< 2.0) for piecewise-constant P
constexpr int    DIFFUSION_MAX_CYCLES          = 24;    // Deterministic W-cycle cap after FMG initialisation
constexpr float  DIFFUSION_CONVERGE_UPDATE     = 1.0e-5f; // Max coarse correction threshold (< 1 LSB of rgba16)
constexpr float  DIFFUSION_CONVERGE_RESIDUAL   = 5.0e-5f; // Max fine-level residual threshold

inline bool diffusion_checked_texels(int Width, int Height, size_t &OutTexels) noexcept
{
   if ((Width <= 0) or (Height <= 0) or (Width > DIFFUSION_MAX_AXIS) or (Height > DIFFUSION_MAX_AXIS)) {
      OutTexels = 0;
      return false;
   }
   const size_t w = size_t(Width);
   const size_t h = size_t(Height);
   if (w > (std::numeric_limits<size_t>::max() / h)) {
      OutTexels = 0;
      return false;
   }
   OutTexels = w * h;
   return true;
}

template <typename Func>
void diffusion_parallel_rows(int Height, int Width, Func &&Body)
{
   const size_t texels = size_t(Width) * size_t(Height);
   if ((texels >= DIFFUSION_PARALLEL_MIN_TEXELS) and (Height >= 64)) {
      if (auto pool = vector_worker_pool(); pool and (BS::this_thread::get_pool() != pool)) {
         pool->submit_blocks(0, Height, [&](int StartY, int EndY) {
            Body(StartY, EndY);
         }).wait();
         return;
      }
   }
   Body(0, Height);
}

// Generalised multigrid level parameterised by channel count (4 for premultiplied RGBA colour, 1 for scalar blur).
// Level 0 uses the uniform 5-point discrete Laplacian; coarse levels (CoarseWeights == true) store the exact
// 5-point Galerkin operator A_H = P^T A_h P via per-face weights (wx, wy) and Dirichlet weight (wdir).  Buffers
// are allocated once per solve and reused across FMG and all cycles with zero per-cycle allocations.

template <int Channels>
struct DiffusionSolverLevel {
   int width = 0, height = 0;
   bool is_coarse = false;
   std::vector<float> solution; // Current solution (level 0) or error correction (coarse levels)
   std::vector<float> rhs;      // Right-hand side: div(grad) on level 0, restricted residual on coarse levels
   std::vector<uint8_t> mask;   // 255 = strictly fixed Dirichlet texel, 0 = unconstrained
   std::vector<float> wx;       // Coarse Galerkin face weight between (x, y) and (x + 1, y)
   std::vector<float> wy;       // Coarse Galerkin face weight between (x, y) and (x, y + 1)
   std::vector<float> wdir;     // Coarse Galerkin Dirichlet boundary weight on (x, y)
   std::vector<float> row_max;  // Finest level only, shared by the update and residual convergence checks

   bool resize(int Width, int Height, bool CoarseWeights = false) {
      size_t texels = 0;
      if (not diffusion_checked_texels(Width, Height, texels)) return false;
      if (texels > (std::numeric_limits<size_t>::max() / size_t(Channels))) return false;

      width     = Width;
      height    = Height;
      is_coarse = CoarseWeights;
      const size_t values = texels * size_t(Channels);
      solution.assign(values, 0.0f);
      rhs.assign(values, 0.0f);
      mask.assign(texels, 0);
      if (CoarseWeights) {
         wx.assign(texels, 0.0f);
         wy.assign(texels, 0.0f);
         wdir.assign(texels, 0.0f);
      }
      else {
         wx.clear();
         wy.clear();
         wdir.clear();
         row_max.resize(height);
      }
      return true;
   }
};

// Finest-level rasterised gradient and centre-line data.  Freed as soon as the Poisson RHS is computed so peak
// memory at 2048x2048 does not retain both gradient fields and the multigrid hierarchy simultaneously.

struct DiffusionGradientField {
   int width = 0, height = 0;
   #ifndef NDEBUG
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

// Rasterise a centre-line segment into the centre coverage mask and signed normal-gradient fields.  The gradient
// contribution uses an integer-radius (1.0 texel) linear hat kernel so its discrete cross-curve sum equals
// (left - right) independently of sub-texel offset and solve resolution.

void diffusion_rasterise_centre_segment(const agg::point_d &C0, const agg::point_d &C1,
   const float (&Left0)[4], const float (&Left1)[4], const float (&Right0)[4], const float (&Right1)[4],
   bool StartOpen, bool EndOpen, DiffusionGradientField &Grad)
{
   const double dx = C1.x - C0.x;
   const double dy = C1.y - C0.y;
   const double len = std::hypot(dx, dy);
   if (len < 1e-9) return;

   const double tx = dx / len;
   const double ty = dy / len;
   const double nx = -ty;
   const double ny = tx;

   const double r_grad   = DIFFUSION_GRADIENT_RADIUS;
   const float inv_kernel_integral = float(1.0 / r_grad);
   const auto bounds = diffusion_segment_bounds(C0, C1, r_grad, Grad.width, Grad.height);

   for (int iy = bounds.top; iy < bounds.bottom; iy++) {
      const double py = double(iy) + 0.5;
      for (int ix = bounds.left; ix < bounds.right; ix++) {
         const double px = double(ix) + 0.5;
         const double rx = px - C0.x;
         const double ry = py - C0.y;
         const double u  = (rx * tx) + (ry * ty);

         // Project from the endpoint directly so a sample at C1 lands exactly at zero even on a diagonal.
         const double end_u = ((px - C1.x) * tx) + ((py - C1.y) * ty);
         if (StartOpen and (u < 0.0)) continue;
         if (EndOpen and (end_u > 0.0)) continue;

         const double v = (rx * nx) + (ry * ny);
         const double u_clamped = std::clamp(u, 0.0, len);
         const double dist = std::hypot(u - u_clamped, v);
         if (dist >= r_grad) continue;

         const size_t idx = (size_t(iy) * size_t(Grad.width)) + size_t(ix);
         #ifndef NDEBUG
         if ((not Grad.centre_mask.empty()) and (dist < DIFFUSION_LANE_RADIUS)) Grad.centre_mask[idx] = 1;
         #endif

         // The outgoing segment owns a shared vertex, including joins between cubics and closed-loop seams.
         if ((u < 0.0) or ((not EndOpen) and (end_u >= 0.0))) continue;

         const float cov = float(1.0 - (dist / r_grad));
         if (cov <= 0.0f) continue;

         const double alpha = u_clamped / len;
         const float w_scale = cov * inv_kernel_integral;
         for (int c = 0; c < 4; c++) {
            const float left_c  = float(Left0[c]  + ((Left1[c]  - Left0[c])  * alpha));
            const float right_c = float(Right0[c] + ((Right1[c] - Right0[c]) * alpha));
            const float delta   = left_c - right_c;
            Grad.grad_x[idx * 4 + c] += delta * float(nx) * w_scale;
            Grad.grad_y[idx * 4 + c] += delta * float(ny) * w_scale;
         }
      }
   }
}

// Continue an open curve through the guard band when it exits the unpadded domain.  Keep its endpoint normal and
// arc fraction so both colour lanes reach the outer boundary without stretching the ramp on the original curve.

bool diffusion_extend_endpoint(DiffusionVertex &Tip, double Direction, int Width, int Height)
{
   constexpr double edge = DIFFUSION_GUARD_TEXELS + DIFFUSION_JOIN_POS_EPS;
   double dx = Direction * Tip.tangent.x;
   double dy = Direction * Tip.tangent.y;
   const bool exits_x = ((Tip.pos.x <= edge) and (dx < -1e-9)) or ((Tip.pos.x >= Width - edge) and (dx > 1e-9));
   const bool exits_y = ((Tip.pos.y <= edge) and (dy < -1e-9)) or ((Tip.pos.y >= Height - edge) and (dy > 1e-9));
   if (not (exits_x or exits_y)) return false;

   // Limit travel along the edge for grazing tangents. At a corner either exit seals the barrier.
   const double major = std::max(std::abs(dx), std::abs(dy));
   if (exits_x and not exits_y) dx = std::copysign(major, dx);
   if (exits_y and not exits_x) dy = std::copysign(major, dy);
   const double scale = (edge + DIFFUSION_SOURCE_DISTANCE + DIFFUSION_LANE_RADIUS) / major;
   Tip.pos.x += dx * scale;
   Tip.pos.y += dy * scale;
   return true;
}

// Rasterise all flattened curves into the finest level using three coverage-aware lanes (right, centre, left)
// with joined chain tangents and deterministic collision handling.

void diffusion_rasterise_constraints(const std::vector<DiffusionFlattenedCurve> &FlattenedCurves,
   const std::vector<DiffusionCurve> &Curves, VCS Space, GCI Interpolation,
   DiffusionSolverLevel<4> &Level, DiffusionGradientField &Grad)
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

   // Identify continuous chains of curves whose endpoints and side colours match within tolerance, including
   // closed loops where the last curve of a chain meets the first.
   std::vector<uint32_t> chain_id(num_curves, 0);
   std::vector<bool> joined_start(num_curves, false);
   std::vector<bool> joined_end(num_curves, false);
   std::vector<agg::point_d> start_normal(num_curves);
   std::vector<agg::point_d> end_normal(num_curves);

   for (size_t i = 0; i < num_curves; i++) {
      start_normal[i] = FlattenedCurves[i].vertices.front().normal;
      end_normal[i]   = FlattenedCurves[i].vertices.back().normal;
   }

   uint32_t current_chain = 0;
   size_t chain_begin = 0;
   for (size_t i = 0; i < num_curves; i++) {
      chain_id[i] = current_chain;
      const bool next_joined = (i + 1 < num_curves) and
         diffusion_can_join(FlattenedCurves[i], FlattenedCurves[i + 1], Curves);

      if (next_joined) {
         joined_end[i] = true;
         joined_start[i + 1] = true;
         const auto miter = diffusion_miter_normal(FlattenedCurves[i].vertices.back().normal,
            FlattenedCurves[i + 1].vertices.front().normal);
         end_normal[i] = miter;
         start_normal[i + 1] = miter;
      }
      else {
         // Check whether the chain closes back onto its first curve.
         if (diffusion_can_join(FlattenedCurves[i], FlattenedCurves[chain_begin], Curves)) {
            joined_end[i] = true;
            joined_start[chain_begin] = true;
            const auto miter = diffusion_miter_normal(FlattenedCurves[i].vertices.back().normal,
               FlattenedCurves[chain_begin].vertices.front().normal);
            end_normal[i] = miter;
            start_normal[chain_begin] = miter;
         }
         current_chain++;
         chain_begin = i + 1;
      }
   }

   for (size_t i = 0; i < num_curves; i++) {
      const auto &flat = FlattenedCurves[i];
      const auto &curve = Curves[flat.source_index];

      float left_start[4], left_end[4], right_start[4], right_end[4];
      diffusion_prepare_colour(curve.left_start, Space, Interpolation, left_start);
      diffusion_prepare_colour(curve.left_end, Space, Interpolation, left_end);
      diffusion_prepare_colour(curve.right_start, Space, Interpolation, right_start);
      diffusion_prepare_colour(curve.right_end, Space, Interpolation, right_end);

      // Extra segments exist only during rasterisation. Joined ends and interior tips retain their original caps.
      auto start = flat.vertices.front();
      auto end = flat.vertices.back();
      const int last = int(flat.vertices.size()) - 1;
      const bool extend_start = (not joined_start[i]) and
         diffusion_extend_endpoint(start, -1.0, Level.width, Level.height);
      const bool extend_end = (not joined_end[i]) and
         diffusion_extend_endpoint(end, 1.0, Level.width, Level.height);
      const int first_seg = extend_start ? -1 : 0;
      const int last_seg = extend_end ? last : last - 1;
      for (int k = first_seg; k <= last_seg; k++) {
         const auto &v0 = (k < 0) ? start : flat.vertices[k];
         const auto &v1 = (k IS last) ? end : flat.vertices[k + 1];

         const agg::point_d n0 = (k IS 0) ? start_normal[i] : v0.normal;
         const agg::point_d n1 = (k + 1 IS last) ? end_normal[i] : v1.normal;

         const bool seg_start_open = (k IS first_seg) and (not joined_start[i]);
         const bool seg_end_open   = (k IS last_seg) and (not joined_end[i]);

         float l0[4], l1[4], r0[4], r1[4];
         diffusion::interpolate(left_start, left_end, v0.arc_fraction, l0);
         diffusion::interpolate(left_start, left_end, v1.arc_fraction, l1);
         diffusion::interpolate(right_start, right_end, v0.arc_fraction, r0);
         diffusion::interpolate(right_start, right_end, v1.arc_fraction, r1);

         const agg::point_d left_p0(v0.pos.x + (n0.x * DIFFUSION_SOURCE_DISTANCE),
            v0.pos.y + (n0.y * DIFFUSION_SOURCE_DISTANCE));
         const agg::point_d left_p1(v1.pos.x + (n1.x * DIFFUSION_SOURCE_DISTANCE),
            v1.pos.y + (n1.y * DIFFUSION_SOURCE_DISTANCE));

         const agg::point_d right_p0(v0.pos.x - (n0.x * DIFFUSION_SOURCE_DISTANCE),
            v0.pos.y - (n0.y * DIFFUSION_SOURCE_DISTANCE));
         const agg::point_d right_p1(v1.pos.x - (n1.x * DIFFUSION_SOURCE_DISTANCE),
            v1.pos.y - (n1.y * DIFFUSION_SOURCE_DISTANCE));

         diffusion_rasterise_colour_segment(left_p0, left_p1, l0, l1, seg_start_open, seg_end_open,
            chain_id[i], 1, Level.width, Level.height, accum, weight, best_cov, best_chain, best_side);
         diffusion_rasterise_colour_segment(right_p0, right_p1, r0, r1, seg_start_open, seg_end_open,
            chain_id[i], 0, Level.width, Level.height, accum, weight, best_cov, best_chain, best_side);
         diffusion_rasterise_centre_segment(v0.pos, v1.pos, l0, l1, r0, r1, seg_start_open, seg_end_open, Grad);
      }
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
#endif

// Exact 2D Galerkin coarsening (A_H = P^T A_h P) for piecewise-constant aggregation over 2x2 blocks of
// unconstrained fine cells.  Because A_h is a 5-point graph Laplacian with Dirichlet mask, A_H remains an exact
// 5-point SPD operator with per-face weights (wx, wy) and Dirichlet weight (wdir).  This guarantees unconditional
// convergence across all grid dimensions, curve positions and barrier geometries without ever averaging opposing
// Dirichlet colours.

template <int Channels>
bool diffusion_coarsen_galerkin(const DiffusionSolverLevel<Channels> &Fine, DiffusionSolverLevel<Channels> &Coarse)
{
   const int cw = std::max(1, (Fine.width + 1) / 2);
   const int ch = std::max(1, (Fine.height + 1) / 2);
   if (not Coarse.resize(cw, ch, true)) return false;

   const int fw = Fine.width;
   const int fh = Fine.height;
   const uint8_t *fmask = Fine.mask.data();
   const bool fine_coarse = Fine.is_coarse;

   // Pass 1: coarse mask (fixed iff every fine child is fixed) and Dirichlet boundary weights.
   for (int cy = 0; cy < ch; cy++) {
      for (int cx = 0; cx < cw; cx++) {
         int fixed_count = 0;
         int count = 0;
         float dir_sum = 0.0f;

         for (int dy = 0; dy < 2; dy++) {
            const int fy = (cy * 2) + dy;
            if (fy >= fh) continue;
            const size_t row = size_t(fy) * size_t(fw);

            for (int dx = 0; dx < 2; dx++) {
               const int fx = (cx * 2) + dx;
               if (fx >= fw) continue;
               const size_t fidx = row + size_t(fx);
               count++;
               if (fmask[fidx] IS 255) {
                  fixed_count++;
               }
               else if (fine_coarse) {
                  dir_sum += Fine.wdir[fidx];
               }
               else {
                  if ((fx > 0) and (fmask[fidx - 1] IS 255)) dir_sum += 1.0f;
                  if ((fx + 1 < fw) and (fmask[fidx + 1] IS 255)) dir_sum += 1.0f;
                  if ((fy > 0) and (fmask[fidx - size_t(fw)] IS 255)) dir_sum += 1.0f;
                  if ((fy + 1 < fh) and (fmask[fidx + size_t(fw)] IS 255)) dir_sum += 1.0f;
               }
            }
         }

         const size_t cidx = (size_t(cy) * size_t(cw)) + size_t(cx);
         if ((count > 0) and (fixed_count IS count)) {
            Coarse.mask[cidx] = 255;
            Coarse.wdir[cidx] = 0.0f;
         }
         else {
            Coarse.mask[cidx] = 0;
            Coarse.wdir[cidx] = dir_sum;
         }
      }
   }

   // Pass 2: exact inter-block face weights (wx to right coarse neighbour, wy to bottom coarse neighbour).
   for (int cy = 0; cy < ch; cy++) {
      for (int cx = 0; cx < cw; cx++) {
         const size_t cidx = (size_t(cy) * size_t(cw)) + size_t(cx);
         if (Coarse.mask[cidx] IS 255) continue;

         // Right face: fine edges from (2*cx + 1, fy) to (2*cx + 2, fy).
         const int fx_r = (cx * 2) + 1;
         if ((cx + 1 < cw) and (Coarse.mask[cidx + 1] != 255) and (fx_r + 1 < fw)) {
            float w = 0.0f;
            for (int dy = 0; dy < 2; dy++) {
               const int fy = (cy * 2) + dy;
               if (fy >= fh) continue;
               const size_t fidx = (size_t(fy) * size_t(fw)) + size_t(fx_r);
               if ((fmask[fidx] != 255) and (fmask[fidx + 1] != 255)) {
                  w += fine_coarse ? Fine.wx[fidx] : 1.0f;
               }
            }
            Coarse.wx[cidx] = w;
         }

         // Bottom face: fine edges from (fx, 2*cy + 1) to (fx, 2*cy + 2).
         const int fy_b = (cy * 2) + 1;
         if ((cy + 1 < ch) and (Coarse.mask[cidx + size_t(cw)] != 255) and (fy_b + 1 < fh)) {
            float w = 0.0f;
            const size_t row_b = size_t(fy_b) * size_t(fw);
            const size_t row_n = size_t(fy_b + 1) * size_t(fw);
            for (int dx = 0; dx < 2; dx++) {
               const int fx = (cx * 2) + dx;
               if (fx >= fw) continue;
               const size_t fidx = row_b + size_t(fx);
               if ((fmask[fidx] != 255) and (fmask[row_n + size_t(fx)] != 255)) {
                  w += fine_coarse ? Fine.wy[fidx] : 1.0f;
               }
            }
            Coarse.wy[cidx] = w;
         }
      }
   }

   return true;
}

// In-place red-black Gauss-Seidel smoother for (L u = Rhs) with Neumann outer boundaries and fixed Dirichlet
// constraints where Mask == 255.  Level 0 uses the uniform 5-point stencil; coarse levels use the exact Galerkin
// face/Dirichlet weights.  Each red or black pass updates only independent texels, so row-parallel execution is
// bit-for-bit deterministic.

template <int Channels>
void diffusion_smooth_rbgs(DiffusionSolverLevel<Channels> &Level, int Iterations)
{
   const int width  = Level.width;
   const int height = Level.height;
   if ((width < 2) and (height < 2)) return;

   float *sol = Level.solution.data();
   const float *rhs = Level.rhs.data();
   const uint8_t *mask = Level.mask.data();

   if (not Level.is_coarse) {
      for (int iter = 0; iter < Iterations; iter++) {
         for (int parity = 0; parity < 2; parity++) {
            diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
               for (int y = StartY; y < EndY; y++) {
                  const bool has_t = (y > 0);
                  const bool has_b = (y + 1 < height);
                  const size_t row  = size_t(y) * size_t(width);
                  const size_t row0 = has_t ? (row - size_t(width)) : row;
                  const size_t row1 = has_b ? (row + size_t(width)) : row;

                  for (int x = (y + parity) & 1; x < width; x += 2) {
                     const size_t idx = row + size_t(x);
                     if (mask[idx] IS 255) continue;

                     const bool has_l = (x > 0);
                     const bool has_r = (x + 1 < width);
                     const size_t out = idx * Channels;

                     if (has_l and has_r and has_t and has_b) {
                        const size_t left   = out - Channels;
                        const size_t right  = out + Channels;
                        const size_t top    = (row0 + size_t(x)) * Channels;
                        const size_t bottom = (row1 + size_t(x)) * Channels;
                        for (int c = 0; c < Channels; c++) {
                           sol[out + c] = (sol[left + c] + sol[right + c] +
                              sol[top + c] + sol[bottom + c] - rhs[out + c]) * 0.25f;
                        }
                     }
                     else {
                        const float inv_diag = 1.0f / float(int(has_l) + int(has_r) + int(has_t) + int(has_b));
                        const size_t left   = has_l ? (out - Channels) : out;
                        const size_t right  = has_r ? (out + Channels) : out;
                        const size_t top    = has_t ? ((row0 + size_t(x)) * Channels) : out;
                        const size_t bottom = has_b ? ((row1 + size_t(x)) * Channels) : out;
                        for (int c = 0; c < Channels; c++) {
                           float sum = -rhs[out + c];
                           if (has_l) sum += sol[left + c];
                           if (has_r) sum += sol[right + c];
                           if (has_t) sum += sol[top + c];
                           if (has_b) sum += sol[bottom + c];
                           sol[out + c] = sum * inv_diag;
                        }
                     }
                  }
               }
            });
         }
      }
      return;
   }

   const float *wx   = Level.wx.data();
   const float *wy   = Level.wy.data();
   const float *wdir = Level.wdir.data();

   for (int iter = 0; iter < Iterations; iter++) {
      for (int parity = 0; parity < 2; parity++) {
         diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
            for (int y = StartY; y < EndY; y++) {
               const size_t row  = size_t(y) * size_t(width);
               const size_t row0 = (y > 0) ? (row - size_t(width)) : row;
               const size_t row1 = (y + 1 < height) ? (row + size_t(width)) : row;

               for (int x = (y + parity) & 1; x < width; x += 2) {
                  const size_t idx = row + size_t(x);
                  if (mask[idx] IS 255) continue;

                  const float wl = (x > 0) ? wx[idx - 1] : 0.0f;
                  const float wr = wx[idx];
                  const float wt = (y > 0) ? wy[row0 + size_t(x)] : 0.0f;
                  const float wb = wy[idx];
                  const float diag = wl + wr + wt + wb + wdir[idx];
                  if (diag <= 0.0f) continue;

                  const float inv_diag = 1.0f / diag;
                  const size_t out    = idx * Channels;
                  const size_t left   = (x > 0) ? (out - Channels) : out;
                  const size_t right  = (x + 1 < width) ? (out + Channels) : out;
                  const size_t top    = (row0 + size_t(x)) * Channels;
                  const size_t bottom = (row1 + size_t(x)) * Channels;

                  for (int c = 0; c < Channels; c++) {
                     sol[out + c] = ((wl * sol[left + c]) + (wr * sol[right + c]) +
                        (wt * sol[top + c]) + (wb * sol[bottom + c]) - rhs[out + c]) * inv_diag;
                  }
               }
            }
         });
      }
   }
}

// Compute fine residual (Rhs - L u) on unconstrained texels and restrict it via R = P^T (sum over unconstrained
// children) directly into Coarse.rhs.  Zero heap allocations.

template <int Channels>
void diffusion_restrict_residual(const DiffusionSolverLevel<Channels> &Fine, DiffusionSolverLevel<Channels> &Coarse)
{
   const int fw = Fine.width;
   const int fh = Fine.height;
   const int cw = Coarse.width;
   const int ch = Coarse.height;
   const float *fsol    = Fine.solution.data();
   const float *frhs    = Fine.rhs.data();
   const uint8_t *fmask = Fine.mask.data();
   const uint8_t *cmask = Coarse.mask.data();
   float *crhs          = Coarse.rhs.data();
   const bool fine_coarse = Fine.is_coarse;
   const float *fwx   = fine_coarse ? Fine.wx.data() : nullptr;
   const float *fwy   = fine_coarse ? Fine.wy.data() : nullptr;
   const float *fwdir = fine_coarse ? Fine.wdir.data() : nullptr;

   diffusion_parallel_rows(ch, cw, [&](int StartY, int EndY) {
      for (int cy = StartY; cy < EndY; cy++) {
         for (int cx = 0; cx < cw; cx++) {
            const size_t cidx = (size_t(cy) * size_t(cw)) + size_t(cx);
            const size_t cout = cidx * Channels;
            if (cmask[cidx] IS 255) {
               for (int c = 0; c < Channels; c++) crhs[cout + c] = 0.0f;
               continue;
            }

            float sum[Channels] = { };
            for (int dy = 0; dy < 2; dy++) {
               const int fy = (cy * 2) + dy;
               if (fy >= fh) continue;
               const bool has_t = (fy > 0);
               const bool has_b = (fy + 1 < fh);
               const size_t row  = size_t(fy) * size_t(fw);
               const size_t row0 = has_t ? (row - size_t(fw)) : row;
               const size_t row1 = has_b ? (row + size_t(fw)) : row;

               for (int dx = 0; dx < 2; dx++) {
                  const int fx = (cx * 2) + dx;
                  if (fx >= fw) continue;
                  const size_t fidx = row + size_t(fx);
                  if (fmask[fidx] IS 255) continue;

                  const size_t cur = fidx * Channels;
                  if (not fine_coarse) {
                     const bool has_l = (fx > 0);
                     const bool has_r = (fx + 1 < fw);
                     if (has_l and has_r and has_t and has_b) {
                        const size_t left   = cur - Channels;
                        const size_t right  = cur + Channels;
                        const size_t top    = (row0 + size_t(fx)) * Channels;
                        const size_t bottom = (row1 + size_t(fx)) * Channels;
                        for (int c = 0; c < Channels; c++) {
                           const float lap = fsol[left + c] + fsol[right + c] +
                              fsol[top + c] + fsol[bottom + c] - (4.0f * fsol[cur + c]);
                           sum[c] += frhs[cur + c] - lap;
                        }
                     }
                     else {
                        const float diag = float(int(has_l) + int(has_r) + int(has_t) + int(has_b));
                        const size_t left   = has_l ? (cur - Channels) : cur;
                        const size_t right  = has_r ? (cur + Channels) : cur;
                        const size_t top    = has_t ? ((row0 + size_t(fx)) * Channels) : cur;
                        const size_t bottom = has_b ? ((row1 + size_t(fx)) * Channels) : cur;
                        for (int c = 0; c < Channels; c++) {
                           float nbrs = 0.0f;
                           if (has_l) nbrs += fsol[left + c];
                           if (has_r) nbrs += fsol[right + c];
                           if (has_t) nbrs += fsol[top + c];
                           if (has_b) nbrs += fsol[bottom + c];
                           sum[c] += frhs[cur + c] - (nbrs - (diag * fsol[cur + c]));
                        }
                     }
                  }
                  else {
                     const float wl = (fx > 0) ? fwx[fidx - 1] : 0.0f;
                     const float wr = fwx[fidx];
                     const float wt = has_t ? fwy[row0 + size_t(fx)] : 0.0f;
                     const float wb = fwy[fidx];
                     const float diag = wl + wr + wt + wb + fwdir[fidx];
                     const size_t left   = (fx > 0) ? (cur - Channels) : cur;
                     const size_t right  = (fx + 1 < fw) ? (cur + Channels) : cur;
                     const size_t top    = (row0 + size_t(fx)) * Channels;
                     const size_t bottom = (row1 + size_t(fx)) * Channels;
                     for (int c = 0; c < Channels; c++) {
                        const float lap = (wl * fsol[left + c]) + (wr * fsol[right + c]) +
                           (wt * fsol[top + c]) + (wb * fsol[bottom + c]) - (diag * fsol[cur + c]);
                        sum[c] += frhs[cur + c] - lap;
                     }
                  }
               }
            }

            for (int c = 0; c < Channels; c++) crhs[cout + c] = sum[c];
         }
      }
   });
}

// Restrict a level's RHS directly to the next coarser level via R = P^T (used during FMG initialisation where
// coarse solutions are still zero, so residual == rhs).

template <int Channels>
void diffusion_restrict_rhs(const DiffusionSolverLevel<Channels> &Fine, DiffusionSolverLevel<Channels> &Coarse)
{
   for (int cy = 0; cy < Coarse.height; cy++) {
      for (int cx = 0; cx < Coarse.width; cx++) {
         const size_t cidx = (size_t(cy) * size_t(Coarse.width)) + size_t(cx);
         const size_t cout = cidx * Channels;
         if (Coarse.mask[cidx] IS 255) {
            for (int c = 0; c < Channels; c++) Coarse.rhs[cout + c] = 0.0f;
            continue;
         }

         float sum[Channels] = { };
         for (int dy = 0; dy < 2; dy++) {
            const int fy = (cy * 2) + dy;
            if (fy >= Fine.height) continue;
            for (int dx = 0; dx < 2; dx++) {
               const int fx = (cx * 2) + dx;
               if (fx >= Fine.width) continue;
               const size_t fidx = (size_t(fy) * size_t(Fine.width)) + size_t(fx);
               if (Fine.mask[fidx] IS 255) continue;
               for (int c = 0; c < Channels; c++) sum[c] += Fine.rhs[fidx * Channels + c];
            }
         }

         for (int c = 0; c < Channels; c++) Coarse.rhs[cout + c] = sum[c];
      }
   }
}

// Piecewise-constant prolongation P (exact transpose of R = P^T). FMG initialises coarse error levels by
// assignment. Only the outer W-cycle needs the L-infinity norm of the correction added to the solution.

enum class DiffusionProlongation { ASSIGN, ADD, ADD_AND_MEASURE };

template <DiffusionProlongation Mode, int Channels>
float diffusion_prolongate(const DiffusionSolverLevel<Channels> &Coarse, DiffusionSolverLevel<Channels> &Fine,
   float Scale = 1.0f)
{
   constexpr bool measure = Mode IS DiffusionProlongation::ADD_AND_MEASURE;
   const int cw = Coarse.width;
   const int fw = Fine.width;
   const int fh = Fine.height;
   const float *csol    = Coarse.solution.data();
   float *fsol          = Fine.solution.data();
   const uint8_t *fmask = Fine.mask.data();

   diffusion_parallel_rows(fh, fw, [&](int StartY, int EndY) {
      for (int y = StartY; y < EndY; y++) {
         const size_t crow = size_t(y >> 1) * size_t(cw);
         const size_t frow = size_t(y) * size_t(fw);
         float local_max = 0.0f;

         for (int x = 0; x < fw; x++) {
            const size_t idx = frow + size_t(x);
            const size_t out = idx * Channels;
            if (fmask[idx] IS 255) {
               if constexpr (Mode IS DiffusionProlongation::ASSIGN) {
                  for (int c = 0; c < Channels; c++) fsol[out + c] = 0.0f;
               }
               continue;
            }

            const size_t cin = (crow + size_t(x >> 1)) * Channels;
            for (int c = 0; c < Channels; c++) {
               const float delta = csol[cin + c] * Scale;
               if constexpr (Mode IS DiffusionProlongation::ASSIGN) {
                  fsol[out + c] = delta;
               }
               else {
                  fsol[out + c] += delta;
                  if constexpr (measure) local_max = std::max(local_max, std::abs(delta));
               }
            }
         }
         if constexpr (measure) Fine.row_max[size_t(y)] = local_max;
      }
   });

   if constexpr (measure) return *std::max_element(Fine.row_max.begin(), Fine.row_max.end());
   return 0.0f;
}

// Compute the L-infinity residual norm on unconstrained texels of the finest level.  Deterministic across thread
// counts because std::max is associative and commutative.

template <int Channels>
float diffusion_max_residual(DiffusionSolverLevel<Channels> &Level)
{
   const int width  = Level.width;
   const int height = Level.height;
   const float *sol    = Level.solution.data();
   const float *rhs    = Level.rhs.data();
   const uint8_t *mask = Level.mask.data();

   diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
      for (int y = StartY; y < EndY; y++) {
         const bool has_t = (y > 0);
         const bool has_b = (y + 1 < height);
         const size_t row  = size_t(y) * size_t(width);
         const size_t row0 = has_t ? (row - size_t(width)) : row;
         const size_t row1 = has_b ? (row + size_t(width)) : row;
         float local_max = 0.0f;

         for (int x = 0; x < width; x++) {
            const size_t idx = row + size_t(x);
            if (mask[idx] IS 255) continue;

            const bool has_l = (x > 0);
            const bool has_r = (x + 1 < width);
            const size_t cur = idx * Channels;
            const float diag = float(int(has_l) + int(has_r) + int(has_t) + int(has_b));
            const size_t left   = has_l ? (cur - Channels) : cur;
            const size_t right  = has_r ? (cur + Channels) : cur;
            const size_t top    = has_t ? ((row0 + size_t(x)) * Channels) : cur;
            const size_t bottom = has_b ? ((row1 + size_t(x)) * Channels) : cur;

            for (int c = 0; c < Channels; c++) {
               float nbrs = 0.0f;
               if (has_l) nbrs += sol[left + c];
               if (has_r) nbrs += sol[right + c];
               if (has_t) nbrs += sol[top + c];
               if (has_b) nbrs += sol[bottom + c];
               const float lap = nbrs - (diag * sol[cur + c]);
               local_max = std::max(local_max, std::abs(rhs[cur + c] - lap));
            }
         }
         Level.row_max[size_t(y)] = local_max;
      }
   });

   return *std::max_element(Level.row_max.begin(), Level.row_max.end());
}

// Galerkin W-cycle with Braess over-relaxation (1.5x) on piecewise-constant prolongation, achieving mesh-independent
// convergence in 5-10 cycles even on 2048x2048 grids with thin barriers aligned to coarse block boundaries.

template <int Channels>
float diffusion_wcycle(size_t LevelIdx, std::vector<DiffusionSolverLevel<Channels>> &Pyramid)
{
   auto &lvl = Pyramid[LevelIdx];
   if (LevelIdx + 1 >= Pyramid.size()) {
      diffusion_smooth_rbgs(lvl, DIFFUSION_COARSE_SMOOTH);
      return 0.0f;
   }

   diffusion_smooth_rbgs(lvl, DIFFUSION_PRE_SMOOTH);

   auto &coarse = Pyramid[LevelIdx + 1];
   diffusion_restrict_residual(lvl, coarse);
   std::fill(coarse.solution.begin(), coarse.solution.end(), 0.0f);

   diffusion_wcycle(LevelIdx + 1, Pyramid);
   diffusion_wcycle(LevelIdx + 1, Pyramid);

   const float max_update = (LevelIdx IS 0) ?
      diffusion_prolongate<DiffusionProlongation::ADD_AND_MEASURE>(coarse, lvl, DIFFUSION_PROLONG_OVERRELAX) :
      diffusion_prolongate<DiffusionProlongation::ADD>(coarse, lvl, DIFFUSION_PROLONG_OVERRELAX);
   diffusion_smooth_rbgs(lvl, DIFFUSION_POST_SMOOTH);
   return max_update;
}

// Full-multigrid (FMG) error initialisation followed by convergent Galerkin W-cycles.  Coarse levels solve only
// for the homogeneous-Dirichlet error equation so fine-level constraints are never overwritten or averaged.

template <int Channels>
void diffusion_solve_multigrid(std::vector<DiffusionSolverLevel<Channels>> &Pyramid)
{
   if (Pyramid.empty()) return;

   if (Pyramid.size() IS 1) {
      diffusion_smooth_rbgs(Pyramid[0], DIFFUSION_COARSE_SMOOTH * 2);
      return;
   }

   // Stage A: FMG initialisation of the global error field from the coarsest level up to level 0.
   diffusion_restrict_residual(Pyramid[0], Pyramid[1]);
   for (size_t l = 1; l + 1 < Pyramid.size(); l++) {
      diffusion_restrict_rhs(Pyramid[l], Pyramid[l + 1]);
   }

   auto &coarsest = Pyramid.back();
   std::fill(coarsest.solution.begin(), coarsest.solution.end(), 0.0f);
   diffusion_smooth_rbgs(coarsest, DIFFUSION_COARSE_SMOOTH);

   for (size_t l = Pyramid.size() - 1; l > 1; l--) {
      diffusion_prolongate<DiffusionProlongation::ASSIGN>(Pyramid[l], Pyramid[l - 1]);
      diffusion_wcycle(l - 1, Pyramid);
   }

   diffusion_prolongate<DiffusionProlongation::ADD>(Pyramid[1], Pyramid[0]);
   diffusion_smooth_rbgs(Pyramid[0], DIFFUSION_POST_SMOOTH);

   // Stage B: Galerkin W-cycles on level 0 until both the coarse error correction and fine residual meet
   // tolerance, bounded by a deterministic cycle cap.
   for (int cycle = 0; cycle < DIFFUSION_MAX_CYCLES; cycle++) {
      const float max_update = diffusion_wcycle(0, Pyramid);
      if (max_update <= DIFFUSION_CONVERGE_UPDATE) {
         const float max_res = diffusion_max_residual(Pyramid[0]);
         if (max_res <= DIFFUSION_CONVERGE_RESIDUAL) break;
      }
   }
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

uint64_t diffusion_output_fingerprint(uint64_t ColourHash)
{
   uint64_t hash = 0xcbf29ce484222325ULL;
   hash ^= DIFFUSION_OUTPUT_FORMAT_VERSION;
   hash *= 0x100000001b3ULL;
   hash ^= ColourHash;
   hash *= 0x100000001b3ULL;
   return hash;
}

} // namespace

//********************************************************************************************************************
// Reuse exact solves across targets with different pixel footprints or user-space bounds.  Only the most recent
// solve needs flattened geometry, as cache hits go straight to bilinear sampling of the premultiplied rgba16 field.

std::span<agg::rgba16> extGradientDiffusion::get_field(int GridWidth, int GridHeight,
   const TClipRectangle<double> &SolveRect)
{
   size_t texels = 0;
   if (not diffusion_checked_texels(GridWidth, GridHeight, texels)) return {};

   const double rect_w = SolveRect.width();
   const double rect_h = SolveRect.height();
   if ((not std::isfinite(SolveRect.left)) or (not std::isfinite(SolveRect.top)) or
       (not std::isfinite(rect_w)) or (not std::isfinite(rect_h)) or
       (rect_w <= 0.0) or (rect_h <= 0.0)) return {};

   const uint64_t geom_hash   = diffusion_geometry_fingerprint(Curves, Units, GridWidth, GridHeight, SolveRect);
   const uint64_t colour_hash = diffusion_colour_fingerprint(geom_hash, Curves, ColourSpace, Interpolation);
   const uint64_t output_hash = diffusion_output_fingerprint(colour_hash);

   size_t total_texels = texels;
   for (auto it = Fields.begin(); it != Fields.end(); ++it) {
      if ((it->hash IS output_hash) and (it->width IS GridWidth) and (it->height IS GridHeight)) {
         Fields.splice(Fields.begin(), Fields, it);
         return it->pixels;
      }
      total_texels += it->pixels.size();
   }

   // Evict before allocating the solver's scratch buffers to keep peak memory down.
   while ((Fields.size() >= DIFFUSION_MAX_FIELDS) or (total_texels > DIFFUSION_CACHE_TEXELS)) {
      total_texels -= Fields.back().pixels.size();
      Fields.pop_back();
   }

   // Stage 1: flatten curves once per geometry/grid configuration.  Palette-only changes reuse FlattenedCurves.

   if (geom_hash != GeometryHash) {
      diffusion_flatten_curves(Curves, SolveRect, GridWidth, GridHeight, FlattenedCurves);
      GeometryHash = geom_hash;
   }

   // Stage 2: rasterise the colour constraints and centre-line normal gradients into the finest level.

   std::vector<DiffusionSolverLevel<4>> pyramid;
   pyramid.emplace_back();
   DiffusionGradientField grad_field;
   if ((not pyramid[0].resize(GridWidth, GridHeight, false)) or
       (not grad_field.resize(GridWidth, GridHeight))) return {};
   #ifndef NDEBUG
   const bool dump = diffusion_debug_dump_enabled();
   if (dump) grad_field.centre_mask.resize(pyramid[0].mask.size());
   #endif

   diffusion_rasterise_constraints(FlattenedCurves, Curves, ColourSpace, Interpolation, pyramid[0], grad_field);

   #ifndef NDEBUG
   std::vector<float> debug_constraints;
   if (dump) debug_constraints = pyramid[0].solution;
   #endif

   // Stage 3: compute the Poisson right-hand side div(grad), release gradient scratch buffers (unless dumping),
   // and solve via FMG + convergent V-cycles.

   bool has_constraints = false;
   for (uint8_t m : pyramid[0].mask) {
      if (m) { has_constraints = true; break; }
   }

   if (has_constraints) {
      diffusion_compute_divergence(grad_field, pyramid[0]);

      #ifndef NDEBUG
      if (not dump) grad_field.clear();
      #else
      grad_field.clear();
      #endif

      while ((pyramid.back().width > 4) or (pyramid.back().height > 4)) {
         DiffusionSolverLevel<4> coarse;
         if (not diffusion_coarsen_galerkin(pyramid.back(), coarse)) break;
         pyramid.push_back(std::move(coarse));
      }

      diffusion_solve_multigrid(pyramid);
   }

   #ifndef NDEBUG
   if (dump) diffusion_maybe_dump_debug(pyramid[0], grad_field, debug_constraints);
   #endif

   // Stage 6: quantise the premultiplied float field.  Sampling remains premultiplied; the renderer converts each
   // filtered span to straight alpha afterwards so translucent boundaries do not develop dark fringes.

   const auto &solution = pyramid[0].solution;
   auto &field = Fields.emplace_front(DiffusionField { output_hash, GridWidth, GridHeight, {} });
   field.pixels.resize(texels);
   auto *pixels = field.pixels.data();
   const float *sol = solution.data();

   if (Interpolation IS GCI::OKLAB) {
      diffusion_parallel_rows(GridHeight, GridWidth, [&](int StartY, int EndY) {
         const size_t start = size_t(StartY) * size_t(GridWidth);
         const size_t end   = size_t(EndY) * size_t(GridWidth);
         for (size_t i = start; i < end; i++) {
            const float *sample = sol + (i * 4);
            const float alpha = std::clamp(sample[3], 0.0f, 1.0f);
            float red = 0.0f, green = 0.0f, blue = 0.0f;
            if (alpha > 0.0f) {
               // Gamut mapping operates on straight OKLab.  Cache premultiplied linear RGB for the bilinear span filter.
               const double scale = (sample[3] IS 1.0f) ? 1.0 : (1.0 / sample[3]);
               const auto rgb = map_oklab_to_linear_rgb(
                  { sample[0] * scale, sample[1] * scale, sample[2] * scale }, alpha);
               red   = std::clamp(float(rgb.r * alpha), 0.0f, alpha);
               green = std::clamp(float(rgb.g * alpha), 0.0f, alpha);
               blue  = std::clamp(float(rgb.b * alpha), 0.0f, alpha);
            }
            pixels[i] = agg::rgba16(agg::uround(red * 65535.0), agg::uround(green * 65535.0),
               agg::uround(blue * 65535.0), agg::uround(alpha * 65535.0));
         }
      });
   }
   else {
      diffusion_parallel_rows(GridHeight, GridWidth, [&](int StartY, int EndY) {
         const size_t start = size_t(StartY) * size_t(GridWidth);
         const size_t end   = size_t(EndY) * size_t(GridWidth);
         for (size_t i = start; i < end; i++) {
            const float *sample = sol + (i * 4);
            const float alpha = std::clamp(sample[3], 0.0f, 1.0f);
            const float red   = std::clamp(sample[0], 0.0f, alpha);
            const float green = std::clamp(sample[1], 0.0f, alpha);
            const float blue  = std::clamp(sample[2], 0.0f, alpha);
            pixels[i] = agg::rgba16(agg::uround(red * 65535.0), agg::uround(green * 65535.0),
               agg::uround(blue * 65535.0), agg::uround(alpha * 65535.0));
         }
      });
   }

   return field.pixels;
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
