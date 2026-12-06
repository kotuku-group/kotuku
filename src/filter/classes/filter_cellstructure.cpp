/*********************************************************************************************************************

-CLASS-
CellStructureFX: Generates cellular stochastic structures such as stone, cobbles, scales, tissue, cracks and masonry.

CellStructureFX is a source effect that takes no input.  It implements the cellular point process texture basis
function (C-PPTBF) of Baldi, Allègre and Dischler (2023).  The plane is partitioned into rectangular tiles by a
procedural #Tiling, each tile holds one feature point, and each output sample combines a window around the cells of
nearby features with a kernel centred on each feature.  The result fills the primitive subregion, and every sample
depends only on its position in primitive units.  Clipped, partial and full redraws therefore produce identical
values.

The lattice is defined by #CellWidth and #CellHeight, positioned by #OriginX and #OriginY, and rotated by #Angle.
Percentages in these fields refer to the filter region, so `CellWidth = 12.5%` gives eight cells across it.  Every
tiling is scaled so that its tiles have a mean area of one lattice unit, and #Subdivision splits a seeded fraction of
the tiles into smaller ones for clustered, multi-scale cells.  Each feature lies #Jitter of the way from the centre
of its tile towards a seeded position inside it.

The cells are Voronoi cells of the features under a distance that #TileBlend morphs from Euclidean, which gives
organic polygons, to a tile distance that reproduces the rectangular tiles.  The cellular window is 1 at each
feature and falls to 0 on its cell boundary, and #Smoothness rounds the corners of the boundary.  The merging window
instead sums overlapping discs of radius #MergeRadius around every feature, and #CellularBlend interpolates from
merging blobs at 0 to separate cells at 1.  Each window is multiplied by a feature kernel whose sharpness, stretch,
orientation and centre are set by #FeatureFalloff, #FeatureAnisotropy, #FeatureAngle, #FeatureAngleJitter and
#FeatureJitter.  #WarpAmplitude displaces the whole pattern with fractal gradient noise.

To orient the kernels by an image, set #FieldMode to `VECTOR` or `ANGLE` and supply a direction field through
#FieldFilter or #FieldType.  The field is sampled once at the centre of each kernel and is blended with
#FeatureAngle by #FieldStrength, so that streaks can follow flow lines, contours or a hand-painted map.

#Mode selects the output.  `INTENSITY` is the continuous basis function, which peaks at 1 when #CellularBlend is 1.
`STRUCTURE` thresholds the intensity at #Threshold, with a smooth transition of width #ThresholdSoftness.
`CELL_DISTANCE` is the rounded radial distance within each cell, and `CELL_ID` is a seeded value that is constant
across each cell.  #PeriodX and #PeriodY make the pattern repeat after a whole number of macro-cells.

In `IMAGE` mode, values are clamped to [0, 1] and drawn as opaque greyscale, or through the colour ramp of
#ColourMap or #Stops.  Set #OutputMode to `HEIGHT` to produce an unclamped floating-point scalar field for numerical
inputs, such as the height map of an enhanced @LightingFX.

Greyscale output is written in the effect's colour space.  In a linear RGB filter, which is the SVG default, values
are therefore treated as linear light and appear brighter once they are converted for display.  Draw the effect in
an sRGB filter to display values directly.  Colour ramps are drawn as authored in either colour space.

Some combinations of fields can only be checked when the effect is drawn, because fields may be set in any order.
A period with an #Angle that is not a multiple of 360, an odd #PeriodY with the `BRICK` tiling and a #PeriodY that is
not a multiple of 3 with the `STAGGERED` tiling each cause the effect to draw nothing.  `Draw` then logs a warning
and returns `ERR::InvalidValue`.

At zero #ThresholdSoftness, `STRUCTURE` image output averages four threshold samples within each device pixel.
Height output uses a binary step at the pixel centre.  `CELL_ID` always samples at the pixel centre.

#CellularBlend, #Smoothness, #Threshold, #FeatureFalloff and #FeatureAnisotropy accept per-pixel parameter maps
through @FilterEffect.SetKey().  `IMAGE` output is cached unless a parameter map or direction field is in use.

SVG documents can use the effect with the `xvg:feCellStructure` element.  Refer to the @SVG class for its attributes.

-END-

Future work:

- SIMD vectorisation (SSE2/AVX2/NEON) of the inner neighbour distance loop (`d_c` and `w_m * f_i`).

- Optional Lloyd-relaxed Poisson-disk tilings (the 3 Gibbs tilings from Guehl et al. 2020 omitted from Baldi et al.'s
  differentiable subset).

- Multi-kernel / Gabor-in-cell feature functions from the full Guehl et al. (2020) PPTBF.

- Analytical screen-space prefiltering (MIP/footprint fade when `CellWidth`/`CellHeight` drops below ~2 device
  pixels) similar to `GaborFX`'s pixel filter.

- `CELL_CENTRE` / `VECTOR_F32` output mode exposing the vector from each pixel to its nearest feature point for
  downstream `LookupFX` or `DisplacementFX` effects.

*********************************************************************************************************************/

#include "../cell_structure.h"
#include "../filter_colour_ramp.h"
#include "flow_direction_field.h"

namespace cs = cell_structure;

static_assert((int(CST::REGULAR) IS int(cs::tiling::REGULAR)) and (int(CST::BISQUARE) IS int(cs::tiling::BISQUARE)));

// Each ring solves eight boundary rays against the neighbouring features, so 256 rings justify a second worker.

constexpr size_t RING_COST = 256;

// Orienting a macro-cell samples the direction field for each of its features, about twice the cost of a pixel.

constexpr size_t ORIENT_COST = 2 * PROCEDURAL_PIXEL_COST;
constexpr int CELLSTRUCTURE_MAX_PERIOD = 65536;

enum cellstructure_param : uint16_t { CS_BLEND, CS_SMOOTHNESS, CS_THRESHOLD, CS_FALLOFF, CS_ANISOTROPY };

static constexpr std::array glCellStructureParams {
   filter_param_desc { "CellularBlend", "cellularBlend", CS_BLEND,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "Smoothness", "smoothness", CS_SMOOTHNESS,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "Threshold", "threshold", CS_THRESHOLD,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "FeatureFalloff", "featureFalloff", CS_FALLOFF,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 10.0 },
   filter_param_desc { "FeatureAnisotropy", "featureAnisotropy", CS_ANISOTROPY,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 5.0 }
};

class extCellStructureFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::CELLSTRUCTUREFX;
   static constexpr CSTRING CLASS_NAME = "CellStructureFX";
   using create = kt::Create<extCellStructureFX>;

   // The exported fields are declared first, in the order of the field table, so that their offsets match it.
   // Eight-byte fields precede four-byte fields so that no padding is required between them.
   std::string ColourMap;
   kt::vector<GradientStop> Stops;
   int64_t Seed = 0;
   Unit CellWidth = Unit(0.125, FD_SCALED);
   Unit CellHeight = Unit(0.125, FD_SCALED);
   Unit OriginX = Unit(0.0);
   Unit OriginY = Unit(0.0);
   double Angle = 0;
   double Subdivision = 0;
   double Jitter = 0.5;
   double CellularBlend = 1.0;
   double TileBlend = 0;
   double Smoothness = 0;
   double MergeRadius = 1.0;
   double FeatureFalloff = 1.0;
   double FeatureAnisotropy = 0;
   double FeatureAngle = 0;
   double FeatureAngleJitter = 0;
   double FeatureJitter = 0;
   double WarpAmplitude = 0;
   double Threshold = 0.5;
   double ThresholdSoftness = 0;
   double FieldStrength = 1;
   CST Tiling = CST::REGULAR;
   CSM Mode = CSM::INTENSITY;
   int WarpOctaves = 4;
   int PeriodX = 0;
   int PeriodY = 0;
   FOM OutputMode = FOM::IMAGE;
   GBF FieldMode = GBF::NONE;
   MCH FieldChannel = MCH::LUMINANCE;

   // Private draw state starts here.

   filter_named_input FieldInput { "Field", { .Kind = filter_input_kind::VECTOR_MAP, .ContributesRegion = false,
      .Optional = true, .XChannel = filter_map_channel::RED, .YChannel = filter_map_channel::GREEN,
      .Interpolation = filter_interpolation::BILINEAR, .Edge = FEM::CLAMP, .WholeProducer = true } };

   filter_effect_extension Extension {
      .Inputs = { &FieldInput, 1 },
      .Active = [](const extFilterEffect *Effect, size_t) {
         return ((const extCellStructureFX *)Effect)->FieldMode != GBF::NONE;
      },
      .Params = glCellStructureParams
   };

   std::unique_ptr<GradientColours> Colours;
   objBitmap *Bitmap = nullptr;
   bool Dirty = true;
   agg::trans_affine CacheTransform;
   TClipRectangle<double> CacheRegion = {};
   TClipRectangle<double> CacheDomain = {};
   VCS CacheColourSpace = VCS::INHERIT;

   cs::parameters params() const {
      cs::output output = cs::output::INTENSITY;
      if (Mode IS CSM::CELL_DISTANCE) output = cs::output::CELL_DISTANCE;
      else if (Mode IS CSM::CELL_ID) output = cs::output::CELL_ID;

      return {
         .Tiling             = cs::tiling(int(Tiling)),
         .Seed               = uint64_t(Seed),
         .PeriodX            = PeriodX,
         .PeriodY            = PeriodY,
         .WarpOctaves        = WarpOctaves,
         .Subdivision        = Subdivision,
         .Jitter             = Jitter,
         .TileBlend          = TileBlend,
         .Smoothness         = Smoothness,
         .CellularBlend      = CellularBlend,
         .MergeRadius        = MergeRadius,
         .FeatureFalloff     = FeatureFalloff,
         .FeatureAnisotropy  = FeatureAnisotropy,
         .FeatureAngle       = FeatureAngle,
         .FeatureAngleJitter = FeatureAngleJitter,
         .FeatureJitter      = FeatureJitter,
         .WarpAmplitude      = WarpAmplitude,
         .Output             = output
      };
   }

   extCellStructureFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::NONE;
      FilterExtension = &Extension;
   }

   ~extCellStructureFX() {
      if (Bitmap) FreeResource(Bitmap);
   }
};

//********************************************************************************************************************
// Builds the transform from primitive units to lattice units.  Domain is the filter region in primitive units.
// Returns ERR::NothingDone if the domain collapses a percentage cell size to zero.

static ERR cellstructure_lattice_transform(const extCellStructureFX *Self, const TClipRectangle<double> &Domain,
   double Angle, agg::trans_affine &Lattice)
{
   const double width = Domain.width(), height = Domain.height();

   const double cell_width = resolve_unit(Self->CellWidth, width);
   const double cell_height = resolve_unit(Self->CellHeight, height);
   const double origin_x = Domain.left + resolve_unit(Self->OriginX, width);
   const double origin_y = Domain.top + resolve_unit(Self->OriginY, height);
   if ((not std::isfinite(cell_width)) or (not std::isfinite(cell_height)) or (not std::isfinite(origin_x)) or
       (not std::isfinite(origin_y))) return ERR::InvalidValue;
   if ((cell_width <= 0) or (cell_height <= 0)) return ERR::NothingDone;

   Lattice.reset();
   Lattice.translate(-origin_x, -origin_y);
   if (Angle != 0) Lattice.rotate(-Angle * agg::pi / 180.0);
   Lattice.scale(1.0 / cell_width, 1.0 / cell_height);
   return finite_transform(Lattice) ? ERR::Okay : ERR::InvalidValue;
}

//********************************************************************************************************************
// Checks the combinations of fields that individual setters cannot, because fields may be set in any order.

static ERR validate_cellstructure(const extCellStructureFX *Self, double Angle)
{
   kt::Log log("CellStructureFX");

   if (((Self->PeriodX > 0) or (Self->PeriodY > 0)) and (Angle != 0)) {
      log.warning("#%d: A periodic pattern cannot be rotated.", Self->UID);
      return ERR::InvalidValue;
   }

   if (not cs::compatible_period(Self->params())) {
      log.warning("#%d: PeriodY must be a multiple of %d for this tiling.", Self->UID,
         (Self->Tiling IS CST::BRICK) ? 2 : 3);
      return ERR::InvalidValue;
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Converts an intensity to a structure map, with a Hermite transition of width Softness centred on Threshold.

static double structure_value(double Value, double Threshold, double Softness)
{
   if (Softness <= 0) return (Value >= Threshold) ? 1.0 : 0.0;
   const double t = std::clamp((Value - Threshold) / Softness + 0.5, 0.0, 1.0);
   return t * t * (3.0 - 2.0 * t);
}

//********************************************************************************************************************
// True if the direction field can change the output.  The kernel orientation only matters to outputs that use the
// kernel, when the kernel is both stretched and not flat.

static bool cellstructure_steered(const extCellStructureFX *Self)
{
   if ((Self->FieldMode IS GBF::NONE) or (Self->FieldStrength <= 0)) return false;
   if ((Self->Mode != CSM::INTENSITY) and (Self->Mode != CSM::STRUCTURE)) return false;
   const bool stretched = (Self->FeatureAnisotropy > 0) or active_filter_param(Self, CS_ANISOTROPY);
   const bool shaped = (Self->FeatureFalloff > 0) or active_filter_param(Self, CS_FALLOFF);
   return stretched and shaped;
}

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.

Draw fails with `ERR::InvalidValue` if a periodic pattern is rotated, or if #PeriodY does not suit the `BRICK` or
`STAGGERED` tiling.  It fails with `ERR::OutOfRange` and logs a warning if the drawn area needs more than 2^18
macro-cells or 2^20 features, or lies so far from the lattice origin that cell positions are no longer exact.  Cells
that are very small relative to a large drawn area can exceed these limits.  Draw fails with `ERR::FieldNotSet` if
#FieldMode is set without a field source.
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

   const double angle = std::fmod(Self->Angle, 360.0);
   if (auto error = validate_cellstructure(Self, angle); error != ERR::Okay) return error;

   if (Self->FieldMode != GBF::NONE) {
      const auto input = planned_named_input(Self, "Field");
      if ((not input) or (input->Source IS VSF::NONE)) return log.warning(ERR::FieldNotSet);
   }

   const auto &render = *Self->Filter->Render;
   const auto clip = render.scratch_clip();
   const int width = clip.right;
   const int height = clip.bottom;
   if ((width <= 0) or (height <= 0)) return ERR::Okay;

   // Express the primitive subregion, the filter region and the inverse sampling transform in primitiveUnits.

   primitive_frame frame;
   if (not frame.init(render)) return ERR::Okay;
   const auto region = frame.map(step->Subregion);
   const auto domain = frame.map(render.FilterRegion);

   auto sampling = frame.transform(render.Transform);
   TClipRectangle<double> samples = { filter_pixel_centre(0), filter_pixel_centre(0),
      filter_pixel_centre(width - 1), filter_pixel_centre(height - 1) };
   if ((not finite_region(region)) or (not finite_region(domain)) or (not invert_filter_transform(sampling)) or
       (not transform_filter_region(samples, sampling))) return ERR::InvalidValue;

   // Only pixel centres inside both the processing bitmap and the primitive can reach the lattice.

   if ((not region.valid()) or (samples.right < region.left) or (samples.bottom < region.top) or
       (samples.left >= region.right) or (samples.top >= region.bottom)) return ERR::Okay;
   samples.shrinking(region);

   agg::trans_affine lattice;
   if (auto error = cellstructure_lattice_transform(Self, domain, angle, lattice); error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
   }

   // The lattice bounds of the sampled area vary with the clip, but the anchor at the corner of the filter region
   // does not.  Building every lattice about the same anchor makes partial redraws match full ones exactly.

   cs::point min { std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity() };
   cs::point max { -min.X, -min.Y };
   for (auto [x, y] : { std::pair(samples.left, samples.top), std::pair(samples.right, samples.top),
         std::pair(samples.left, samples.bottom), std::pair(samples.right, samples.bottom) }) {
      lattice.transform(&x, &y);
      min = { std::min(min.X, x), std::min(min.Y, y) };
      max = { std::max(max.X, x), std::max(max.Y, y) };
   }

   // Rotate the four subpixel taps in device space, then carry their footprint into the lattice bounds.
   const bool structure = Self->Mode IS CSM::STRUCTURE;
   const bool antialias = structure and (not scalar) and (Self->ThresholdSoftness IS 0);
   std::array<cs::point, 4> taps {{ { -0.375, -0.125 }, { 0.125, -0.375 }, { 0.375, 0.125 }, { -0.125, 0.375 } }};
   if (antialias) {
      cs::point pad {};
      for (auto &tap : taps) {
         sampling.transform_2x2(&tap.X, &tap.Y);
         lattice.transform_2x2(&tap.X, &tap.Y);
         pad = { std::max(pad.X, std::abs(tap.X)), std::max(pad.Y, std::abs(tap.Y)) };
      }
      min = min - pad;
      max = max + pad;
   }

   cs::point anchor { domain.left, domain.top };
   lattice.transform(&anchor.X, &anchor.Y);
   const double extent = std::max({ std::abs(min.X), std::abs(min.Y), std::abs(max.X), std::abs(max.Y),
      std::abs(anchor.X), std::abs(anchor.Y) });
   if (not (extent < cs::MAX_COORDINATE)) {
      log.warning("#%d: The drawn area lies too far from the lattice origin.", Self->UID);
      return ERR::OutOfRange;
   }

   const bool mapped = has_param_maps(Self);
   std::array<filter_param_sampler, glCellStructureParams.size()> maps;
   if (mapped) {
      const std::array constants { Self->CellularBlend, Self->Smoothness, Self->Threshold, Self->FeatureFalloff,
         Self->FeatureAnisotropy };
      for (const auto &desc : glCellStructureParams) {
         if (auto error = prepare_param_sampler(Self, desc.ParamID, constants[desc.ParamID], maps[desc.ParamID]);
             error != ERR::Okay) return error;
      }
      Self->Dirty = true;
   }

   // The direction field is drawn by another effect, so the cached image cannot detect changes to it.

   const bool steered = cellstructure_steered(Self);
   filter_map_view field_map;
   flow_direction_field field;
   if (steered) {
      if (auto error = get_filter_map(Self, "Field", field_map); error != ERR::Okay) return error;
      if (not field_map.Source.Data) return ERR::InvalidState;
      field.Map = &field_map;
      field.ToScene = frame.transform(render.ToScene);
      field.Angle = Self->FieldMode IS GBF::ANGLE;
      field.Encoded = field_map.Source.Format IS filter_surface_format::RGBA8;
   }

   objBitmap *dest_bitmap = Self->Target;
   const bool use_cache = (not scalar) and (not mapped) and (not steered);

   if (use_cache) {
      if (auto error = prepare_cache_bitmap(Self->Bitmap, "cellstructure_bmp", width, height, Self->Dirty);
          error != ERR::Okay) return error;

      if ((not Self->CacheTransform.is_equal(sampling, 0.0)) or (Self->CacheColourSpace != effect_colour_space(Self)) or
          (Self->CacheRegion.as_array() != region.as_array()) or (Self->CacheDomain.as_array() != domain.as_array())) {
         Self->Dirty = true;
      }

      if (not Self->Dirty) return gfx::CopyArea(Self->Bitmap, Self->Target, BAF::NIL, 0, 0, width, height, 0, 0);
      dest_bitmap = Self->Bitmap;
   }

   // Generate the features around the sampled area in scratch storage, then their boundary rings in parallel.

   cs::lattice grid;
   ERR alloc_error = ERR::Okay;
   auto allocate = [&](size_t Count, auto *&Data) {
      alloc_error = get_filter_scratch(Self, Count, Data);
      return alloc_error IS ERR::Okay;
   };

   if (not grid.build(Self->params(), min, max, anchor, allocate, maps[CS_BLEND].Bound, maps[CS_SMOOTHNESS].Bound)) {
      if (alloc_error != ERR::Okay) return alloc_error;
      log.warning("#%d: The lattice exceeds its precision or size limits (%d macro-cells, %d features).", Self->UID,
         int(cs::MAX_MACRO_CELLS), int(cs::MAX_FEATURES));
      return ERR::OutOfRange;
   }

   filter_rows(1, 0, int(grid.Rings.size()), [&grid](int Start, int End) {
      grid.make_rings(size_t(Start), size_t(End));
   }, RING_COST);

   if (steered) {
      // Kernel coordinates are lattice offsets divided by the half-extents of the tile.  The base direction is
      // carried into primitive coordinates, blended with the field there, and the result is carried back.

      auto to_primitive = lattice;
      to_primitive.invert();
      const cs::point origin { double(grid.OriginX) * grid.Scale, double(grid.OriginY) * grid.Scale };
      const double base = std::remainder(Self->FeatureAngle, 360.0) * agg::pi / 180.0;
      const cs::point base_unit { std::cos(base), std::sin(base) };
      const double strength = Self->FieldStrength;

      filter_rows(grid.Width, 0, grid.Height, [&](int Start, int End) {
         grid.orient(Start, End, [&](const cs::feature &F, cs::point Centre) {
            double bx = base_unit.X * F.Half.X, by = base_unit.Y * F.Half.Y;
            to_primitive.transform_2x2(&bx, &by);
            double px = Centre.X + origin.X, py = Centre.Y + origin.Y;
            to_primitive.transform(&px, &py);
            const auto direction = field(px, py, flow_base_direction(std::atan2(by, bx)), strength);
            double lx = direction.X, ly = direction.Y;
            lattice.transform_2x2(&lx, &ly);
            return cs::point { lx / F.Half.X, ly / F.Half.Y };
         });
      }, ORIENT_COST);
   }

   const bool linear_rgb = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   const auto colours = Self->Colours.get();
   const int origin_x = render.VectorClip.left, origin_y = render.VectorClip.top;
   const double threshold = Self->Threshold;
   const double softness = Self->ThresholdSoftness;

   filter_rows(width, 0, height, [=, &grid, &maps](int Start, int End) {
      // Calls WritePixel(X, Y, Covered, Value) for each pixel in the band.  Value is meaningless when uncovered.
      auto draw_band = [&](auto WritePixel) {
         for (int y=Start; y < End; ++y) {
            for (int x=0; x < width; ++x) {
               double px, py;
               map_filter_pixel_centre(sampling, x, y, px, py);
               const bool covered = (px >= region.left) and (px < region.right) and
                  (py >= region.top) and (py < region.bottom);
               double value = 0;
               if (covered) {
                  lattice.transform(&px, &py);
                  const cs::point q { px, py };
                  auto controls = grid.Controls;
                  double cutoff = threshold;
                  if (mapped) {
                     const int sx = origin_x + x, sy = origin_y + y;
                     controls.CellularBlend = maps[CS_BLEND].sample_pixel(sx, sy);
                     controls.Smoothness = maps[CS_SMOOTHNESS].sample_pixel(sx, sy);
                     controls.FeatureFalloff = maps[CS_FALLOFF].sample_pixel(sx, sy);
                     if (maps[CS_ANISOTROPY].Bound) {
                        controls.Stretch = std::exp2(-maps[CS_ANISOTROPY].sample_pixel(sx, sy));
                     }
                     cutoff = maps[CS_THRESHOLD].sample_pixel(sx, sy);
                  }

                  if (antialias) {
                     for (auto tap : taps) {
                        if (grid.sample(q + tap, controls) >= cutoff) value += 0.25;
                     }
                  }
                  else {
                     value = grid.sample(q, controls);
                     if (structure) value = structure_value(value, cutoff, softness);
                  }
               }
               WritePixel(x, y, covered, value);
            }
         }
      };

      if (scalar) {
         draw_band([&](int X, int Y, bool Covered, double Value) {
            auto row = heights + std::ptrdiff_t(Y) * (layout.Stride / sizeof(float));
            row[X] = Covered ? float(Value) : 0.0f;
         });
      }
      else {
         const uint8_t a = dest_bitmap->ColourFormat->AlphaPos>>3;
         const uint8_t r = dest_bitmap->ColourFormat->RedPos>>3;
         const uint8_t g = dest_bitmap->ColourFormat->GreenPos>>3;
         const uint8_t b = dest_bitmap->ColourFormat->BluePos>>3;
         draw_band([&](int X, int Y, bool Covered, double Value) {
            auto pixel = dest_bitmap->Data + std::ptrdiff_t(Y) * dest_bitmap->LineWidth + std::ptrdiff_t(X) * 4;
            if (not Covered) {
               pixel[r] = pixel[g] = pixel[b] = pixel[a] = 0;
               return;
            }

            if (colours) write_colour_ramp_pixel(*colours, Value, pixel, r, g, b, a);
            else {
               const auto level = uint8_t(std::lround(std::clamp(Value, 0.0, 1.0) * 255.0));
               pixel[r] = pixel[g] = pixel[b] = linear_rgb ? glLinearRGB.invert(level) : level;
               pixel[a] = 255;
            }
         });
      }
   }, PROCEDURAL_PIXEL_COST);

   if (not use_cache) return ERR::Okay;

   Self->CacheTransform = sampling;
   Self->CacheRegion = region;
   Self->CacheDomain = domain;
   Self->CacheColourSpace = effect_colour_space(Self);
   Self->Dirty = false;
   return gfx::CopyArea(Self->Bitmap, Self->Target, BAF::NIL, 0, 0, width, height, 0, 0);
}

//********************************************************************************************************************
// Field updates invalidate the cached image and notify the scene only when the value changes.

static void cellstructure_modified(extCellStructureFX *Self)
{
   Self->Dirty = true;
   effect_modified(Self);
}

// Changes that alter which inputs the effect reads also require the filter to be planned again.

static void cellstructure_graph_modified(extCellStructureFX *Self)
{
   if (Self->Filter) Self->Filter->GraphRevision++;
   cellstructure_modified(Self);
}

template <class T> static ERR update_cellstructure(extCellStructureFX *Self, T &Field, T Value)
{
   if (Field != Value) {
      Field = Value;
      cellstructure_modified(Self);
   }
   return ERR::Okay;
}

static ERR update_cellstructure_range(extCellStructureFX *Self, double &Field, double Value, double Min, double Max)
{
   if (not std::isfinite(Value)) return kt::Log().warning(ERR::InvalidValue);
   if ((Value < Min) or (Value > Max)) return kt::Log().warning(ERR::OutOfRange);
   return update_cellstructure(Self, Field, Value);
}

static ERR update_cellstructure_unit(extCellStructureFX *Self, Unit &Field, const Unit &Value, bool Positive)
{
   if (not std::isfinite(Value.Value)) return kt::Log().warning(ERR::InvalidValue);
   if (Positive and (Value.Value <= 0)) return kt::Log().warning(ERR::OutOfRange);
   if ((Field.Value != Value.Value) or (Field.scaled() != Value.scaled())) {
      Field = Unit(Value.Value, Value.scaled() ? FD_SCALED : 0);
      cellstructure_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Angle: Rotates the lattice clockwise about its origin, in degrees.

The rotation is applied about the point given by #OriginX and #OriginY.  The value must be finite and defaults to 0.
A periodic pattern cannot be rotated: if #PeriodX or #PeriodY is set, the Angle must be a multiple of 360 or the
effect will fail to draw.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Angle(extCellStructureFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_cellstructure(Self, Self->Angle, Value);
}

/*********************************************************************************************************************

-FIELD-
CellHeight: The height of one lattice unit.

The value must be finite and greater than zero.  A percentage refers to the height of the filter region.  The
default is 12.5%, which gives eight rows of unit tiles within the filter region.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_CellHeight(extCellStructureFX *Self, Unit &Value)
{
   return update_cellstructure_unit(Self, Self->CellHeight, Value, true);
}

/*********************************************************************************************************************

-FIELD-
CellWidth: The width of one lattice unit.

The value must be finite and greater than zero.  A percentage refers to the width of the filter region.  The default
is 12.5%, which gives eight columns of unit tiles within the filter region.  Every #Tiling has a mean tile area of
one lattice unit, so changing the tiling preserves the density of cells.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_CellWidth(extCellStructureFX *Self, Unit &Value)
{
   return update_cellstructure_unit(Self, Self->CellWidth, Value, true);
}

/*********************************************************************************************************************

-FIELD-
CellularBlend: Interpolates from merging blobs (0) to separate cells (1).

At 1, the default, each sample takes the cellular window of the cell that contains it, which is 1 at the feature and
0 on the cell boundary.  At 0, each sample sums the merging windows of every feature within #MergeRadius, so that
neighbouring features coalesce into blobs and networks.  The value must lie in the range [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_CellularBlend(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->CellularBlend, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
ColourMap: Draws `IMAGE` output through a pre-defined colour ramp.

The clamped value of each sample selects a colour from the named colourmap, from the first colour at 0 to the last at
1.  The following colourmaps from the matplotlib and seaborn projects are supported: `cmap:crest`, `cmap:flare`,
`cmap:icefire`, `cmap:inferno`, `cmap:magma`, `cmap:mako`, `cmap:plasma`, `cmap:rocket`, `cmap:viridis`.

Setting a colourmap replaces custom #Stops.  Set an empty string to clear the ramp and draw in greyscale.  `HEIGHT`
output ignores the ramp.  Unknown names fail with `ERR::NotFound`.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_ColourMap(extCellStructureFX *Self, const std::string_view &Value)
{
   if (auto error = set_colour_ramp_map(*Self, Value); error != ERR::Okay) return error;
   cellstructure_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FeatureAngle: The base orientation of the feature kernels, in degrees clockwise.

The orientation is relative to the lattice, so it turns with #Angle.  It only has a visible effect when
#FeatureAnisotropy stretches the kernels.  The value must be finite and defaults to 0.  A direction field set
through #FieldMode is blended with it by #FieldStrength.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureAngle(extCellStructureFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_cellstructure(Self, Self->FeatureAngle, Value);
}

/*********************************************************************************************************************

-FIELD-
FeatureAngleJitter: The maximum seeded deviation of each kernel from #FeatureAngle, in degrees.

Each feature turns its kernel by a seeded angle of up to this value in either direction.  The value must lie in the
range [0, 90] and defaults to 0.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureAngleJitter(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FeatureAngleJitter, Value, 0.0, 90.0);
}

/*********************************************************************************************************************

-FIELD-
FeatureAnisotropy: Stretches the feature kernels along #FeatureAngle.

The kernel is stretched by a factor of 2^FeatureAnisotropy across its orientation, which turns round peaks into
streaks for flakes, grain and fibres.  The value must lie in the range [0, 5] and defaults to 0, which leaves the
kernels isotropic.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureAnisotropy(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FeatureAnisotropy, Value, 0.0, 5.0);
}

/*********************************************************************************************************************

-FIELD-
FeatureFalloff: The sharpness of the feature kernels.

Each kernel is `exp(-(FeatureFalloff / MergeRadius) * d)`, where `d` is the distance from the kernel centre measured
relative to the size of its tile.  Higher values concentrate each cell's intensity around its centre.  The value must
lie in the range [0, 10] and defaults to 1.  A value of 0 gives a flat kernel, which leaves only the windows.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureFalloff(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FeatureFalloff, Value, 0.0, 10.0);
}

/*********************************************************************************************************************

-FIELD-
FeatureJitter: Moves each kernel centre away from its feature point.

At 0, the default, each kernel is centred on the feature point of its cell.  Higher values move the centre towards an
independently seeded position within the tile, so that the brightest point of a cell no longer coincides with the
centre of its window.  The value must lie in the range [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FeatureJitter(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FeatureJitter, Value, 0.0, 1.0);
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

The field is sampled at kernel centres.  A kernel can reach the drawn area from a centre that lies several cells
outside it, and samples beyond the edge of the producer read its clamped edge.  The field does not contribute to the
default primitive subregion.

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

The field is read once at the centre of each kernel and takes the place of #FeatureAngle, which it is blended with by
#FieldStrength.  As with #FeatureAngle, kernels are stretched across the field direction, so a gradient field gives
streaks that follow its contours.  Field directions are measured in primitive coordinates and do not turn with
#Angle.  They are converted to the frame of each tile in the same way as #FeatureAngle, so a uniform field over an
unrotated lattice of square tiles matches a #FeatureAngle of the same direction.  #FeatureAngleJitter is still added
to every kernel.  Copies of a feature in a periodic pattern read the field at the position of the original copy, in
the first period after the lattice origin, so the pattern remains periodic.

The field only changes `INTENSITY` and `STRUCTURE` output, and only where #FeatureAnisotropy stretches the kernels.
It is not read in other cases.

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
FieldStrength: Blends the field direction with the base #FeatureAngle.

A value of 1, the default, follows the field, and 0 ignores it and gives the uniform orientation of #FeatureAngle.
The value must lie in the range [0, 1].

Intermediate values add the field to the base direction in proportion to the field's local strength.  A `VECTOR`
field pulls in proportion to its length, so a unit vector pulls as strongly as the base direction.  Angles read in
`ANGLE` mode are unit vectors.  Where a vector field has no length, kernels keep the base direction.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_FieldStrength(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->FieldStrength, Value, 0.0, 1.0);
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
Jitter: Moves each feature point from the centre of its tile towards a seeded position inside it.

A value of 0 places every feature at the centre of its tile.  A value of 1 moves it to a seeded position that stays at
least a tenth of the tile's half-extent from every edge.  The value must lie in the range [0, 1] and defaults to 0.5.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Jitter(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->Jitter, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
MergeRadius: The radius of the merging windows, in lattice units.

Each feature contributes a merging window that falls from 1 at the feature point to exactly 0 at this radius.  Larger
radii make neighbouring features coalesce further when #CellularBlend is below 1.  The radius also scales the
#FeatureFalloff.  The value must lie in the range [0.1, 4] and defaults to 1.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_MergeRadius(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->MergeRadius, Value, 0.1, 4.0);
}

/*********************************************************************************************************************

-FIELD-
Mode: Selects the output derived from the cellular structure.
Lookup: CSM

`INTENSITY`, the default, gives the continuous basis function.  It lies in [0, 1] when #CellularBlend is 1 and peaks
at 1 on each feature point when #FeatureJitter is 0; overlapping merging windows can exceed 1.  `STRUCTURE`
thresholds the intensity at #Threshold to give 0 or 1, with a smooth transition of width #ThresholdSoftness.

`CELL_DISTANCE` gives the normalised radial distance within each cell, rounded by #Smoothness.  It is 1 on each
feature point and 0 on the cell boundary, independently of #CellularBlend and the feature kernel.  `CELL_ID` gives
each cell a seeded value in [0, 1) that is constant across the cell, which suits per-cell colouring.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Mode(extCellStructureFX *Self, CSM Value)
{
   if ((int(Value) < int(CSM::INTENSITY)) or (int(Value) > int(CSM::CELL_ID))) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->Mode, Value);
}

/*********************************************************************************************************************

-FIELD-
OriginX: The horizontal origin of the lattice, relative to the left edge of the filter region.

A percentage refers to the width of the filter region.  The value must be finite and defaults to 0.  Moving the
origin translates the pattern without changing it, and #Angle rotates the lattice about this point.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_OriginX(extCellStructureFX *Self, Unit &Value)
{
   return update_cellstructure_unit(Self, Self->OriginX, Value, false);
}

/*********************************************************************************************************************

-FIELD-
OriginY: The vertical origin of the lattice, relative to the top edge of the filter region.

A percentage refers to the height of the filter region.  The value must be finite and defaults to 0.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_OriginY(extCellStructureFX *Self, Unit &Value)
{
   return update_cellstructure_unit(Self, Self->OriginY, Value, false);
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects an image or a floating-point scalar result.
Lookup: FOM

`IMAGE`, the default, draws clamped greyscale or colour-mapped pixels.  `HEIGHT` writes the unclamped field values
to a scalar surface for numerical inputs and ignores the colour ramp.  A height cannot be the final result of a
filter, so a `HEIGHT` effect must be read by a later effect.  `NATIVE` is unsupported.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_OutputMode(extCellStructureFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::HEIGHT)) return ERR::OutOfRange;

   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      Self->Extension.Format = (Value IS FOM::HEIGHT) ?
         filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8;
      if (Self->Filter) Self->Filter->GraphRevision++;
      cellstructure_modified(Self);
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
PeriodX: Repeats the pattern horizontally after this number of macro-cells.

A macro-cell is the repeating unit of the #Tiling.  It measures one lattice unit for the rectangular tilings, and
2&radic;2, 2&radic;3 and &radic;10 lattice units for `CROSS_2`, `CROSS_3` and `BISQUARE`.  The value must lie in the
range [0, 65536], and 0, the default, disables horizontal repetition.  The warp of #WarpAmplitude repeats with the
same period, so a warped pattern still tiles seamlessly.  A periodic pattern cannot be rotated.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_PeriodX(extCellStructureFX *Self, int Value)
{
   if ((Value < 0) or (Value > CELLSTRUCTURE_MAX_PERIOD)) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->PeriodX, Value);
}

/*********************************************************************************************************************

-FIELD-
PeriodY: Repeats the pattern vertically after this number of macro-cells.

The value must lie in the range [0, 65536], and 0, the default, disables vertical repetition.  The `BRICK` tiling
requires an even period and the `STAGGERED` tiling a multiple of 3, or the effect will fail to draw.  See #PeriodX.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_PeriodY(extCellStructureFX *Self, int Value)
{
   if ((Value < 0) or (Value > CELLSTRUCTURE_MAX_PERIOD)) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->PeriodY, Value);
}

/*********************************************************************************************************************

-FIELD-
Seed: Selects the tiles, subdivisions, feature positions, orientations, cell values and warp.

Any 64-bit value is accepted, including 0, which is the default.  The same seed always produces the same pattern.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Seed(extCellStructureFX *Self, int64_t Value)
{
   return update_cellstructure(Self, Self->Seed, Value);
}

/*********************************************************************************************************************

-FIELD-
Smoothness: Rounds the corners of the cellular windows.

At 0, the default, the cellular window follows the exact polygonal boundary of each cell.  At 1, the boundary is
replaced by quadratic B&eacute;zier arcs through eight points on it, which softens polygons into pebbles, droplets
and biological cells.  Intermediate values blend the two.  The value must lie in the range [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Smoothness(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->Smoothness, Value, 0.0, 1.0);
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
   cellstructure_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Subdivision: The probability that a tile splits into smaller tiles.

Each tile draws a seeded value and splits when it is below Subdivision.  Near-square tiles split into four and
elongated tiles into two, which produces clustered, multi-scale cells.  The value must lie in the range [0, 1] and
defaults to 0.  A value of 0.5 reproduces the clustered tilings of Baldi et al.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Subdivision(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->Subdivision, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Threshold: The intensity at which `STRUCTURE` output changes from 0 to 1.

The value must lie in the range [0, 1] and defaults to 0.5.  Lower thresholds enlarge the cells of the structure map.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Threshold(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->Threshold, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
ThresholdSoftness: The width of the transition around #Threshold in `STRUCTURE` output.

A positive value replaces the hard step with a Hermite transition from `Threshold - ThresholdSoftness / 2` to
`Threshold + ThresholdSoftness / 2`.  The value must lie in the range [0, 1] and defaults to 0.
At zero softness, `IMAGE` averages four binary samples per pixel and `HEIGHT` returns a single binary sample.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_ThresholdSoftness(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->ThresholdSoftness, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
TileBlend: Morphs the cells from Voronoi polygons (0) to the rectangular tiles (1).

At 0, the default, cells are the Euclidean Voronoi cells of the feature points.  At 1, each cell is the tile that holds
its feature point, which gives masonry, paving and parquet.  Intermediate values blend the two distances, which is
slower to draw unless #Smoothness is 1.  The value must lie in the range [0, 1].

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_TileBlend(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->TileBlend, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Tiling: Selects the procedural tiling that positions the feature points.
Lookup: CST

`REGULAR` is a square grid, `BRICK` offsets alternate rows by half a tile and `STAGGERED` offsets rows by successive
thirds.  `IRREGULAR` varies both the row heights and the column widths, and `IRREGULAR_X` varies only the column
widths, as in coursed ashlar.  `CROSS_2` and `CROSS_3` interlock horizontal and vertical bars with 2:1 and 3:1
aspect ratios, as in herringbone parquet.  `BISQUARE` is the Pythagorean tiling of large and small squares.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_Tiling(extCellStructureFX *Self, CST Value)
{
   if ((int(Value) < int(CST::REGULAR)) or (int(Value) > int(CST::BISQUARE))) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->Tiling, Value);
}

/*********************************************************************************************************************

-FIELD-
WarpAmplitude: Displaces the pattern with fractal gradient noise, in lattice units.

Each sample is displaced by up to twice this amplitude, which bends straight tile edges into natural irregularity.
The value must lie in the range [0, 2] and defaults to 0, which disables the warp.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_WarpAmplitude(extCellStructureFX *Self, double Value)
{
   return update_cellstructure_range(Self, Self->WarpAmplitude, Value, 0.0, 2.0);
}

/*********************************************************************************************************************

-FIELD-
WarpOctaves: The number of noise octaves summed by the warp.

Each octave doubles the frequency and halves the amplitude of the last.  The value must lie in the range [1, 8] and
defaults to 4.  It has no effect unless #WarpAmplitude is set.

*********************************************************************************************************************/

static ERR CELLSTRUCTUREFX_SET_WarpOctaves(extCellStructureFX *Self, int Value)
{
   if ((Value < 1) or (Value > 8)) return ERR::OutOfRange;
   return update_cellstructure(Self, Self->WarpOctaves, Value);
}

#include "filter_cellstructure_def.c"

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

ERR cellstructure_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &effect = (const extCellStructureFX &)Base;
   auto same_length = [](const Unit &A, const Unit &B) {
      return (A.Value IS B.Value) and (A.scaled() IS B.scaled());
   };

   Element.Name = "xvg:feCellStructure";
   if (effect.Seed) Element.attribute("seed", effect.Seed);

   static constexpr std::string_view tilings[] = {
      "regular", "brick", "staggered", "irregular", "irregular-x", "cross-2", "cross-3", "bisquare"
   };
   if (effect.Tiling != CST::REGULAR) Element.attribute("tiling", tilings[int(effect.Tiling)]);
   if (effect.Subdivision != 0) Element.attribute("subdivision", effect.Subdivision);

   const Unit default_cell(0.125, FD_SCALED);
   if ((not same_length(effect.CellWidth, default_cell)) or (not same_length(effect.CellHeight, default_cell))) {
      if (same_length(effect.CellWidth, effect.CellHeight)) {
         Element.attribute("cellSize", format_filter_xml_unit(Element, effect.CellWidth));
      }
      else Element.attribute("cellSize", format_filter_xml_units(Element, effect.CellWidth, effect.CellHeight));
   }

   if ((effect.OriginX.Value != 0) or (effect.OriginY.Value != 0)) {
      Element.attribute("origin", format_filter_xml_units(Element, effect.OriginX, effect.OriginY));
   }

   if (effect.Angle != 0) Element.attribute("angle", effect.Angle);
   if (effect.Jitter != 0.5) Element.attribute("jitter", effect.Jitter);
   if (effect.CellularBlend != 1.0) Element.attribute("cellularBlend", effect.CellularBlend);
   if (effect.TileBlend != 0) Element.attribute("tileBlend", effect.TileBlend);
   if (effect.Smoothness != 0) Element.attribute("smoothness", effect.Smoothness);
   if (effect.MergeRadius != 1.0) Element.attribute("mergeRadius", effect.MergeRadius);
   if (effect.FeatureFalloff != 1.0) Element.attribute("featureFalloff", effect.FeatureFalloff);
   if (effect.FeatureAnisotropy != 0) Element.attribute("featureAnisotropy", effect.FeatureAnisotropy);
   if (effect.FeatureAngle != 0) Element.attribute("featureAngle", effect.FeatureAngle);
   if (effect.FeatureAngleJitter != 0) Element.attribute("featureAngleJitter", effect.FeatureAngleJitter);
   if (effect.FeatureJitter != 0) Element.attribute("featureJitter", effect.FeatureJitter);
   if (effect.WarpAmplitude != 0) Element.attribute("warpAmplitude", effect.WarpAmplitude);
   if (effect.WarpOctaves != 4) Element.attribute("warpOctaves", effect.WarpOctaves);

   static constexpr std::string_view modes[] = { "intensity", "structure", "cell-distance", "cell-id" };
   if (effect.Mode != CSM::INTENSITY) Element.attribute("mode", modes[int(effect.Mode)]);
   if (effect.Threshold != 0.5) Element.attribute("threshold", effect.Threshold);
   if (effect.ThresholdSoftness != 0) Element.attribute("thresholdSoftness", effect.ThresholdSoftness);

   if ((effect.PeriodX != 0) or (effect.PeriodY != 0)) {
      if (effect.PeriodX IS effect.PeriodY) Element.attribute("period", effect.PeriodX);
      else Element.attribute("period", Element.number(effect.PeriodX) + ' ' + Element.number(effect.PeriodY));
   }

   static constexpr std::string_view field_modes[] = { "none", "vector", "angle" };
   if (effect.FieldMode != GBF::NONE) Element.attribute("fieldMode", field_modes[int(effect.FieldMode)]);
   if (effect.FieldChannel != MCH::LUMINANCE) {
      bool known = false;
      for (auto option = clCellStructureFXMCH; option->Name; option++) {
         if (option->Value != int(effect.FieldChannel)) continue;
         std::string text(option->Name);
         text.front() = char(std::tolower(uint8_t(text.front())));
         Element.attribute("fieldChannel", text);
         known = true;
         break;
      }
      if (not known) Element.Valid = false;
   }
   if (effect.FieldStrength != 1) Element.attribute("fieldStrength", effect.FieldStrength);

   if (effect.OutputMode IS FOM::HEIGHT) Element.attribute("xvg:outputMode", "height");

   return colour_ramp_xml(effect, Element);
}

//********************************************************************************************************************

static const FieldArray clCellStructureFXFields[] = {
   { "ColourMap",          FDF_CPPSTRING|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_ColourMap },
   { "Stops",              FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Stops, "GradientStop" },
   { "Seed",               FDF_INT64|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Seed },
   { "CellWidth",          FDF_UNIT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_CellWidth },
   { "CellHeight",         FDF_UNIT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_CellHeight },
   { "OriginX",            FDF_UNIT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_OriginX },
   { "OriginY",            FDF_UNIT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_OriginY },
   { "Angle",              FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Angle },
   { "Subdivision",        FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Subdivision },
   { "Jitter",             FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Jitter },
   { "CellularBlend",      FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_CellularBlend },
   { "TileBlend",          FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_TileBlend },
   { "Smoothness",         FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Smoothness },
   { "MergeRadius",        FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_MergeRadius },
   { "FeatureFalloff",     FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureFalloff },
   { "FeatureAnisotropy",  FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureAnisotropy },
   { "FeatureAngle",       FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureAngle },
   { "FeatureAngleJitter", FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureAngleJitter },
   { "FeatureJitter",      FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FeatureJitter },
   { "WarpAmplitude",      FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_WarpAmplitude },
   { "Threshold",          FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Threshold },
   { "ThresholdSoftness",  FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_ThresholdSoftness },
   { "FieldStrength",      FDF_DOUBLE|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FieldStrength },
   { "Tiling",             FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Tiling, &clCellStructureFXCST },
   { "Mode",               FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_Mode, &clCellStructureFXCSM },
   { "WarpOctaves",        FDF_INT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_WarpOctaves },
   { "PeriodX",            FDF_INT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_PeriodX },
   { "PeriodY",            FDF_INT|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_PeriodY },
   { "OutputMode",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_OutputMode, &clCellStructureFXFOM },
   { "FieldMode",          FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FieldMode, &clCellStructureFXGBF },
   { "FieldChannel",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLSTRUCTUREFX_SET_FieldChannel,
      &clCellStructureFXMCH },
   { "FieldFilter",        FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, CELLSTRUCTUREFX_GET_FieldFilter,
      CELLSTRUCTUREFX_SET_FieldFilter, CLASSID::FILTEREFFECT },
   { "FieldType",          FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, CELLSTRUCTUREFX_GET_FieldType,
      CELLSTRUCTUREFX_SET_FieldType, &clCellStructureFXVSF },
   { "XMLDef",             FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_cellstructurefx(void)
{
   clCellStructureFX = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::CELLSTRUCTUREFX),
      fl::Name("CellStructureFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clCellStructureFXActions),
      fl::Fields(clCellStructureFXFields),
      fl::Size(sizeof(extCellStructureFX)),
      fl::Path(MOD_PATH));

   return clCellStructureFX ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_cellstructurefx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::GENERATOR,
      .Sampling = [](const filter_step &Step) {
         const auto &fx = *(const extCellStructureFX *)Step.Effect;

         // Copies of a periodic feature read a standard field source at their original position, which can lie
         // anywhere in the first period, even on a partial draw.

         const bool periodic = (fx.PeriodX > 0) or (fx.PeriodY > 0);
         const bool whole = periodic and cellstructure_steered(&fx) and
            std::ranges::any_of(Step.Inputs, [](const auto &Input) {
               return (Input.Role IS filter_input_role::NAMED) and (Input.Source != VSF::NONE) and
                  (Input.Source != VSF::REFERENCE);
            });
         return filter_sampling { .EntireRegion = whole };
      },
      .Format = ((const extCellStructureFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8
   };
}

//********************************************************************************************************************
// Distance in scene pixels by which a standard field source must extend beyond the drawn area to reach every kernel
// centre that affects it.  A sample is displaced by the warp, then reaches its owner within the lattice REACH or a
// merging feature within MergeRadius, and that feature's kernel centre lies within the diagonal of its tile.  One
// pixel is added for the interpolation taps of the field and one for the subpixel taps of structure output.

std::pair<double, double> cellstructure_map_reach(const extFilterEffect *Base, const filter_render_context &Render)
{
   const auto &fx = *(const extCellStructureFX *)Base;
   if (not cellstructure_steered(&fx)) return {};

   primitive_frame frame;
   if (not frame.init(Render)) return {};
   const auto domain = frame.map(Render.FilterRegion);
   const double cell = std::max(resolve_unit(fx.CellWidth, domain.width()),
      resolve_unit(fx.CellHeight, domain.height()));

   double reach = 2 * std::numbers::sqrt2 * fx.WarpAmplitude + std::max(cs::lattice::REACH, fx.MergeRadius);
   if (fx.FeatureJitter > 0) reach += cs::MAX_TILE_DIAGONAL;
   const double radius = reach * cell;
   if (not std::isfinite(radius)) return {};

   const auto transform = frame.transform(Render.ToScene);
   return { (radius * std::hypot(transform.sx, transform.shx)) + 2,
      (radius * std::hypot(transform.shy, transform.sy)) + 2 };
}
