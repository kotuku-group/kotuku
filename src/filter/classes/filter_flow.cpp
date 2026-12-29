/*********************************************************************************************************************

-CLASS-
FlowFX: Synthesises directional height maps and fibre fields along a 2D vector or angle field.

FlowFX is a generator effect that renders a 2D direction field in one of three #Mode settings.  `STREAMLINES` traces
curves from a deterministic seeding lattice and splats analytical cross-section height profiles, which suits flowing
hair locks, combed fur, felt, wool and coarse fibres.  `LIC` (line integral convolution) smears a fine seeded grain
along the field at every pixel, which suits brushed metal, silk sheen, velvet and dense undercoat where individual
strands approach the pixel scale.  `FOLDS` raises cloth-like folds whose crests follow the streamlines of the `CURL`
field, which gives displacement maps for draped satin, pleats, crepe and creased linen.

The direction field is built in (#FieldMode `CURL` or `PERLIN_ANGLE`), or read from an earlier result or standard
source through #FieldFilter or #FieldType.  `INPUT_VECTOR` reads a `VECTOR_F32` direction, or the red and green
channels of an `RGBA8` image decoded as `(2R - 1, 2G - 1)`.  `INPUT_ANGLE` reads a `SCALAR_F32` value, or the
#FieldChannel of an image, as an angle in turns: `[0, 1)` covers `[0, 360)` degrees clockwise from `+X`.  Directions
are in primitive coordinates.  #FieldStrength blends the field with the base direction given by #Angle.

By default FlowFX outputs a `SCALAR_F32` height field (`OutputMode = HEIGHT`) so results feed directly into
@LightingFX, @GradientMapFX, @DisplacementFX and @CompositeFX without 8-bit quantisation.  Setting #OutputMode to
`IMAGE` renders an opaque greyscale `RGBA8` preview.  #Content selects what is rendered: the `HEIGHT` map, a
per-strand `ID` in `[0, 1)` for colour variation, the accumulated strand `COVERAGE` in `[0, 1]`, the unit tangent
`DIRECTION` as a `VECTOR_F32` surface (which requires `OutputMode = VECTOR`), anti-aliased `COLOUR` strands drawn
through the #ColourMap or #Stops ramp, or the `DISTANCE` along each strand.  `LIC` and `FOLDS` modes support `HEIGHT`
and `DIRECTION` only.

Lengths are in primitive units.  Percentages in #CellWidth, #WavelengthX and #OriginX refer to the width of the
filter region, percentages in #CellHeight, #WavelengthY and #OriginY refer to its height, and percentages in
#StepLength, #StrandWidth and #FoldLength refer to the normalised diagonal of the filter region
(`sqrt((width^2 + height^2) / 2)`).
Percentages in #MinSeparation and #MinGap refer to the resolved nominal #StrandWidth.
#OriginX and #OriginY are measured from the top-left corner of the filter region.  In `LIC` mode #StrandWidth is the
grain scale and #Steps is the number of steps traced in each direction.

#Layers and #LayerScale add finer strands over the primary locks in `STREAMLINES` mode.  Each layer seeds its own
strands along the same direction field.

#PeriodX and #PeriodY repeat the output after a whole number of cells when #MinSeparation and #MinGap are zero.  The
built-in field must then repeat too:
`PeriodX * CellWidth` must be a whole multiple of #WavelengthX (likewise for Y), and #Lacunarity must be an integer if
#Octaves is greater than 1.  In `LIC` mode the grain is rounded to a whole number of grain cells per period.

#Density, #StrandWidth, #Angle, #FieldStrength and #PeakHeight can also vary across the area through parameter maps
configured with @FilterEffect.SetKey(), for example `fx.acSetKey('Angle', 'noise -45 45')`.  In `STREAMLINES` mode
each map is sampled once at a strand's seed, before the strand's random variation is applied, so a strand is never
cut by a change in the map.  `LIC` and `FOLDS` modes sample the maps at each output pixel.  Percentages in a mapped
#StrandWidth refer to the normalised diagonal of the filter region.

All seeding and integration decisions depend only on #Seed and cell coordinates, so clipped, partial and full redraws
produce identical pixels.  With #MinSeparation or #MinGap enabled, strands are accepted in a deterministic pass across
the full filter region so these redraws use the same set of strands.  Streamline cost grows with the number of strands
and their steps, so prefer `LIC` mode once strand spacing approaches the pixel scale.

In `STREAMLINES` mode, #Taper, #WidthJitter and #HeightJitter can also be mapped.  Each value is sampled at the strand
seed and held for the full strand.

In SVG, the effect is declared with the `xvg:feFlow` element and its parameter maps with `xvg:param` children.  See
#XMLDef and the XVG Reference Manual for the attributes.

-END-

*********************************************************************************************************************/

#include "../../link/simd_avx2.h"
#include "flow_lic_simd.h"
#include "filter_colour_ramp.h"
#include <atomic>
#include <numeric>

enum flow_param : uint16_t {
   FLOW_PARAM_DENSITY,
   FLOW_PARAM_STRAND_WIDTH,
   FLOW_PARAM_ANGLE,
   FLOW_PARAM_FIELD_STRENGTH,
   FLOW_PARAM_PEAK_HEIGHT, FLOW_PARAM_TAPER, FLOW_PARAM_WIDTH_JITTER, FLOW_PARAM_HEIGHT_JITTER
};

static constexpr std::array glFlowParams {
   filter_param_desc { "Density", "density", FLOW_PARAM_DENSITY,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, FLOW_MAX_DENSITY, FEM::CLAMP },
   filter_param_desc { "StrandWidth", "strandWidth", FLOW_PARAM_STRAND_WIDTH, filter_param_kind::UNIT,
      filter_param_cadence::POINT, std::numeric_limits<double>::denorm_min(),
      std::numeric_limits<double>::infinity(), FEM::CLAMP },
   filter_param_desc { "Angle", "angle", FLOW_PARAM_ANGLE, filter_param_kind::DOUBLE, filter_param_cadence::POINT,
      -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(), FEM::CLAMP },
   filter_param_desc { "FieldStrength", "fieldStrength", FLOW_PARAM_FIELD_STRENGTH,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, 1.0, FEM::CLAMP },
   filter_param_desc { "PeakHeight", "peakHeight", FLOW_PARAM_PEAK_HEIGHT, filter_param_kind::DOUBLE,
      filter_param_cadence::POINT, 0.0, std::numeric_limits<double>::infinity(), FEM::CLAMP },
   filter_param_desc { "Taper", "taper", FLOW_PARAM_TAPER,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, FLOW_MAX_TAPER, FEM::CLAMP },
   filter_param_desc { "WidthJitter", "widthJitter", FLOW_PARAM_WIDTH_JITTER,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, FLOW_MAX_WIDTH_JITTER, FEM::CLAMP },
   filter_param_desc { "HeightJitter", "heightJitter", FLOW_PARAM_HEIGHT_JITTER,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, 1.0, FEM::CLAMP }
};

class extFlowFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::FLOWFX;
   static constexpr CSTRING CLASS_NAME = "FlowFX";
   using create = kt::Create<extFlowFX>;

   // Exported fields are declared first, in the order of the field table, so that their concrete offsets match it.
   // Eight-byte aligned fields precede four-byte aligned fields to avoid padding between them.
   std::string ColourMap;
   kt::vector<GradientStop> Stops;
   int64_t Seed = 0;
   Unit WavelengthX = Unit(0.25, FD_SCALED);
   Unit WavelengthY = Unit(0.25, FD_SCALED);
   Unit OriginX = Unit(0.0, FD_SCALED);
   Unit OriginY = Unit(0.0, FD_SCALED);
   Unit CellWidth = Unit(0.04, FD_SCALED);
   Unit CellHeight = Unit(0.04, FD_SCALED);
   Unit StepLength = Unit(0.01, FD_SCALED);
   Unit StrandWidth = Unit(0.008, FD_SCALED);
   Unit MinSeparation = Unit(0.0, FD_SCALED);
   Unit MinGap = Unit(0.0, FD_SCALED);
   Unit FoldLength = Unit(0.4, FD_SCALED);
   double Persistence = 0.5;
   double Lacunarity = 2.0;
   double Angle = 0.0;
   double FieldStrength = 1.0;
   double Density = 1.0;
   double Jitter = 1.0;
   double StepsJitter = 0.25;
   double WidthJitter = 0.2;
   double Taper = 1.0;
   double PeakHeight = 1.0;
   double HeightJitter = 0.15;
   double LayerScale = 0.5;
   FLM Mode = FLM::STREAMLINES;
   FLD FieldMode = FLD::CURL;
   MCH FieldChannel = MCH::LUMINANCE;
   FLC CombineMode = FLC::MAX;
   FLK Content = FLK::HEIGHT;
   FOM OutputMode = FOM::HEIGHT;
   GEZ Easing = GEZ::LINEAR;
   FLS Stacking = FLS::RANDOM;
   VLC LineCap = VLC::ROUND;
   int Octaves = 2;
   int Steps = 24;
   int Bidirectional = TRUE;
   int PeriodX = 0;
   int PeriodY = 0;
   int Layers = 1;
   FLF Flags = FLF::NIL;

   std::array<filter_named_input, 1> MapInputs = {{
      { "Field", { .Kind = filter_input_kind::VECTOR_MAP, .ContributesRegion = false, .Optional = true,
         .XChannel = filter_map_channel::RED, .YChannel = filter_map_channel::GREEN,
         .Interpolation = filter_interpolation::BILINEAR, .Edge = FEM::CLAMP, .WholeProducer = true }, "field" }
   }};
   filter_named_input &FieldInput = MapInputs[0];
   extFilterCurve *ProfileCurve = nullptr;
   enum : uint16_t { PROFILE };
   static const std::array<filter_curve_slot, 1> CurveSlots;

   static bool slot_active(const extFilterEffect *Effect, size_t Slot) {
      if (Slot != 0) return false;
      const auto flow = (const extFlowFX *)Effect;
      return (flow->FieldMode IS FLD::INPUT_VECTOR) or (flow->FieldMode IS FLD::INPUT_ANGLE);
   }

   filter_effect_extension Extension = {
      .Inputs = std::span(MapInputs),
      .Format = filter_surface_format::SCALAR_F32,
      .Active = slot_active,
      .Params = glFlowParams,
      .ParamActive = [](const extFilterEffect *Effect, uint16_t ParamID) {
         return (ParamID < FLOW_PARAM_TAPER) or (((const extFlowFX *)Effect)->Mode IS FLM::STREAMLINES);
      },
      .Curves = CurveSlots,
      .CurveActive = [](const extFilterEffect *Effect, uint16_t Slot) {
         const auto self = (const extFlowFX *)Effect;
         return (self->Mode IS FLM::STREAMLINES) or
            ((self->Mode IS FLM::FOLDS) and (self->Content IS FLK::HEIGHT));
      },
      .ParamSampling = [](const extFilterEffect *Effect, uint16_t ParamID, filter_sampling &Sampling) {
         // The fold phase gradient reads neighbouring map pixels.
         if ((((const extFlowFX *)Effect)->Mode IS FLM::FOLDS) and
             ((ParamID IS FLOW_PARAM_ANGLE) or (ParamID IS FLOW_PARAM_FIELD_STRENGTH) or
              (ParamID IS FLOW_PARAM_STRAND_WIDTH))) {
            Sampling.Access = filter_access::BOUNDED;
            Sampling.X = Sampling.Y = 1;
         }
      }
   };

   std::unique_ptr<GradientColours> Colours; // Sampled ramp of ColourMap or Stops for COLOUR content

   filter_sampling sampling() const {
      return { .EntireRegion = (Mode IS FLM::STREAMLINES) and
         ((MinSeparation.Value > 0.0) or (MinGap.Value > 0.0)) };
   }

   extFlowFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::NONE;
      FilterExtension = &Extension;
   }
};

const std::array<filter_curve_slot, 1> extFlowFX::CurveSlots {
   make_filter_curve_slot<extFlowFX, &extFlowFX::ProfileCurve>("Profile", "profile", PROFILE)
};

using FLOWFX_Profile = filter_curve_fields<extFlowFX::PROFILE>;

//********************************************************************************************************************

static double flow_trace_reach(const extFlowFX &Effect, double StepLength)
{
   if (Effect.Mode IS FLM::FOLDS) return 0.0; // No streamline or kernel tracing
   if (Effect.Mode IS FLM::LIC) {
      // Fractional grain taps can require the midpoint of the step after the last whole tap.
      return (Effect.Content IS FLK::DIRECTION) ? 0.0 : (double(Effect.Steps) + 0.5) * StepLength;
   }
   const double steps = std::min(double(FLOW_MAX_STEPS),
      std::ceil(double(Effect.Steps) * (1.0 + Effect.StepsJitter)));
   return (Effect.Bidirectional ? std::ceil(steps * 0.5) : steps) * StepLength;
}

//********************************************************************************************************************

static void update_flow_format(extFlowFX *Self)
{
   if ((Self->Content IS FLK::DIRECTION) or (Self->OutputMode IS FOM::VECTOR)) {
      Self->Extension.Format = filter_surface_format::VECTOR_F32;
   }
   else if (Self->OutputMode IS FOM::IMAGE) Self->Extension.Format = filter_surface_format::RGBA8;
   else Self->Extension.Format = filter_surface_format::SCALAR_F32;
}

static flow_vec2 flow_angle_unit(double Turns)
{
   if (not std::isfinite(Turns)) {
      return { std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN() };
   }
   const double theta = Turns * FLOW_TWO_PI;
   return { std::cos(theta), std::sin(theta) };
}

// A projected streamline segment in local device coordinates, ready for banded capsule splatting.  (TX, TY) is the
// unit tangent of the segment in primitive coordinates.  TA and TB are the seed-relative taper positions of its ends,
// and TMin is the strand's backward tip: -1 for a bidirectional trace and 0 for a forward-only trace.
//
// For DISTANCE content, TX and TY are instead the distances of A and B from the start of the strand, and ID is the
// length of the strand, all in primitive units.

struct flow_segment {
   struct tip_distances { float Before, After; };

   float AX, AY;
   float BX, BY;
   float TA, TB;
   union {
      float TMin;          // Round caps extrapolate taper beyond segment ends.
      tip_distances Tips;  // Flat caps use the distances to the two ends instead.
   };
   float Radius;
   float Peak;
   double Taper;
   float TX, TY;
   float ID;
   uint32_t StrandIndex;
   int Left, Top, Right, Bottom;
};

//********************************************************************************************************************
// FlowFX pixels sample the half-open primitive region at their centres.  Each affine coordinate is monotonic along
// a scanline, so its accepted range can be found using the same comparisons as an individual pixel test.

struct flow_span {
   int Left, Right;
};

template<class Fn>
static flow_span flow_clip_axis(int Size, double Low, double High, bool Increasing, const Fn &Project)
{
   if (not (Low < High)) return { 0, 0 };
   const double left = Project(0), right = Project(Size - 1);
   auto first = [&](const auto &Test) {
      if (Test(left)) return 0;
      if (not Test(right)) return Size;
      int lo = 1, hi = Size - 1;
      while (lo < hi) {
         const int mid = lo + (hi - lo) / 2;
         if (Test(Project(mid))) hi = mid;
         else lo = mid + 1;
      }
      return lo;
   };

   if (Increasing) {
      return { first([&](double P) { return P >= Low; }), first([&](double P) { return P >= High; }) };
   }
   return { first([&](double P) { return P < High; }), first([&](double P) { return P < Low; }) };
}

constexpr int FLOW_SCAN_BLOCK = 32;

struct flow_region_clip {
   agg::trans_affine Transform;
   TClipRectangle<double> Region;
   int Width;
   int SceneX, SceneY;
   bool AxisAligned;
   flow_span XSpan{}, YSpan{};

   flow_region_clip(const agg::trans_affine &Inverse, const TClipRectangle<double> &Bounds, int Width, int Height,
      int SceneX, int SceneY) : Transform(Inverse), Region(Bounds), Width(Width), SceneX(SceneX), SceneY(SceneY),
      AxisAligned((Inverse.shx IS 0.0) and (Inverse.shy IS 0.0)) {
      if (AxisAligned) {
         XSpan = flow_clip_axis(Width, Region.left, Region.right, Transform.sx >= 0.0,
            [&](int X) { return (centre(X, SceneX) * Transform.sx) + Transform.tx; });
         YSpan = flow_clip_axis(Height, Region.top, Region.bottom, Transform.sy >= 0.0,
            [&](int Y) { return (centre(Y, SceneY) * Transform.sy) + Transform.ty; });
      }
   }

   static double centre(int Pixel, int Origin) { return double(int64_t(Origin) + Pixel) + 0.5; }

   static double project(double X, double Scale, double Row, double Translation) {
      return ((X * Scale) + Row) + Translation;
   }

   flow_span span(int Y) const {
      if (AxisAligned) return ((Y >= YSpan.Left) and (Y < YSpan.Right)) ? XSpan : flow_span{ 0, 0 };

      const double qy = centre(Y, SceneY);
      const double row_x = qy * Transform.shx, row_y = qy * Transform.sy;
      const auto x_span = flow_clip_axis(Width, Region.left, Region.right, Transform.sx >= 0.0,
         [&](int X) { return project(centre(X, SceneX), Transform.sx, row_x, Transform.tx); });
      const auto y_span = flow_clip_axis(Width, Region.top, Region.bottom, Transform.shy >= 0.0,
         [&](int X) { return project(centre(X, SceneX), Transform.shy, row_y, Transform.ty); });
      const int left = std::max(x_span.Left, y_span.Left);
      return { left, std::max(left, std::min(x_span.Right, y_span.Right)) };
   }

   template<class Fn>
   void sample_row(int Y, flow_span Span, const Fn &Visit) const {
      const double qy = centre(Y, SceneY);
      if (AxisAligned) {
         const double py = (qy * Transform.sy) + Transform.ty;
         for (int x = Span.Left; x < Span.Right; x++) {
            Visit(x, (centre(x, SceneX) * Transform.sx) + Transform.tx, py);
         }
      }
      else {
         const double row_x = qy * Transform.shx, row_y = qy * Transform.sy;
         for (int x = Span.Left; x < Span.Right; x++) {
            const double qx = centre(x, SceneX);
            Visit(x, project(qx, Transform.sx, row_x, Transform.tx), project(qx, Transform.shy, row_y, Transform.ty));
         }
      }
   }
};

//********************************************************************************************************************
// Numerical rows are zero outside the primitive region.  Image rows are transparent there.

enum class flow_output { SCALAR, VECTOR, SRGB, LINEAR_RGB, COLOUR };

struct flow_writer {
   flow_output Format;
   float *Data = nullptr;
   uint8_t *Image = nullptr;
   std::ptrdiff_t Stride = 0;
   uint8_t R = 0, G = 0, B = 0, A = 0;

   flow_writer(extFlowFX *Self, bool IsNumeric, float *Floats, const filter_surface_view &Layout, bool Linear) {
      if (IsNumeric) {
         Format = (Self->OutputMode IS FOM::VECTOR) ? flow_output::VECTOR : flow_output::SCALAR;
         Data = Floats;
         Stride = Layout.Stride / std::ptrdiff_t(sizeof(float));
      }
      else {
         Format = (Self->Content IS FLK::COLOUR) ? flow_output::COLOUR :
            (Linear ? flow_output::LINEAR_RGB : flow_output::SRGB);
         Image = Self->Target->Data;
         Stride = Self->Target->LineWidth;
         const auto &fmt = *Self->Target->ColourFormat;
         R = fmt.RedPos >> 3;
         G = fmt.GreenPos >> 3;
         B = fmt.BluePos >> 3;
         A = fmt.AlphaPos >> 3;
      }
   }

   template<class Fn>
   void dispatch(const Fn &Run) const {
      switch (Format) {
         case flow_output::SCALAR:     Run.template operator()<flow_output::SCALAR>(); break;
         case flow_output::VECTOR:     Run.template operator()<flow_output::VECTOR>(); break;
         case flow_output::SRGB:       Run.template operator()<flow_output::SRGB>(); break;
         case flow_output::LINEAR_RGB: Run.template operator()<flow_output::LINEAR_RGB>(); break;
         case flow_output::COLOUR:     Run.template operator()<flow_output::COLOUR>(); break;
      }
   }

   template<flow_output Output>
   auto row(int Y) const {
      const auto offset = std::ptrdiff_t(Y) * Stride;
      if constexpr ((Output IS flow_output::SCALAR) or (Output IS flow_output::VECTOR)) return Data + offset;
      else return Image + offset;
   }

   template<flow_output Output>
   void clear(auto *Row, int Left, int Right) const {
      if constexpr (Output IS flow_output::SCALAR) std::fill_n(Row + Left, Right - Left, 0.0f);
      else if constexpr (Output IS flow_output::VECTOR) {
         std::fill_n(Row + (std::ptrdiff_t(Left) * 2), std::ptrdiff_t(Right - Left) * 2, 0.0f);
      }
      else std::fill_n(Row + (std::ptrdiff_t(Left) * 4), std::ptrdiff_t(Right - Left) * 4, uint8_t(0));
   }

   template<flow_output Output>
   void scalar(auto *Row, int X, float Value) const {
      if constexpr (Output IS flow_output::SCALAR) Row[X] = Value;
      else {
         uint8_t *pixel = Row + (std::ptrdiff_t(X) * 4);
         const double v = std::clamp(double(Value), 0.0, 1.0);
         uint8_t grey = 0;
         if (v > 0.0) {
            if constexpr (Output IS flow_output::LINEAR_RGB) grey = glLinearRGB.invert16(uint16_t(v * 65535.0 + 0.5));
            else grey = uint8_t(v * 255.0 + 0.5);
         }
         pixel[R] = pixel[G] = pixel[B] = grey;
         pixel[A] = 255;
      }
   }

   static uint8_t colour_byte(float Value) {
      return (Value > 0.0f) ? uint8_t(double(std::min(Value, 255.0f)) + 0.5) : uint8_t(0);
   }

   // Writes a premultiplied colour (PR, PG, PB, PA) as a straight-alpha pixel.

   void colour(uint8_t *Row, int X, float PR, float PG, float PB, float PA) const {
      uint8_t *pixel = Row + (std::ptrdiff_t(X) * 4);
      const uint8_t alpha = colour_byte(PA * 255.0f);
      if (not alpha) {
         pixel[R] = pixel[G] = pixel[B] = pixel[A] = 0;
         return;
      }

      const float inv = 255.0f / PA;
      pixel[R] = colour_byte(PR * inv);
      pixel[G] = colour_byte(PG * inv);
      pixel[B] = colour_byte(PB * inv);
      pixel[A] = alpha;
   }

   void vector(float *Row, int X, float VX, float VY) const {
      float *out = Row + (std::ptrdiff_t(X) * 2);
      out[0] = VX;
      out[1] = VY;
   }
};

//********************************************************************************************************************
// Select the easing curve once for the draw.  Untapered capsules need no easing.

using flow_ease_fn = double (*)(double);

static flow_ease_fn flow_easing(GEZ Easing)
{
   auto fn = []<GEZ Curve>() -> flow_ease_fn { return [](double T) { return gez_ease(Curve, T); }; };
   switch (Easing) {
      case GEZ::IN:            return fn.operator()<GEZ::IN>();
      case GEZ::OUT:           return fn.operator()<GEZ::OUT>();
      case GEZ::IN_OUT:        return fn.operator()<GEZ::IN_OUT>();
      case GEZ::CUBIC_IN:      return fn.operator()<GEZ::CUBIC_IN>();
      case GEZ::CUBIC_OUT:     return fn.operator()<GEZ::CUBIC_OUT>();
      case GEZ::CUBIC_IN_OUT:  return fn.operator()<GEZ::CUBIC_IN_OUT>();
      case GEZ::CIRCLE_IN:     return fn.operator()<GEZ::CIRCLE_IN>();
      case GEZ::CIRCLE_OUT:    return fn.operator()<GEZ::CIRCLE_OUT>();
      case GEZ::CIRCLE_IN_OUT: return fn.operator()<GEZ::CIRCLE_IN_OUT>();
      default:                return fn.operator()<GEZ::LINEAR>();
   }
}

struct flow_capsule_prep {
   double DX, DY, InvLen2, DeltaT;
   double Radius, InvRadius, CoverageScale, Peak, Outer2;
};

// Bounds the pixels of each row that can lie within the outer radius of a capsule.  The capsule is the union of the
// discs at its ends and the slab between them, so each row meets it in the union of three intervals.  The slab's
// limit between the ends is dropped when the capsule is less than one pixel wide in x, which only widens the span,
// and the span is padded by one pixel on each side so that rounding cannot exclude a pixel that the distance test
// accepts.  Computing a span costs about as much as testing a few pixels, so the bounding box is retained unless it
// is at least FLOW_TIGHT_SPAN_SAVING pixels wider than the slab's interval on a row.  The threshold was chosen from
// instruction counts: short strands gain little, but long diagonal segments scan far fewer pixels.  Near-horizontal
// capsules fill their bounding box, and coordinates beyond the float integer range are not narrowed.

constexpr double FLOW_TIGHT_SPAN_SAVING = 4.0;

struct flow_capsule_rows {
   bool Active = false;
   bool Proj = false;
   double DX = 0, DY = 0, Outer2 = 0;
   double PerpSlope = 0, PerpHalf = 0; // Within the outer radius of the axis: qx = qy * PerpSlope -/+ PerpHalf
   double ProjSlope = 0, ProjLo = 0, ProjHi = 0; // Between the ends: qx = qy * ProjSlope + [ProjLo, ProjHi]

   flow_capsule_rows(const flow_segment &Seg, const flow_capsule_prep &Prep, double Outer) {
      constexpr double LIMIT = 0x1p24;
      if (not (std::abs(Prep.DY) >= 1.0)) return;
      if (not ((std::abs(Seg.AX) < LIMIT) and (std::abs(Seg.AY) < LIMIT) and (std::abs(Seg.BX) < LIMIT) and
         (std::abs(Seg.BY) < LIMIT) and (Outer < LIMIT))) return;

      DX = Prep.DX;
      DY = Prep.DY;
      const double len2 = (DX * DX) + (DY * DY);
      PerpSlope = DX / DY;
      PerpHalf = Outer * std::sqrt(len2) / std::abs(DY);
      if (double(Seg.Right - Seg.Left) - (2.0 * PerpHalf) < FLOW_TIGHT_SPAN_SAVING) return;

      Active = true;
      Outer2 = Prep.Outer2;
      if (std::abs(DX) >= 1.0) {
         Proj = true;
         ProjSlope = -DY / DX;
         const double span = len2 / DX;
         ProjLo = std::min(0.0, span);
         ProjHi = std::max(0.0, span);
      }
   }

   // Narrows [Left, Right) to the pixels of the row at QY (relative to the capsule's start) that the capsule can
   // reach.  The pixel at x has qx = x + 0.5 - AX.

   void span(const flow_segment &Seg, double QY, int &Left, int &Right) const {
      constexpr double INF = std::numeric_limits<double>::infinity();
      double lo = INF, hi = -INF;
      auto disc = [&](double CX, double CY) {
         const double h2 = Outer2 - (CY * CY);
         if (h2 > 0.0) {
            const double h = std::sqrt(h2);
            lo = std::min(lo, CX - h);
            hi = std::max(hi, CX + h);
         }
      };
      disc(0.0, QY);
      disc(DX, QY - DY);

      const double centre = QY * PerpSlope;
      double slab_lo = centre - PerpHalf, slab_hi = centre + PerpHalf;
      if (Proj) {
         const double origin = QY * ProjSlope;
         slab_lo = std::max(slab_lo, origin + ProjLo);
         slab_hi = std::min(slab_hi, origin + ProjHi);
      }
      if (slab_lo < slab_hi) {
         lo = std::min(lo, slab_lo);
         hi = std::max(hi, slab_hi);
      }

      const double offset = double(Seg.AX) - 0.5;
      const double first = std::floor(lo + offset) - 1.0;
      const double last = std::floor(hi + offset) + 2.0;
      if (first > double(Left)) Left = (first < double(Right)) ? int(first) : Right;
      if (last < double(Right)) Right = (last > double(Left)) ? int(last) : Left;
   }
};

//********************************************************************************************************************
// Stock curves can use the original analytic profiles.  Compare compiled parameters so edits and mapped values
// take effect even when the curve was originally assigned as a preset.

std::optional<FLP> flow_profile_preset(const filter_curve_sampler &Curve)
{
   if (not Curve.Program) return FLP::CYLINDER;
   if (Curve.Spatial or (Curve.Program->Nodes.size() != 1)) return std::nullopt;

   using namespace filter_curve;
   const auto &root = Curve.Program->Nodes.front();
   auto params = program::make_node(root.Op).Params;
   if (root.Op IS curve_op::LINEAR) {
      if (root.Params IS params) return FLP::LINEAR;
      params[idx::LIN_MINIMUM] = 1.0;
      if (root.Params IS params) return FLP::FLAT;
   }
   else if (root.Op IS curve_op::EASE) {
      params[idx::W_SHAPE] = root.Params[idx::W_SHAPE];
      if (root.Params IS params) {
         switch (int(params[idx::W_SHAPE])) {
            case int(GEZ::OUT):        return FLP::PARABOLA;
            case int(GEZ::CIRCLE_OUT): return FLP::CYLINDER;
            case EASE_COSINE:          return FLP::COSINE;
         }
      }
   }
   return std::nullopt;
}

//********************************************************************************************************************

constexpr FLP FLOW_CUSTOM_PROFILE = FLP(-1);
constexpr double FLOW_JOINT_OVERLAP = 1e-3; // In pixels.  Prevents rounding from opening a seam at a joint.

// Short steps can place several segments within one cap's antialiasing fringe.  Accumulate the distances once
// in each direction, even for a strand made up of hundreds of subpixel steps.  Beyond one pixel the cap has no
// influence.  A missing segment is too far from the target for its end to be visible.

static void flow_prepare_caps(std::span<flow_segment> Segments)
{
   auto advance = [](const flow_segment &Seg, double Distance) {
      if (Distance >= 1.0) return 1.0;
      const double dx = double(Seg.BX) - Seg.AX, dy = double(Seg.BY) - Seg.AY;
      const double len2 = (dx * dx) + (dy * dy);
      return (len2 > 1e-12) ? Distance + std::sqrt(len2) : Distance;
   };

   double before = 0.0, after = 0.0;
   for (size_t i = 0; i < Segments.size(); i++) {
      auto &seg = Segments[i];
      if ((i > 0) and (seg.StrandIndex != Segments[i - 1].StrandIndex)) before = 0.0;
      seg.Tips.Before = float(before);
      before = advance(seg, before);
   }
   for (size_t i = Segments.size(); i > 0; i--) {
      auto &seg = Segments[i - 1];
      if ((i < Segments.size()) and (seg.StrandIndex != Segments[i].StrandIndex)) after = 0.0;
      seg.Tips.After = float(after);
      after = advance(seg, after);
   }
}

// Find the next non-degenerate segment for the outside of a bend.

static flow_vec2 flow_next_axis(std::span<const flow_segment> Segments, size_t Index)
{
   const auto &seg = Segments[Index];
   if ((seg.Tips.After <= 0.0f) or ((seg.AX IS seg.BX) and (seg.AY IS seg.BY))) return {};
   for (size_t i = Index + 1; (i < Segments.size()) and (Segments[i].StrandIndex IS seg.StrandIndex); i++) {
      const auto &next = Segments[i];
      const double dx = double(next.BX) - next.AX, dy = double(next.BY) - next.AY;
      const double len2 = (dx * dx) + (dy * dy);
      if (len2 > 1e-12) {
         const double inv = 1.0 / std::sqrt(len2);
         return { dx * inv, dy * inv };
      }
   }
   return {};
}

//********************************************************************************************************************
// Walks the portion of one capsule in a band.  Periodic reseeding of the projection limits roundoff even for long
// segments.  Blocks start on the scene subpixel grid so partial redraws use the same anchors.
//
// Visit receives the pixel index, height and alpha.  It can also accept the unclamped position along the segment,
// from 0 at A to 1 at B, and the squared distance from the centre line.
//
// If Flat is set then the capsule is cut square at the ends of the strand and Next is the next tangent.  At an
// interior joint, a segment covers only the wedge on the outside of the bend that neither rectangle reaches.

template<bool Tapered, FLP Profile, bool Flat, class Fn>
static void flow_scan_capsule(const flow_segment &Seg, int Top, int Bottom, int Width, int64_t SceneSubX,
   flow_ease_fn Ease, const Fn &Visit, const filter_curve_sampler &Curve, int64_t SceneSubY, int Subsampling,
   flow_vec2 Next)
{
   if (Seg.Radius <= 0.0f) return;
   const auto dx = double(Seg.BX) - Seg.AX, dy = double(Seg.BY) - Seg.AY;
   const double len2 = (dx * dx) + (dy * dy);
   const double max_radius = std::max(0.5, double(Seg.Radius));
   const double outer = max_radius + 0.5;
   const flow_capsule_prep prep { dx, dy, (len2 > 1e-12) ? 1.0 / len2 : 0.0, double(Seg.TB - Seg.TA),
      max_radius, 1.0 / max_radius, Seg.Radius / max_radius, Seg.Peak, outer * outer };
   const double step = prep.DX * prep.InvLen2;
   [[maybe_unused]] double length = 0.0;
   if constexpr (Flat) {
      if (prep.InvLen2 <= 0.0) return; // Omitted by flow_next_axis()
      length = std::sqrt(len2);
   }

   auto visit = [&](int32_t Index, double Height, double Alpha, double Projection, double Distance2) {
      if constexpr (std::is_invocable_v<Fn, int32_t, float, float, double, double>) {
         Visit(Index, float(Height), float(Alpha), Projection, Distance2);
      }
      else Visit(Index, float(Height), float(Alpha));
   };

   const int y0 = std::max(Top, Seg.Top), y1 = std::min(Bottom, Seg.Bottom);
   auto scan_rows = [&](const auto &Span) {
      for (int y = y0; y < y1; y++) {
         const double qy = (double(y) + 0.5) - Seg.AY;
         const double proj_y = qy * prep.DY;
         const int32_t row = (y - Top) * Width;
         int x = Seg.Left, x_end = Seg.Right;
         Span(qy, x, x_end);
         while (x < x_end) {
            const int offset = int(uint64_t(SceneSubX + x) % FLOW_SCAN_BLOCK);
            const int end = x + std::min(x_end - x, FLOW_SCAN_BLOCK - offset);
            const double anchor = (double(x - offset) + 0.5) - Seg.AX;
            double qx = anchor + offset;
            double projection = (((anchor * prep.DX) + proj_y) * prep.InvLen2) + (offset * step);
            for (; x < end; x++, qx += 1.0, projection += step) {
               const double u = std::clamp(projection, 0.0, 1.0);
               const double px = qx - (u * prep.DX), py = qy - (u * prep.DY);
               double d2 = (px * px) + (py * py);
               if (not (d2 < prep.Outer2)) continue;

               [[maybe_unused]] double cut = 1.0;
               if constexpr (Flat) {
                  const double along = projection * length;
                  if ((Seg.Tips.Before > 0.0) and (along < -FLOW_JOINT_OVERLAP)) continue;
                  if ((Seg.Tips.After > 0.0) and (projection > 1.0)) {
                     const double joint = ((qx - prep.DX) * Next.X) + ((qy - prep.DY) * Next.Y);
                     if (joint > FLOW_JOINT_OVERLAP) continue;
                     cut -= std::max(0.0, 0.5 - Seg.Tips.Before - length);
                     cut -= std::max(0.0, 0.5 - Seg.Tips.After);
                  }
                  else {
                     cut -= std::max(0.0, 0.5 - Seg.Tips.Before - along);
                     cut -= std::max(0.0, along + 0.5 - length - Seg.Tips.After);
                     if (u != projection) {
                        const double cx = qx - (projection * prep.DX), cy = qy - (projection * prep.DY);
                        d2 = (cx * cx) + (cy * cy);
                     }
                  }
                  if (cut <= 0.0) continue;
               }

               double tau = 1.0, r = prep.Radius, inv_r = prep.InvRadius, coverage = prep.CoverageScale;
               if constexpr (Tapered) {
                  // Use the unclamped projection for taper, extending the width beyond interior joints while keeping
                  // the tip width at the caps.  Flat strands have a constant width across the wedge at a joint, as no
                  // other segment covers it.  Subpixel strands retain coverage proportional to their width.
                  const double position = Flat ? u : projection;
                  double t = double(Seg.TA) + (position * prep.DeltaT);
                  if constexpr (not Flat) t = std::clamp(t, double(Seg.TMin), 1.0);
                  tau = 1.0 + ((Seg.Taper - 1.0) * Ease(std::min(std::abs(t), 1.0)));
                  const double radius = Seg.Radius * tau;
                  if (radius <= 0.0) continue;
                  r = std::max(0.5, radius);
                  inv_r = 1.0 / r;
                  coverage = radius * inv_r;
               }
               if constexpr (Flat) coverage *= cut;

               const double inner = r - 0.5;
               if constexpr ((Profile IS FLP::PARABOLA) or (Profile IS FLP::FLAT)) {
                  if (d2 <= inner * inner) {
                     double h = 1.0;
                     if constexpr (Profile IS FLP::PARABOLA) h -= (d2 * inv_r) * inv_r;
                     visit(row + x, h * prep.Peak * tau, coverage, projection, d2);
                     continue;
                  }
               }
               const double d = std::sqrt(d2);
               const double alpha = std::min(1.0, (r + 0.5) - d) * coverage;
               if (alpha <= 0.0) continue;

               double profile;
               if constexpr (Profile IS FLOW_CUSTOM_PROFILE) {
                  const double t = 1.0 - d * inv_r;
                  if (Curve.Spatial) {
                     const auto sx = int64_t(std::floor(double(SceneSubX + x) / Subsampling));
                     const auto sy = int64_t(std::floor(double(SceneSubY + y) / Subsampling));
                     profile = Curve.eval_pixel(t, sx, sy);
                  }
                  else profile = Curve.eval(t);
               }
               else profile = flow_profile_height<Profile>(d * inv_r);
               const double h = profile * prep.Peak * tau;
               visit(row + x, h, alpha, projection, d2);
            }
         }
      }
   };

   // Wide capsules scan only the part of each row that can lie within the outer radius (see flow_capsule_rows).
   // The span always exceeds the capsule's width, which rules out most short segments before any setup.

   if (double(Seg.Right - Seg.Left) - (2.0 * outer) >= FLOW_TIGHT_SPAN_SAVING) {
      const flow_capsule_rows rows(Seg, prep, outer);
      if (rows.Active) {
         scan_rows([&](double QY, int &Left, int &Right) { rows.span(Seg, QY, Left, Right); });
         return;
      }
   }
   scan_rows([](double, int &, int &) { });
}

//********************************************************************************************************************
// Selects a band-local supersampling factor for thin streamlines so closely spaced strands are composited above
// pixel resolution and low-pass filtered below Nyquist.  ID, DIRECTION and DISTANCE outputs stay at 1x because
// discrete identifiers, unit tangents and the distances along different strands cannot be linearly averaged.

constexpr int FLOW_MAX_SS = 4;
constexpr int FLOW_MAX_TAPS = FLOW_MAX_SS * 4;

static int flow_supersample_factor(FLK Content, double MinWidthPx)
{
   if ((Content IS FLK::ID) or (Content IS FLK::DIRECTION) or (Content IS FLK::DISTANCE)) return 1;
   if (not (MinWidthPx < 2.0)) return 1;
   if (MinWidthPx < 0.75) return 4;
   if (MinWidthPx < 1.25) return 3;
   return 2;
}

// Normalised 1D Mitchell-Netravali (B = 1/3, C = 1/3) reconstruction weights for supersampling factor SS with
// HaloSub subpixels on each side.  Preserves thin-line sharpness in the passband while strongly attenuating
// spatial frequencies above Nyquist.

static int flow_downsample_weights(int SS, int HaloSub, float (&Weights)[FLOW_MAX_TAPS])
{
   constexpr double B = 1.0 / 3.0;
   constexpr double C = 1.0 / 3.0;
   const int taps = SS + (2 * HaloSub);
   double sum = 0.0;
   for (int k = 0; k < taps; k++) {
      const double x = std::abs((double(k) + 0.5 - (0.5 * double(taps))) / double(SS));
      double w = 0.0;
      if (x < 1.0) {
         w = (((12.0 - (9.0 * B) - (6.0 * C)) * x * x * x) +
              ((-18.0 + (12.0 * B) + (6.0 * C)) * x * x) +
              (6.0 - (2.0 * B))) / 6.0;
      }
      else if (x < 2.0) {
         w = (((-B - (6.0 * C)) * x * x * x) +
              (((6.0 * B) + (30.0 * C)) * x * x) +
              (((-12.0 * B) - (48.0 * C)) * x) +
              ((8.0 * B) + (24.0 * C))) / 6.0;
      }
      Weights[k] = float(w);
      sum += w;
   }
   const float inv = (sum > 0.0) ? float(1.0 / sum) : 0.0f;
   for (int k = 0; k < taps; k++) Weights[k] *= inv;
   return taps;
}

// Resolves the minimum strand width (in primitive units) used to select the supersampling factor.  When a StrandWidth
// parameter map is supplied by an earlier effect producer (WholeProducer = true, so its full region is available
// identically on clipped and full redraws), scan the map if its range or fallback crosses a supersampling threshold.
// This lets a constant map choose the same factor as the equivalent constant field.

static double flow_min_width_for_ss(const filter_step &Step, const filter_param_sampler &WidthMap, double FinestScale,
   double DevScale, FLK Content)
{
   const auto &src = WidthMap.Map.Source;
   if ((not WidthMap.Bound) or (not src.Data)) return WidthMap.Constant;
   const double low = std::min({ WidthMap.Min, WidthMap.Max, WidthMap.Constant });
   const double high = std::max({ WidthMap.Min, WidthMap.Max, WidthMap.Constant });
   const double scale = FinestScale * DevScale;
   const int ss_low = flow_supersample_factor(Content, low * scale);
   if (ss_low IS flow_supersample_factor(Content, high * scale)) return low;

   const auto input = std::ranges::find_if(Step.Inputs, [](const filter_input &Input) {
      return (Input.Role IS filter_input_role::PARAMETER) and (Input.Slot IS FLOW_PARAM_STRAND_WIDTH);
   });
   if ((input IS Step.Inputs.end()) or (not input->Producer)) return low;

   const auto &bounds = WidthMap.Map.ParameterBounds;
   if ((not bounds.valid()) or (bounds.left < 0) or (bounds.top < 0) or
       (bounds.right > src.Width) or (bounds.bottom > src.Height)) return low;

   // Transparent edge addressing can use the fallback beyond the pixels covered by this scan.
   double min_w = (WidthMap.Map.Contract.Edge IS FEM::TRANSPARENT) ? WidthMap.Constant : high;
   if (flow_supersample_factor(Content, min_w * scale) IS ss_low) return min_w;
   for (int64_t y = bounds.top; y < bounds.bottom; y++) {
      const int64_t sy = y + src.OriginY;
      for (int64_t x = bounds.left; x < bounds.right; x++) {
         const double w = WidthMap.sample_pixel(x + src.OriginX, sy);
         if (w < min_w) {
            min_w = w;
            if (flow_supersample_factor(Content, min_w * scale) IS ss_low) return min_w;
         }
      }
   }
   return min_w;
}

//********************************************************************************************************************
// Prepares Table to decode the INPUT_ANGLE map without trigonometry.  Straight RGBA8 channels use a 256-entry table
// and are always prepared.  Other maps are decoded per pixel, which is done only when Evaluations, the expected
// number of field samples, exceeds a quarter of the map's pixels and the storage fits comfortably in the budget.
// Table is left inactive if neither applies, and sample_angle() then decodes each tap itself.

static void prepare_flow_angles(extFlowFX *Self, const filter_map_view &Map, size_t Evaluations,
   flow_angle_table &Table)
{
   if (Table.active()) return;
   const auto &source = Map.Source;
   const auto &contract = Map.Contract;
   if ((not source.Data) or (source.Valid.left >= source.Valid.right) or (source.Valid.top >= source.Valid.bottom) or
       (contract.Interpolation != filter_interpolation::NEAREST) or (contract.Edge != FEM::CLAMP)) return;

   Table.Valid = source.Valid;
   Table.OriginX = source.OriginX;
   Table.OriginY = source.OriginY;

   const auto channel = contract.XChannel;
   const bool byte_channel = (source.Format IS filter_surface_format::RGBA8) and source.Bitmap and
      (channel != filter_map_channel::LUMINANCE) and
      ((source.Alpha IS filter_alpha::STRAIGHT) or (channel IS filter_map_channel::ALPHA));

   if (byte_channel) {
      // Decode every byte value through a one-pixel copy of the map, so that the conversion is the map view's own.
      const auto &format = *source.Bitmap->ColourFormat;
      const int alpha = format.AlphaPos >> 3;
      int offset = alpha;
      if (channel IS filter_map_channel::RED) offset = format.RedPos >> 3;
      else if (channel IS filter_map_channel::GREEN) offset = format.GreenPos >> 3;
      else if (channel IS filter_map_channel::BLUE) offset = format.BluePos >> 3;

      std::array<uint8_t, 4> pixel;
      filter_map_view probe = Map;
      probe.Source.Data = pixel.data();
      probe.Source.Width = 1;
      probe.Source.Height = 1;
      probe.Source.Stride = 4;
      probe.Source.OriginX = 0;
      probe.Source.OriginY = 0;
      probe.Source.Valid = { 0, 0, 1, 1 };
      for (size_t b = 0; b < Table.Units.size(); b++) {
         pixel.fill(0);
         pixel[alpha] = 255;
         pixel[offset] = uint8_t(b);
         Table.Units[b] = flow_angle_unit(probe.sample(0.5, 0.5)[0]);
      }

      Table.Fallback = flow_angle_unit(contract.Fallback[0]);
      Table.Channel = offset;
      Table.Alpha = alpha;
      Table.CheckEmpty = contract.TransparentFallback and (channel != filter_map_channel::ALPHA);
      Table.Stride = source.Stride;
      Table.Data = source.Data;
      return;
   }

   const int width = source.Valid.width(), height = source.Valid.height();
   const size_t pixels = size_t(width) * size_t(height);
   if (Evaluations < pixels / 4) return;

   const size_t bytes = pixels * sizeof(flow_angle_pixel);
   const size_t live = Self->Filter->Render->LiveBytes;
   if ((live > MAX_FILTER_SURFACE_BYTES) or (bytes > (MAX_FILTER_SURFACE_BYTES - live) / 4)) return;

   if (acquire_filter_surface(Self->Filter, bytes, Table.Storage) != ERR::Okay) return;
   auto *units = (flow_angle_pixel *)Table.Storage->Data.get();

   // Pixel centres map to whole local indices in the view, so each tap reads exactly one source pixel.

   filter_rows(width, 0, height, [&](int Y0, int Y1) {
      for (int y = Y0; y < Y1; y++) {
         const double sy = double(int64_t(source.OriginY) + source.Valid.top + y) + 0.5;
         auto *row = units + (std::ptrdiff_t(y) * width);
         for (int x = 0; x < width; x++) {
            const double sx = double(int64_t(source.OriginX) + source.Valid.left + x) + 0.5;
            const auto unit = flow_angle_unit(Map.sample(sx, sy)[0]);
            row[x] = { float(unit.X), float(unit.Y) };
         }
      }
   }, PROCEDURAL_PIXEL_COST);
   Table.Pixels = units;
}

//********************************************************************************************************************
// Clears the rows Top to Bottom.  Empty numeric and colour rows are zero.  Greyscale image rows remain opaque inside
// the subregion.

static void clear_flow_rows(const flow_writer &Writer, const flow_region_clip &RegionClip, int Width, int Top,
   int Bottom)
{
   Writer.dispatch([&]<flow_output Output>() {
      for (int y = Top; y < Bottom; y++) {
         auto *row = Writer.row<Output>(y);
         Writer.clear<Output>(row, 0, Width);
         if constexpr ((Output IS flow_output::SRGB) or (Output IS flow_output::LINEAR_RGB)) {
            const auto span = RegionClip.span(y);
            for (int x = span.Left; x < span.Right; x++) row[std::ptrdiff_t(x) * 4 + Writer.A] = 255;
         }
      }
   });
}

//********************************************************************************************************************
// The draw state that FLOWFX_Draw() resolves for every mode, shared by the FOLDS, LIC and STREAMLINES renderers.
// Lengths and the transforms' primitive side are in primitiveUnits.  The referenced objects are owned by the draw.

struct flow_draw_context {
   extFlowFX *Self;
   kt::Log &Log;
   const filter_render_context &Render;
   const filter_step &Step;
   const flow_writer &Writer;
   const flow_region_clip &RegionClip;
   const std::array<filter_param_sampler, glFlowParams.size()> &Maps;
   const flow_field_params &FieldParams;
   const flow_field_sampler &Sampler;
   flow_direction_field &Field;
   flow_angle_table &AngleTable;
   const filter_map_view &FieldMap;
   const flow_base_direction &BaseDirection;
   const TClipRectangle<double> &Domain;
   const agg::trans_affine &ToScene, &ToLocal, &ToPrimitive;
   int Width, Height;
   double DomainDiag;
   double OriginX, OriginY;    // Field and seeding origin
   double CellWidth, CellHeight;
   double StepLength, StrandWidth, Separation, Gap;
   bool Direction, Colour;     // DIRECTION or COLOUR content
   bool Mapped;                // Parameter maps are bound
   bool ReadsAngles;           // The field reads an INPUT_ANGLE map

   // Clears the pixels of Row outside of Span.

   template <flow_output Output> void clear_outside(auto *Row, flow_span Span) const {
      Writer.clear<Output>(Row, 0, Span.Left);
      Writer.clear<Output>(Row, Span.Right, Width);
   }

   void clear_rows(int Top, int Bottom) const {
      clear_flow_rows(Writer, RegionClip, Width, Top, Bottom);
   }

   ERR clear_target() const {
      clear_rows(0, Height);
      return ERR::Okay;
   }

   // Decodes the INPUT_ANGLE map ahead of tracing when Evaluations field samples are expected.  Fields with no
   // positive strength never read the map.

   void prepare_angles(size_t Evaluations) {
      if (not ReadsAngles) return;
      prepare_flow_angles(Self, FieldMap, Evaluations, AngleTable);
      if (AngleTable.active()) Field.Angles = &AngleTable;
   }
};

//********************************************************************************************************************
// FOLDS: contour the stream function of the CURL field at every pixel, so that the crests follow the streamlines.
// StrandWidth is the crest spacing where the field moves at the speed of the base flow.  A fold that is finer
// than about two pixels fades to the mean of its cross-section rather than aliasing.

static ERR draw_flow_folds(flow_draw_context &Ctx)
{
   const auto Self = Ctx.Self;
   const auto &render = Ctx.Render;
   const auto &writer = Ctx.Writer;
   const auto &region_clip = Ctx.RegionClip;
   const auto &maps = Ctx.Maps;
   const auto &angle_map = maps[FLOW_PARAM_ANGLE];
   const auto &base_direction = Ctx.BaseDirection;
   const auto &sampler = Ctx.Sampler;
   const auto &field_params = Ctx.FieldParams;
   const auto &to_scene = Ctx.ToScene;
   const auto &to_primitive = Ctx.ToPrimitive;
   const int width = Ctx.Width, height = Ctx.Height;
   const double domain_diag = Ctx.DomainDiag;

   const double fold_length = filter_length(Self->FoldLength, domain_diag, Self->FoldLength.Value);
   if (not (fold_length > 0.0)) return ERR::OutOfRange;
   flow_field_params envelope_params = field_params;
   envelope_params.Seed = int64_t(uint64_t(Self->Seed) + 2);
   envelope_params.WavelengthX = fold_length;
   envelope_params.WavelengthY = fold_length;
   envelope_params.Octaves = 1;
   const flow_field_sampler envelope(envelope_params);
   filter_curve_sampler profile;
   if (auto curve = live_filter_curve(Self->ProfileCurve)) {
      if (auto error = prepare_curve_sampler(Self, extFlowFX::PROFILE, profile, curve);
          error != ERR::Okay) return error;
   }
   const auto preset = flow_profile_preset(profile);
   const auto cross_section = preset.value_or(FLP::CYLINDER);
   const flow_fold_shaper shaper = {
      .Envelope = &envelope,
      .SeedBase = flow_seed_base(int64_t(uint64_t(Self->Seed) + 3)),
      .FoldLength = fold_length,
      .HeightJitter = std::clamp(Self->HeightJitter, 0.0, 1.0),
      .Profile = cross_section,
      .Mean = (not preset and not profile.Spatial) ? profile.mean_pixel(0, 0) : flow_fold_mean(cross_section)
   };
   const auto &strength_map = maps[FLOW_PARAM_FIELD_STRENGTH];
   const auto &spacing_map = maps[FLOW_PARAM_STRAND_WIDTH];
   const bool mapped_phase = angle_map.Bound or strength_map.Bound or spacing_map.Bound;

   writer.dispatch([&]<flow_output Output>() {
      if constexpr (Output != flow_output::COLOUR) {
         filter_rows(width, 0, height, [&](int Y0, int Y1) {
            for (int y = Y0; y < Y1; y++) {
               auto *row = writer.row<Output>(y);
               const auto span = region_clip.span(y);
               Ctx.clear_outside<Output>(row, span);
               const int64_t scene_y = int64_t(render.VectorClip.top) + y;
               region_clip.sample_row(y, span, [&](int X, double PX, double PY) {
                  const int64_t scene_x = int64_t(render.VectorClip.left) + X;
                  const auto base = angle_map.Bound ? flow_base_direction(
                     angle_map.sample_pixel(scene_x, scene_y) * FLOW_DEG_TO_RAD) : base_direction;
                  const double strength = strength_map.sample_pixel(scene_x, scene_y);
                  const double spacing = spacing_map.sample_pixel(scene_x, scene_y);
                  const auto stream = sampler.eval_stream(PX, PY, base, strength);
                  double peak = 0.0;
                  if constexpr (Output != flow_output::VECTOR) {
                     peak = maps[FLOW_PARAM_PEAK_HEIGHT].sample_pixel(scene_x, scene_y);
                     if ((peak <= 0.0) or (spacing <= 0.0) or (not std::isfinite(stream.Value))) {
                        writer.scalar<Output>(row, X, 0.0f);
                        return;
                     }
                  }
                  const double phase = stream.Value / spacing;

                  // Vary the maps at a fixed primitive position to leave the analytic stream gradient intact.
                  // Keep the gradient scaled by spacing so magnitude one gives the nominal pitch.
                  double dx = stream.Dx, dy = stream.Dy;
                  if (mapped_phase and std::isfinite(phase)) {
                     auto map_phase = [&](int64_t X, int64_t Y) {
                        const double a = angle_map.Bound ?
                           angle_map.sample_pixel(X, Y) * FLOW_DEG_TO_RAD : base.Angle;
                        const double s = strength_map.sample_pixel(X, Y);
                        const double w = spacing_map.sample_pixel(X, Y);
                        const double value = ((a IS base.Angle) and (s IS strength)) ? stream.Value :
                           sampler.eval_stream(PX, PY, (a IS base.Angle) ? base : flow_base_direction(a), s).Value;
                        const double sample = value / w;
                        return std::isfinite(sample) ? sample : phase;
                     };
                     const double map_dx = (0.5 * spacing) *
                        (map_phase(scene_x + 1, scene_y) - map_phase(scene_x - 1, scene_y));
                     const double map_dy = (0.5 * spacing) *
                        (map_phase(scene_x, scene_y + 1) - map_phase(scene_x, scene_y - 1));
                     dx += (to_scene.sx * map_dx) + (to_scene.shy * map_dy);
                     dy += (to_scene.shx * map_dx) + (to_scene.sy * map_dy);
                  }

                  const double speed = flow_direction_length({ dx, dy });
                  if constexpr (Output IS flow_output::VECTOR) {
                     if (std::isfinite(speed) and (speed > FLOW_CURL_EPSILON)) {
                        writer.vector(row, X, float(dy / speed), float(-dx / speed));
                     }
                     else writer.vector(row, X, float(base.Unit.X), float(base.Unit.Y));
                  }
                  else {
                     const double cycles_per_pixel = std::hypot((to_primitive.sx * dx) + (to_primitive.shy * dy),
                        (to_primitive.shx * dx) + (to_primitive.sy * dy)) / spacing;
                     const double fade = std::isfinite(cycles_per_pixel) ?
                        std::clamp((cycles_per_pixel - 0.25) * 4.0, 0.0, 1.0) : 1.0;
                     const double coverage = maps[FLOW_PARAM_DENSITY].sample_pixel(scene_x, scene_y);
                     const double pitch_ratio =
                        (speed > FLOW_CURL_EPSILON) ? (1.0 / speed) : FLOW_FOLD_MAX_PITCH_GAIN;
                     auto local = shaper;
                     double ridge = -1.0;
                     if (not preset) {
                        if (profile.Spatial) local.Mean = profile.mean_pixel(scene_x, scene_y);
                        ridge = profile.eval_pixel(1.0 - 2.0 * std::abs(phase - std::round(phase)), scene_x, scene_y);
                     }
                     writer.scalar<Output>(row, X, float(peak * local.height(PX, PY, phase, pitch_ratio,
                        coverage, fade, ridge)));
                  }
               });
            }
         }, PROCEDURAL_PIXEL_COST);
      }
   });
   return ERR::Okay;
}

#ifdef KOTUKU_AVX2
//********************************************************************************************************************
// A failed tile retries the entire band.  The larger vector tile matches the scalar fallback's precision, so
// a band that used to exceed the float lattice budget still produces the same samples.

template <flow_output Output, class Tile>
static bool draw_flow_lic_band(const flow_draw_context &Ctx, int Top, std::span<const flow_span> Rows,
   const flow_grain_noise &Grain, const flow_lic_kernel &Kernel, Tile &Cache)
{
   using namespace flow_lic_simd;
   constexpr bool wide = std::is_same_v<Tile, wide_tile>;
   constexpr int lanes = wide ? 4 : 8;
   const int height = int(Rows.size());
   const double reach = Ctx.StepLength * std::ceil(double(Kernel.taps()) * Kernel.TapStep);
   const double peak = Ctx.Maps[FLOW_PARAM_PEAK_HEIGHT].Constant;
   const double strength = Ctx.Maps[FLOW_PARAM_FIELD_STRENGTH].Constant;
   const auto base = Ctx.BaseDirection.Unit;
   for (int left = 0; left < Ctx.Width; left += TILE_WIDTH) {
      const int right = std::min(left + TILE_WIDTH, Ctx.Width);

      // The float tile budget selects the precision of the entire band, even for a crop.  Once that pass
      // fails, the wide and scalar samplers agree and we can skip all tiles outside the visible spans.
      if constexpr (wide) {
         if (std::ranges::none_of(Rows, [&](flow_span Span) {
            return std::max(left, Span.Left) < std::min(right, Span.Right);
         })) continue;
      }
      if (not Cache.prepare(Ctx.RegionClip, left, Top, right - left, height, Grain, Ctx.Field, reach)) {
         return false;
      }
      for (int y = Top; y < Top + height; y++) {
         const auto span = Rows[y - Top];
         auto *row = Ctx.Writer.row<Output>(y);
         const int last = std::min(right, span.Right);
         for (int x = std::max(left, span.Left); x < last; x += lanes) {
            const int count = std::min(last - x, lanes);
            std::conditional_t<wide, double, float> values[lanes];
            if constexpr (wide) {
               double px[lanes], py[lanes];
               Ctx.RegionClip.sample_row(y, { x, x + count }, [&](int X, double PX, double PY) {
                  px[X - x] = PX;
                  py[X - x] = PY;
               });
               for (int i = count; i < lanes; i++) {
                  px[i] = px[0];
                  py[i] = py[0];
               }
               wide_batch batch { Cache, Grain, Ctx.Field, base, strength };
               if (not batch.sample(px, py, Kernel, Ctx.StepLength, values)) return false;
            }
            else {
               seeds g, f;
               bool valid = true;
               Ctx.RegionClip.sample_row(y, { x, x + count }, [&](int X, double PX, double PY) {
                  valid = valid and g.set(X - x, (PX - Grain.OriginX) * Grain.InvSpacingX,
                     (PY - Grain.OriginY) * Grain.InvSpacingY, Cache.Grain);
                  Ctx.Field.ToScene.transform(&PX, &PY);
                  valid = valid and f.set(X - x, PX - 0.5, PY - 0.5, Cache.Field);
               });
               if (not valid) return false;
               g.fill_tail(count);
               f.fill_tail(count);
               sample(Cache, g, f, Grain, Kernel, Ctx.Field, base, strength, Ctx.StepLength, values);
            }
            for (int i = 0; i < count; i++) {
               Ctx.Writer.scalar<Output>(row, x + i, float(flow_lic_height(values[i], peak)));
            }
         }
      }
   }
   return true;
}
#endif

//********************************************************************************************************************
// LIC: convolve a seeded grain along the field at every pixel.  The grain lattice spacing is StrandWidth.

static ERR draw_flow_lic(flow_draw_context &Ctx)
{
   const auto Self = Ctx.Self;
   const auto &render = Ctx.Render;
   const auto &writer = Ctx.Writer;
   const auto &region_clip = Ctx.RegionClip;
   const auto &maps = Ctx.Maps;
   const auto &angle_map = maps[FLOW_PARAM_ANGLE];
   const auto &base_direction = Ctx.BaseDirection;
   const auto &field = Ctx.Field;
   const int width = Ctx.Width, height = Ctx.Height;
   const bool direction = Ctx.Direction;
   const double orig_x = Ctx.OriginX, orig_y = Ctx.OriginY;
   const double cell_w = Ctx.CellWidth, cell_h = Ctx.CellHeight;
   const double step_len = Ctx.StepLength;

   const auto &width_map = maps[FLOW_PARAM_STRAND_WIDTH];
   const bool mapped_width = (not direction) and width_map.Bound;
   flow_grain_noise base_grain {
      .Seed = flow_seed_base(int64_t(uint64_t(Self->Seed) + 1)), .OriginX = orig_x, .OriginY = orig_y
   };
   flow_lic_kernel base_kernel(direction ? 0 : Self->Steps);

   // Each grain tap takes one RK2 step of two field samples, in both directions along the field.
   Ctx.prepare_angles(size_t(width) * size_t(height) * (direction ? size_t(1) : size_t(4) * size_t(Self->Steps)));

   auto configure_grain = [&](double Width, flow_grain_noise &Grain, flow_lic_kernel &Kernel) {
      double spacing_x, spacing_y;
      flow_grain_axis(Width, Self->PeriodX, cell_w, spacing_x, Grain.PeriodX);
      flow_grain_axis(Width, Self->PeriodY, cell_h, spacing_y, Grain.PeriodY);
      Grain.InvSpacingX = 1.0 / spacing_x;
      Grain.InvSpacingY = 1.0 / spacing_y;
      Kernel.set_grain(std::min(spacing_x, spacing_y) / step_len, std::midpoint(spacing_x, spacing_y) / step_len);
   };
   if ((not direction) and (not mapped_width)) configure_grain(width_map.Constant, base_grain, base_kernel);

   auto render_rows = [&]<flow_output Output>(int Y0, int Y1, const auto &SampleHeight) {
      for (int y = Y0; y < Y1; y++) {
         auto *row = writer.row<Output>(y);
         const auto span = region_clip.span(y);
         Ctx.clear_outside<Output>(row, span);
         const int64_t scene_y = int64_t(render.VectorClip.top) + y;
         region_clip.sample_row(y, span, [&](int X, double PX, double PY) {
            const int64_t scene_x = int64_t(render.VectorClip.left) + X;
            const auto base = angle_map.Bound ?
               flow_base_direction(angle_map.sample_pixel(scene_x, scene_y) * FLOW_DEG_TO_RAD) : base_direction;
            const double strength = maps[FLOW_PARAM_FIELD_STRENGTH].sample_pixel(scene_x, scene_y);
            auto direction_at = [&](double X, double Y) { return field(X, Y, base, strength); };
            if constexpr (Output IS flow_output::VECTOR) {
               const auto v = direction_at(PX, PY);
               writer.vector(row, X, float(v.X), float(v.Y));
            }
            else {
               const double peak = maps[FLOW_PARAM_PEAK_HEIGHT].sample_pixel(scene_x, scene_y);
               const float value = (peak <= 0.0) ? 0.0f : SampleHeight(PX, PY, scene_x, scene_y, peak, direction_at);
               writer.scalar<Output>(row, X, value);
            }
         });
      }
   };

   writer.dispatch([&]<flow_output Output>() {
      if constexpr (Output != flow_output::COLOUR) {
         filter_rows(width, 0, height, [&](int Start, int End) {
            if (mapped_width) {
               auto grain = base_grain;
               auto kernel = base_kernel;
               double last_width = 0.0;
               render_rows.template operator()<Output>(Start, End,
                  [&](double PX, double PY, int64_t SceneX, int64_t SceneY, double Peak, const auto &DirectionAt) {
                     const double grain_width = width_map.sample_pixel(SceneX, SceneY);
                     if (grain_width <= 0.0) return 0.0f;
                     if (grain_width != last_width) {
                        configure_grain(grain_width, grain, kernel);
                        last_width = grain_width;
                     }
                     const double sample = flow_lic_sample(PX, PY, step_len, kernel, grain, DirectionAt);
                     return float(flow_lic_height(sample, Peak));
                  });
            }
            else {
               auto scalar = [&](int Y0, int Y1) {
                  render_rows.template operator()<Output>(Y0, Y1,
                     [&](double PX, double PY, int64_t, int64_t, double Peak, const auto &DirectionAt) {
                        const double sample = flow_lic_sample(PX, PY, step_len, base_kernel, base_grain, DirectionAt);
                        return float(flow_lic_height(sample, Peak));
                     });
               };
#ifdef KOTUKU_AVX2
               if constexpr (Output != flow_output::VECTOR) {
                  if (not Ctx.Mapped and not direction and field.Map and (not field.Angle or field.Angles) and
                      (maps[FLOW_PARAM_FIELD_STRENGTH].Constant > 0.0) and simd_has_avx2()) {
                     flow_lic_simd::tile cache;
                     std::unique_ptr<flow_lic_simd::wide_tile> wide;
                     for (int y = Start; y < End; y += flow_lic_simd::TILE_HEIGHT) {
                        const int bottom = std::min(y + flow_lic_simd::TILE_HEIGHT, End);
                        std::array<flow_span, flow_lic_simd::TILE_HEIGHT> spans;
                        bool visible = false;
                        for (int row = y; row < bottom; row++) {
                           const auto span = region_clip.span(row);
                           spans[row - y] = span;
                           Ctx.clear_outside<Output>(writer.row<Output>(row), span);
                           if (span.Left < span.Right) visible = true;
                        }
                        if (not visible) continue;

                        const auto rows = std::span(spans).first(bottom - y);
                        if (draw_flow_lic_band<Output>(Ctx, y, rows, base_grain, base_kernel, cache)) continue;
                        if (not field.Angle and filter_simd_lerp_available()) {
                           if (not wide) wide.reset(new (std::nothrow) flow_lic_simd::wide_tile);
                           if (wide and draw_flow_lic_band<Output>(Ctx, y, rows, base_grain, base_kernel, *wide)) {
                              continue;
                           }
                        }
                        scalar(y, bottom);
                     }
                     return;
                  }
               }
#endif
               scalar(Start, End);
            }
         }, PROCEDURAL_PIXEL_COST);
      }
   });
   return ERR::Okay;
}

//********************************************************************************************************************
// STREAMLINES: seed strands on a jittered lattice in each layer, trace them through the field and rasterise their
// segments in horizontal bands.

static ERR draw_flow_streamlines(flow_draw_context &Ctx)
{
   const auto Self = Ctx.Self;
   auto &log = Ctx.Log;
   const auto &render = Ctx.Render;
   const auto &step = Ctx.Step;
   const auto &writer = Ctx.Writer;
   const auto &region_clip = Ctx.RegionClip;
   const auto &maps = Ctx.Maps;
   const auto &angle_map = maps[FLOW_PARAM_ANGLE];
   const auto &base_direction = Ctx.BaseDirection;
   const auto &field = Ctx.Field;
   auto &angle_table = Ctx.AngleTable;
   const auto &domain = Ctx.Domain;
   const auto &to_scene = Ctx.ToScene;
   const auto &to_local = Ctx.ToLocal;
   const auto &to_primitive = Ctx.ToPrimitive;
   const int width = Ctx.Width, height = Ctx.Height;
   const bool direction = Ctx.Direction, colour = Ctx.Colour, mapped = Ctx.Mapped;
   const double orig_x = Ctx.OriginX, orig_y = Ctx.OriginY;
   const double cell_w = Ctx.CellWidth, cell_h = Ctx.CellHeight;
   const double step_len = Ctx.StepLength, strand_w = Ctx.StrandWidth, separation = Ctx.Separation;
   const double gap = Ctx.Gap;
   const bool distance = Self->Content IS FLK::DISTANCE;
   const bool square = Self->LineCap IS VLC::SQUARE;
   const bool flat = square or (Self->LineCap IS VLC::BUTT);
   const bool bounded = (Self->Flags & FLF::BOUNDED) != FLF::NIL;
   auto bounds = region_clip.Region; // Limits the strands if bounded is true
   bounds.shrinking(domain);

   struct flow_layer {
      double Scale;
      int64_t PeriodX, PeriodY;
      flow_cell_range Range, AngleRange;
   };

   std::array<flow_layer, FLOW_MAX_LAYERS> layer_storage;
   auto layers = std::span(layer_storage).first(size_t(Self->Layers));
   for (int l = 0; l < Self->Layers; l++) {
      auto &layer = layers[l];
      layer.Scale = std::pow(Self->LayerScale, l);
      if ((not cellular_layer_period(Self->PeriodX, layer.Scale, FLOW_MAX_PERIOD, layer.PeriodX)) or
          (not cellular_layer_period(Self->PeriodY, layer.Scale, FLOW_MAX_PERIOD, layer.PeriodY))) {
         log.warning("#%d: Layer %d cannot repeat with LayerScale %g.", Self->UID, l, Self->LayerScale);
         return ERR::InvalidValue;
      }
   }

   auto map_max = [&](flow_param Param) {
      const auto &map = maps[Param];
      return map.Bound ? std::max({ map.Constant, map.Min, map.Max }) : map.Constant;
   };
   const double max_density = map_max(FLOW_PARAM_DENSITY);
   if ((max_density <= 0.0) or ((Self->Content IS FLK::HEIGHT) and (map_max(FLOW_PARAM_PEAK_HEIGHT) <= 0.0))) {
      return Ctx.clear_target();
   }

   // Device-pixel scale for converting primitive widths and AA fringes.

   const double dev_scale = filter_render_context::uniform_scale(to_scene);
   const double px_in_prim = std::max(std::hypot(to_primitive.sx, to_primitive.shx),
      std::hypot(to_primitive.shy, to_primitive.sy));

   // Supersample thin streamlines in band-local space and low-pass filter to output resolution to prevent moire
   // beating when closely spaced strands approach or exceed Nyquist.  Enabled only when FLF::SSAA is set.

   int ss = 1;
   constexpr int FLOW_BAND_HEIGHT = 32;
   if ((Self->Flags & FLF::SSAA) != FLF::NIL) {
      const double min_prim_width = flow_min_width_for_ss(step, maps[FLOW_PARAM_STRAND_WIDTH], layers.back().Scale,
         dev_scale, Self->Content);
      const double min_width_px = std::max(0.0, min_prim_width * layers.back().Scale * dev_scale);
      ss = flow_supersample_factor(Self->Content, min_width_px);
      while (ss > 1) {
         const int hs = (3 * ss) / 2;
         const int64_t sub_w = (int64_t(width) * ss) + (2 * hs);
         const int64_t sub_h = (int64_t(height) * ss) + (2 * hs);
         const int bh = std::min(std::max(4, FLOW_BAND_HEIGHT / ss), height);
         const int64_t bp = sub_w * ((int64_t(bh) * ss) + (2 * hs));
         if ((sub_w <= std::numeric_limits<int>::max()) and (sub_h <= std::numeric_limits<int>::max()) and
             (bp <= std::numeric_limits<int32_t>::max())) break;
         ss--;
      }
   }
   const int halo_sub = (ss > 1) ? ((3 * ss) / 2) : 0;
   const int sub_width = (width * ss) + (2 * halo_sub);
   const int sub_height = (height * ss) + (2 * halo_sub);
   const double ss_scale = double(ss);
   const double halo_px = (ss > 1) ? (double(halo_sub) / ss_scale) + 0.5 : 0.0;

   // Separation and clearance need a stable candidate range and full coverage for any field and parameter inputs.
   // Otherwise, only seed around visible pixel centres.  Each layer adds its own trace and raster reach below.

   TClipRectangle<double> samples = domain, target = domain;
   if ((separation > 0.0) or (gap > 0.0)) {
      const auto &full = render.FilterClip;
      const auto &actual = render.VectorClip;
      if ((actual.left != full.left) or (actual.top != full.top) or
          (actual.right != full.right) or (actual.bottom != full.bottom)) {
         log.warning("#%d: MinSeparation and MinGap require the full filter region.", Self->UID);
         return ERR::OutOfRange;
      }
   }
   else {
      samples = { filter_pixel_centre(0), filter_pixel_centre(0), filter_pixel_centre(width - 1),
         filter_pixel_centre(height - 1) };
      if (not transform_filter_region(samples, to_primitive)) return ERR::InvalidValue;
      target = samples;

      // The layer reach below already includes a circular halo.  At a subregion edge the square reconstruction
      // kernel can reach further under rotation or shear.  Extend only the crop, preserving the full seed range.

      auto crop = region_clip.Region;
      if (ss > 1) {
         const double dx = halo_px * std::max(0.0, std::abs(to_primitive.sx) + std::abs(to_primitive.shx) - px_in_prim);
         const double dy = halo_px * std::max(0.0, std::abs(to_primitive.shy) + std::abs(to_primitive.sy) - px_in_prim);
         crop.left -= dx;
         crop.right += dx;
         crop.top -= dy;
         crop.bottom += dy;
      }
      samples.shrinking(crop);
      // A single pixel or scanline has coincident centre bounds.
      if ((samples.left > samples.right) or (samples.top > samples.bottom)) return Ctx.clear_target();
   }

   const double max_width = (1.0 + map_max(FLOW_PARAM_WIDTH_JITTER)) * map_max(FLOW_PARAM_STRAND_WIDTH);
   const double max_radius = 0.5 * max_width * dev_scale;
   if (not ((max_radius * ss_scale) <= std::numeric_limits<float>::max())) return ERR::OutOfRange;
   double total_cells = 0.0;
   for (auto &layer : layers) {
      const double seg_pad_px = (ss > 1) ?
         (std::max(0.5, max_radius * layer.Scale * ss_scale) + 1.0) / ss_scale :
         (std::max(0.5, max_radius * layer.Scale) + 1.0);
      double reach = flow_trace_reach(*Self, step_len * layer.Scale) + ((seg_pad_px + halo_px) * px_in_prim);
      if (square) reach += 0.5 * max_width * layer.Scale;
      if (not flow_cells(orig_x, orig_y, cell_w * layer.Scale, cell_h * layer.Scale, samples.left, samples.top,
          samples.right, samples.bottom, reach, layer.Range)) return ERR::OutOfRange;
      if (Ctx.ReadsAngles and (samples.as_array() != target.as_array())) {
         if (not flow_cells(orig_x, orig_y, cell_w * layer.Scale, cell_h * layer.Scale, target.left, target.top,
             target.right, target.bottom, reach, layer.AngleRange) or (layer.AngleRange.count() > FLOW_MAX_CELLS)) {
            layer.AngleRange = layer.Range;
         }
      }

      if (bounded) {
         // Seeds never leave their cell, so none are needed from cells that lie beyond the bounds.
         flow_cell_range inside;
         if (not flow_cells(orig_x, orig_y, cell_w * layer.Scale, cell_h * layer.Scale, bounds.left, bounds.top,
             bounds.right, bounds.bottom, 0.0, inside)) return ERR::OutOfRange;
         layer.Range.shrinking(inside);
         layer.AngleRange.shrinking(inside);
      }
      total_cells += layer.Range.count();
   }
   if (total_cells > double(FLOW_MAX_CELLS)) {
      log.warning("#%d: Seeding requires %.0f cells (limit %" PRId64 ").", Self->UID, total_cells, FLOW_MAX_CELLS);
      return ERR::OutOfRange;
   }

   flow_seed_config seed_cfg = {
      .OriginX = orig_x,
      .OriginY = orig_y,
      .Jitter = Self->Jitter,
      .Steps = Self->Steps,
      .StepsJitter = Self->StepsJitter
   };

   std::vector<flow_vertex> poly;
   poly.reserve(size_t(FLOW_MAX_STEPS) * FLOW_MAX_SUBDIV + 3);
   std::vector<flow_segment> segments;
   std::vector<flow_strand_seed> strands;
   std::vector<flow_strand_order> strand_order;
   size_t strand_count = 0;
   size_t indexed_segments = 0;
   uint32_t strand_base = 0; // Strand indices used by earlier layers

   const FLK content = Self->Content;
   const FLC combine = Self->CombineMode;
   const bool fast_max = (combine IS FLC::MAX) and (content IS FLK::HEIGHT);
   const bool ignore_zero_height = (combine != FLC::OVER) and
      ((content IS FLK::HEIGHT) or (content IS FLK::ID) or direction or distance);
   seed_cfg.NeedStrandID = colour or (content IS FLK::ID);
   const int max_candidates = flow_max_candidates(max_density);
   const bool bidirectional = Self->Bidirectional != FALSE;

   auto segment_overflow = [&]() {
      log.warning("#%d: More than %zu segments would be rasterised.", Self->UID, FLOW_MAX_SEGMENTS);
      return ERR::OutOfRange;
   };

   // Width and gap use the same device scale as the rasteriser.  Omit translation so the inverse rows project
   // directly onto the primitive bounds, even for a rotated or sheared client.

   flow_clearance clearance(gap * dev_scale);
   const flow_vec2 axis_x { to_primitive.sx, to_primitive.shx }, axis_y { to_primitive.shy, to_primitive.sy };
   const double axis_x_scale = std::hypot(axis_x.X, axis_x.Y), axis_y_scale = std::hypot(axis_y.X, axis_y.Y);
   const bool vector_out = Self->OutputMode IS FOM::VECTOR;

   auto project = [&](flow_vec2 Point) {
      to_scene.transform_2x2(&Point.X, &Point.Y);
      return Point;
   };

   // Traces Strand into Poly, including any square caps.  Only the serial path uses the separation and clearance
   // indices.  Poly holds the accepted vertices, including the previous half in reverse order at the seed.

   auto trace_strand = [&](const flow_strand_seed &Strand, double LayerStep, std::vector<flow_vertex> &Poly,
      const flow_separation *Spacing = nullptr) {
      const auto base = angle_map.Bound ? flow_base_direction(Strand.AngleRad) : base_direction;
      auto direction_at = [&](double X, double Y) { return field(X, Y, base, Strand.FieldStrength); };
      const double radius = 0.5 * Strand.Width;

      auto accept = [&](double AX, double AY, double BX, double BY) {
         flow_vec2 a { AX, AY }, b { BX, BY };
         if ((not bounded) and (gap <= 0.0)) return (not Spacing) or Spacing->allows({ a, b });

         flow_vec2 axis, incoming;
         if (flat) {
            const bool seed = (AX IS BX) and (AY IS BY);
            const auto delta = seed ? direction_at(AX, AY) : flow_vec2{ BX - AX, BY - AY };
            const auto tangent = project(delta);
            axis = flow_unit_vector(tangent.X, tangent.Y);
            if (Poly.size() >= 2) {
               const auto &previous = Poly[Poly.size() - 2];
               const auto d = project({ AX - previous.X, AY - previous.Y });
               incoming = flow_unit_vector(d.X, d.Y);
            }

            // A square cap can follow any step, and one lies behind the seed if nothing is traced backward.
            if (square) {
               const auto unit = flow_unit_vector(delta.X, delta.Y);
               const double dx = unit.X * radius, dy = unit.Y * radius;
               if (Poly.size() < 2) a = { AX - dx, AY - dy };
               b = { BX + dx, BY + dy };
            }
         }
         const flow_footprint area(project(a), project(b), axis, radius * dev_scale, flat);
         if (bounded and (not area.inside(bounds, axis_x, axis_y, incoming, axis_x_scale, axis_y_scale))) {
            return false;
         }
         if (Spacing and (not Spacing->allows({ { AX, AY }, { BX, BY } }))) return false;
         return (gap <= 0.0) or clearance.allows(area.including_joint(incoming));
      };

      if (Spacing or bounded or (gap > 0.0)) {
         flow_trace_streamline(Strand.X, Strand.Y, Strand.Steps, LayerStep, bidirectional, direction_at, Poly, accept);
      }
      else flow_trace_streamline(Strand.X, Strand.Y, Strand.Steps, LayerStep, bidirectional, direction_at, Poly);

      if (square and (Poly.size() >= 2)) {
         auto tip = [&](const flow_vertex &Vertex) { return (Vertex.T != 0.0) ? radius * Strand.Taper : radius; };
         flow_extend_tips(Poly, tip(Poly.front()), tip(Poly.back()));
      }
   };

   // Projects the traced Poly of Strand into band coordinates.  Emit accepts each segment that touches the target
   // and can stop projection if the draw reaches its segment limit.  StrandIndex lets bands merge a strand's segments.

   auto project_strand = [&](const flow_strand_seed &Strand, uint32_t StrandIndex,
      const std::vector<flow_vertex> &Poly, const auto &Emit) {
      const double radius = 0.5 * Strand.Width * dev_scale * ss_scale;
      const double pad = std::max(0.5, radius) + 1.0;

      double prev_x = Poly[0].X, prev_y = Poly[0].Y;
      to_local.transform(&prev_x, &prev_y);
      prev_x = (prev_x * ss_scale) + double(halo_sub);
      prev_y = (prev_y * ss_scale) + double(halo_sub);

      auto segment_length = [](double DX, double DY) {
         const double len2 = (DX * DX) + (DY * DY);
         return std::isnormal(len2) ? std::sqrt(len2) : std::hypot(DX, DY);
      };

      double distances[size_t(FLOW_MAX_STEPS) * FLOW_MAX_SUBDIV + 3];
      const bool cached_distances = distance and vector_out and (Poly.size() <= std::size(distances));
      double strand_length = 0.0, along = 0.0;
      if (distance and vector_out) {
         if (cached_distances) distances[0] = 0.0;
         for (size_t v = 1; v < Poly.size(); v++) {
            strand_length += segment_length(Poly[v].X - Poly[v - 1].X, Poly[v].Y - Poly[v - 1].Y);
            if (cached_distances) distances[v] = strand_length;
         }
      }

      for (size_t v = 1; v < Poly.size(); v++) {
         double cur_x = Poly[v].X, cur_y = Poly[v].Y;
         to_local.transform(&cur_x, &cur_y);
         cur_x = (cur_x * ss_scale) + double(halo_sub);
         cur_y = (cur_y * ss_scale) + double(halo_sub);

         const double min_x = std::min(prev_x, cur_x) - pad;
         const double max_x = std::max(prev_x, cur_x) + pad;
         const double min_y = std::min(prev_y, cur_y) - pad;
         const double max_y = std::max(prev_y, cur_y) + pad;

         double start = 0.0;
         if (distance) {
            if (cached_distances) {
               start = distances[v - 1];
               along = distances[v];
            }
            else {
               start = along;
               along += segment_length(Poly[v].X - Poly[v - 1].X, Poly[v].Y - Poly[v - 1].Y);
            }
         }

         const int left   = int(std::clamp(std::floor(min_x), 0.0, double(sub_width)));
         const int right  = int(std::clamp(std::ceil(max_x), 0.0, double(sub_width)));
         const int top    = int(std::clamp(std::floor(min_y), 0.0, double(sub_height)));
         const int bottom = int(std::clamp(std::ceil(max_y), 0.0, double(sub_height)));

         if ((left < right) and (top < bottom)) {
            float tx = 0.0f, ty = 0.0f;
            if (direction) {
               const double tdx = Poly[v].X - Poly[v - 1].X;
               const double tdy = Poly[v].Y - Poly[v - 1].Y;
               const double len2 = (tdx * tdx) + (tdy * tdy);
               // Scale via hypot when squaring a primitive-space delta can lose range.
               const double len = ((len2 >= std::numeric_limits<double>::min()) and std::isfinite(len2)) ?
                  std::sqrt(len2) : std::hypot(tdx, tdy);
               if (len > 0.0) {
                  tx = float(tdx / len);
                  ty = float(tdy / len);
               }
            }
            else if (distance) {
               tx = float(start);
               ty = float(along);
            }

            if (not Emit(flow_segment {
               .AX = float(prev_x),
               .AY = float(prev_y),
               .BX = float(cur_x),
               .BY = float(cur_y),
               .TA = float(Poly[v - 1].T),
               .TB = float(Poly[v].T),
               .TMin = float(Poly.front().T),
               .Radius = float(radius),
               .Peak = float(Strand.PeakHeight),
               .Taper = Strand.Taper,
               .TX = tx,
               .TY = ty,
               .ID = distance ? float(strand_length) : Strand.StrandID,
               .StrandIndex = StrandIndex,
               .Left = left,
               .Top = top,
               .Right = right,
               .Bottom = bottom
            })) return false;
         }

         prev_x = cur_x;
         prev_y = cur_y;
      }
      return true;
   };

   auto append_segment = [&](const flow_segment &Segment) {
      if (segments.size() >= FLOW_MAX_SEGMENTS) return false;
      segments.push_back(Segment);
      return true;
   };

   // Append segments in coarse-to-fine order.  Each layer has its own stacking order and separation index, while the
   // clearance index holds the strands of every layer.

   for (int l = 0; l < Self->Layers; l++) {
      const auto &layer = layers[l];
      const auto &range = layer.Range;
      const double scale = layer.Scale;
      const double layer_step = step_len * scale;
      const double layer_separation = Self->MinSeparation.scaled() ? separation * scale : separation;
      const bool spaced = (layer_separation > 0.0) or (gap > 0.0);
      const bool sort_strands = (not fast_max) or spaced;
      seed_cfg.SeedBase = cellular_octave_seed(Self->Seed, l);
      seed_cfg.CellWidth = cell_w * scale;
      seed_cfg.CellHeight = cell_h * scale;
      seed_cfg.NeedZKey = sort_strands;
      strands.clear();

      const flow_local_params const_local = {
         .Density = Self->Density,
         .Width = strand_w * scale,
         .AngleDeg = Self->Angle,
         .FieldStrength = Self->FieldStrength,
         .PeakHeight = Self->PeakHeight * scale,
         .Taper = Self->Taper,
         .WidthJitter = Self->WidthJitter,
         .HeightJitter = Self->HeightJitter
      };

      auto local_params = [&](double X, double Y) {
         if (not mapped) return const_local;
         to_scene.transform(&X, &Y);
         return flow_local_params {
            .Density = maps[FLOW_PARAM_DENSITY].sample_point(X, Y),
            .Width = maps[FLOW_PARAM_STRAND_WIDTH].sample_point(X, Y) * scale,
            .AngleDeg = maps[FLOW_PARAM_ANGLE].sample_point(X, Y),
            .FieldStrength = maps[FLOW_PARAM_FIELD_STRENGTH].sample_point(X, Y),
            .PeakHeight = maps[FLOW_PARAM_PEAK_HEIGHT].sample_point(X, Y) * scale,
            .Taper = maps[FLOW_PARAM_TAPER].sample_point(X, Y),
            .WidthJitter = maps[FLOW_PARAM_WIDTH_JITTER].sample_point(X, Y),
            .HeightJitter = maps[FLOW_PARAM_HEIGHT_JITTER].sample_point(X, Y)
         };
      };

      // Copies of a periodic strand share a key based on the wrapped cell indices.
      bool strand_overflow = false;
      for (int64_t j = range.J0; (j <= range.J1) and (not strand_overflow); j++) {
         const int64_t wj = cellular_wrap(j, layer.PeriodY);
         for (int64_t i = range.I0; (i <= range.I1) and (not strand_overflow); i++) {
            flow_cell_seeds(seed_cfg, i, j, cellular_wrap(i, layer.PeriodX), wj, max_candidates, local_params,
               [&](const flow_strand_seed &Seed) {
                  if (strand_count >= FLOW_MAX_STRANDS) {
                     strand_overflow = true;
                     return;
                  }
                  strand_count++;
                  if ((not ignore_zero_height) or (Seed.PeakHeight > 0.0)) strands.push_back(Seed);
               });
         }
      }
      if (strand_overflow) {
         log.warning("#%d: More than %zu strands would be traced.", Self->UID, FLOW_MAX_STRANDS);
         return ERR::OutOfRange;
      }

      // Preserve relative strand order on partial redraws when stacking or separation depends on it.

      const bool sort_along = sort_strands and (Self->Stacking IS FLS::FLOW);
      if (sort_strands) {
         if (sort_along) flow_sort_along(strands, base_direction.Unit.X, base_direction.Unit.Y, strand_order);
         else std::sort(strands.begin(), strands.end(), flow_before);
      }

      auto strand_at = [&](size_t Rank) -> const flow_strand_seed & {
         return strands[sort_along ? strand_order[Rank].Index : Rank];
      };

      const size_t estimated_segments = strands.size() * size_t(Self->Steps);
      if (segments.empty()) segments.reserve(std::min(estimated_segments, size_t(65536)));

      // The dense angle table stores float vectors, while uncached decoding uses doubles.  Keep the original
      // precision decision even if the subregion discards enough strands to cross the preparation threshold.

      if (Ctx.ReadsAngles and not angle_table.active()) {
         const auto &full = layer.AngleRange;
         const auto &valid = Ctx.FieldMap.Source.Valid;
         const size_t threshold = size_t(valid.width()) * size_t(valid.height()) / 4;
         const size_t samples_per_strand = size_t(Self->Steps) * 2;
         size_t evaluations = strands.size() * samples_per_strand;
         const double omitted = full.count() - range.count();
         if ((omitted > 0) and (evaluations < threshold) and
             (evaluations + omitted * max_candidates * samples_per_strand >= threshold)) {
            // At constant integral density all candidates survive unless jitter can reduce width or height to zero.
            if (not mapped and (Self->Density IS max_candidates) and (Self->WidthJitter < 1.0) and
                (Self->HeightJitter < 1.0)) evaluations = threshold;
            else {
               // Count only until the choice is known.  No omitted strand is stored, sorted or traced.
               for (int64_t j = full.J0; (j <= full.J1) and (evaluations < threshold); j++) {
                  const int64_t wj = cellular_wrap(j, layer.PeriodY);
                  for (int64_t i = full.I0; (i <= full.I1) and (evaluations < threshold); i++) {
                     if ((i >= range.I0) and (i <= range.I1) and (j >= range.J0) and (j <= range.J1)) continue;
                     flow_cell_seeds(seed_cfg, i, j, cellular_wrap(i, layer.PeriodX), wj, max_candidates,
                        local_params, [&](const flow_strand_seed &Seed) {
                           if ((not ignore_zero_height) or (Seed.PeakHeight > 0.0)) evaluations += samples_per_strand;
                        });
                  }
               }
            }
         }
         Ctx.prepare_angles(evaluations);
      }

      if (spaced) {
         // Each strand is tested against the strands accepted before it, so tracing is serial.
         flow_separation spacing(layer_separation, estimated_segments);
         if ((gap > 0.0) and (clearance.size() IS 0)) clearance.reserve(estimated_segments);
         for (size_t s = 0; s < strands.size(); s++) {
            const auto &strand = strand_at(s);
            trace_strand(strand, layer_step, poly, (layer_separation > 0.0) ? &spacing : nullptr);
            if (poly.size() < 2) continue;

            const size_t first_segment = segments.size();
            if (not project_strand(strand, strand_base + uint32_t(s), poly, append_segment)) return segment_overflow();

            // Strands that cannot contribute anywhere in the full region do not reserve space.
            if (segments.size() > first_segment) {
               indexed_segments += poly.size() - 1;
               const auto line = std::span<const flow_vertex>(poly);
               bool indexed = indexed_segments <= FLOW_MAX_SEGMENTS;
               if (indexed and (layer_separation > 0.0)) {
                  indexed = spacing.add(square ? line.subspan(1, line.size() - 2) : line); // Less the square caps
               }
               if (indexed and (gap > 0.0)) {
                  for (auto &vertex : poly) to_scene.transform_2x2(&vertex.X, &vertex.Y);
                  indexed = clearance.add(line, 0.5 * strand.Width * dev_scale, flat);
               }
               if (not indexed) {
                  log.warning("#%d: More than %zu segments would be indexed for MinSeparation or MinGap.", Self->UID,
                     FLOW_MAX_SEGMENTS);
                  return ERR::OutOfRange;
               }
            }
         }
      }
      else {
         // Unseparated strands are independent.  Contiguous chunks of strands are traced in parallel and their
         // segments are appended in chunk order, which reproduces the serial result exactly.

         constexpr size_t MIN_STRANDS_PER_WORKER = 128;
         constexpr size_t MIN_STEPS_PER_WORKER = 4096;
         constexpr size_t MAX_BATCH_SEGMENTS = 65536;
         constexpr size_t MAX_TRACE_WORKERS = 64;
         const size_t workers = std::min({ size_t(std::thread::hardware_concurrency()),
            strands.size() / MIN_STRANDS_PER_WORKER, estimated_segments / MIN_STEPS_PER_WORKER,
            MAX_TRACE_WORKERS });

         if (workers < 2) {
            for (size_t s = 0; s < strands.size(); s++) {
               const auto &strand = strand_at(s);
               trace_strand(strand, layer_step, poly);
               if (poly.size() < 2) continue;
               if (not project_strand(strand, strand_base + uint32_t(s), poly, append_segment)) {
                  return segment_overflow();
               }
            }
         }
         else {
            // Size each chunk for maximum subdivision and allocate its segment slots before dispatch.

            const size_t max_steps = std::ranges::max_element(strands, {}, &flow_strand_seed::Steps)->Steps;
            const size_t max_strand_segments = (max_steps * FLOW_MAX_SUBDIV) + (square ? 2 : 0);
            const size_t chunk_size = std::max<size_t>(1,
               std::min(MIN_STEPS_PER_WORKER, MAX_BATCH_SEGMENTS / workers) / max_strand_segments);
            const size_t chunk_capacity = chunk_size * max_strand_segments;
            const size_t batch_size = workers * chunk_size;
            auto batch = std::unique_ptr<flow_segment[]>(new (std::nothrow) flow_segment[workers * chunk_capacity]);
            if (not batch) return ERR::AllocMemory;
            std::vector<std::vector<flow_vertex>> traces(workers);
            for (auto &trace : traces) trace.reserve(max_strand_segments + 1);
            std::array<size_t, MAX_TRACE_WORKERS> counts;

            BS::thread_pool pool(workers);
            for (size_t first = 0; first < strands.size(); first += batch_size) {
               const size_t chunks = std::min(workers, 1 + ((strands.size() - first - 1) / chunk_size));
               for (size_t c = 0; c < chunks; c++) {
                  const size_t start = first + (c * chunk_size);
                  pool.detach_task([&, c, start]() {
                     auto &trace = traces[c];
                     auto *out = batch.get() + (c * chunk_capacity);
                     size_t count = 0;
                     auto emit = [&](const flow_segment &Segment) {
                        out[count++] = Segment;
                        return true;
                     };

                     const size_t end = std::min(strands.size(), start + chunk_size);
                     for (size_t s = start; s < end; s++) {
                        const auto &strand = strand_at(s);
                        trace_strand(strand, layer_step, trace);
                        if (trace.size() >= 2) project_strand(strand, strand_base + uint32_t(s), trace, emit);
                     }
                     counts[c] = count;
                  });
               }
               pool.wait();

               const size_t added = std::accumulate(counts.begin(), counts.begin() + chunks, size_t(0));
               if (added > FLOW_MAX_SEGMENTS - segments.size()) return segment_overflow();
               const size_t required = segments.size() + added;
               if (required > segments.capacity()) {
                  segments.reserve(std::min(FLOW_MAX_SEGMENTS, std::max(required, segments.capacity() * 2)));
               }
               for (size_t c = 0; c < chunks; c++) {
                  const auto *out = batch.get() + (c * chunk_capacity);
                  segments.insert(segments.end(), out, out + counts[c]);
               }
            }
         }
      }

      strand_base += uint32_t(strands.size());
   }

   // Release tracing storage before allocating the band index and worker buffers.
   clearance.release();
   release_filter_surface(Self->Filter, angle_table.Storage);
   if (segments.empty()) return Ctx.clear_target();
   if (flat) flow_prepare_caps(segments);

   // Bin segments into horizontal bands (CSR index), preserving strand order in each band.  When supersampling,
   // each band includes a vertical halo of HaloSub subpixels on both sides so adjacent bands filter identically.

   const int band_height = std::min(std::max(4, FLOW_BAND_HEIGHT / ss), height);
   const int bands = (height + band_height - 1) / band_height;
   const int band_sub_step = band_height * ss;
   const int max_sub_rows = band_sub_step + (2 * halo_sub);

   std::vector<size_t> band_start(size_t(bands) + 1, 0);
   for (const auto &seg : segments) {
      const int b_first = std::max(0, seg.Top - (2 * halo_sub)) / band_sub_step;
      const int b_last = std::min(bands - 1, (seg.Bottom - 1) / band_sub_step);
      for (int b = b_first; b <= b_last; b++) band_start[b + 1]++;
   }
   int occupied_bands = 0;
   for (int b = 0; b < bands; b++) {
      if (band_start[b + 1] > 0) occupied_bands++;
      band_start[b + 1] += band_start[b];
   }

   uint32_t *entries = nullptr;
   if (const auto total = band_start[bands]; total > 0) {
      if (auto error = get_filter_scratch(Self, total, entries); error != ERR::Okay) return error;
      std::vector<size_t> cursor(band_start.begin(), band_start.end() - 1);
      for (size_t i = 0; i < segments.size(); i++) {
         const auto &seg = segments[i];
         const int b_first = std::max(0, seg.Top - (2 * halo_sub)) / band_sub_step;
         const int b_last = std::min(bands - 1, (seg.Bottom - 1) / band_sub_step);
         for (int b = b_first; b <= b_last; b++) {
            entries[cursor[b]++] = uint32_t(i);
         }
      }
   }

   // Per-worker band buffers.  Dst holds the height or coverage, or the winning contribution when tracking a
   // payload (strand ID, tangent X and Y, or the distances from each end of the strand).  For COLOUR content, Dst
   // holds the alpha and the payloads hold the premultiplied red, green and blue.  Strand buffers merge the segments
   // of one strand before compositing so that a strand never overlaps itself at segment joins.

   const bool pair = direction or distance;
   const int payloads = vector_out ? 2 : (((content IS FLK::ID) or distance) ? 1 : (colour ? 3 : 0));
   const int strand_floats = fast_max ? 0 : (pair ? 4 : 2);

   const size_t band_pixels = size_t(sub_width) * size_t(max_sub_rows);
   const size_t floats_per_pixel = size_t(1 + payloads + strand_floats);
   const size_t bytes_per_worker = band_pixels * ((floats_per_pixel * sizeof(float)) +
      (fast_max ? 0 : sizeof(uint32_t)));

   constexpr size_t MIN_ENTRIES_PER_WORKER = 256;
   const size_t worker_limit = std::min({ size_t(std::thread::hardware_concurrency()), size_t(occupied_bands),
      band_start.back() / MIN_ENTRIES_PER_WORKER, (64 * 1024 * 1024) / bytes_per_worker });
   const int threads = int(std::max(size_t(1), worker_limit));

   float *worker_floats = nullptr;
   if (auto error = get_filter_scratch(Self, band_pixels * floats_per_pixel * size_t(threads), worker_floats);
       error != ERR::Okay) return error;

   uint32_t *stamp_buffers = nullptr;
   if (not fast_max) {
      if (auto error = get_filter_scratch(Self, band_pixels * size_t(threads), stamp_buffers); error != ERR::Okay) {
         return error;
      }
   }

   float weights[FLOW_MAX_TAPS] = { };
   const int taps = (ss > 1) ? flow_downsample_weights(ss, halo_sub, weights) : 1;

   const auto &taper_map = maps[FLOW_PARAM_TAPER];
   const auto ease = ((taper_map.Constant < 1.0) or
      (taper_map.Bound and (std::min(taper_map.Min, taper_map.Max) < 1.0))) ? flow_easing(Self->Easing) : nullptr;
   const int64_t scene_sub_x = (int64_t(render.VectorClip.left) * ss) - halo_sub;
   const int64_t scene_sub_y = (int64_t(render.VectorClip.top) * ss) - halo_sub;
   filter_curve_sampler profile_curve;
   if (auto curve = live_filter_curve(Self->ProfileCurve)) {
      if (auto error = prepare_curve_sampler(Self, extFlowFX::PROFILE, profile_curve, curve);
          error != ERR::Okay) return error;
   }
   const auto preset = flow_profile_preset(profile_curve);

   // Strand colours for COLOUR content, looked up by strand ID.  Without a ramp, strands are drawn in greyscale.

   const GradientColours *ramp = Self->Colours.get();
   auto strand_colour = [ramp](float ID) -> std::array<float, 4> {
      if (not ramp) return { ID, ID, ID, 1.0f };
      const auto &rgb = ramp->table[uint8_t(std::lround(std::clamp(double(ID), 0.0, 1.0) * 255.0))];
      return { rgb.r * (1.0f / 255.0f), rgb.g * (1.0f / 255.0f), rgb.b * (1.0f / 255.0f), rgb.a * (1.0f / 255.0f) };
   };

   // Write the finished band, applying separable low-pass downsampling when supersampled.
   auto write_band = [&](int Top, int Bottom, const float *Dst, const float *Pay0, const float *Pay1,
      const float *Pay2, std::vector<float> &DownsampleRow) {
      auto vertical_filter = [&](const float *Src, int SY0, float *Out) {
         const float w0 = weights[0];
         const float *row0 = Src + (std::ptrdiff_t(SY0) * sub_width);
         for (int bx = 0; bx < sub_width; bx++) Out[bx] = row0[bx] * w0;
         for (int k = 1; k < taps; k++) {
            const float wk = weights[k];
            const float *rowk = Src + (std::ptrdiff_t(SY0 + k) * sub_width);
            for (int bx = 0; bx < sub_width; bx++) Out[bx] += rowk[bx] * wk;
         }
      };
      auto horizontal_tap = [&](const float *Row, int X) {
         const float *src = Row + (std::ptrdiff_t(X) * ss);
         float sum = 0.0f;
         for (int k = 0; k < taps; k++) sum += src[k] * weights[k];
         return sum;
      };

      writer.dispatch([&]<flow_output Output>() {
         if constexpr (Output != flow_output::VECTOR) {
            if (ss > 1) {
               constexpr bool is_colour = Output IS flow_output::COLOUR;
               constexpr size_t channels = is_colour ? 4 : 1;
               DownsampleRow.resize(size_t(sub_width) * channels);
               float *tmp_a = DownsampleRow.data();
               const bool coverage = content IS FLK::COVERAGE;
               for (int y = Top; y < Bottom; y++) {
                  auto *row = writer.row<Output>(y);
                  const auto span = region_clip.span(y);
                  Ctx.clear_outside<Output>(row, span);
                  if (span.Left IS span.Right) continue;

                  const int sy0 = (y - Top) * ss;
                  vertical_filter(Dst, sy0, tmp_a);
                  if constexpr (is_colour) {
                     float *tmp_r = tmp_a + sub_width, *tmp_g = tmp_r + sub_width, *tmp_b = tmp_g + sub_width;
                     vertical_filter(Pay0, sy0, tmp_r);
                     vertical_filter(Pay1, sy0, tmp_g);
                     vertical_filter(Pay2, sy0, tmp_b);
                     for (int x = span.Left; x < span.Right; x++) {
                        const float pa = std::clamp(horizontal_tap(tmp_a, x), 0.0f, 1.0f);
                        const float pr = std::clamp(horizontal_tap(tmp_r, x), 0.0f, pa);
                        const float pg = std::clamp(horizontal_tap(tmp_g, x), 0.0f, pa);
                        const float pb = std::clamp(horizontal_tap(tmp_b, x), 0.0f, pa);
                        writer.colour(row, x, pr, pg, pb, pa);
                     }
                  }
                  else {
                     for (int x = span.Left; x < span.Right; x++) {
                        const float v = horizontal_tap(tmp_a, x);
                        writer.scalar<Output>(row, x, coverage ? std::clamp(v, 0.0f, 1.0f) : std::max(0.0f, v));
                     }
                  }
               }
               return;
            }
         }

         const float *values = ((content IS FLK::ID) or distance) ? Pay0 : Dst;
         for (int y = Top; y < Bottom; y++) {
            auto *row = writer.row<Output>(y);
            const auto span = region_clip.span(y);
            Ctx.clear_outside<Output>(row, span);
            const auto offset = std::ptrdiff_t(y - Top) * width;
            if constexpr (Output IS flow_output::SCALAR) {
               std::copy_n(values + offset + span.Left, span.Right - span.Left, row + span.Left);
            }
            else {
               for (int x = span.Left; x < span.Right; x++) {
                  const auto i = offset + x;
                  if constexpr (Output IS flow_output::VECTOR) writer.vector(row, x, Pay0[i], Pay1[i]);
                  else if constexpr (Output IS flow_output::COLOUR) {
                     writer.colour(row, x, Pay0[i], Pay1[i], Pay2[i], Dst[i]);
                  }
                  else writer.scalar<Output>(row, x, values[i]);
               }
            }
         }
      });
   };

   auto render_band = [&]<bool Tapered, FLP Profile>(int Worker, int Band, std::vector<int32_t> &Touched,
      std::vector<float> &DownsampleRow) {
      const int top = Band * band_height;
      const int bottom = std::min(height, top + band_height);
      const size_t e_begin = band_start[Band];
      const size_t e_end = band_start[Band + 1];
      if (e_begin IS e_end) {
         Ctx.clear_rows(top, bottom);
         return;
      }

      const int sub_top = top * ss;
      const int sub_bottom = (bottom * ss) + (2 * halo_sub);
      const int sub_rows = sub_bottom - sub_top;
      const size_t active_pixels = size_t(sub_width) * size_t(sub_rows);

      float *dst = worker_floats + (band_pixels * floats_per_pixel * size_t(Worker));
      float *pay0 = (payloads > 0) ? dst + band_pixels : nullptr;
      float *pay1 = (payloads > 1) ? dst + (band_pixels * 2) : nullptr;
      float *pay2 = (payloads > 2) ? dst + (band_pixels * 3) : nullptr;

      std::fill_n(dst, active_pixels, 0.0f);
      if (pay0) std::fill_n(pay0, active_pixels, 0.0f);
      if (pay1) std::fill_n(pay1, active_pixels, 0.0f);
      if (pay2) std::fill_n(pay2, active_pixels, 0.0f);

      // Composites one strand's merged height H, alpha A and tangent (TX, TY) at band pixel Idx.  For DISTANCE
      // content, TX and TY are the distances from the start and end of the strand.

      auto composite = [&](int32_t Idx, float H, float A, float TX, float TY, float ID,
         const std::array<float, 4> &RGBA) {
         switch (content) {
            case FLK::HEIGHT:
               if (combine IS FLC::OVER) dst[Idx] = (H * A) + (dst[Idx] * (1.0f - A));
               else if (combine IS FLC::ADD) dst[Idx] += H * A;
               else dst[Idx] = std::max(dst[Idx], H * A);
               break;

            case FLK::COVERAGE:
               dst[Idx] = A + (dst[Idx] * (1.0f - A));
               break;

            case FLK::COLOUR: {
               // Strands arrive in stacking order, so each one is composited over those beneath it.
               const float a = A * RGBA[3];
               const float keep = 1.0f - a;
               dst[Idx] = a + (dst[Idx] * keep);
               pay0[Idx] = (RGBA[0] * a) + (pay0[Idx] * keep);
               pay1[Idx] = (RGBA[1] * a) + (pay1[Idx] * keep);
               pay2[Idx] = (RGBA[2] * a) + (pay2[Idx] * keep);
               break;
            }

            case FLK::ID:
            case FLK::DIRECTION:
            case FLK::DISTANCE: {
               bool wins;
               if (combine IS FLC::OVER) wins = A >= 0.5f;
               else {
                  const float v = H * A;
                  wins = v > dst[Idx];
                  if (wins) dst[Idx] = v;
               }
               if (wins) {
                  if (vector_out) {
                     pay0[Idx] = TX;
                     pay1[Idx] = TY;
                  }
                  else pay0[Idx] = distance ? TX : ID;
               }
               break;
            }
         }
      };

      auto scan = [&](const flow_segment &Seg, const auto &Visit) {
         auto run = [&]<bool Taper>() {
            if (flat) {
               flow_scan_capsule<Taper, Profile, true>(Seg, sub_top, sub_bottom, sub_width, scene_sub_x, ease, Visit,
                  profile_curve, scene_sub_y, ss, flow_next_axis(segments, size_t(&Seg - segments.data())));
            }
            else {
               flow_scan_capsule<Taper, Profile, false>(Seg, sub_top, sub_bottom, sub_width, scene_sub_x, ease, Visit,
                  profile_curve, scene_sub_y, ss, {});
            }
         };
         if constexpr (Tapered) {
            if (Seg.Taper IS 1.0) {
               run.template operator()<false>();
               return;
            }
         }
         run.template operator()<Tapered>();
      };

      // Distance of a position on Seg from the start of its strand.  Round caps take the value of the tip.

      auto distance_along = [](const flow_segment &Seg, double Projection) {
         return float(std::lerp(double(Seg.TX), double(Seg.TY), std::clamp(Projection, 0.0, 1.0)));
      };

      if (fast_max) {
         for (size_t e = e_begin; e < e_end; e++) {
            scan(segments[entries[e]], [&](int32_t Idx, float H, float A) {
               const float v = H * A;
               if (v > dst[Idx]) dst[Idx] = v;
            });
         }
      }
      else {
         float *sh = dst + (band_pixels * size_t(1 + payloads));
         float *sa = sh + band_pixels;
         float *stx = pair ? sa + band_pixels : nullptr;
         float *sty = pair ? stx + band_pixels : nullptr;
         uint32_t *stamp = stamp_buffers + (band_pixels * size_t(Worker));
         std::fill_n(stamp, active_pixels, uint32_t(0));
         uint32_t cur_stamp = 0;

         size_t e = e_begin;
         while (e < e_end) {
            const auto &first = segments[entries[e]];
            size_t e_next = e + 1;
            while ((e_next < e_end) and (segments[entries[e_next]].StrandIndex IS first.StrandIndex)) e_next++;
            const auto rgba = colour ? strand_colour(first.ID) : std::array<float, 4>{};

            if (distance and ((e_next - e) IS 1)) {
               scan(first, [&](int32_t Idx, float H, float A, double Projection, double) {
                  const float d = distance_along(first, Projection);
                  composite(Idx, H, A, d, vector_out ? std::max(0.0f, first.ID - d) : 0.0f, 0.0f, rgba);
               });
            }
            else if (distance) {
               // Each pixel takes its distance from the nearest segment of the strand.  Stx holds the distance along
               // the strand and sty the squared distance from its centre line.
               Touched.clear();
               cur_stamp++;
               for (size_t s = e; s < e_next; s++) {
                  const auto &seg = segments[entries[s]];
                  scan(seg, [&](int32_t Idx, float H, float A, double Projection, double Distance2) {
                     const float d2 = float(Distance2);
                     if (stamp[Idx] != cur_stamp) {
                        stamp[Idx] = cur_stamp;
                        sh[Idx] = H;
                        sa[Idx] = A;
                        stx[Idx] = distance_along(seg, Projection);
                        sty[Idx] = d2;
                        Touched.push_back(Idx);
                     }
                     else {
                        sh[Idx] = std::max(sh[Idx], H);
                        sa[Idx] = std::max(sa[Idx], A);
                        if (d2 < sty[Idx]) {
                           stx[Idx] = distance_along(seg, Projection);
                           sty[Idx] = d2;
                        }
                     }
                  });
               }
               for (const int32_t idx : Touched) {
                  composite(idx, sh[idx], sa[idx], stx[idx], vector_out ? std::max(0.0f, first.ID - stx[idx]) : 0.0f,
                     0.0f, rgba);
               }
            }
            else if ((e_next - e) IS 1) {
               scan(first, [&](int32_t Idx, float H, float A) {
                  composite(Idx, H, A, first.TX, first.TY, first.ID, rgba);
               });
            }
            else {
               Touched.clear();
               cur_stamp++;
               for (size_t s = e; s < e_next; s++) {
                  const auto &seg = segments[entries[s]];
                  scan(seg, [&](int32_t Idx, float H, float A) {
                     if (stamp[Idx] != cur_stamp) {
                        stamp[Idx] = cur_stamp;
                        sh[Idx] = H;
                        sa[Idx] = A;
                        if (direction) {
                           stx[Idx] = seg.TX;
                           sty[Idx] = seg.TY;
                        }
                        Touched.push_back(Idx);
                     }
                     else {
                        if (H > sh[Idx]) {
                           sh[Idx] = H;
                           if (direction) {
                              stx[Idx] = seg.TX;
                              sty[Idx] = seg.TY;
                           }
                        }
                        if (A > sa[Idx]) sa[Idx] = A;
                     }
                  });
               }

               for (const int32_t idx : Touched) {
                  composite(idx, sh[idx], sa[idx], direction ? stx[idx] : 0.0f, direction ? sty[idx] : 0.0f,
                     first.ID, rgba);
               }
            }
            e = e_next;
         }
      }

      write_band(top, bottom, dst, pay0, pay1, pay2, DownsampleRow);
   };

   auto render_bands = [&]<bool Tapered, FLP Profile>() {
      if (threads <= 1) {
         std::vector<int32_t> touched;
         std::vector<float> downsample_row;
         for (int band = 0; band < bands; band++) {
            render_band.template operator()<Tapered, Profile>(0, band, touched, downsample_row);
         }
      }
      else {
         std::atomic<int> next_band{0};
         BS::thread_pool pool(threads);
         for (int worker = 0; worker < threads; worker++) {
            pool.detach_task([&, worker]() {
               std::vector<int32_t> touched;
               std::vector<float> downsample_row;
               for (int band = next_band.fetch_add(1, std::memory_order_relaxed); band < bands;
                    band = next_band.fetch_add(1, std::memory_order_relaxed)) {
                  render_band.template operator()<Tapered, Profile>(worker, band, touched, downsample_row);
               }
            });
         }
         pool.wait();
      }
   };
   auto render_profile = [&]<bool Tapered>() {
      if (not preset) {
         render_bands.template operator()<Tapered, FLOW_CUSTOM_PROFILE>();
         return;
      }
      switch (*preset) {
         case FLP::FLAT:     render_bands.template operator()<Tapered, FLP::FLAT>(); break;
         case FLP::PARABOLA: render_bands.template operator()<Tapered, FLP::PARABOLA>(); break;
         case FLP::COSINE:   render_bands.template operator()<Tapered, FLP::COSINE>(); break;
         case FLP::LINEAR:   render_bands.template operator()<Tapered, FLP::LINEAR>(); break;
         case FLP::CYLINDER: render_bands.template operator()<Tapered, FLP::CYLINDER>(); break;
      }
   };
   if (ease) render_profile.operator()<true>();
   else render_profile.operator()<false>();

   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.

Draw fails with `ERR::FieldNotSet` if an `INPUT_VECTOR` or `INPUT_ANGLE` #FieldMode has no field, with
`ERR::InvalidValue` if #Content and #OutputMode disagree or a periodic field or seeding lattice cannot repeat,
and with `ERR::NoSupport` for `ID`, `COVERAGE`, `COLOUR` or `DISTANCE` content in `LIC` or `FOLDS` mode.  `FOLDS`
mode also fails with `ERR::NoSupport` if #FieldMode is not `CURL` or #PeriodX or #PeriodY is set.  A draw exceeding
500,000 cells, 100,000 strands or 2,000,000 segments across all layers fails with `ERR::OutOfRange`.
-END-
*********************************************************************************************************************/

static ERR FLOWFX_Draw(extFlowFX *Self, struct acDraw *Args)
{
   kt::Log log(__FUNCTION__);

   if ((not Self->Filter) or (not Self->Filter->Render)) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;
   const auto step = render.ActiveStep;
   if (not step) return ERR::InvalidState;

   // Validate Content / OutputMode compatibility.

   if (Self->Content IS FLK::DISTANCE) {
      if (Self->OutputMode IS FOM::IMAGE) {
         log.warning("#%d: DISTANCE content requires OutputMode HEIGHT or VECTOR.", Self->UID);
         return ERR::InvalidValue;
      }
   }
   else if ((Self->Content IS FLK::DIRECTION) != (Self->OutputMode IS FOM::VECTOR)) {
      return log.warning(ERR::InvalidValue);
   }

   const bool lic = Self->Mode IS FLM::LIC;
   const bool folds = Self->Mode IS FLM::FOLDS;
   if ((lic or folds) and
       ((Self->Content IS FLK::ID) or (Self->Content IS FLK::COVERAGE) or (Self->Content IS FLK::COLOUR) or
        (Self->Content IS FLK::DISTANCE))) {
      log.warning("#%d: %s mode supports HEIGHT and DIRECTION content only.", Self->UID, lic ? "LIC" : "FOLDS");
      return ERR::NoSupport;
   }

   if (folds) {
      if (Self->FieldMode != FLD::CURL) {
         log.warning("#%d: FOLDS mode requires the CURL field.", Self->UID);
         return ERR::NoSupport;
      }
      if ((Self->PeriodX > 0) or (Self->PeriodY > 0)) {
         log.warning("#%d: FOLDS mode does not support PeriodX or PeriodY.", Self->UID);
         return ERR::NoSupport;
      }
   }

   if (Self->Content IS FLK::COLOUR) {
      if (Self->OutputMode != FOM::IMAGE) {
         log.warning("#%d: COLOUR content requires OutputMode IMAGE.", Self->UID);
         return ERR::InvalidValue;
      }
      if (Self->CombineMode != FLC::OVER) {
         log.warning("#%d: COLOUR content requires CombineMode OVER.", Self->UID);
         return ERR::InvalidValue;
      }
   }

   // An external field must be bound when FieldMode is INPUT_VECTOR or INPUT_ANGLE.

   const bool external = (Self->FieldMode IS FLD::INPUT_VECTOR) or (Self->FieldMode IS FLD::INPUT_ANGLE);
   filter_map_view field_map;
   if (external) {
      const auto input = planned_named_input(Self, Self->FieldInput.Name);
      if ((not input) or (input->Source IS VSF::NONE)) {
         log.warning("#%d: FieldMode %s requires FieldFilter or FieldType.", Self->UID,
            (Self->FieldMode IS FLD::INPUT_ANGLE) ? "INPUT_ANGLE" : "INPUT_VECTOR");
         return ERR::FieldNotSet;
      }
      if (auto error = get_filter_map(Self, Self->FieldInput.Name, field_map); error != ERR::Okay) return error;
      if (not field_map.Source.Data) return ERR::InvalidState;
   }

   const bool numeric = Self->OutputMode != FOM::IMAGE;
   filter_surface_view layout;
   float *floats = nullptr;
   if (numeric) {
      if (auto error = get_numeric_target(Self, layout, floats); error != ERR::Okay) return error;
   }
   else if ((not Self->Target) or (Self->Target->BytesPerPixel != 4)) return ERR::InvalidState;

   const auto clip = render.scratch_clip();
   const int width = clip.right;
   const int height = clip.bottom;
   if ((width <= 0) or (height <= 0)) return ERR::Okay;

   const bool direction = Self->Content IS FLK::DIRECTION;
   const bool colour = Self->Content IS FLK::COLOUR;
   const flow_writer writer(Self, numeric, floats, layout, effect_colour_space(Self) IS VCS::LINEAR_RGB);

   // Express the primitive subregion, filter region and transforms in primitiveUnits.

   primitive_frame frame;
   if (not frame.init(render)) return ERR::Okay;
   const auto region = frame.map(filter_coverage_region(render, step->Subregion));
   const auto domain = frame.map(render.FilterRegion);
   const auto to_scene = frame.transform(render.ToScene);

   auto to_local = to_scene;
   to_local.translate(-double(render.VectorClip.left), -double(render.VectorClip.top));
   agg::trans_affine to_primitive = to_local;
   if ((not finite_region(region)) or (not finite_region(domain)) or
       (not finite_transform(to_local)) or (not invert_filter_transform(to_primitive))) {
      return ERR::InvalidValue;
   }

   auto from_scene = to_scene;
   const bool use_scene_coords = invert_filter_transform(from_scene);
   const flow_region_clip region_clip(use_scene_coords ? from_scene : to_primitive, region, width, height,
      use_scene_coords ? render.VectorClip.left : 0, use_scene_coords ? render.VectorClip.top : 0);

   const double domain_w = domain.width();
   const double domain_h = domain.height();
   const double domain_diag = filter_render_context::normalised_diagonal(domain_w, domain_h);

   const double cell_w = filter_length(Self->CellWidth, domain_w, Self->CellWidth.Value);
   const double cell_h = filter_length(Self->CellHeight, domain_h, Self->CellHeight.Value);
   const double wave_x = filter_length(Self->WavelengthX, domain_w, Self->WavelengthX.Value);
   const double wave_y = filter_length(Self->WavelengthY, domain_h, Self->WavelengthY.Value);
   const double orig_x = domain.left + filter_length(Self->OriginX, domain_w, Self->OriginX.Value);
   const double orig_y = domain.top + filter_length(Self->OriginY, domain_h, Self->OriginY.Value);
   const double step_len = filter_length(Self->StepLength, domain_diag, Self->StepLength.Value);
   const double strand_w = filter_length(Self->StrandWidth, domain_diag, Self->StrandWidth.Value);
   const double separation = (lic or folds) ? 0.0 : filter_length(Self->MinSeparation, strand_w, Self->MinSeparation.Value);
   const double gap = (lic or folds) ? 0.0 : filter_length(Self->MinGap, strand_w, Self->MinGap.Value);
   if ((not std::isfinite(separation)) or (not std::isfinite(gap))) return ERR::OutOfRange;

   if ((not region.valid()) or (cell_w <= 0.0) or (cell_h <= 0.0) or (wave_x <= 0.0) or (wave_y <= 0.0) or
       (step_len <= 0.0) or (strand_w <= 0.0)) {
      clear_flow_rows(writer, region_clip, width, 0, height);
      return ERR::Okay;
   }

   const bool mapped = not planned_filter_params(Self).empty();
   const std::array constants {
      Self->Density, strand_w, Self->Angle, Self->FieldStrength, Self->PeakHeight,
      Self->Taper, Self->WidthJitter, Self->HeightJitter
   };
   std::array<filter_param_sampler, glFlowParams.size()> maps;
   for (const auto &param : glFlowParams) {
      const auto id = param.ParamID;
      if (mapped) {
         const double reference = (id IS FLOW_PARAM_STRAND_WIDTH) ? domain_diag : 1.0;
         if (auto error = prepare_param_sampler(Self, id, constants[id], maps[id], reference);
             error != ERR::Okay) return error;
      }
      else maps[id].Constant = constants[id];
   }

   // A periodic built-in field must repeat over the seeding period.  External fields are used as given.

   int64_t noise_period_x = 0, noise_period_y = 0;
   if (not external) {
      if ((not flow_noise_period(Self->PeriodX, cell_w, wave_x, Self->Octaves, Self->Lacunarity, noise_period_x)) or
          (not flow_noise_period(Self->PeriodY, cell_h, wave_y, Self->Octaves, Self->Lacunarity, noise_period_y))) {
         log.warning("#%d: The field noise cannot repeat over the period.  PeriodX * CellWidth and "
            "PeriodY * CellHeight must be whole multiples of WavelengthX and WavelengthY, and Lacunarity must be an "
            "integer if Octaves > 1.", Self->UID);
         return ERR::InvalidValue;
      }
   }

   // Build the direction field.

   const flow_field_params field_params = {
      .FieldMode = Self->FieldMode,
      .Seed = Self->Seed,
      .OriginX = orig_x,
      .OriginY = orig_y,
      .WavelengthX = wave_x,
      .WavelengthY = wave_y,
      .Octaves = Self->Octaves,
      .Persistence = Self->Persistence,
      .Lacunarity = Self->Lacunarity,
      .NoisePeriodX = noise_period_x,
      .NoisePeriodY = noise_period_y
   };
   const flow_field_sampler sampler(field_params);

   flow_direction_field field;
   flow_angle_table angle_table;
   auto release_angles = kt::Defer([&]() { release_filter_surface(Self->Filter, angle_table.Storage); });
   if (external) {
      field.Map = &field_map;
      field.Angle = Self->FieldMode IS FLD::INPUT_ANGLE;
      field.Encoded = is_colour_format(field_map.Source.Format);
      field.ToScene = to_scene;
   }
   else field.Builtin = &sampler;
   const auto &angle_map = maps[FLOW_PARAM_ANGLE];
   const flow_base_direction base_direction(angle_map.Constant * FLOW_DEG_TO_RAD);

   const auto &strength_param = maps[FLOW_PARAM_FIELD_STRENGTH];
   const bool reads_angles = field.Angle and ((strength_param.Constant > 0.0) or
      (strength_param.Bound and ((strength_param.Min > 0.0) or (strength_param.Max > 0.0))));

   flow_draw_context ctx = {
      .Self = Self, .Log = log, .Render = render, .Step = *step, .Writer = writer, .RegionClip = region_clip,
      .Maps = maps, .FieldParams = field_params, .Sampler = sampler, .Field = field, .AngleTable = angle_table,
      .FieldMap = field_map, .BaseDirection = base_direction, .Domain = domain, .ToScene = to_scene,
      .ToLocal = to_local, .ToPrimitive = to_primitive, .Width = width, .Height = height, .DomainDiag = domain_diag,
      .OriginX = orig_x, .OriginY = orig_y, .CellWidth = cell_w, .CellHeight = cell_h, .StepLength = step_len,
      .StrandWidth = strand_w, .Separation = separation, .Gap = gap, .Direction = direction, .Colour = colour,
      .Mapped = mapped, .ReadsAngles = reads_angles
   };

   if (folds) return draw_flow_folds(ctx);
   else if (lic) return draw_flow_lic(ctx);
   else return draw_flow_streamlines(ctx);
}

//********************************************************************************************************************
// Field update helpers.

template <class T> static ERR update_flow(extFlowFX *Self, T &Field, T Value)
{
   if (Field != Value) {
      Field = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

static ERR update_flow_range(extFlowFX *Self, double &Field, double Value, double Min, double Max)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if ((Value < Min) or (Value > Max)) return ERR::OutOfRange;
   return update_flow(Self, Field, Value);
}

static ERR update_flow_unit(extFlowFX *Self, Unit &Field, const Unit &Value, bool Positive)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Positive and (Value.Value <= 0.0)) return ERR::OutOfRange;
   if ((Field.Value != Value.Value) or (Field.Type != Value.Type)) {
      Field = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Angle: Base flow direction, in degrees clockwise from +X.

The direction that strands follow where the field has no influence.  #FieldStrength blends the field direction with
this base direction, so `FieldStrength = 0` gives straight parallel strands at this angle.  The value must be finite
and defaults to 0, which points along +X.  This control accepts a parameter map, which bends the flow across the area.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Angle(extFlowFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_flow(Self, Self->Angle, Value);
}

/*********************************************************************************************************************

-FIELD-
Bidirectional: Traces each streamline both ways from its seed.

When `TRUE` (the default), half of each strand's steps are traced backward from its seed and half forward, so strands
are centred on the seeding lattice.  When `FALSE`, every step is traced forward and the strands start at their seeds.
Ignored in `LIC` mode, which always traces #Steps in each direction.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Bidirectional(extFlowFX *Self, int Value)
{
   return update_flow(Self, Self->Bidirectional, Value ? TRUE : FALSE);
}

/*********************************************************************************************************************

-FIELD-
CellHeight: Vertical spacing of the streamline seeding lattice.
Range: (0,)

Percentages refer to the height of the filter region.  The value must be finite and greater than zero, and defaults to
`4%`.  Each cell receives #Density candidate strands on average.  #PeriodY counts whole cells of this height.  Ignored
in `LIC` mode, except to size the period.

*********************************************************************************************************************/

static ERR FLOWFX_SET_CellHeight(extFlowFX *Self, Unit &Value)
{
   return update_flow_unit(Self, Self->CellHeight, Value, true);
}

/*********************************************************************************************************************

-FIELD-
CellWidth: Horizontal spacing of the streamline seeding lattice.
Range: (0,)

Percentages refer to the width of the filter region.  The value must be finite and greater than zero, and defaults to
`4%`.  Each cell receives #Density candidate strands on average.  #PeriodX counts whole cells of this width.  Ignored in
`LIC` mode, except to size the period.

*********************************************************************************************************************/

static ERR FLOWFX_SET_CellWidth(extFlowFX *Self, Unit &Value)
{
   return update_flow_unit(Self, Self->CellWidth, Value, true);
}

/*********************************************************************************************************************

-FIELD-
ColourMap: Colours `COLOUR` content through a pre-defined colour ramp.

Each strand is drawn in the colour that its strand ID, in `[0, 1)`, selects from the named colourmap.  The following
colourmaps from the matplotlib and seaborn projects are supported: `cmap:crest`, `cmap:flare`, `cmap:icefire`,
`cmap:inferno`, `cmap:magma`, `cmap:mako`, `cmap:plasma`, `cmap:rocket`, `cmap:viridis`.

Setting a colourmap replaces custom #Stops.  Set an empty string to clear the ramp and draw strands in greyscale.
Other content ignores the ramp.  Unknown names fail with `ERR::NotFound`.

*********************************************************************************************************************/

static ERR FLOWFX_SET_ColourMap(extFlowFX *Self, const std::string_view &Value)
{
   if (auto error = set_colour_ramp_map(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
CombineMode: Selects how overlapping strands combine in `STREAMLINES` mode.
Lookup: FLC

`MAX` (the default) keeps the highest strand at each pixel and is independent of drawing order.  `OVER` stacks strands
in the order selected by #Stacking, so that upper strands occlude lower ones with anti-aliased edges, which suits
layered hair.  `ADD` sums the strands, which suits soft felt and fur where crossings build up height.

For `ID`, `DIRECTION` and `DISTANCE` content, `MAX` and `ADD` report the strand that contributes the most height at
each pixel, and `OVER` reports the top-most strand.  `COVERAGE` content ignores this setting.  `COLOUR` content
requires `OVER`, as colours can only be layered.

*********************************************************************************************************************/

static ERR FLOWFX_SET_CombineMode(extFlowFX *Self, FLC Value)
{
   if ((int(Value) < int(FLC::MAX)) or (int(Value) > int(FLC::ADD))) return ERR::OutOfRange;
   return update_flow(Self, Self->CombineMode, Value);
}

/*********************************************************************************************************************

-FIELD-
Content: Selects what the effect renders.
Lookup: FLK

`HEIGHT` (the default) renders the strand height map.  `ID` renders a deterministic per-strand value in `[0, 1)`, and
0 on the background, which can be fed to @GradientMapFX to colour individual strands.  `COVERAGE` renders the
accumulated strand mask in `[0, 1]`, independent of #PeakHeight.  `DIRECTION` renders the unit tangent of the strands,
or of the field in `LIC` mode, and requires #OutputMode to be `VECTOR`.

`COLOUR` renders each strand in the colour that its ID selects from the #ColourMap or #Stops ramp, or in greyscale if
neither is set.  Strands are layered in their `OVER` stacking order, and their anti-aliased edges blend with the
strands beneath them, so edges stay smooth where `ID` content must choose a single strand at each pixel.  The
background is transparent, so the result can serve directly as the albedo for @LightingFX or be composited over a
backdrop.  `COLOUR` requires #OutputMode `IMAGE` and #CombineMode `OVER`.  Drawing fails with `ERR::InvalidValue`
otherwise.

`DISTANCE` renders the distance along each strand from its start, in primitive units, and 0 on the background.  It
suits colour bands, dashes and gradients that follow the strands.  Set #OutputMode to `VECTOR` to render the distances
from both the start and the end, `(from start, to end)`, which add up to the length of the strand at every pixel that
it covers.  The start is the backward tip if #Bidirectional is `TRUE`, or else the seed.  Rounded ends have the value
of the tip, while the square caps described in #LineCap count towards the length.  Edges are not anti-aliased, so
combine the result with `COVERAGE` or `HEIGHT` content where smooth edges are needed.  Drawing fails with
`ERR::InvalidValue` if #OutputMode is `IMAGE`.

`LIC` and `FOLDS` modes support `HEIGHT` and `DIRECTION` only.  Drawing fails with `ERR::NoSupport` for other
content in those modes, and with `ERR::InvalidValue` if `DIRECTION` is used without `VECTOR` or if `VECTOR` is used
with content other than `DIRECTION` or `DISTANCE`.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Content(extFlowFX *Self, FLK Value)
{
   if ((int(Value) < int(FLK::HEIGHT)) or (int(Value) > int(FLK::DISTANCE))) return ERR::OutOfRange;
   if (Self->Content != Value) {
      Self->Content = Value;
      update_flow_format(Self);
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Density: Average number of candidate strands in each seeding cell.
Range: [0,16]

Fractional values accept a share of the candidates, so `0.5` seeds a strand in about half of the cells.  The value
must lie in [0, 16] and defaults to 1.  A density of 0 produces empty output.  Raising the density adds strands without
moving existing ones.  This control accepts a parameter map, which is sampled at each candidate's seed.  Ignored in
`LIC` mode.  In `FOLDS` mode it is the fraction of each fold's length that is raised, where 1 or more raises every
fold along its full length, and its parameter map is sampled at each pixel.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Density(extFlowFX *Self, double Value)
{
   return update_flow_range(Self, Self->Density, Value, 0.0, FLOW_MAX_DENSITY);
}

/*********************************************************************************************************************

-FIELD-
Easing: Shapes the change in strand width from the seed to the #Taper at the tips.
Lookup: GEZ

The width of each strand changes from its full #StrandWidth at the seed to #Taper times that width at the tips.  The
easing curve remaps the distance from the seed before the width is interpolated, so it controls where the narrowing
happens.  `LINEAR` (the default) narrows evenly.  The `IN` curves hold the width and narrow late, so `CUBIC_IN` with a
#Taper of 0 gives grass blades with a sharp tip, and `CIRCLE_IN` gives a rounded, elliptical tip.  The `OUT` curves
narrow early and leave a long fine tail, which suits hair and whiskers.  The `IN_OUT` curves hold the width near the
seed and near the tips and narrow in between.  A #Bidirectional strand applies the curve to each half, so `CUBIC_IN`
gives a cigar and `OUT` a narrow body with fine tails.  Height follows the width.  Has no effect when #Taper is 1, and
ignored in `LIC` mode.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Easing(extFlowFX *Self, GEZ Value)
{
   if ((int(Value) < int(GEZ::LINEAR)) or (int(Value) > int(GEZ::CIRCLE_IN_OUT))) return ERR::OutOfRange;
   return update_flow(Self, Self->Easing, Value);
}

/*********************************************************************************************************************

-FIELD-
FieldChannel: Selects the channel read as an angle from an image field.
Lookup: MCH

Used when #FieldMode is `INPUT_ANGLE` and the field is an `RGBA8` image.  Accepts `RED`, `GREEN`, `BLUE`, `ALPHA` and
`LUMINANCE` (the default).  The channel value in `[0, 1)` maps to `[0, 360)` degrees.  Ignored for `SCALAR_F32` fields
and in other field modes.

*********************************************************************************************************************/

static ERR FLOWFX_SET_FieldChannel(extFlowFX *Self, MCH Value)
{
   if ((int(Value) < int(MCH::RED)) or (int(Value) > int(MCH::LUMINANCE))) return ERR::OutOfRange;
   if (Self->FieldChannel != Value) {
      Self->FieldChannel = Value;
      set_flow_field_contract(Self->FieldInput.Contract, Self->FieldMode IS FLD::INPUT_ANGLE, Self->FieldChannel);
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FieldFilter: Optional earlier effect that supplies the direction field.

Bind an earlier effect in the same filter to steer the flow when #FieldMode is `INPUT_VECTOR` or `INPUT_ANGLE`.  The
producer is sampled bilinearly with clamped edges, and its whole result is computed even when only part of the FlowFX
is drawn.  Setting a non-null producer sets #FieldType to `REFERENCE`, and setting `NULL` sets it to `NONE`.

The field does not contribute to the default primitive subregion.  A `DIRECTION` output from another FlowFX can be
used directly, so that one flow steers another.

*********************************************************************************************************************/

static ERR FLOWFX_GET_FieldFilter(extFlowFX *Self, objFilterEffect **Value)
{
   *Value = Self->FieldInput.Reference;
   return ERR::Okay;
}

static ERR FLOWFX_SET_FieldFilter(extFlowFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, "Field", Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
FieldMode: Selects the source of the direction field.
Lookup: FLD

`CURL` (the default) uses the curl of a built-in Perlin potential.  The result is divergence-free, so strands stay
evenly spaced and roughly parallel without clumping, which suits combed hair and fibres.  `PERLIN_ANGLE` maps built-in
Perlin noise directly to angles.  This is the classic generative flow field, but strands can converge where the angle
folds back on itself.  Both built-in fields are shaped by #WavelengthX, #WavelengthY, #Octaves, #Persistence,
#Lacunarity and #Seed.

`INPUT_VECTOR` and `INPUT_ANGLE` read the field from #FieldFilter or #FieldType.  Drawing fails with
`ERR::FieldNotSet` if neither is set.  See the class description for how the inputs are decoded.

*********************************************************************************************************************/

static ERR FLOWFX_SET_FieldMode(extFlowFX *Self, FLD Value)
{
   if ((int(Value) < int(FLD::CURL)) or (int(Value) > int(FLD::INPUT_ANGLE))) return ERR::OutOfRange;
   if (Self->FieldMode != Value) {
      Self->FieldMode = Value;
      set_flow_field_contract(Self->FieldInput.Contract, Self->FieldMode IS FLD::INPUT_ANGLE, Self->FieldChannel);
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FieldStrength: Blends the field direction with the base #Angle.
Range: [0,1]

A value of 1 (the default) follows the field, and 0 ignores it and gives straight parallel flow along #Angle.  The
value must lie in [0, 1].  This control accepts a parameter map.

Intermediate values add the field to the base direction in proportion to the field's local strength, so strands bend
less where the field is weak and turn smoothly where it reverses.  The built-in field pulls as strongly as the base
direction at its typical strength, and an external vector pulls in proportion to its length, so a unit vector pulls as
strongly as the base direction.  Angles read in `INPUT_ANGLE` mode are unit vectors.

*********************************************************************************************************************/

static ERR FLOWFX_SET_FieldStrength(extFlowFX *Self, double Value)
{
   return update_flow_range(Self, Self->FieldStrength, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
FieldType: Selects a standard source or earlier effect as the direction field.
Lookup: VSF

Defaults to `NONE`.  Setting a standard source (`GRAPHIC`, `ALPHA`, `BKGD` or `BKGD_ALPHA`) reads the field from that
source and clears #FieldFilter.  Setting `REFERENCE` requires #FieldFilter to be bound before drawing.  Other values
fail with `ERR::NoSupport`.  Only used when #FieldMode is `INPUT_VECTOR` or `INPUT_ANGLE`.

*********************************************************************************************************************/

static ERR FLOWFX_GET_FieldType(extFlowFX *Self, VSF &Value)
{
   Value = Self->FieldInput.Source;
   return ERR::Okay;
}

static ERR FLOWFX_SET_FieldType(extFlowFX *Self, VSF Value)
{
   switch (Value) {
      case VSF::NONE:
      case VSF::GRAPHIC:
      case VSF::ALPHA:
      case VSF::BKGD:
      case VSF::BKGD_ALPHA:
         return set_named_filter_input(Self, "Field", Value, nullptr);
      case VSF::REFERENCE:
         return set_named_filter_input(Self, "Field", Value, Self->FieldInput.Reference);
      default:
         return ERR::NoSupport;
   }
}

/*********************************************************************************************************************

-FIELD-
Flags: Optional rendering flags for FlowFX.
Lookup: FLF

Defaults to `NIL`.  Setting `SSAA` enables adaptive band-local supersampling (`2x` to `4x`) with a separable
Mitchell-Netravali reconstruction filter for thin streamlines (`StrandWidth` below two device pixels), suppressing
moiré interference when strands pack closely together.  `SSAA` applies to `HEIGHT`, `COVERAGE` and `COLOUR` content
in `STREAMLINES` mode and is ignored for `ID`, `DIRECTION`, `DISTANCE`, `LIC` and `FOLDS`.

Setting `BOUNDED` stops strands at the edges of the primitive subregion, which is the full filter region by default.
Strands otherwise continue past the edges and are clipped.  A bounded strand stops at the last whole step that keeps all
of it inside, including its width before #Taper is applied and its #LineCap, and seeds without enough room are dropped.
The ends keep their shape, and `DISTANCE` content measures to the place where the strand stopped.  A shorter #StepLength
brings the ends closer to the edge.  Ignored in `LIC` and `FOLDS` modes.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Flags(extFlowFX *Self, FLF Value)
{
   if ((Value & ~(FLF::SSAA|FLF::BOUNDED)) != FLF::NIL) return ERR::InvalidValue;
   return update_flow(Self, Self->Flags, Value);
}

/*********************************************************************************************************************

-FIELD-
FoldLength: Distance over which folds rise and subside in `FOLDS` mode.
Range: (0,)

Percentages refer to the normalised diagonal of the filter region.  The value must be finite and greater than zero, and
defaults to `40%`.  Each fold is raised over a #Density fraction of its length and subsides elsewhere, through a smooth
noise of this wavelength that differs for every fold.  Short lengths give scattered, crumpled wrinkles, and long
lengths give folds that run across the region.  Only `FOLDS` mode uses this field.

*********************************************************************************************************************/

static ERR FLOWFX_SET_FoldLength(extFlowFX *Self, Unit &Value)
{
   return update_flow_unit(Self, Self->FoldLength, Value, true);
}

/*********************************************************************************************************************

-FIELD-
HeightJitter: Maximum fractional random variation in strand height.
Range: [0,1]

Each strand's peak height is #PeakHeight scaled by a random factor within `1 ± HeightJitter`.  The value must lie in
[0, 1] and defaults to 0.15.  Ignored in `LIC` mode.  In `FOLDS` mode each fold's depth is reduced by a random
fraction of up to `HeightJitter`.

*********************************************************************************************************************/

static ERR FLOWFX_SET_HeightJitter(extFlowFX *Self, double Value)
{
   return update_flow_range(Self, Self->HeightJitter, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Jitter: Random displacement of each strand seed within its cell.
Range: [0,1]

A value of 0 seeds strands at the centre of each cell, giving a regular grid, and 1 (the default) places them
anywhere in the cell.  The value must lie in [0, 1].  Ignored in `LIC` mode.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Jitter(extFlowFX *Self, double Value)
{
   return update_flow_range(Self, Self->Jitter, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Lacunarity: Frequency multiplier between octaves of the built-in field.
Range: [1,8]

The value must lie in [1, 8] and defaults to 2.  It must be a whole number if #Octaves is greater than 1 and the
output is periodic.  Ignored when #FieldMode reads an external field.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Lacunarity(extFlowFX *Self, double Value)
{
   return update_flow_range(Self, Self->Lacunarity, Value, 1.0, 8.0);
}

/*********************************************************************************************************************

-FIELD-
Layers: Number of independently seeded streamline layers.
Range: [1,8]

The value must lie in [1, 8] and defaults to 1.  Each successive layer uses #LayerScale to produce a finer set of
strands along the same direction field.  New layers preserve the strands in existing layers.  With `OVER` compositing,
finer layers lie above coarser layers and #Stacking orders the strands within each layer.  `LIC` ignores this field.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Layers(extFlowFX *Self, int Value)
{
   if ((Value < 1) or (Value > FLOW_MAX_LAYERS)) return ERR::OutOfRange;
   return update_flow(Self, Self->Layers, Value);
}

/*********************************************************************************************************************

-FIELD-
LayerScale: Multiplies strand and cell dimensions between consecutive layers.
Range: [0.1,1]

In layer `L`, counting from zero, `LayerScale^L` multiplies #CellWidth, #CellHeight, #StepLength, #StrandWidth and
#PeakHeight.  Mapped widths and heights are scaled after sampling the map.  #Density remains the number of candidate
strands per cell, so halving cell dimensions gives roughly four times as many strands.

The value must lie in [0.1, 1] and defaults to 0.5.  It applies when #Layers is greater than 1 in `STREAMLINES` mode.
Each layer must fit a whole number of cells into any period set by #PeriodX or #PeriodY.

*********************************************************************************************************************/

static ERR FLOWFX_SET_LayerScale(extFlowFX *Self, double Value)
{
   return update_flow_range(Self, Self->LayerScale, Value, FLOW_MIN_LAYER_SCALE, 1.0);
}

/*********************************************************************************************************************

-FIELD-
LineCap: Shapes the ends of each strand.
Lookup: VLC

`ROUND` (the default) finishes each strand with a half circle beyond its tips.  `BUTT` cuts the strand square at its
tips, which suits ribbons, planks and bristles.  `SQUARE` also cuts it square, after extending each tip by half of the
strand's width at that point.  Bends between the steps of a strand are always rounded.

A strand with a #Taper of 0 comes to a point, so its cap has no effect.  Setting any other value fails with
`ERR::OutOfRange`.  Ignored in `LIC` and `FOLDS` modes.

*********************************************************************************************************************/

static ERR FLOWFX_SET_LineCap(extFlowFX *Self, VLC Value)
{
   if ((Value != VLC::BUTT) and (Value != VLC::SQUARE) and (Value != VLC::ROUND)) return ERR::OutOfRange;
   return update_flow(Self, Self->LineCap, Value);
}

/*********************************************************************************************************************

-FIELD-
MinGap: Minimum clear space between the edges of strands.
Range: [0,)

The value is a finite, non-negative length in primitive units.  A value of `100%` equals the resolved #StrandWidth
before #LayerScale, parameter maps and #WidthJitter are applied.  The default is zero, which allows strands to
overlap.  `LIC` and `FOLDS` ignore this field.

With a positive value, each new strand stops in either direction before the space between its edge and that of an
earlier strand would be less than this distance.  The test uses the width of each strand at its seed, after parameter
maps and #WidthJitter are applied, and allows for the #LineCap.  It ignores #Taper, so tapered tips are further apart.
Where #MinSeparation measures from centre lines within a layer, this field packs strands of mixed widths evenly and
applies across all #Layers.  Coarser layers are placed first, so finer strands fill the spaces that they leave.  Any
small value is enough to prevent overlaps.

Acceptance follows #Stacking order within each layer and requires processing the full filter region.  #PeriodX and
#PeriodY still repeat the seed lattice and built-in field, while strand acceptance depends on the full region.  If
#MinSeparation is also set, strands must satisfy both.

*********************************************************************************************************************/

static ERR FLOWFX_SET_MinGap(extFlowFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Value.Value < 0.0) return ERR::OutOfRange;
   return update_flow_unit(Self, Self->MinGap, Value, false);
}

/*********************************************************************************************************************

-FIELD-
MinSeparation: Minimum distance between streamline centre lines.
Range: [0,)

The value is a finite, non-negative length in primitive units.  A value of `100%` equals the resolved #StrandWidth
of each layer before parameter maps and #WidthJitter are applied.  Fixed lengths apply equally in every layer.
The default is zero, which disables separation.  `LIC` ignores this field.

With a positive value, each new strand stops in either direction before coming closer than this distance to an
earlier strand in the same layer.  Acceptance follows #Stacking order and requires processing the full filter
region.  Choose a distance at least as large as the rendered strand width to keep similarly sized strands apart.
#PeriodX and #PeriodY still repeat the seed lattice and built-in field, while strand acceptance depends on the
full region.  Use #MinGap to space strands of mixed widths by their edges, or to separate layers.

*********************************************************************************************************************/

static ERR FLOWFX_SET_MinSeparation(extFlowFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Value.Value < 0.0) return ERR::OutOfRange;
   return update_flow_unit(Self, Self->MinSeparation, Value, false);
}

/*********************************************************************************************************************

-FIELD-
Mode: Selects streamline, line integral convolution or fold rendering.
Lookup: FLM

`STREAMLINES` (the default) traces discrete strands from a seeding lattice and draws a height profile across each
one, which suits hair, fur and coarse fibres.  `LIC` smears a fine seeded grain along the field at every pixel, which
suits brushed metal, silk and dense undercoat where strands would be smaller than a pixel.  Prefer `LIC` when strand
spacing approaches the pixel scale, as streamline cost grows with the number of strands and steps.

`FOLDS` raises cloth-like folds whose crests follow the streamlines of the `CURL` field, as a height map for
@DisplacementFX or @LightingFX.  It contours the stream function of the field at every pixel, so it traces nothing and
is the cheapest mode.  The surface rests at the mean height of the cross-section, which is where flat cloth sits.
Folds rise and dip around it within `[0, PeakHeight]`.  The controls are:

<list type="bullet">
<li>#StrandWidth: the spacing between fold crests where the field moves at the speed of the base flow.  Folds crowd
together and become shallower where the flow is faster, and spread out and deepen where it is slower, as buckled cloth
keeps a near-constant slope.</li>
<li>#Density: the fraction of each fold's length that is raised, in [0, 1].  Elsewhere the fold subsides into flat
cloth.  Values of 1 or more raise every fold along its full length.</li>
<li>#FoldLength: the distance over which folds rise and subside.</li>
<li>#HeightJitter: the random variation in depth between neighbouring folds.</li>
<li>#Profile: the cross-section.  `COSINE` gives soft drapes, `CYLINDER` rounded folds with sharp creases between
them, and `LINEAR` sharp pleats.</li>
</list>

Each fold varies independently of its neighbours without seams, and folds finer than about two pixels fade to the flat
level rather than aliasing.  With unequal #WavelengthX and #WavelengthY, or with an #Angle or #FieldStrength parameter
map, the crests closely approximate the streamlines rather than following them exactly.  #FieldStrength values of about
0.3 to 0.6 give drapes, while stronger fields form closed rings around eddies.  `FOLDS` mode requires `FieldMode =
CURL`, supports `HEIGHT` and `DIRECTION` content only, and does not support #PeriodX or #PeriodY.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Mode(extFlowFX *Self, FLM Value)
{
   if ((Value != FLM::STREAMLINES) and (Value != FLM::LIC) and (Value != FLM::FOLDS)) return ERR::OutOfRange;
   return update_flow(Self, Self->Mode, Value);
}

/*********************************************************************************************************************

-FIELD-
Octaves: Number of noise octaves in the built-in field.
Range: [1,8]

The value must lie in [1, 8] and defaults to 2.  Each octave adds detail at #Lacunarity times the frequency and
#Persistence times the amplitude of the previous one.  Ignored when #FieldMode reads an external field.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Octaves(extFlowFX *Self, int Value)
{
   if ((Value < 1) or (Value > FLOW_MAX_OCTAVES)) return ERR::OutOfRange;
   return update_flow(Self, Self->Octaves, Value);
}

/*********************************************************************************************************************

-FIELD-
OriginX: Horizontal origin of the seeding lattice and built-in field.

Measured from the left edge of the filter region.  Percentages refer to the width of the filter region.  The value must
be finite and defaults to `0%`.  Changing the origin translates the whole pattern.

*********************************************************************************************************************/

static ERR FLOWFX_SET_OriginX(extFlowFX *Self, Unit &Value)
{
   return update_flow_unit(Self, Self->OriginX, Value, false);
}

/*********************************************************************************************************************

-FIELD-
OriginY: Vertical origin of the seeding lattice and built-in field.

Measured from the top edge of the filter region.  Percentages refer to the height of the filter region.  The value must
be finite and defaults to `0%`.  Changing the origin translates the whole pattern.

*********************************************************************************************************************/

static ERR FLOWFX_SET_OriginY(extFlowFX *Self, Unit &Value)
{
   return update_flow_unit(Self, Self->OriginY, Value, false);
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects the format of the output surface.
Lookup: FOM

`HEIGHT` (the default) produces a `SCALAR_F32` surface that can feed @LightingFX, @GradientMapFX and other numerical
inputs without 8-bit quantisation.  `IMAGE` produces an opaque greyscale `RGBA8` image with values clamped to `[0,
1]`.  `VECTOR` produces a `VECTOR_F32` surface for `DIRECTION` or `DISTANCE` #Content.

*********************************************************************************************************************/

static ERR FLOWFX_SET_OutputMode(extFlowFX *Self, FOM Value)
{
   if ((Value != FOM::HEIGHT) and (Value != FOM::IMAGE) and (Value != FOM::VECTOR)) return ERR::OutOfRange;
   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      update_flow_format(Self);
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
PeakHeight: Nominal peak height of the strands.
Range: [0,)

Height is measured at the centre of a strand's cross-section at its seed, before #HeightJitter is applied.  #Taper
scales it along the strand.  In `LIC` and `FOLDS` modes the output is scaled to `[0, PeakHeight]`.  The value must
be finite and zero or greater, and defaults to 1.  A height of 0 produces an empty height field.  This control accepts
a parameter map.

*********************************************************************************************************************/

static ERR FLOWFX_SET_PeakHeight(extFlowFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Value < 0.0) return ERR::OutOfRange;
   return update_flow(Self, Self->PeakHeight, Value);
}

/*********************************************************************************************************************

-FIELD-
PeriodX: Horizontal repeat period, in seeding cells.
Range: [0,1048576]

A value greater than 0 repeats the seed lattice and built-in field every `PeriodX * CellWidth`.  This supports
seamless tiling with @TileFX when #MinSeparation is disabled.  The value must lie in [0, 1048576] and defaults to 0,
which disables wrapping.  For a built-in field, `PeriodX * CellWidth` must be a whole multiple of #WavelengthX, and
#Lacunarity must be a whole number if #Octaves is greater than 1.  In `STREAMLINES` mode, `PeriodX / LayerScale^L`
must be a whole number in [1, 1048576] for every seeding layer `L`.  Otherwise drawing fails with `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR FLOWFX_SET_PeriodX(extFlowFX *Self, int Value)
{
   if ((Value < 0) or (Value > FLOW_MAX_PERIOD)) return ERR::OutOfRange;
   return update_flow(Self, Self->PeriodX, Value);
}

/*********************************************************************************************************************

-FIELD-
PeriodY: Vertical repeat period, in seeding cells.
Range: [0,1048576]

A value greater than 0 repeats the seed lattice and built-in field every `PeriodY * CellHeight`.  The value must lie
in [0, 1048576] and defaults to 0, which disables wrapping.  The same conditions as #PeriodX apply to #WavelengthY.

*********************************************************************************************************************/

static ERR FLOWFX_SET_PeriodY(extFlowFX *Self, int Value)
{
   if ((Value < 0) or (Value > FLOW_MAX_PERIOD)) return ERR::OutOfRange;
   return update_flow(Self, Self->PeriodY, Value);
}

/*********************************************************************************************************************

-FIELD-
Persistence: Amplitude multiplier between octaves of the built-in field.
Range: [0,1]

The value must lie in [0, 1] and defaults to 0.5.  Lower values give smoother flow.  Ignored when #FieldMode reads an
external field.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Persistence(extFlowFX *Self, double Value)
{
   return update_flow_range(Self, Self->Persistence, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Profile: Shapes the cross-section of each strand or fold.

Maps distance from the edge (0) to the crest (1) to a height fraction in `STREAMLINES` and `FOLDS` modes.  In
`STREAMLINES` the height can also determine which overlapping strand supplies the ID or direction.
`Cylinder` gives a semicircular ridge, `Parabola` and `Cosine` give smooth arches, `Linear` gives a triangular ridge,
and `Flat` gives a constant height.

Assign a preset, expression or `#name` reference to a filter-owned @FilterCurve.  Reading returns the canonical
expression.  An empty string selects the default cylinder.

-FIELD-
ProfileCurve: Provides direct access to the @FilterCurve used by #Profile.

Assign a shared curve.  Assign NULL to restore the default cylinder.

-FIELD-
Seed: Selects the built-in field, strand placement and per-strand variation.

Any 64-bit value is accepted.  Defaults to 0.  The same seed always produces the same output, and clipped, partial and
full redraws produce identical pixels.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Seed(extFlowFX *Self, int64_t Value)
{
   return update_flow(Self, Self->Seed, Value);
}

/*********************************************************************************************************************

-FIELD-
Stacking: Selects the order in which strands are stacked.
Lookup: FLS

`RANDOM` (the default) stacks strands in a random order fixed by #Seed.  `FLOW` stacks them by the position of their
seeds along the base #Angle: a strand seeded further along the flow lies beneath one seeded further back.  For grass
growing up the image (an #Angle of -90), blades rooted lower down are drawn in front, so that each blade hides the
roots of those behind it as it would in a lawn seen from the side.  A parameter map on #Angle does not affect the
order.

The order decides which strand is on top where strands overlap with #CombineMode `OVER` and for `COLOUR` content, and
which strand wins a tie for `ID`, `DIRECTION` and `DISTANCE` content.  Both orders are independent of the drawn area,
and both repeat with #PeriodX and #PeriodY.  Ignored in `LIC` mode.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Stacking(extFlowFX *Self, FLS Value)
{
   if ((int(Value) < int(FLS::RANDOM)) or (int(Value) > int(FLS::FLOW))) return ERR::OutOfRange;
   return update_flow(Self, Self->Stacking, Value);
}

/*********************************************************************************************************************

-FIELD-
StepLength: Distance moved along the field at each integration step.
Range: (0,)

Percentages refer to the normalised diagonal of the filter region.  The value must be finite and greater than zero,
and defaults to `1%`.  A strand's length is approximately `Steps * StepLength`.  Shorter steps follow tight curves more
accurately at a higher cost.

*********************************************************************************************************************/

static ERR FLOWFX_SET_StepLength(extFlowFX *Self, Unit &Value)
{
   return update_flow_unit(Self, Self->StepLength, Value, true);
}

/*********************************************************************************************************************

-FIELD-
Steps: Number of integration steps for each strand.
Range: [1,256]

The value must lie in [1, 256] and defaults to 24.  In `STREAMLINES` mode this is the nominal number of steps in each
strand, varied by #StepsJitter.  In `LIC` mode it is the number of steps traced in each direction from every pixel, so
the kernel covers `2 * Steps * StepLength`.  The grain is sampled at most half a grain cell apart along the trace, with
extra samples interpolated between steps, so a #StepLength longer than the grain costs no extra field evaluations and
does not alias.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Steps(extFlowFX *Self, int Value)
{
   if ((Value < 1) or (Value > FLOW_MAX_STEPS)) return ERR::OutOfRange;
   return update_flow(Self, Self->Steps, Value);
}

/*********************************************************************************************************************

-FIELD-
StepsJitter: Maximum fractional random variation in strand length.
Range: [0,1]

Each strand's step count is #Steps scaled by a random factor within `1 ± StepsJitter`.  The value must lie in [0, 1]
and defaults to 0.25.  Ignored in `LIC` mode.

*********************************************************************************************************************/

static ERR FLOWFX_SET_StepsJitter(extFlowFX *Self, double Value)
{
   return update_flow_range(Self, Self->StepsJitter, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Stops: Colours `COLOUR` content through a custom colour ramp.

Each strand is drawn in the colour that its strand ID, in `[0, 1)`, selects from the gradient defined by the stops.
Because neighbouring strands have unrelated IDs, stops placed in an irregular order of tone give the most natural
variation.  At least two stops are required, or the setter fails with `ERR::InvalidValue`.

Setting stops replaces any named #ColourMap.  Set an empty array to clear the ramp and draw strands in greyscale.
Other content ignores the ramp.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Stops(extFlowFX *Self, std::span<const GradientStop> &Value)
{
   if (auto error = set_colour_ramp_stops(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
StrandWidth: Nominal strand diameter, the grain scale in `LIC` mode, or the fold spacing in `FOLDS` mode.
Range: (0,)

Percentages refer to the normalised diagonal of the filter region.  The value must be finite and greater than zero, and
defaults to `0.8%`.  In `STREAMLINES` mode this is the width of each strand at its seed, its widest point, before
#WidthJitter is applied.  #Taper sets the width at the tips.  In `LIC` mode it is the size of the grain cells smeared
along the field.  In `FOLDS` mode it is the distance between fold crests where the field moves at the speed of the
base flow.  This control accepts a parameter map, whose percentages also refer to the normalised diagonal.

*********************************************************************************************************************/

static ERR FLOWFX_SET_StrandWidth(extFlowFX *Self, Unit &Value)
{
   return update_flow_unit(Self, Self->StrandWidth, Value, true);
}

/*********************************************************************************************************************

-FIELD-
Taper: Width at the tips of each strand, as a fraction of its width at the seed.
Range: [0,1]

Each strand is at its full #StrandWidth at its seed and narrows towards its tips to `Taper` times that width, following
the #Easing curve, which is linear by default.  Height falls in proportion to width.  A value of 0 brings strands to a
fine point, which suits grass blades and hair tips, and 1 (the default) keeps them at full width and height to their
ends, which #LineCap shapes.  The value must lie in [0, 1].

When #Bidirectional is `FALSE`, the seed is the start of the strand, so the strand narrows from one end to the other.
When `TRUE` (the default), the seed lies at the middle of the strand and both halves narrow towards their tips, giving
a `Taper` to #StrandWidth to `Taper` progression.  Ignored in `LIC` mode.

*********************************************************************************************************************/

static ERR FLOWFX_SET_Taper(extFlowFX *Self, double Value)
{
   return update_flow_range(Self, Self->Taper, Value, 0.0, FLOW_MAX_TAPER);
}

/*********************************************************************************************************************

-FIELD-
WavelengthX: Horizontal wavelength of the first octave of the built-in field.
Range: (0,)

Percentages refer to the width of the filter region.  The value must be finite and greater than zero, and defaults to
`25%`.  Larger values give broader sweeps.  Ignored when #FieldMode reads an external field.

*********************************************************************************************************************/

static ERR FLOWFX_SET_WavelengthX(extFlowFX *Self, Unit &Value)
{
   return update_flow_unit(Self, Self->WavelengthX, Value, true);
}

/*********************************************************************************************************************

-FIELD-
WavelengthY: Vertical wavelength of the first octave of the built-in field.
Range: (0,)

Percentages refer to the height of the filter region.  The value must be finite and greater than zero, and defaults to
`25%`.  Ignored when #FieldMode reads an external field.

*********************************************************************************************************************/

static ERR FLOWFX_SET_WavelengthY(extFlowFX *Self, Unit &Value)
{
   return update_flow_unit(Self, Self->WavelengthY, Value, true);
}

/*********************************************************************************************************************

-FIELD-
WidthJitter: Maximum fractional random variation in strand width.
Range: [0,0.95]

Each strand's width is #StrandWidth scaled by a random factor within `1 ± WidthJitter`.  The value must lie in [0,
0.95] and defaults to 0.2.  Ignored in `LIC` mode.

*********************************************************************************************************************/

static ERR FLOWFX_SET_WidthJitter(extFlowFX *Self, double Value)
{
   return update_flow_range(Self, Self->WidthJitter, Value, 0.0, FLOW_MAX_WIDTH_JITTER);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feFlow`, with lower camel-case attributes named after the fields, a `field` attribute for the
direction field, an `xvg:param` child for each parameter map, and a `colormap` attribute or `stop` children for the
colour ramp.  Fields at their default values are omitted.
-END-

*********************************************************************************************************************/

#include "filter_flow_def.c"

ERR flow_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extFlowFX &)Base;
   auto unit = [&](std::string_view Name, const Unit &Value, double Default) {
      if ((Value.Value != Default) or (not Value.scaled())) write_filter_xml_unit(Element, Name, Value);
   };

   auto choice = [&](std::string_view Name, auto Value, auto Default, const FieldDef *Choices) {
      if (Value IS Default) return;
      for (auto option = Choices; option->Name; option++) {
         if (option->Value != int(Value)) continue;
         std::string text(option->Name);
         text.front() = char(std::tolower(uint8_t(text.front())));
         Element.attribute(Name, text);
         return;
      }
      Element.Valid = false;
   };

   Element.Name = "xvg:feFlow";

   choice("mode", Effect.Mode, FLM::STREAMLINES, clFlowFXFLM);
   choice("fieldMode", Effect.FieldMode, FLD::CURL, clFlowFXFLD);
   choice("fieldChannel", Effect.FieldChannel, MCH::LUMINANCE, clFlowFXMCH);
   choice("combineMode", Effect.CombineMode, FLC::MAX, clFlowFXFLC);
   choice("content", Effect.Content, FLK::HEIGHT, clFlowFXFLK);
   choice("xvg:outputMode", Effect.OutputMode, FOM::HEIGHT, clFlowFXFOM);

   unit("wavelengthX", Effect.WavelengthX, 0.25);
   unit("wavelengthY", Effect.WavelengthY, 0.25);
   unit("originX", Effect.OriginX, 0.0);
   unit("originY", Effect.OriginY, 0.0);
   unit("cellWidth", Effect.CellWidth, 0.04);
   unit("cellHeight", Effect.CellHeight, 0.04);
   unit("stepLength", Effect.StepLength, 0.01);
   unit("strandWidth", Effect.StrandWidth, 0.008);
   if (Effect.MinSeparation.Value > 0.0) write_filter_xml_unit(Element, "minSeparation", Effect.MinSeparation);
   if (Effect.MinGap.Value > 0.0) write_filter_xml_unit(Element, "minGap", Effect.MinGap);
   unit("foldLength", Effect.FoldLength, 0.4);

   if (Effect.Seed != 0) Element.attribute("seed", Effect.Seed);
   if (Effect.Octaves != 2) Element.attribute("octaves", Effect.Octaves);
   if (Effect.Persistence != 0.5) Element.attribute("persistence", Effect.Persistence);
   if (Effect.Lacunarity != 2.0) Element.attribute("lacunarity", Effect.Lacunarity);
   if (Effect.Angle != 0.0) Element.attribute("angle", Effect.Angle);
   if (Effect.FieldStrength != 1.0) Element.attribute("fieldStrength", Effect.FieldStrength);
   if (Effect.Density != 1.0) Element.attribute("density", Effect.Density);
   if (Effect.Jitter != 1.0) Element.attribute("jitter", Effect.Jitter);
   if (Effect.Layers != 1) Element.attribute("layers", Effect.Layers);
   if (Effect.LayerScale != 0.5) Element.attribute("layerScale", Effect.LayerScale);
   if (Effect.Steps != 24) Element.attribute("steps", Effect.Steps);
   if (not Effect.Bidirectional) Element.attribute("bidirectional", "false");
   if ((Effect.Flags & FLF::BOUNDED) != FLF::NIL) Element.attribute("bounded", "true");
   if (Effect.StepsJitter != 0.25) Element.attribute("stepsJitter", Effect.StepsJitter);
   if (Effect.WidthJitter != 0.2) Element.attribute("widthJitter", Effect.WidthJitter);
   if (Effect.Taper != 1.0) Element.attribute("taper", Effect.Taper);
   choice("easing", Effect.Easing, GEZ::LINEAR, clFlowFXGEZ);
   choice("stacking", Effect.Stacking, FLS::RANDOM, clFlowFXFLS);
   choice("lineCap", Effect.LineCap, VLC::ROUND, clFlowFXVLC);
   if (Effect.PeakHeight != 1.0) Element.attribute("peakHeight", Effect.PeakHeight);
   if (Effect.HeightJitter != 0.15) Element.attribute("heightJitter", Effect.HeightJitter);
   if (Effect.PeriodX != 0) Element.attribute("periodX", Effect.PeriodX);
   if (Effect.PeriodY != 0) Element.attribute("periodY", Effect.PeriodY);

   return colour_ramp_xml(Effect, Element);
}

//********************************************************************************************************************

static const FieldArray clFlowFXFields[] = {
   { "ColourMap",     FDF_CPPSTRING|FDF_RW, nullptr, FLOWFX_SET_ColourMap },
   { "Stops",         FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, FLOWFX_SET_Stops, "GradientStop" },
   { "Seed",          FDF_INT64|FDF_RW, nullptr, FLOWFX_SET_Seed },
   { "WavelengthX",   FDF_UNIT|FDF_RW, nullptr, FLOWFX_SET_WavelengthX },
   { "WavelengthY",   FDF_UNIT|FDF_RW, nullptr, FLOWFX_SET_WavelengthY },
   { "OriginX",       FDF_UNIT|FDF_RW, nullptr, FLOWFX_SET_OriginX },
   { "OriginY",       FDF_UNIT|FDF_RW, nullptr, FLOWFX_SET_OriginY },
   { "CellWidth",     FDF_UNIT|FDF_RW, nullptr, FLOWFX_SET_CellWidth },
   { "CellHeight",    FDF_UNIT|FDF_RW, nullptr, FLOWFX_SET_CellHeight },
   { "StepLength",    FDF_UNIT|FDF_RW, nullptr, FLOWFX_SET_StepLength },
   { "StrandWidth",   FDF_UNIT|FDF_RW, nullptr, FLOWFX_SET_StrandWidth },
   { "MinSeparation", FDF_UNIT|FDF_RW, nullptr, FLOWFX_SET_MinSeparation },
   { "MinGap",        FDF_UNIT|FDF_RW, nullptr, FLOWFX_SET_MinGap },
   { "FoldLength",    FDF_UNIT|FDF_RW, nullptr, FLOWFX_SET_FoldLength },
   { "Persistence",   FDF_DOUBLE|FDF_RW, nullptr, FLOWFX_SET_Persistence },
   { "Lacunarity",    FDF_DOUBLE|FDF_RW, nullptr, FLOWFX_SET_Lacunarity },
   { "Angle",         FDF_DOUBLE|FDF_RW, nullptr, FLOWFX_SET_Angle },
   { "FieldStrength", FDF_DOUBLE|FDF_RW, nullptr, FLOWFX_SET_FieldStrength },
   { "Density",       FDF_DOUBLE|FDF_RW, nullptr, FLOWFX_SET_Density },
   { "Jitter",        FDF_DOUBLE|FDF_RW, nullptr, FLOWFX_SET_Jitter },
   { "StepsJitter",   FDF_DOUBLE|FDF_RW, nullptr, FLOWFX_SET_StepsJitter },
   { "WidthJitter",   FDF_DOUBLE|FDF_RW, nullptr, FLOWFX_SET_WidthJitter },
   { "Taper",         FDF_DOUBLE|FDF_RW, nullptr, FLOWFX_SET_Taper },
   { "PeakHeight",    FDF_DOUBLE|FDF_RW, nullptr, FLOWFX_SET_PeakHeight },
   { "HeightJitter",  FDF_DOUBLE|FDF_RW, nullptr, FLOWFX_SET_HeightJitter },
   { "LayerScale",    FDF_DOUBLE|FDF_RW, nullptr, FLOWFX_SET_LayerScale },
   { "Mode",          FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FLOWFX_SET_Mode, &clFlowFXFLM },
   { "FieldMode",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FLOWFX_SET_FieldMode, &clFlowFXFLD },
   { "FieldChannel",  FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FLOWFX_SET_FieldChannel, &clFlowFXMCH },
   { "CombineMode",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FLOWFX_SET_CombineMode, &clFlowFXFLC },
   { "Content",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FLOWFX_SET_Content, &clFlowFXFLK },
   { "OutputMode",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FLOWFX_SET_OutputMode, &clFlowFXFOM },
   { "Easing",        FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FLOWFX_SET_Easing, &clFlowFXGEZ },
   { "Stacking",      FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FLOWFX_SET_Stacking, &clFlowFXFLS },
   { "LineCap",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FLOWFX_SET_LineCap, &clFlowFXVLC },
   { "Octaves",       FDF_INT|FDF_RW, nullptr, FLOWFX_SET_Octaves },
   { "Steps",         FDF_INT|FDF_RW, nullptr, FLOWFX_SET_Steps },
   { "Bidirectional", FDF_INT|FDF_RW, nullptr, FLOWFX_SET_Bidirectional },
   { "PeriodX",       FDF_INT|FDF_RW, nullptr, FLOWFX_SET_PeriodX },
   { "PeriodY",       FDF_INT|FDF_RW, nullptr, FLOWFX_SET_PeriodY },
   { "Layers",        FDF_INT|FDF_RW, nullptr, FLOWFX_SET_Layers },
   { "Flags",         FDF_INTFLAGS|FDF_RW, nullptr, FLOWFX_SET_Flags, &clFlowFXFLF },
   // Virtual fields
   { "FieldFilter",   FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, FLOWFX_GET_FieldFilter, FLOWFX_SET_FieldFilter, CLASSID::FILTEREFFECT },
   { "FieldType",     FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, FLOWFX_GET_FieldType, FLOWFX_SET_FieldType, &clFlowFXVSF },
   { "ProfileCurve",  FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, FLOWFX_Profile::get_curve, FLOWFX_Profile::set_curve, CLASSID::FILTERCURVE },
   { "Profile",       FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, FLOWFX_Profile::get_expression, FLOWFX_Profile::set_expression },
   { "XMLDef",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_flowfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::FLOWFX),
      fl::Name("FlowFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clFlowFXActions),
      fl::Fields(clFlowFXFields),
      fl::Size(sizeof(extFlowFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************
// A contributing strand can read maps at its seed and the field at any point on its trace.  LIC reads maps at the
// output pixel and the external field along the kernel.  Include the pixel footprint and bilinear fringe.

static std::pair<double, double> flow_map_reach(const extFilterEffect *Base,
   const filter_render_context &Render, bool, bool StandardField)
{
   const auto &effect = *(const extFlowFX *)Base;
   const bool bounding_box = Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX;
   const double scale_x = bounding_box ? Render.ClientBounds.width() : 1.0;
   const double scale_y = bounding_box ? Render.ClientBounds.height() : 1.0;
   if ((scale_x <= 0.0) or (scale_y <= 0.0)) return {};

   const double diagonal = filter_render_context::normalised_diagonal(Render.FilterRegion.width() / scale_x,
      Render.FilterRegion.height() / scale_y);
   const double step_length = filter_length(effect.StepLength, diagonal, effect.StepLength.Value);
   double reach = flow_trace_reach(effect, step_length);
   double fringe = 2.0;
   agg::trans_affine to_scene;
   to_scene.scale(scale_x, scale_y);
   to_scene *= Render.ToScene;

   if (effect.Mode IS FLM::STREAMLINES) {
      double min_width, max_width;
      param_range_bounds(&effect, FLOW_PARAM_STRAND_WIDTH,
         filter_length(effect.StrandWidth, diagonal, effect.StrandWidth.Value), min_width, max_width, diagonal);

      double min_jitter, max_jitter;
      param_range_bounds(&effect, FLOW_PARAM_WIDTH_JITTER, effect.WidthJitter, min_jitter, max_jitter);

      const double radius = 0.5 * (1.0 + max_jitter) * max_width * filter_render_context::uniform_scale(to_scene);
      fringe += std::max(0.5, radius);
      if (StandardField) reach *= 2.0;
      if (effect.LineCap IS VLC::SQUARE) reach += 0.5 * (1.0 + max_jitter) * max_width;
   }
   else if (not StandardField) return {};

   return { reach * std::hypot(to_scene.sx, to_scene.shx) + fringe,
      reach * std::hypot(to_scene.shy, to_scene.sy) + fringe };
}

//********************************************************************************************************************

filter_operation describe_flowfx(const extFilterEffect *Effect)
{
   const auto flow = (const extFlowFX *)Effect;
   auto format = filter_surface_format::SCALAR_F32;

   if ((flow->Content IS FLK::DIRECTION) or (flow->OutputMode IS FOM::VECTOR)) {
      format = filter_surface_format::VECTOR_F32;
   }
   else if (flow->OutputMode IS FOM::IMAGE) format = filter_surface_format::RGBA8;

   return {
      .Inputs = filter_inputs::GENERATOR,
      .Sampling = [](const filter_step &Step) { return ((const extFlowFX *)Step.Effect)->sampling(); },
      .Format = format,
      .NumericClipValue = 0.0f,
      .LocalCoordinates = true,
      .PointReach = flow_map_reach
   };
}

#ifdef UNIT_TESTS
#include "../tests/unit_filter_flow.cpp"
#endif
