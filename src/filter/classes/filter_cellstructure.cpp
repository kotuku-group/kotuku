/*********************************************************************************************************************

-CLASS-
CellStructureFX: Generates point process texture basis functions for paving, cobbles, tiles and similar cell textures.

CellStructureFX is a source effect that takes no input.  It implements the point process texture basis function
(PPTBF) of Guehl et al. (2020) and follows the arithmetic of the authors' reference implementation, so parameter sets
taken from that work reproduce the reference values.  The function is built from three parts:

<list type="bullet">
<li>A point process divides the plane into cells around feature points.  #Tiling selects one of 18 reference
presets, from square grids to bricks, herringbone bars and pavements, and #Jitter moves each point away from the
centre of its tile.</li>
<li>A window weights each cell around its point.  #CellularBlend blends a regular window, chosen by #WindowShape,
with a cellular window that follows the cell boundary.  #TileBlend, #WindowNorm, #WindowArity, #Smoothness and
#WindowDecay shape the cellular window.</li>
<li>Features fill each cell with a pattern.  #FeatureMixture selects how the features are combined.  The default,
`CONSTANT`, produces the window alone.  The Gabor and kernel mixtures place between #FeatureMinKernels and
#FeatureMaxKernels oscillating kernels in each cell, shaped by the other Feature fields and by #CarrierPhase and
#CarrierPhaseJitter.</li>
</list>

The pattern is evaluated on a raster that covers the full filter region, whatever the primitive subregion and
whichever part is drawn, so clipped, partial and full redraws produce identical values.  The raster width divided by
#Resolution gives the number of lattice units across the region.  #ShiftX, #ShiftY, #Angle and #RescaleX position
the lattice, and #WarpAmplitude, #WarpGain and #WarpFrequency distort it with four octaves of turbulence.  The effect
has no seed.  Its random values come from fixed reference tables, so use #ShiftX and #ShiftY to select a different
part of the pattern.

When the pattern is not periodic, the raster is measured in device pixels.  A lattice unit therefore spans
#Resolution device pixels, and scaling the vector changes the number of cells that cover it rather than their size on
screen.  Setting #PeriodX or #PeriodY makes the pattern repeat seamlessly after a whole number of lattice units.  A
periodic raster is measured in user units instead, so a lattice unit spans #Resolution user units, the cells scale
with the vector and tiled subregions stay seamless at any zoom.  This also applies when the filter uses
bounding-box primitive units.  A periodic pattern cannot be rotated, and the `BRICK` and `STAGGERED` presets restrict
#PeriodY.

Set #CellSize to size the lattice in the filter's primitive units instead.  In bounding-box primitive units the cells
are then a fixed fraction of the client, at any size and display scale, which suits effects that are shared between
clients of different sizes.

#Mode selects the result.  `INTENSITY`, the default, outputs the continuous basis function.  `STRUCTURE` applies
#Threshold and #ThresholdSoftness to preview the binary structure.  `CELL_DISTANCE` and `CELL_ID` are diagnostics
that show the window profile and a seeded value for each owning cell.

To steer the kernels, set #FieldMode to `VECTOR` or `ANGLE` and supply a direction field through #FieldFilter or
#FieldType.  The field is sampled at each kernel centre and blended with #FeatureAngle according to #FieldStrength.
Steering only applies in the `INTENSITY` and `STRUCTURE` modes, with the `SIGNED_GABOR`, `POSITIVE_GABOR`,
`PRIORITY` and `NEIGHBOUR_MAX` mixtures.

In `IMAGE` mode, values are clamped to [0, 1] and drawn as opaque greyscale, or through the colour ramp of
#ColourMap or #Stops.  Set #OutputMode to `HEIGHT` to produce an unclamped floating-point scalar field for numerical
inputs, such as the height map of an enhanced @LightingFX or the amount mask of a @CompositeFX.  Prefer `HEIGHT` for
lighting, because the 8-bit greyscale of `IMAGE` output produces visible terraces.

Greyscale output is written in the effect's colour space.  In a linear RGB filter, which is the SVG default, values
are therefore treated as linear light and appear brighter once they are converted for display.  Draw the effect in
an sRGB filter to display values directly.  Colour ramps are drawn as authored in either colour space.

Samples are taken once at each pixel centre.  The exception is `STRUCTURE` mode with `IMAGE` output and a
#ThresholdSoftness of 0, which averages four subpixel threshold tests to antialias the edges.

Some combinations of fields can only be checked when the effect is drawn, because fields may be set in any order.
Refer to #Draw() for the conditions that cause it to fail.

SVG documents can use the effect with the `xvg:feCellStructure` element.  Refer to the XVG Reference Manual for its
attributes.  #CellularBlend, #Smoothness, #Threshold, #FeatureDecay, #FeatureAnisotropy and #FeatureCycles can also be
varied per pixel through parameter maps configured with @FilterEffect.SetKey() or `xvg:param` child elements.

-END-

*********************************************************************************************************************/

#include "pptbf.h"
#include "filter_colour_ramp.h"
#include "flow_direction_field.h"
#include "filter_region_clip.h"

#include <atomic>

namespace pf = pptbf;

constexpr double CELLSTRUCTURE_TAU = 2 * std::numbers::pi;
constexpr double CELLSTRUCTURE_DEG = std::numbers::pi / 180;
constexpr int CELLSTRUCTURE_MAX_RESOLUTION = 65535;

enum cellstructure_param : uint16_t { CS_BLEND, CS_SMOOTHNESS, CS_THRESHOLD, CS_DECAY, CS_ANISOTROPY, CS_CYCLES };

static constexpr std::array glCellStructureParams {
   filter_param_desc { "CellularBlend", "cellularBlend", CS_BLEND,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0, 1 },
   filter_param_desc { "Smoothness", "smoothness", CS_SMOOTHNESS,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0, 2 },
   filter_param_desc { "Threshold", "threshold", CS_THRESHOLD,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0, 1 },
   filter_param_desc { "FeatureDecay", "featureDecay", CS_DECAY,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0, 128 },
   filter_param_desc { "FeatureAnisotropy", "featureAnisotropy", CS_ANISOTROPY,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0, 16 },
   filter_param_desc { "FeatureCycles", "featureCycles", CS_CYCLES,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0, 64 }
};

class extCellStructureFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::CELLSTRUCTUREFX;
   static constexpr CSTRING CLASS_NAME = "CellStructureFX";
   using create = kt::Create<extCellStructureFX>;

   // The exported fields follow the registration table, with eight-byte fields before four-byte fields.
   static constexpr auto &Defaults = pf::glCellStructureDefaults;
   std::string ColourMap;
   kt::vector<GradientStop> Stops;
   Unit CellSize = Unit(0.0);
   double Angle = 0;
   double ShiftX = Defaults.Transform.ShiftX;
   double ShiftY = Defaults.Transform.ShiftY;
   double RescaleX = Defaults.Transform.RescaleX;
   double Jitter = pf::DEFAULT_JITTER;
   double CellularBlend = Defaults.Window.Blend;
   double TileBlend = Defaults.Window.TileBlend;
   double Smoothness = Defaults.Window.Smoothness;
   double WindowArity = Defaults.Window.Arity;
   double WindowNorm = Defaults.Window.Norm;
   double WindowDecay = Defaults.Window.Decay;
   double FeatureNorm = Defaults.Feature.Norm;
   double FeatureCorrelation = Defaults.Feature.Correlation;
   double FeatureAnisotropy = Defaults.Feature.Anisotropy;
   double FeatureDecay = Defaults.Feature.Decay;
   double FeatureDecayVariation = Defaults.Feature.DecayVariation;
   double FeatureCycles = Defaults.Feature.Frequency / 2;
   double FeatureInversion = 0;
   double FeatureThickness = Defaults.Feature.Thickness;
   double FeatureCurvature = Defaults.Feature.Curvature;
   double FeatureAngle = 0;
   double FeatureOrientation = 0;
   double CarrierPhase = 0;
   double CarrierPhaseJitter = 0;
   double WarpAmplitude = Defaults.Transform.Turbulence;
   double WarpGain = pf::DEFAULT_WARP_GAIN;
   double WarpFrequency = Defaults.Transform.NoiseFrequency;
   double Threshold = 0.5;
   double ThresholdSoftness = 0;
   double FieldStrength = 1;
   int Resolution = Defaults.Transform.Resolution;
   int FeatureMinKernels = Defaults.Feature.MinKernels;
   int FeatureMaxKernels = Defaults.Feature.MaxKernels;
   int PeriodX = 0;
   int PeriodY = 0;
   CST Tiling = CST(Defaults.Points.Preset);
   CSW WindowShape = CSW(Defaults.Window.Shape);
   CSF FeatureMixture = CSF(Defaults.Feature.Mixture);
   CSM Mode = CSM::INTENSITY;
   FOM OutputMode = FOM::IMAGE;
   GBF FieldMode = GBF::NONE;
   MCH FieldChannel = MCH::LUMINANCE;

   filter_named_input FieldInput { "Field", { .Kind = filter_input_kind::VECTOR_MAP, .ContributesRegion = false,
      .Optional = true, .XChannel = filter_map_channel::RED, .YChannel = filter_map_channel::GREEN,
      .Interpolation = filter_interpolation::BILINEAR, .Edge = FEM::CLAMP, .WholeProducer = true }, "field" };

   filter_effect_extension Extension {
      .Inputs = { &FieldInput, 1 },
      .Active = [](const extFilterEffect *Effect, size_t) {
         return ((const extCellStructureFX *)Effect)->uses_field();
      },
      .Params = glCellStructureParams
   };

   std::unique_ptr<GradientColours> Colours;

   bool periodic() const { return PeriodX > 0 or PeriodY > 0; }
   bool metric() const { return CellSize.Value > 0; }

   bool uses_field() const {
      return FieldMode != GBF::NONE and FieldStrength > 0 and FeatureMaxKernels > 0 and
         (Mode IS CSM::INTENSITY or Mode IS CSM::STRUCTURE) and pf::uses_kernels(pf::mixture(FeatureMixture));
   }

   pf::raster_parameters params() const {
      const double angle = (periodic() and std::fmod(Angle, 360.0) IS 0) ? 0.0 : Angle;
      return {
         .Points = { int(Tiling), float(Jitter), PeriodX, PeriodY },
         .Window = { pf::window_shape(WindowShape), float(WindowNorm), float(TileBlend), float(CellularBlend),
            float(WindowArity), float(Smoothness), float(WindowDecay) },
         .Transform = { Resolution, float(ShiftX), float(ShiftY), float(angle * CELLSTRUCTURE_DEG),
            float(RescaleX), float(WarpAmplitude), float(WarpGain), float(WarpFrequency) },
         .Feature = {
            .Mixture = pf::mixture(FeatureMixture),
            .MinKernels = FeatureMinKernels, .MaxKernels = FeatureMaxKernels,
            .Frequency = 2 * FeatureCycles, .Norm = FeatureNorm, .Correlation = FeatureCorrelation,
            .Anisotropy = FeatureAnisotropy, .Decay = FeatureDecay, .DecayVariation = FeatureDecayVariation,
            .Phase = FeatureInversion * (std::numbers::pi / 2), .Thickness = FeatureThickness,
            .Curvature = FeatureCurvature, .OrientationSpread = FeatureOrientation * CELLSTRUCTURE_DEG,
            .BaseAngle = -FeatureAngle * CELLSTRUCTURE_DEG, .CarrierPhase = CarrierPhase * CELLSTRUCTURE_TAU,
            .CarrierPhaseJitter = CarrierPhaseJitter * CELLSTRUCTURE_TAU
         },
         .AnalyticBoundary = true
      };
   }

   extCellStructureFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::NONE;
      FilterExtension = &Extension;
   }
};

//********************************************************************************************************************
// Resolves CellSize to the length of a lattice unit on each axis, in user units.  A percentage refers to the normalised
// diagonal of the filter region.  Otherwise the value is in primitive units, which in BOUNDING_BOX units scale by the
// normalised diagonal of the client bounds if AspectRatio is NONE, or by the bounds of each axis.

static pf::point cellstructure_cell_size(const extCellStructureFX &Effect, const filter_render_context &Render,
   const primitive_frame &Frame)
{
   const double size = Effect.CellSize.Value;
   if (Effect.CellSize.scaled()) {
      const double length = size * filter_render_context::normalised_diagonal(Render.FilterRegion.width(),
         Render.FilterRegion.height());
      return { length, length };
   }

   if ((Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) and (Render.AspectRatio IS VFA::NONE)) {
      const double length = size * filter_render_context::normalised_diagonal(Frame.Width, Frame.Height);
      return { length, length };
   }

   return { size * Frame.Width, size * Frame.Height };
}

//********************************************************************************************************************
// The effective raster covers the full filter region, regardless of which part is drawn.
//
// Periodic patterns lock their lattice scale to user-space filter units so tiled subregions stay seamless across
// viewport zoom and DPI scaling.  With CellSize, the raster is measured so that Resolution raster units span one cell,
// which makes the lattice follow the primitive units.  The frame converts bounding-box primitive units to user space.
// Otherwise the raster is measured in device pixels, as for the reference implementation.

static bool cellstructure_raster(const extCellStructureFX &Effect, const filter_render_context &Render,
   const primitive_frame &Frame, const TClipRectangle<double> &Domain, const agg::trans_affine &ToScene,
   pf::raster_domain &Raster)
{
   const auto [sx, sy] = filter_render_context::axis_scales(ToScene);
   if (not finite_region(Domain) or not Domain.valid() or not std::isfinite(sx) or not std::isfinite(sy)) {
      return false;
   }

   double extent_x, extent_y;
   if (Effect.metric()) {
      const auto cell = cellstructure_cell_size(Effect, Render, Frame);
      if (not (cell.X > 0 and cell.Y > 0)) return false;
      extent_x = Domain.width() * Frame.Width / cell.X * Effect.Resolution;
      extent_y = Domain.height() * Frame.Height / cell.Y * Effect.Resolution;
   }
   else if (Effect.periodic()) {
      extent_x = Domain.width() * Frame.Width;
      extent_y = Domain.height() * Frame.Height;
   }
   else {
      extent_x = Domain.width() * sx;
      extent_y = Domain.height() * sy;
   }

   if (not std::isfinite(extent_x) or not std::isfinite(extent_y)) return false;
   const double width = std::max(1.0, std::round(extent_x));
   const double height = std::max(1.0, std::round(extent_y));
   if (width > std::numeric_limits<int>::max() or height > std::numeric_limits<int>::max()) return false;
   Raster = { 0, 0, int(width), int(height) };
   if (Effect.metric() or Effect.periodic()) Raster.PeriodicExtent = { extent_x, extent_y };
   Raster.Metric = Effect.metric();
   return true;
}

//********************************************************************************************************************
// Field positions use the inverse of the unwarped model transform. The stripe axis is blended in primitive units.

struct cellstructure_direction {
   flow_direction_field Field;
   agg::trans_affine ToPrimitive, ToLattice;
   double Strength, BaseX, BaseY;
   int PeriodX = 0, PeriodY = 0;
   double OriginX = 0, OriginY = 0;

   static double angle(const void *Context, const pf::cell &Cell, pf::point Centre, double) {
      const auto &source = *(const cellstructure_direction *)Context;
      double bx = source.BaseX * Cell.Half.X, by = source.BaseY * Cell.Half.Y;
      source.ToPrimitive.transform_2x2(&bx, &by);
      if (source.PeriodX > 0) {
         const double period = source.PeriodX;
         Centre.X -= std::floor((Centre.X - source.OriginX) / period) * period;
      }
      if (source.PeriodY > 0) {
         const double period = source.PeriodY;
         Centre.Y -= std::floor((Centre.Y - source.OriginY) / period) * period;
      }
      source.ToPrimitive.transform(&Centre.X, &Centre.Y);
      flow_base_direction base(0);
      const double length = flow_direction_length({ bx, by });
      if (length > 0) base.Unit = { bx / length, by / length };
      const auto direction = source.Field(Centre.X, Centre.Y, base, source.Strength);
      double lx = direction.X, ly = direction.Y;
      source.ToLattice.transform_2x2(&lx, &ly);
      return -std::atan2(ly / Cell.Half.Y, lx / Cell.Half.X);
   }
};

// The unwarped mapping from primitive units to lattice coordinates, matching raster_sampler::map_raster().  The
// reference mapping rotates the normalised region before zooming it.  A metric lattice is zoomed first and then
// rotated, so that its cells stay isotropic.

static agg::trans_affine cellstructure_affine(const TClipRectangle<double> &Domain, const pf::raster_domain &Raster,
   const pf::domain_transform &Transform, bool Periodic)
{
   const auto extent = Raster.extent();
   const double zoom_x = extent.X / Transform.Resolution;
   const double zoom_y = (Periodic or Raster.Metric) ? extent.Y / Transform.Resolution : zoom_x;
   agg::trans_affine affine;
   affine.translate(-Domain.left, -Domain.top);
   affine.scale(1 / Domain.width(), 1 / Domain.height());
   affine.translate(Transform.ShiftX - 0.5 / extent.X, Transform.ShiftY - 0.5 / extent.Y);
   if (Raster.Metric) {
      affine.scale(zoom_x, zoom_y);
      affine.rotate(Transform.Rotation);
      affine.scale(1 / Transform.RescaleX, 1);
   }
   else {
      affine.rotate(Transform.Rotation);
      affine.scale(zoom_x / Transform.RescaleX, zoom_y);
   }
   affine.translate(100, 100);
   return affine;
}

//********************************************************************************************************************
// Steering reads the field once per kernel when a pavement enters the worker's cache.  Estimate the number of
// pavements from the covered area in the unwarped lattice, allowing for reuse across pixels in large cells.
// Each basic pavement contains nine cells.  Subdivision, warping and cache misses can increase the actual count.

static size_t cellstructure_field_samples(const filter_region_clip &Coverage, int Height,
   const agg::trans_affine &ToLattice, const pf::parameters &Feature)
{
   size_t pixels = 0;
   if (Coverage.AxisAligned) {
      pixels = size_t(Coverage.XSpan.Right - Coverage.XSpan.Left) * (Coverage.YSpan.Right - Coverage.YSpan.Left);
   }
   else {
      for (int y = 0; y < Height; ++y) {
         const auto span = Coverage.span(y);
         pixels += span.Right - span.Left;
      }
   }

   const double area = std::abs(Coverage.Transform.determinant() * ToLattice.determinant());
   const double pavements = std::ceil(pixels * std::min(1.0, area));
   const double kernels = 0.5 * (Feature.MinKernels + Feature.MaxKernels);
   return size_t(pavements * 9 * kernels);
}

//********************************************************************************************************************
// A hard preview is a step. A positive softness uses a Hermite transition around the cutoff.

static double structure_value(double Value, double Threshold, double Softness)
{
   if (Softness <= 0) return (Value >= Threshold) ? 1.0 : 0.0;
   const double t = std::clamp((Value - Threshold) / Softness + 0.5, 0.0, 1.0);
   return t * t * (3.0 - 2.0 * t);
}

/*********************************************************************************************************************

-ACTION-
Draw: Renders the effect to the current filter surface.

Draw returns `ERR::InvalidValue` if #FeatureMinKernels exceeds #FeatureMaxKernels, if a periodic pattern is rotated
by an #Angle that is not a multiple of 360, or if #PeriodY is incompatible with `BRICK` (odd) or `STAGGERED` (not a
multiple of 3). It returns `ERR::OutOfRange` if a covered sample exceeds the supported lattice bounds and
`ERR::FieldNotSet` if active field steering has no source. It returns `ERR::AllocMemory` if a worker cannot allocate
its kernel cache. Setters accept the kernel bounds in either order before drawing.

-END-

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_Draw(extCellStructureFX *Self, struct acDraw *Args)
{
   kt::Log log("CellStructureFX");

   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const bool scalar = step->Format IS filter_surface_format::SCALAR_F32;
   filter_surface_view layout;
   float *heights = nullptr;
   if (scalar) {
      if (auto error = get_numeric_target(Self, layout, heights); error != ERR::Okay) return error;
   }
   else if ((not Self->Target) or (Self->Target->BytesPerPixel != 4)) return ERR::InvalidState;

   if (Self->FeatureMinKernels > Self->FeatureMaxKernels) {
      log.warning("FeatureMinKernels exceeds FeatureMaxKernels.");
      return ERR::InvalidValue;
   }

   if (Self->periodic()) {
      if (std::fmod(Self->Angle, 360.0) != 0) {
         log.warning("A periodic CellStructureFX pattern cannot be rotated.");
         return ERR::InvalidValue;
      }
      if (not pf::valid_period(int(Self->Tiling), Self->PeriodX, Self->PeriodY)) {
         log.warning("PeriodY is incompatible with the selected tiling.");
         return ERR::InvalidValue;
      }
   }

   const auto &render = *Self->Filter->Render;
   const auto clip = render.scratch_clip();
   const int width = clip.right, height = clip.bottom;
   if (width <= 0 or height <= 0) return ERR::Okay;

   primitive_frame frame;
   if (not frame.init(render)) return ERR::Okay;
   const auto region = frame.map(filter_coverage_region(render, step->Subregion));
   const auto domain = frame.map(render.FilterRegion);
   const auto to_scene = frame.transform(render.ToScene);
   auto sampling = frame.transform(render.Transform);
   if (not finite_region(region) or not invert_filter_transform(sampling)) return ERR::InvalidValue;
   if (not region.valid() or not domain.valid()) return ERR::Okay;

   // Project absolute pixel centres so the sampling arithmetic is independent of the scratch origin and row span.
   auto from_scene = to_scene;
   const bool use_scene_coords = invert_filter_transform(from_scene);
   const filter_region_clip coverage(use_scene_coords ? from_scene : sampling, region, width, height,
      use_scene_coords ? render.VectorClip.left : 0, use_scene_coords ? render.VectorClip.top : 0);

   pf::raster_domain raster;
   if (not cellstructure_raster(*Self, render, frame, domain, to_scene, raster)) return ERR::OutOfRange;
   const auto extent = raster.extent();
   const double scale_x = extent.X / domain.width(), scale_y = extent.Y / domain.height();

   auto params = Self->params();
#ifdef KOTUKU_PPTBF_FLOAT_GABOR
   params.Feature.FloatGabor = true;
#endif
   const bool structure = Self->Mode IS CSM::STRUCTURE;
   const auto diagnostic = Self->Mode IS CSM::CELL_DISTANCE ? pf::diagnostic::CELL_DISTANCE :
      (Self->Mode IS CSM::CELL_ID ? pf::diagnostic::CELL_ID : pf::diagnostic::NONE);
   if (diagnostic != pf::diagnostic::NONE) params.Feature.Mixture = pf::mixture::CONSTANT;
   if (not pf::valid_raster_parameters(params, raster)) {
      log.warning("The effective sampling parameters are invalid.");
      return ERR::InvalidValue;
   }

   filter_map_view field_map;
   flow_angle_table angles;
   auto release_angles = kt::Defer([&]() { release_filter_surface(Self->Filter, angles.Storage); });
   cellstructure_direction direction;
   pf::orientation_field orientation;
   if (Self->uses_field()) {
      const auto input = planned_named_input(Self, "Field");
      if (not input or input->Source IS VSF::NONE) return log.warning(ERR::FieldNotSet);
      if (auto error = get_filter_map(Self, "Field", field_map); error != ERR::Okay) return error;
      if (not field_map.Source.Data) return ERR::InvalidState;
      direction.Field = { .Map = &field_map, .ToScene = to_scene, .Angle = Self->FieldMode IS GBF::ANGLE,
         .Encoded = is_colour_format(field_map.Source.Format) };
      direction.Strength = Self->FieldStrength;
      direction.BaseX = std::cos(params.Feature.BaseAngle);
      direction.BaseY = -std::sin(params.Feature.BaseAngle);
      direction.PeriodX = Self->PeriodX;
      direction.PeriodY = Self->PeriodY;
      direction.OriginX = 100.0 + double(params.Transform.ShiftX) * extent.X /
         (params.Transform.Resolution * double(params.Transform.RescaleX));
      direction.OriginY = 100.0 + double(params.Transform.ShiftY) * extent.Y / params.Transform.Resolution;
      direction.ToLattice = cellstructure_affine(domain, raster, params.Transform, Self->periodic());
      direction.ToPrimitive = direction.ToLattice;
      if (not invert_filter_transform(direction.ToPrimitive)) return ERR::InvalidValue;
      if (direction.Field.Angle) {
         const auto samples = cellstructure_field_samples(coverage, height, direction.ToLattice, params.Feature);
         prepare_flow_angles(Self->Filter, field_map, samples, angles, true);
         if (angles.active()) direction.Field.Angles = &angles;
      }
      orientation = { &direction, cellstructure_direction::angle };
   }

   const bool mapped = has_param_maps(Self);
   std::array<filter_param_sampler, glCellStructureParams.size()> maps;
   if (mapped) {
      const std::array constants{ Self->CellularBlend, Self->Smoothness, Self->Threshold, Self->FeatureDecay,
         Self->FeatureAnisotropy, Self->FeatureCycles };
      for (const auto &desc : glCellStructureParams) {
         if (auto error = prepare_param_sampler(Self, desc.ParamID, constants[desc.ParamID], maps[desc.ParamID]);
             error != ERR::Okay) return error;
      }
   }

   const bool antialias = structure and not scalar and Self->ThresholdSoftness IS 0;
   pf::point taps[] = { { -.375, -.125 }, { .125, -.375 }, { .375, .125 }, { -.125, .375 } };
   if (antialias) {
      for (auto &tap : taps) {
         coverage.Transform.transform_2x2(&tap.X, &tap.Y);
         tap.X *= scale_x;
         tap.Y *= scale_y;
      }
   }

   const bool mapped_features = mapped and pf::uses_kernels(params.Feature.Mixture) and
      (maps[CS_DECAY].Bound or maps[CS_ANISOTROPY].Bound or maps[CS_CYCLES].Bound);
   const auto target = Self->Target;
   uint8_t r = 0, g = 0, b = 0, a = 0;
   if (not scalar) {
      const auto format = target->ColourFormat;
      r = format->RedPos >> 3;
      g = format->GreenPos >> 3;
      b = format->BluePos >> 3;
      a = format->AlphaPos >> 3;
   }
   const auto colours = Self->Colours.get();
   const bool linear_rgb = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   std::atomic<ERR> failure = ERR::Okay;

   filter_rows(width, 0, height, [&](int Start, int End) {
      pf::raster_sampler sampler;
      if (not sampler.initialise(params, raster, orientation)) { // The parameters were validated before drawing.
         failure.store(ERR::AllocMemory, std::memory_order_relaxed);
         return;
      }

      pf::sample_controls controls{ params.Window, pf::feature_controls(params.Feature) };

      for (int y = Start; y < End and failure.load(std::memory_order_relaxed) IS ERR::Okay; ++y) {
         const auto height_row = scalar ? heights + std::ptrdiff_t(y) * (layout.Stride / sizeof(float)) : nullptr;
         const auto pixel_row = scalar ? nullptr : target->Data + std::ptrdiff_t(y) * target->LineWidth;
         const auto span = coverage.span(y);
         auto clear = [&](int Left, int Right) {
            if (scalar) std::fill(height_row + Left, height_row + Right, 0.f);
            else std::memset(pixel_row + std::ptrdiff_t(Left) * 4, 0, size_t(Right - Left) * 4);
         };
         clear(0, span.Left);
         clear(span.Right, width);

         coverage.sample_row(y, span, [&](int Column, double PX, double PY) {
            const double rx = (PX - domain.left) * scale_x - 0.5;
            const double ry = (PY - domain.top) * scale_y - 0.5;
            double cutoff = Self->Threshold;
            if (mapped) {
               const int sx = render.VectorClip.left + Column, sy = render.VectorClip.top + y;
               controls.Window.Blend = float(maps[CS_BLEND].sample_pixel(sx, sy));
               controls.Window.Smoothness = float(maps[CS_SMOOTHNESS].sample_pixel(sx, sy));
               if (mapped_features) {
                  controls.Feature.Decay = maps[CS_DECAY].sample_pixel(sx, sy);
                  controls.Feature.StripeRate = CELLSTRUCTURE_TAU * maps[CS_CYCLES].sample_pixel(sx, sy);
                  if (maps[CS_ANISOTROPY].Bound) {
                     controls.Feature.Stretch = std::exp2(-maps[CS_ANISOTROPY].sample_pixel(sx, sy));
                  }
               }
               if (structure) cutoff = maps[CS_THRESHOLD].sample_pixel(sx, sy);
            }

            auto sample = [&](double X, double Y) {
               pf::position lattice;
               float raw = 0;
               if (not sampler.map_raster(X, Y, lattice) or
                   not sampler.sample_lattice(lattice, raw, mapped ? &controls : nullptr, diagnostic)) {
                  failure.store(ERR::OutOfRange, std::memory_order_relaxed);
               }
               return raw;
            };

            double value = 0;
            if (antialias) {
               for (const auto &tap : taps) {
                  if (sample(rx + tap.X, ry + tap.Y) >= cutoff) value += 0.25;
               }
            }
            else {
               value = sample(rx, ry);
               if (structure) value = structure_value(value, cutoff, Self->ThresholdSoftness);
            }

            if (scalar) height_row[Column] = float(value);
            else {
               auto pixel = pixel_row + std::ptrdiff_t(Column) * 4;
               if (colours) write_colour_ramp_pixel(*colours, value, pixel, r, g, b, a);
               else {
                  const auto level = uint8_t(std::clamp(value, 0.0, 1.0) * 255.0 + 0.5);
                  pixel[r] = pixel[g] = pixel[b] = linear_rgb ? glLinearRGB.invert(level) : level;
                  pixel[a] = 255;
               }
            }
         });
      }
   }, PROCEDURAL_PIXEL_COST);

   if (auto error = failure.load(std::memory_order_relaxed); error != ERR::Okay) return log.warning(error);
   return ERR::Okay;
}

//********************************************************************************************************************
// Plan changes affect the active direction-field dependency as well as the generated pixels.

static void cellstructure_graph_modified(extCellStructureFX *Self)
{
   if (Self->Filter) Self->Filter->GraphRevision++;
   effect_modified(Self);
}

template <class T> static ERR update_cellstructure(extCellStructureFX *Self, T &Field, T Value)
{
   const bool used_field = Self->uses_field();
   if (filter_assign(Field, Value)) {
      if (Self->uses_field() != used_field) cellstructure_graph_modified(Self);
      else effect_modified(Self);
   }
   return ERR::Okay;
}

static ERR update_cellstructure_range(extCellStructureFX *Self, double &Field, double Value, double Min, double Max)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Value < Min or Value > Max) return ERR::OutOfRange;
   return update_cellstructure(Self, Field, Value);
}

/*********************************************************************************************************************

-FIELD-
Angle: Rotates the texture in the reference model, in degrees.
Range: [-3600,3600]

Rotation takes place after the raster shift and turbulence. Defaults to 0. The range is [-3600, 3600].  A periodic
pattern cannot be rotated.  When #CellSize is set, the lattice is rotated after it is scaled, so that the cells are
not sheared.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Angle(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->Angle, Value, -3600, 3600);
}

/*********************************************************************************************************************

-FIELD-
CarrierPhase: Offsets the oscillating carrier, in turns.
Range: [-16,16]

A full turn moves the carrier by one cycle. Defaults to 0. The range is [-16, 16].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_CarrierPhase(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->CarrierPhase, Value, -16, 16);
}

/*********************************************************************************************************************

-FIELD-
CarrierPhaseJitter: Adds seeded phase variation to the oscillating carrier, in turns.
Range: [0,1]

Each kernel draws a signed offset in this range. Defaults to 0. The range is [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_CarrierPhaseJitter(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->CarrierPhaseJitter, Value, 0, 1);
}

/*********************************************************************************************************************

-FIELD-
CellSize: Sets the size of a lattice unit in primitive units, in place of #Resolution.
Range: [0,)

By default the lattice is scaled by #Resolution, which measures a lattice unit in device pixels, or in user units if
the pattern is periodic.  Setting CellSize measures it in the primitive units of the filter instead, so that the
cells follow the client.  In `BOUNDING_BOX` primitive units the value is a fraction of the client's bounding box, and
the cells keep the same proportion to any client, at any display scale.  If @VectorFilter.AspectRatio is `NONE`,
both axes are scaled by the normalised diagonal of the bounding box so that the cells are not stretched by a
bounding box that is not square.  In user-space primitive units the value is a length in user units, and it need
not be a whole number.  A percentage refers to the normalised diagonal of the filter region.

A lattice is measured in the same way on both axes when CellSize is set, as for a periodic pattern.  #Angle rotates it
unless the pattern is periodic, and #WarpAmplitude is measured in lattice units.  #ShiftX and #ShiftY remain
fractions of the filter region, and #PeriodX and #PeriodY repeat the pattern every period multiplied by the cell
size.  A lattice unit holds about one cell for most #Tiling presets, but the subdivided and relaxed presets place
several cells in each unit.

The value must be finite and not negative.  The default of 0 disables CellSize, so that the reference behaviour of
#Resolution applies.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_CellSize(extCellStructureFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Value.Value < 0) return ERR::OutOfRange;
   if ((Self->CellSize.Value != Value.Value) or (Self->CellSize.scaled() != Value.scaled())) {
      Self->CellSize = Unit(Value.Value, Value.scaled() ? FD_SCALED : 0);
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
CellularBlend: Blends the regular and cellular windows.
Range: [0,1]

A value of 0 uses the regular window alone. A value of 1, the default, uses the cellular window alone. The range is
[0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_CellularBlend(extCellStructureFX *Self, double Value)
{
   const auto &range = glCellStructureParams[CS_BLEND];
   return update_cellstructure_range(Self, Self->CellularBlend, Value, range.MinLimit, range.MaxLimit);
}

/*********************************************************************************************************************

-FIELD-
ColourMap: Draws `IMAGE` output through a pre-defined colour ramp.

Setting a colourmap replaces custom #Stops.  Set an empty string to clear the ramp and draw in greyscale.  `HEIGHT`
output ignores the ramp.  Unknown names fail with `ERR::NotFound`.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_ColourMap(extCellStructureFX *Self, const std::string_view &Value)
{
   if (auto error = set_colour_ramp_map(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FeatureAngle: Sets the base stripe direction in tile coordinates, in degrees.
Range: [-3600,3600]

Zero aligns straight stripes with the tile X axis. Positive angles turn towards the tile Y axis.
#FeatureOrientation adds a seeded deviation. Defaults to 0. The range is [-3600, 3600].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureAngle(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FeatureAngle, Value, -3600, 3600);
}

/*********************************************************************************************************************

-FIELD-
FeatureAnisotropy: Stretches the kernel across its stripe direction.
Range: [0,16]

The transverse coordinate is divided by 2 raised to this value, affecting stripe spacing and the envelope.
Defaults to 0. The range is [0, 16].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureAnisotropy(extCellStructureFX *Self, double Value)
{
   const auto &range = glCellStructureParams[CS_ANISOTROPY];
   return update_cellstructure_range(Self, Self->FeatureAnisotropy, Value, range.MinLimit, range.MaxLimit);
}

/*********************************************************************************************************************

-FIELD-
FeatureCorrelation: Controls kernel placement within each tile.
Range: [0,1]

At 0, the default, kernel centres are scattered within the tile. At 1 they coincide with the jittered seed. The
range is [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureCorrelation(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FeatureCorrelation, Value, 0, 1);
}

/*********************************************************************************************************************

-FIELD-
FeatureCurvature: Curves the carrier from straight stripes towards rings.
Range: [0,1]

At 1 the carrier is circular when #FeatureAnisotropy is 0. Defaults to 0. The range is [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureCurvature(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FeatureCurvature, Value, 0, 1);
}

/*********************************************************************************************************************

-FIELD-
FeatureCycles: Sets the cycles per unit of carrier radius.
Range: [0,64]

The unit is measured in half-tile coordinates before #FeatureAnisotropy. A reference frequency of 8
corresponds to 4 cycles. The default of 0 gives a flat carrier. The range is [0, 64].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureCycles(extCellStructureFX *Self, double Value)
{
   const auto &range = glCellStructureParams[CS_CYCLES];
   return update_cellstructure_range(Self, Self->FeatureCycles, Value, range.MinLimit, range.MaxLimit);
}

/*********************************************************************************************************************

-FIELD-
FeatureDecay: Controls the exponential decay of the feature kernels.
Range: [0,128]

Defaults to 1. A value of 0 gives a flat envelope. #WindowShape and #Tiling also set the decay footprint. The range
is [0, 128].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureDecay(extCellStructureFX *Self, double Value)
{
   const auto &range = glCellStructureParams[CS_DECAY];
   return update_cellstructure_range(Self, Self->FeatureDecay, Value, range.MinLimit, range.MaxLimit);
}

/*********************************************************************************************************************

-FIELD-
FeatureDecayVariation: Adds seeded variation to kernel decay.
Range: [0,16]

The decay of each kernel is multiplied by a seeded factor between 1 and 1 plus this value. Defaults to 0. The range
is [0, 16].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureDecayVariation(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FeatureDecayVariation, Value, 0, 16);
}

/*********************************************************************************************************************

-FIELD-
FeatureInversion: Blends the cell response with its complement.
Range: [0,1]

A value of 0 preserves the response, 0.5 gives an even blend, and 1 inverts it. The complement receives
a weight of sin²(value × π/2). Applies to the signed and positive mixtures and the Markov fallback. The range is [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureInversion(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FeatureInversion, Value, 0, 1);
}

/*********************************************************************************************************************

-FIELD-
FeatureMaxKernels: Sets the upper bound used to draw the number of kernels per cell.
Range: [0,20]

Set the same value as #FeatureMinKernels for a fixed count. In the positive mixture, this bound also
determines the normalisation divisor. Valid values range from 0 to 20. Defaults to 1.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureMaxKernels(extCellStructureFX *Self, int Value)
{
   if (Value < 0 or Value > pf::MAX_KERNELS_PER_CELL) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->FeatureMaxKernels, Value);
}

/*********************************************************************************************************************

-FIELD-
FeatureMinKernels: Sets the minimum number of kernels per cell.
Range: [0,20]

The seeded draw interpolates from this value to #FeatureMaxKernels and truncates the result.
Valid values range from 0 to 20. Defaults to 1.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureMinKernels(extCellStructureFX *Self, int Value)
{
   if (Value < 0 or Value > pf::MAX_KERNELS_PER_CELL) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->FeatureMinKernels, Value);
}

/*********************************************************************************************************************

-FIELD-
FeatureMixture: Selects how the reference kernels combine across cells.
Lookup: CSF

`CONSTANT`, the default, produces the window alone. `SIGNED_GABOR` sums signed kernel amplitudes and
remaps around 0.5. `POSITIVE_GABOR` divides the positive sum by max(1, floor(#FeatureMaxKernels / 2)).
`PRIORITY` takes the highest priority eligible kernel. `NEIGHBOUR_MAX` takes the strongest kernel
response. These two modes bypass window weighting and inversion. `MARKOV_PLACEHOLDER` reproduces the
reference fallback, a constant per-cell response with inversion. `RESERVED_PLACEHOLDER` uses one for cells
with a non-zero drawn kernel count and zero elsewhere, then applies inversion.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureMixture(extCellStructureFX *Self, CSF Value)
{
   if (int(Value) < 0 or int(Value) > int(CSF::RESERVED_PLACEHOLDER)) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->FeatureMixture, Value);
}

/*********************************************************************************************************************

-FIELD-
FeatureNorm: Selects the distance norm for the kernel envelope.
Range: [1,3]

The range from 1 to 3 passes through Manhattan, Euclidean and Chebyshev distances. Defaults to Euclidean. The range
is [1, 3].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureNorm(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FeatureNorm, Value, 1, 3);
}

/*********************************************************************************************************************

-FIELD-
FeatureOrientation: Sets the seeded angular spread around #FeatureAngle, in degrees.
Range: [0,360]

Each kernel rotates by a seeded angle drawn between minus and plus this value. Defaults to 0. The range is [0, 360].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureOrientation(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FeatureOrientation, Value, 0, 360);
}

/*********************************************************************************************************************

-FIELD-
FeatureThickness: Controls the thickness of the stripes.
Range: [0,1]

Smaller values sharpen the carrier peaks. Defaults to 1. The range is [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureThickness(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FeatureThickness, Value, 0, 1);
}

/*********************************************************************************************************************

-FIELD-
FieldChannel: Selects the channel read as an angle from an image field.
Lookup: MCH

Used when #FieldMode is `ANGLE` and the field is an `RGBA8` image.  Accepts `RED`, `GREEN`, `BLUE`, `ALPHA` and
`LUMINANCE` (the default).  The channel value in [0, 1) maps to [0, 360) degrees.  Ignored for `SCALAR_F32` fields and
in other field modes.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FieldChannel(extCellStructureFX *Self, MCH Value)
{
   if ((int(Value) < int(MCH::RED)) or (int(Value) > int(MCH::LUMINANCE))) return ERR::OutOfRange;
   if (Self->FieldChannel != Value) {
      Self->FieldChannel = Value;
      set_flow_field_contract(Self->FieldInput.Contract, Self->FieldMode IS GBF::ANGLE, Self->FieldChannel);
      cellstructure_graph_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FieldFilter: Optional earlier effect that supplies the direction field.

Bind an earlier effect in the same filter to orient the kernels when #FieldMode is `VECTOR` or `ANGLE`.  The whole
result of the producer is computed, even when only part of the CellStructureFX is drawn.  Setting a non-null producer
sets #FieldType to `REFERENCE`, and setting `NULL` sets it to `NONE`.

The field is sampled at each kernel centre.  A kernel can reach the drawn area from a centre
that lies several cells outside it, and samples beyond the edge of the producer read its clamped edge.  The field
does not contribute to the default primitive subregion.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_GET_FieldFilter(extCellStructureFX *Self, objFilterEffect **Value)
{
   *Value = Self->FieldInput.Reference;
   return ERR::Okay;
}

static ERR CELLSTRUCTUREFX_SET_FieldFilter(extCellStructureFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, "Field", Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
FieldMode: Selects how a direction field orients the feature kernels.
Lookup: GBF

`NONE`, the default, uses #FeatureAngle alone.  `VECTOR` reads a `VECTOR_F32` direction, or the red and green
channels of an `RGBA8` image decoded as `(2R - 1, 2G - 1)`.  `ANGLE` reads a `SCALAR_F32` value, or the
#FieldChannel of an image, as an angle in turns: [0, 1) covers [0, 360) degrees clockwise from the positive X axis.
Vectors are sampled bilinearly, and angles are interpolated as unit vectors so that they do not sweep across the
0/360 degree wrap.  Set the field source with #FieldFilter or #FieldType.

The field is sampled at each kernel centre, mapped through the inverse unwarped model transform. It blends
with #FeatureAngle in primitive coordinates, then #FeatureOrientation adds its seeded deviation. The
direction follows the straight stripe axis. Steering applies to intensity and structure in kernel mixtures.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FieldMode(extCellStructureFX *Self, GBF Value)
{
   if ((int(Value) < int(GBF::NONE)) or (int(Value) > int(GBF::ANGLE))) return ERR::OutOfRange;
   if (Self->FieldMode != Value) {
      Self->FieldMode = Value;
      set_flow_field_contract(Self->FieldInput.Contract, Self->FieldMode IS GBF::ANGLE, Self->FieldChannel);
      cellstructure_graph_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FieldStrength: Blends the supplied direction field with #FeatureAngle.
Range: [0,1]

The default of 1 follows the field. Zero uses the base direction. With vector input, influence is also
weighted by the vector length. A zero vector preserves the base direction. The range is [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FieldStrength(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FieldStrength, Value, 0, 1);
}

/*********************************************************************************************************************

-FIELD-
FieldType: Selects a standard source or earlier effect as the direction field.
Lookup: VSF

Defaults to `NONE`.  Setting a standard source (`GRAPHIC`, `ALPHA`, `BKGD` or `BKGD_ALPHA`) reads the field from that
source and clears #FieldFilter.  Setting `REFERENCE` requires #FieldFilter to be bound before drawing.  Other values
fail with `ERR::NoSupport`.  Only used when #FieldMode is `VECTOR` or `ANGLE`.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_GET_FieldType(extCellStructureFX *Self, VSF &Value)
{
   Value = Self->FieldInput.Source;
   return ERR::Okay;
}

static ERR CELLSTRUCTUREFX_SET_FieldType(extCellStructureFX *Self, VSF Value)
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
Jitter: Moves feature points from their tile centres towards seeded positions.
Range: [0,1]

Defaults to 0.8. Relaxed tilings place their points using the reference relaxation process. The range is [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Jitter(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->Jitter, Value, 0, 1);
}

/*********************************************************************************************************************

-FIELD-
Mode: Selects the intensity, preview structure, or an owning-cell diagnostic.
Lookup: CSM

`INTENSITY` is the default. `STRUCTURE` applies #Threshold and #ThresholdSoftness. `CELL_DISTANCE`
reports the owning-cell boundary profile before decay, with 1 at the seed and 0 at the boundary.
`CELL_ID` gives a stable seeded greyscale value per cell.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Mode(extCellStructureFX *Self, CSM Value)
{
   if (int(Value) < 0 or int(Value) > int(CSM::CELL_ID)) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->Mode, Value);
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects an image or a floating-point scalar result.
Lookup: FOM

`IMAGE`, the default, draws clamped greyscale or colour-mapped pixels.  `HEIGHT` writes the unclamped field values
to a scalar surface for numerical inputs and ignores the colour ramp.  Use @VectorFilter.Evaluate() to read a final
height field directly or connect it to a numerical input for an image filter. The supported formats are `IMAGE` and
`HEIGHT`.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_OutputMode(extCellStructureFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::HEIGHT)) return ERR::OutOfRange;

   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      Self->Extension.Format = (Value IS FOM::HEIGHT) ?
         filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8;
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
PeriodX: Repeats the pattern horizontally after this number of lattice units.
Range: [0,8192]

Each preset repeats after one lattice unit, so a positive value wraps the point process, warp turbulence and
direction-field lookup every `PeriodX` units along X with no seam. The value must lie in the range [0, 8192], and 0,
the default, disables horizontal repetition. A periodic pattern cannot be rotated.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_PeriodX(extCellStructureFX *Self, int Value)
{
   if (Value < 0 or Value > pf::MAX_PERIOD) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->PeriodX, Value);
}

/*********************************************************************************************************************

-FIELD-
PeriodY: Repeats the pattern vertically after this number of lattice units.
Range: [0,8192]

The value must lie in the range [0, 8192], and 0, the default, disables vertical repetition. `BRICK` requires an even
PeriodY and `STAGGERED` requires a multiple of 3. See #PeriodX.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_PeriodY(extCellStructureFX *Self, int Value)
{
   if (Value < 0 or Value > pf::MAX_PERIOD) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->PeriodY, Value);
}

/*********************************************************************************************************************

-FIELD-
RescaleX: Divides the rotated lattice X coordinate.
Range: [0.0001,10000]

Defaults to 1. The range is [0.0001, 10000].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_RescaleX(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->RescaleX, Value, 0.0001, 10000);
}

/*********************************************************************************************************************

-FIELD-
Resolution: Sets the reference sampling scale, in pixels.
Range: [1,65535]

The full raster width divided by Resolution gives the lattice zoom. Defaults to 20.
Valid values range from 1 to 65,535.  Resolution has no effect on the size of the cells when #CellSize is set.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Resolution(extCellStructureFX *Self, int Value)
{
   if (Value < 1 or Value > CELLSTRUCTURE_MAX_RESOLUTION) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->Resolution, Value);
}

/*********************************************************************************************************************

-FIELD-
ShiftX: Translates the sampling position along X.
Range: [-8192,8192]

The unit is one full raster width. Defaults to 0. The reference parameter-generation workflow uses 10. The range is
[-8192, 8192].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_ShiftX(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->ShiftX, Value, -8192, 8192);
}

/*********************************************************************************************************************

-FIELD-
ShiftY: Translates the sampling position along Y.
Range: [-8192,8192]

The unit is one full raster height. Defaults to 0. The reference parameter-generation workflow uses 10. The range
is [-8192, 8192].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_ShiftY(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->ShiftY, Value, -8192, 8192);
}

/*********************************************************************************************************************

-FIELD-
Smoothness: Rounds the cellular window boundary in two stages.
Range: [0,2]

From 0 to 1, interpolates from the polygon to a chord between edge midpoints. From 1 to 2, interpolates
from the chord to a quadratic curve. Defaults to 0.5. The range is [0, 2].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Smoothness(extCellStructureFX *Self, double Value)
{
   const auto &range = glCellStructureParams[CS_SMOOTHNESS];
   return update_cellstructure_range(Self, Self->Smoothness, Value, range.MinLimit, range.MaxLimit);
}

/*********************************************************************************************************************

-FIELD-
Stops: Draws `IMAGE` output through a custom colour ramp.

The clamped value of each sample selects a colour from the gradient defined by the stops.  At least two stops are
required, or the setter fails with `ERR::InvalidValue`.

Setting stops replaces any named #ColourMap.  Set an empty array to clear the ramp and draw in greyscale.  `HEIGHT`
output ignores the ramp.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Stops(extCellStructureFX *Self, std::span<const GradientStop> &Value)
{
   if (auto error = set_colour_ramp_stops(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Threshold: Sets the raw cutoff for the structure preview.
Range: [0,1]

Used when #Mode is `STRUCTURE`. Values at or above the cutoff are included. Defaults to 0.5. The range is [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Threshold(extCellStructureFX *Self, double Value)
{
   const auto &range = glCellStructureParams[CS_THRESHOLD];
   return update_cellstructure_range(Self, Self->Threshold, Value, range.MinLimit, range.MaxLimit);
}

/*********************************************************************************************************************

-FIELD-
ThresholdSoftness: Sets the width of the transition around #Threshold.
Range: [0,1]

A positive value applies a smooth transition. At the default of 0, height output uses one binary sample
per pixel and image output averages four subpixel threshold samples. The range is [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_ThresholdSoftness(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->ThresholdSoftness, Value, 0, 1);
}

/*********************************************************************************************************************

-FIELD-
TileBlend: Blends Voronoi ownership with distance to the pavement edges.
Range: [0,1]

A value of 0, the default, uses #WindowNorm around the jittered seeds. A value of 1 follows the tiles. The range is
[0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_TileBlend(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->TileBlend, Value, 0, 1);
}

/*********************************************************************************************************************

-FIELD-
Tiling: Selects one of the 18 reference point-process presets.
Lookup: CST

Defaults to `REGULAR` (preset 0). Subdivision and relaxation belong to the preset.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Tiling(extCellStructureFX *Self, CST Value)
{
   if (int(Value) < 0 or int(Value) >= pf::PRESET_COUNT) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->Tiling, Value);
}

/*********************************************************************************************************************

-FIELD-
WarpAmplitude: Sets the initial amplitude of the reference turbulence.
Range: [0,16]

Displacements use normalised raster coordinates and four value-noise octaves. Defaults to 0. The range is [0, 16].
When #CellSize is set, the amplitude is measured in lattice units instead, so that the warp keeps its proportion to
the cells whatever the size of the filter region.  #WarpFrequency is always measured in cycles per lattice unit.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_WarpAmplitude(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->WarpAmplitude, Value, 0, 16);
}

/*********************************************************************************************************************

-FIELD-
WarpFrequency: Scales the input coordinates of the turbulence.
Range: [0,64]

The frequency is measured in cycles per lattice unit, so the turbulence follows the size of the cells.  Defaults to
0.75. The range is [0, 64].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_WarpFrequency(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->WarpFrequency, Value, 0, 64);
}

/*********************************************************************************************************************

-FIELD-
WarpGain: Multiplies the turbulence amplitude between successive octaves.
Range: [0,4]

Defaults to 0.4. The range is [0, 4].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_WarpGain(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->WarpGain, Value, 0, 4);
}

/*********************************************************************************************************************

-FIELD-
WindowArity: Controls the angular resolution of the cellular boundary.
Range: [1,10]

The number of sectors is 2 raised to the nearest integer arity. Defaults to 3. The range is [1, 10].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_WindowArity(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->WindowArity, Value, 1, 10);
}

/*********************************************************************************************************************

-FIELD-
WindowDecay: Controls the exponential falloff of the cellular window.
Range: [0,128]

Defaults to 1. A decay of 0 gives a linear profile from seed to boundary. The range is [0, 128].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_WindowDecay(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->WindowDecay, Value, 0, 128);
}

/*********************************************************************************************************************

-FIELD-
WindowNorm: Selects the distance norm used for window weights and ownership.
Range: [1,3]

The range from 1 to 3 passes through Manhattan, Euclidean and Chebyshev distances. Defaults to Euclidean. The range
is [1, 3].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_WindowNorm(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->WindowNorm, Value, 1, 3);
}

/*********************************************************************************************************************

-FIELD-
WindowShape: Selects the regular window and its footprint.
Lookup: CSW

Shape 0 divides the weighted sum by the sum of window weights. Shape 1, the default, omits this
normalisation. Shapes 2 and 3 use a triangle or a box. The footprint also scales feature decay.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_WindowShape(extCellStructureFX *Self, CSW Value)
{
   if (int(Value) < 0 or int(Value) > int(CSW::BOX)) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->WindowShape, Value);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

-END-

*********************************************************************************************************************/

ERR cellstructure_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &effect = (const extCellStructureFX &)Base;
   const auto &defaults = pf::glCellStructureDefaults;
   Element.Name = "xvg:feCellStructure";
   if (effect.Angle != 0) Element.attribute("angle", effect.Angle);
   if (effect.ShiftX != defaults.Transform.ShiftX) Element.attribute("shiftX", effect.ShiftX);
   if (effect.ShiftY != defaults.Transform.ShiftY) Element.attribute("shiftY", effect.ShiftY);
   if (effect.RescaleX != defaults.Transform.RescaleX) Element.attribute("rescaleX", effect.RescaleX);
   if (effect.Jitter != pf::DEFAULT_JITTER) Element.attribute("jitter", effect.Jitter);
   if (effect.CellularBlend != defaults.Window.Blend) Element.attribute("cellularBlend", effect.CellularBlend);
   if (effect.TileBlend != defaults.Window.TileBlend) Element.attribute("tileBlend", effect.TileBlend);
   if (effect.Smoothness != defaults.Window.Smoothness) Element.attribute("smoothness", effect.Smoothness);
   if (effect.WindowArity != defaults.Window.Arity) Element.attribute("windowArity", effect.WindowArity);
   if (effect.WindowNorm != defaults.Window.Norm) Element.attribute("windowNorm", effect.WindowNorm);
   if (effect.WindowDecay != defaults.Window.Decay) Element.attribute("windowDecay", effect.WindowDecay);
   if (effect.FeatureNorm != defaults.Feature.Norm) Element.attribute("featureNorm", effect.FeatureNorm);
   if (effect.FeatureCorrelation != defaults.Feature.Correlation) {
      Element.attribute("featureCorrelation", effect.FeatureCorrelation);
   }
   if (effect.FeatureAnisotropy != defaults.Feature.Anisotropy) {
      Element.attribute("featureAnisotropy", effect.FeatureAnisotropy);
   }
   if (effect.FeatureDecay != defaults.Feature.Decay) Element.attribute("featureDecay", effect.FeatureDecay);
   if (effect.FeatureDecayVariation != defaults.Feature.DecayVariation) {
      Element.attribute("featureDecayVariation", effect.FeatureDecayVariation);
   }
   if (effect.FeatureCycles != defaults.Feature.Frequency / 2) Element.attribute("featureCycles", effect.FeatureCycles);
   if (effect.FeatureInversion != 0) Element.attribute("featureInversion", effect.FeatureInversion);
   if (effect.FeatureThickness != defaults.Feature.Thickness) {
      Element.attribute("featureThickness", effect.FeatureThickness);
   }
   if (effect.FeatureCurvature != defaults.Feature.Curvature) {
      Element.attribute("featureCurvature", effect.FeatureCurvature);
   }
   if (effect.FeatureAngle != 0) Element.attribute("featureAngle", effect.FeatureAngle);
   if (effect.FeatureOrientation != 0) Element.attribute("featureOrientation", effect.FeatureOrientation);
   if (effect.CarrierPhase != 0) Element.attribute("carrierPhase", effect.CarrierPhase);
   if (effect.CarrierPhaseJitter != 0) Element.attribute("carrierPhaseJitter", effect.CarrierPhaseJitter);
   if (effect.WarpAmplitude != defaults.Transform.Turbulence) Element.attribute("warpAmplitude", effect.WarpAmplitude);
   if (effect.WarpGain != pf::DEFAULT_WARP_GAIN) Element.attribute("warpGain", effect.WarpGain);
   if (effect.WarpFrequency != defaults.Transform.NoiseFrequency) {
      Element.attribute("warpFrequency", effect.WarpFrequency);
   }
   if (effect.Threshold != 0.5) Element.attribute("threshold", effect.Threshold);
   if (effect.ThresholdSoftness != 0) Element.attribute("thresholdSoftness", effect.ThresholdSoftness);
   if (effect.FieldStrength != 1) Element.attribute("fieldStrength", effect.FieldStrength);
   if (effect.Resolution != defaults.Transform.Resolution) Element.attribute("resolution", effect.Resolution);
   if (effect.metric()) Element.attribute("cellSize", format_filter_xml_unit(Element, effect.CellSize));
   if (effect.FeatureMinKernels != defaults.Feature.MinKernels) {
      Element.attribute("featureMinKernels", effect.FeatureMinKernels);
   }
   if (effect.FeatureMaxKernels != defaults.Feature.MaxKernels) {
      Element.attribute("featureMaxKernels", effect.FeatureMaxKernels);
   }
   if (effect.PeriodX != 0 or effect.PeriodY != 0) {
      if (effect.PeriodX IS effect.PeriodY) Element.attribute("period", effect.PeriodX);
      else Element.attribute("period", Element.number(effect.PeriodX) + ' ' + Element.number(effect.PeriodY));
   }
   static constexpr std::string_view tilings[] = {
      "regular", "regular-subdivided", "regular-relaxed", "regular-subdivided-relaxed", "brick", "staggered",
      "irregular", "irregular-subdivided", "irregular-x", "irregular-x-subdivided", "cross-2",
      "cross-2-subdivided", "cross-3", "cross-3-subdivided", "bisquare", "bisquare-subdivided", "pavement",
      "pavement-subdivided"
   };
   if (effect.Tiling != CST(defaults.Points.Preset)) Element.attribute("tiling", tilings[int(effect.Tiling)]);
   static constexpr std::string_view shapes[] = {
      "normalised-exponential", "exponential", "triangle", "box"
   };
   if (effect.WindowShape != CSW(defaults.Window.Shape)) {
      Element.attribute("windowShape", shapes[int(effect.WindowShape)]);
   }
   static constexpr std::string_view mixtures[] = {
      "constant", "signed-gabor", "positive-gabor", "priority", "neighbour-max", "markov-placeholder",
      "reserved-placeholder"
   };
   if (effect.FeatureMixture != CSF(defaults.Feature.Mixture)) {
      Element.attribute("featureMixture", mixtures[int(effect.FeatureMixture)]);
   }
   static constexpr std::string_view modes[] = {
      "intensity", "structure", "cell-distance", "cell-id"
   };
   if (effect.Mode != CSM::INTENSITY) Element.attribute("mode", modes[int(effect.Mode)]);

   static constexpr std::string_view field_modes[] = { "none", "vector", "angle" };
   if (effect.FieldMode != GBF::NONE) Element.attribute("fieldMode", field_modes[int(effect.FieldMode)]);
   switch (effect.FieldChannel) {
      case MCH::RED: Element.attribute("fieldChannel", "red"); break;
      case MCH::GREEN: Element.attribute("fieldChannel", "green"); break;
      case MCH::BLUE: Element.attribute("fieldChannel", "blue"); break;
      case MCH::ALPHA: Element.attribute("fieldChannel", "alpha"); break;
      default: break;
   }
   if (effect.OutputMode IS FOM::HEIGHT) Element.attribute("xvg:outputMode", "height");

   return colour_ramp_xml(effect, Element);
}

//********************************************************************************************************************

#include "filter_cellstructure_def.c"

static const FieldArray clCellStructureFXFields[] = {
   { "ColourMap",              FDF_CPPSTRING|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_ColourMap },
   { "Stops",                  FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Stops, "GradientStop" },
   { "CellSize",               FDF_UNIT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_CellSize },
   { "Angle",                  FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Angle },
   { "ShiftX",                 FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_ShiftX },
   { "ShiftY",                 FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_ShiftY },
   { "RescaleX",               FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_RescaleX },
   { "Jitter",                 FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Jitter },
   { "CellularBlend",          FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_CellularBlend },
   { "TileBlend",              FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_TileBlend },
   { "Smoothness",             FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Smoothness },
   { "WindowArity",            FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_WindowArity },
   { "WindowNorm",             FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_WindowNorm },
   { "WindowDecay",            FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_WindowDecay },
   { "FeatureNorm",            FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureNorm },
   { "FeatureCorrelation",     FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureCorrelation },
   { "FeatureAnisotropy",      FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureAnisotropy },
   { "FeatureDecay",           FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureDecay },
   { "FeatureDecayVariation",  FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureDecayVariation },
   { "FeatureCycles",          FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureCycles },
   { "FeatureInversion",       FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureInversion },
   { "FeatureThickness",       FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureThickness },
   { "FeatureCurvature",       FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureCurvature },
   { "FeatureAngle",           FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureAngle },
   { "FeatureOrientation",     FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureOrientation },
   { "CarrierPhase",           FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_CarrierPhase },
   { "CarrierPhaseJitter",     FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_CarrierPhaseJitter },
   { "WarpAmplitude",          FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_WarpAmplitude },
   { "WarpGain",               FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_WarpGain },
   { "WarpFrequency",          FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_WarpFrequency },
   { "Threshold",              FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Threshold },
   { "ThresholdSoftness",      FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_ThresholdSoftness },
   { "FieldStrength",          FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FieldStrength },
   { "Resolution",             FDF_INT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Resolution },
   { "FeatureMinKernels",      FDF_INT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureMinKernels },
   { "FeatureMaxKernels",      FDF_INT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureMaxKernels },
   { "PeriodX",                FDF_INT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_PeriodX },
   { "PeriodY",                FDF_INT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_PeriodY },
   { "Tiling",                 FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Tiling, &clCellStructureFXCST },
   { "WindowShape",            FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_WindowShape, &clCellStructureFXCSW },
   { "FeatureMixture",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureMixture, &clCellStructureFXCSF },
   { "Mode",                   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Mode, &clCellStructureFXCSM },
   { "OutputMode",             FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_OutputMode, &clCellStructureFXFOM },
   { "FieldMode",              FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FieldMode, &clCellStructureFXGBF },
   { "FieldChannel",           FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FieldChannel, &clCellStructureFXMCH },
   { "FieldFilter",            FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, CELLSTRUCTUREFX_GET_FieldFilter, CELLSTRUCTUREFX_SET_FieldFilter, CLASSID::FILTEREFFECT },
   { "FieldType",              FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, CELLSTRUCTUREFX_GET_FieldType, CELLSTRUCTUREFX_SET_FieldType, &clCellStructureFXVSF },
   { "XMLDef",                 FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_cellstructurefx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::CELLSTRUCTUREFX),
      fl::Name("CellStructureFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clCellStructureFXActions),
      fl::Fields(clCellStructureFXFields),
      fl::Size(sizeof(extCellStructureFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************
// Account for the local pavement and for the distance turbulence can move the field lookup.

static std::pair<double, double> cellstructure_map_reach(const extFilterEffect *Base,
   const filter_render_context &Render, bool, bool StandardField)
{
   if (not StandardField) return {};

   const auto &fx = *(const extCellStructureFX *)Base;
   if (not fx.uses_field()) return {};

   primitive_frame frame;
   if (not frame.init(Render)) return {};
   const auto domain = frame.map(Render.FilterRegion);
   const auto to_scene = frame.transform(Render.ToScene);
   pf::raster_domain raster;
   if (not cellstructure_raster(fx, Render, frame, domain, to_scene, raster)) return {};
   const auto transform = fx.params().Transform;
   auto from_lattice = cellstructure_affine(domain, raster, transform, fx.periodic());
   if (not invert_filter_transform(from_lattice)) return {};
   from_lattice *= to_scene;
   constexpr double pavement_reach = 3; // The local search reaches a neighbouring tile in each direction.
   const double gain = fx.WarpGain;
   const double warp = fx.WarpAmplitude * (1 + gain + gain * gain + gain * gain * gain);

   // The warp is a fraction of the region, or for a metric lattice a number of lattice units.

   double warp_x = warp * domain.width(), warp_y = warp * domain.height();
   if (raster.Metric) {
      const auto extent = raster.extent();
      warp_x *= transform.Resolution / extent.X;
      warp_y *= transform.Resolution / extent.Y;
   }
   return {
      pavement_reach * (std::abs(from_lattice.sx) + std::abs(from_lattice.shx)) +
         warp_x * std::abs(to_scene.sx) + warp_y * std::abs(to_scene.shx) + 2,
      pavement_reach * (std::abs(from_lattice.shy) + std::abs(from_lattice.sy)) +
         warp_x * std::abs(to_scene.shy) + warp_y * std::abs(to_scene.sy) + 2
   };
}

//********************************************************************************************************************

filter_operation describe_cellstructurefx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::GENERATOR,
      .Sampling = [](const filter_step &Step) {
         const auto &fx = *(const extCellStructureFX *)Step.Effect;

         // Copies of a periodic feature read a standard field source at their canonical position in the first period,
         // even on a partial draw.

         const bool whole = fx.periodic() and fx.uses_field() and
            std::ranges::any_of(Step.Inputs, [](const auto &Input) {
               return (Input.Role IS filter_input_role::NAMED) and (Input.Source != VSF::NONE) and
                  (Input.Source != VSF::REFERENCE);
            });
         return filter_sampling { .EntireRegion = whole };
      },
      .Format = ((const extCellStructureFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8,
      .LocalCoordinates = true,
      .PointReach = cellstructure_map_reach
   };
}
