/*********************************************************************************************************************

-CLASS-
CellularFX: Generates cellular (Worley) noise for stone, foam, cracks, cells and similar textures.

CellularFX is a source effect that takes no input.  It places one feature point in every cell of an unbounded
lattice and derives each output sample from the distances between the sample and its nearest features.  The
result fills the primitive subregion, and every sample depends only on its position in primitive units.  Clipped,
partial and full redraws therefore produce identical values.

The lattice is defined by #CellWidth and #CellHeight, positioned by #OriginX and #OriginY, and rotated by #Angle.
Percentages in these fields refer to the filter region, so `CellWidth = 12.5%` gives eight cells across it.  Each
feature is displaced from its cell centre by up to #Jitter, and its position, height, value and orientation are
chosen by #Seed.  Distances are measured in lattice units, in which one cell measures 1 &times; 1.  #WorleyMetric
selects the distance function, and #Anisotropy can stretch it along a seeded axis for each feature.

#WorleyMode selects how the distances are converted to a value.  `F1`, `F2` and `F2_F1` produce distances to the
nearest features, `WEIGHTED` and `PEAKS` combine distances with the seeded feature heights from #HeightMin to
#HeightMax, and `CELL` gives each cell a seeded value in [0, 1).  #Smoothness can blend neighbouring values.

`CELL_RADIUS` gives the fraction of the distance from the nearest seed to its cell boundary along the ray through
the sample.  It requires the Euclidean metric.  Thresholding a single octave at 0.7 retains a similar outline
at 70% of each cell's radius when selecting values below the threshold.  `EDGE` gives the perpendicular distance
to the nearest Euclidean cell boundary.  Both modes require zero #Anisotropy.

#Octaves sums independently seeded layers, each sampled #Lacunarity times more finely than the last and weighted by
#Persistence.  The sum is divided by the total weight, so several octaves stay within the range of a single octave.
#PeriodX and #PeriodY make the pattern repeat after a whole number of cells.

In `IMAGE` mode, values are clamped to [0, 1] and drawn as opaque greyscale, or through the colour ramp of
#ColourMap or #Stops.  Set #OutputMode to `HEIGHT` to produce an unclamped floating-point scalar field for numerical
inputs, such as the height map of an enhanced @LightingFX or the amount mask of a @CompositeFX.  Prefer `HEIGHT` for
lighting, because the 8-bit greyscale of `IMAGE` output produces visible terraces.

Greyscale output is written in the effect's colour space.  In a linear RGB filter, which is the SVG default, values
are therefore treated as linear light and appear brighter once they are converted for display.  For example, 0.25
is displayed as 135 rather than 64.  Draw the effect in an sRGB filter to display values directly.  Colour ramps are
drawn as authored in either colour space.

Fields may be set in any order.  Draw checks field combinations and logs a warning if they are invalid.
See @CellularFX.Draw() for the constraints.

Samples are taken once at each pixel centre, so the hard edges of `CELL` and `F2_F1` output are not antialiased.

SVG documents can use the effect with the `xvg:feCellular` element.  Refer to the XVG Reference Manual for its
attributes.  #Jitter, #HeightMin, #HeightMax, #Persistence, #Smoothness and #Anisotropy can also be varied per pixel
through parameter maps configured with @FilterEffect.SetKey() or `xvg:param` child elements.

-END-

*********************************************************************************************************************/

#include "cellular_noise.h"
#include "filter_colour_ramp.h"

enum cellular_param : uint16_t {
   CELL_PARAM_JITTER, CELL_PARAM_HEIGHT_MIN, CELL_PARAM_HEIGHT_MAX, CELL_PARAM_PERSISTENCE,
   CELL_PARAM_SMOOTHNESS, CELL_PARAM_ANISOTROPY
};

static constexpr std::array glCellularParams {
   filter_param_desc { "Jitter", "jitter", CELL_PARAM_JITTER,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "HeightMin", "heightMin", CELL_PARAM_HEIGHT_MIN,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -CELLULAR_MAX_HEIGHT, CELLULAR_MAX_HEIGHT },
   filter_param_desc { "HeightMax", "heightMax", CELL_PARAM_HEIGHT_MAX,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -CELLULAR_MAX_HEIGHT, CELLULAR_MAX_HEIGHT },
   filter_param_desc { "Persistence", "persistence", CELL_PARAM_PERSISTENCE,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "Smoothness", "smoothness", CELL_PARAM_SMOOTHNESS,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "Anisotropy", "anisotropy", CELL_PARAM_ANISOTROPY,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 }
};

class extCellularFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::CELLULARFX;
   static constexpr CSTRING CLASS_NAME = "CellularFX";
   using create = kt::Create<extCellularFX>;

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
   double Jitter = 1.0;
   double HeightMin = 0;
   double HeightMax = 1.0;
   double Persistence = 0.5;
   double Lacunarity = 2.0;
   double Smoothness = 0.0;
   double Anisotropy = 0.0;
   WLF WorleyMode = WLF::F1;
   WLM WorleyMetric = WLM::EUCLIDEAN;
   int Octaves = 1;
   int PeriodX = 0;
   int PeriodY = 0;
   FOM OutputMode = FOM::IMAGE;

   extFilterCurve *OctaveCurve = nullptr;
   enum : uint16_t { OCTAVE_PROFILE };
   static const std::array<filter_curve_slot, 1> CurveSlots;
   filter_effect_extension Extension = { .Params = glCellularParams, .Curves = CurveSlots };

   std::unique_ptr<GradientColours> Colours;

   cellular_params params() const {
      return {
         .Mode        = cellular_mode(int(WorleyMode)),
         .Metric      = WorleyMetric,
         .Seed        = Seed,
         .Jitter      = Jitter,
         .HeightMin   = HeightMin,
         .HeightMax   = HeightMax,
         .Octaves     = Octaves,
         .Persistence = Persistence,
         .Lacunarity  = Lacunarity,
         .PeriodX     = PeriodX,
         .PeriodY     = PeriodY,
         .Smoothness  = Smoothness,
         .Anisotropy  = Anisotropy
      };
   }

   extCellularFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::NONE;
      FilterExtension = &Extension;
   }
};

const std::array<filter_curve_slot, 1> extCellularFX::CurveSlots {
   make_filter_curve_slot<extCellularFX, &extCellularFX::OctaveCurve>("OctaveProfile", "octaveProfile", OCTAVE_PROFILE)
};

using CELLULARFX_Profile = filter_curve_fields<extCellularFX::OCTAVE_PROFILE>;

//********************************************************************************************************************

struct cellular_domain_transform {
   agg::trans_affine Matrix;
   double TileWidth = 0, TileHeight = 0;

   static double fold(double Value, double Period) {
      if ((Period IS 0) or ((Value >= 0) and (Value < Period))) return Value;
      const double remainder = std::fmod(Value, Period);
      return (remainder < 0) ? remainder + Period : remainder;
   }

   void transform(double &X, double &Y) const {
      X = fold(X, TileWidth);
      Y = fold(Y, TileHeight);
      Matrix.transform(&X, &Y);
   }

   void enclose_folded_samples(TClipRectangle<double> &Samples) const {
      if ((TileWidth > 0) and ((Samples.left < 0) or (Samples.right >= TileWidth))) {
         Samples.left = 0;
         Samples.right = TileWidth;
      }
      if ((TileHeight > 0) and ((Samples.top < 0) or (Samples.bottom >= TileHeight))) {
         Samples.top = 0;
         Samples.bottom = TileHeight;
      }
   }
};

//********************************************************************************************************************
// Builds the transform from primitive units to base lattice units.  Domain is the filter region in primitive units.
// Returns ERR::NothingDone if the domain collapses a percentage cell size to zero.

static ERR cellular_lattice_transform(const extCellularFX *Self, const TClipRectangle<double> &Domain,
   double Angle, cellular_params &Params, cellular_domain_transform &Lattice)
{
   const double width = Domain.width(), height = Domain.height();

   const double cell_width = resolve_unit(Self->CellWidth, width);
   const double cell_height = resolve_unit(Self->CellHeight, height);
   const double origin_x = Domain.left + resolve_unit(Self->OriginX, width);
   const double origin_y = Domain.top + resolve_unit(Self->OriginY, height);
   if ((not std::isfinite(cell_width)) or (not std::isfinite(cell_height)) or (not std::isfinite(origin_x)) or
       (not std::isfinite(origin_y))) return ERR::InvalidValue;
   if ((cell_width <= 0) or (cell_height <= 0)) return ERR::NothingDone;

   if ((Angle != 0) and ((Params.PeriodX > 0) or (Params.PeriodY > 0))) {
      const double finest = std::pow(Params.Lacunarity, Params.Octaves - 1);
      periodic_domain_matrix matrix;
      if (auto error = build_periodic_lattice(Params.PeriodX, Params.PeriodY, 1.0 / cell_width, 1.0 / cell_height,
          Angle, int64_t(CELLULAR_LATTICE_LIMIT / finest), Params.Lattice, matrix); error != ERR::Okay) return error;
      if (double(Params.Lattice.max_modulus()) * finest >= CELLULAR_LATTICE_LIMIT) return ERR::OutOfRange;

      // Evaluate repeated samples at the same primitive coordinates.  Applying the affine transform to each
      // tile separately can round equivalent samples to opposite sides of a sharp cell boundary.
      Lattice.TileWidth = Params.PeriodX * cell_width;
      Lattice.TileHeight = Params.PeriodY * cell_height;
      if ((not std::isfinite(Lattice.TileWidth)) or (not std::isfinite(Lattice.TileHeight))) return ERR::OutOfRange;
      Lattice.Matrix.translate(-Lattice.fold(origin_x, Lattice.TileWidth), -Lattice.fold(origin_y, Lattice.TileHeight));
      Lattice.Matrix *= agg::trans_affine(matrix.M00, matrix.M10, matrix.M01, matrix.M11, 0.0, 0.0);
   }
   else {
      Lattice.Matrix.translate(-origin_x, -origin_y);
      if (Angle != 0) Lattice.Matrix.rotate(-Angle * agg::pi / 180.0);
      Lattice.Matrix.scale(1.0 / cell_width, 1.0 / cell_height);
   }
   return finite_transform(Lattice.Matrix) ? ERR::Okay : ERR::InvalidValue;
}

//********************************************************************************************************************
// Checks the combinations of fields that individual setters cannot, because fields may be set in any order.

static ERR validate_cellular(const extCellularFX *Self, const cellular_params &Params)
{
   kt::Log log("CellularFX");

   const bool edge = Params.Mode IS cellular_mode::EDGE;
   if (edge or (Params.Mode IS cellular_mode::CELL_RADIUS)) {
      const auto mode = edge ? "EDGE" : "CELL_RADIUS";
      if (Params.Metric != WLM::EUCLIDEAN) {
         log.warning("#%d: %s requires the Euclidean metric.", Self->UID, mode);
         return ERR::InvalidValue;
      }
      if ((Params.Anisotropy != 0.0) or active_filter_param(Self, CELL_PARAM_ANISOTROPY)) {
         log.warning("#%d: %s requires zero Anisotropy and cannot use an Anisotropy map.", Self->UID, mode);
         return ERR::InvalidValue;
      }
   }

   if (cellular_check(Params) != ERR::Okay) {
      log.warning("#%d: A periodic octave stack requires an integer Lacunarity.", Self->UID);
      return ERR::InvalidValue;
   }

   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.

`CELL_RADIUS` and `EDGE` require the Euclidean metric, zero #Anisotropy and an unbound Anisotropy parameter map.
Periodic patterns require integer #Lacunarity when using several octaves.
Draw returns `ERR::InvalidValue` if any of these requirements fail.  It returns `ERR::OutOfRange` if lattice
coordinates or the rotated period lattice reach 2^52 in magnitude at the finest octave.
-END-
*********************************************************************************************************************/

static ERR CELLULARFX_Draw(extCellularFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const bool scalar = step->Format IS filter_surface_format::SCALAR_F32;
   filter_surface_view layout;
   float *heights = nullptr;
   if (scalar) {
      if (auto error = get_numeric_target(Self, layout, heights); error != ERR::Okay) return error;
   }
   else if ((not Self->Target) or (Self->Target->BytesPerPixel != 4)) return ERR::InvalidState;

   auto params = Self->params();
   const double angle = std::fmod(Self->Angle, 360.0);
   if (auto error = validate_cellular(Self, params); error != ERR::Okay) return error;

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

   cellular_domain_transform lattice;
   if (auto error = cellular_lattice_transform(Self, domain, angle, params, lattice); error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
   }

   const cellular_sampler sampler(params);
   double extent = 0;
   lattice.enclose_folded_samples(samples);
   for (auto [x, y] : { std::pair(samples.left, samples.top), std::pair(samples.right, samples.top),
         std::pair(samples.left, samples.bottom), std::pair(samples.right, samples.bottom) }) {
      lattice.Matrix.transform(&x, &y);
      if ((not std::isfinite(x)) or (not std::isfinite(y))) return ERR::OutOfRange;
      extent = std::max({ extent, std::abs(x), std::abs(y) });
   }
   if (not sampler.lattice_fits(extent)) return ERR::OutOfRange;

   const bool mapped = has_param_maps(Self);
   filter_param_sampler jitter_map, height_min_map, height_max_map, persistence_map, smoothness_map, anisotropy_map;
   if (mapped) {
      if (auto error = prepare_param_sampler(Self, CELL_PARAM_JITTER, Self->Jitter, jitter_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, CELL_PARAM_HEIGHT_MIN, Self->HeightMin, height_min_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, CELL_PARAM_HEIGHT_MAX, Self->HeightMax, height_max_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, CELL_PARAM_PERSISTENCE, Self->Persistence, persistence_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, CELL_PARAM_SMOOTHNESS, Self->Smoothness, smoothness_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, CELL_PARAM_ANISOTROPY, Self->Anisotropy, anisotropy_map);
          error != ERR::Okay) return error;
   }

   const auto target = Self->Target;
   const bool linear_rgb = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   const auto colours = Self->Colours.get();
   const int origin_px = render.VectorClip.left;
   const int origin_py = render.VectorClip.top;
   filter_curve_sampler profile;
   if (auto curve = live_filter_curve(Self->OctaveCurve)) {
      if (auto error = prepare_curve_sampler(Self, extCellularFX::OCTAVE_PROFILE, profile, curve);
          error != ERR::Okay) {
         return error;
      }
   }

   filter_rows(width, 0, height,
      [=, &sampler, &jitter_map, &height_min_map, &height_max_map, &persistence_map, &smoothness_map,
         &anisotropy_map, &profile](int Start, int End) {
      // Calls WritePixel(X, Y, Covered, Value) for each pixel in the band.  Value is meaningless when uncovered.
      auto draw_band = [&](auto WritePixel) {
         for (int y = Start; y < End; ++y) {
            const int sy = origin_py + y;
            for (int x=0; x < width; ++x) {
               double px, py;
               map_filter_pixel_centre(sampling, x, y, px, py);
               const bool covered = (px >= region.left) and (px < region.right) and
                  (py >= region.top) and (py < region.bottom);
               double value = 0;
               if (covered) {
                  lattice.transform(px, py);
                  if (mapped) {
                     const int sx = origin_px + x;
                     const double jitter = jitter_map.sample_pixel(sx, sy);
                     const double height_min = height_min_map.sample_pixel(sx, sy);
                     const double height_max = height_max_map.sample_pixel(sx, sy);
                     const double persistence = persistence_map.sample_pixel(sx, sy);
                     const double smoothness = smoothness_map.sample_pixel(sx, sy);
                     const double anisotropy = anisotropy_map.sample_pixel(sx, sy);
                     if (profile.Program) {
                        value = sampler.sample(px, py, jitter, height_min, height_max, persistence, smoothness,
                           anisotropy, [&](double Sample) { return profile.eval_pixel(Sample, sx, sy); });
                     }
                     else value = sampler.sample(px, py, jitter, height_min, height_max, persistence, smoothness,
                        anisotropy);
                  }
                  else if (profile.Program) {
                     const int sx = origin_px + x;
                     value = sampler.sample(px, py, params.Jitter, params.HeightMin, params.HeightMax,
                        params.Persistence, [&](double Sample) { return profile.eval_pixel(Sample, sx, sy); });
                  }
                  else value = sampler.sample(px, py);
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
         const uint8_t a = target->ColourFormat->AlphaPos>>3;
         const uint8_t r = target->ColourFormat->RedPos>>3;
         const uint8_t g = target->ColourFormat->GreenPos>>3;
         const uint8_t b = target->ColourFormat->BluePos>>3;
         draw_band([&](int X, int Y, bool Covered, double Value) {
            auto pixel = target->Data + std::ptrdiff_t(Y) * target->LineWidth + std::ptrdiff_t(X) * 4;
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

   return ERR::Okay;
}

//********************************************************************************************************************

template <class T> static ERR update_cellular(extCellularFX *Self, T &Field, T Value)
{
   if (Field != Value) {
      Field = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

static ERR update_cellular_range(extCellularFX *Self, double &Field, double Value, double Min, double Max)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if ((Value < Min) or (Value > Max)) return ERR::OutOfRange;
   return update_cellular(Self, Field, Value);
}

static ERR update_cellular_unit(extCellularFX *Self, Unit &Field, const Unit &Value, bool Positive)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Positive and (Value.Value <= 0)) return ERR::OutOfRange;
   if ((Field.Value != Value.Value) or (Field.scaled() != Value.scaled())) {
      Field = Unit(Value.Value, Value.scaled() ? FD_SCALED : 0);
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Angle: Rotates the lattice clockwise about its origin, in degrees.

The rotation is applied about the point given by #OriginX and #OriginY.  The value must be finite and defaults to 0.
With #PeriodX or #PeriodY, the rotation and stretch snap to an integer lattice to preserve the repeat distances.
Small changes in Angle can select the same lattice, especially at short periods.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_Angle(extCellularFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_cellular(Self, Self->Angle, Value);
}

/*********************************************************************************************************************

-FIELD-
Anisotropy: Elongates the cells along individually seeded axes.
Range: [0,1]

Each feature has a seeded axis at an angle in [0, 180) degrees relative to the lattice axes.  Before applying the
metric, the displacement from the feature is compressed along that axis and expanded across it by the same factor.
This elongates the contours without changing their area.  A value of 0, the default, leaves the contours unchanged.
The contour's aspect ratio along the stretch axis increases by a factor of `4^Anisotropy`.  Because neighbouring
features are stretched in different directions, boundaries between their cells may curve.

The orientations are chosen by #Seed, independently for each octave, and the stretch applies to every
#WorleyMetric.  `CELL_RADIUS` and `EDGE` modes require a constant Anisotropy of zero.  The value must be finite and
lie in [0, 1].  A non-finite value returns `ERR::InvalidValue` and a finite value outside the range returns
`ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_Anisotropy(extCellularFX *Self, double Value)
{
   return update_cellular_range(Self, Self->Anisotropy, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
CellHeight: The vertical spacing of the base lattice.
Range: (0,)

The value must be finite and greater than zero.  A percentage refers to the height of the filter region.  The
default is 12.5%, which gives eight rows of cells within the filter region.

Distances are measured in cell units, so cells of different width and height stretch the distance metric with them.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_CellHeight(extCellularFX *Self, Unit &Value)
{
   return update_cellular_unit(Self, Self->CellHeight, Value, true);
}

/*********************************************************************************************************************

-FIELD-
CellWidth: The horizontal spacing of the base lattice.
Range: (0,)

The value must be finite and greater than zero.  A percentage refers to the width of the filter region.  The default
is 12.5%, which gives eight columns of cells within the filter region.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_CellWidth(extCellularFX *Self, Unit &Value)
{
   return update_cellular_unit(Self, Self->CellWidth, Value, true);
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

static ERR CELLULARFX_SET_ColourMap(extCellularFX *Self, const std::string_view &Value)
{
   if (auto error = set_colour_ramp_map(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
HeightMax: The highest seeded feature height, for the `WEIGHTED` and `PEAKS` modes.
Range: [-4,4]

Each feature is given a height between #HeightMin and HeightMax, in cell units.  The value must lie in the range
[-4, 4] and defaults to 1.  If HeightMax is lower than #HeightMin, the two are swapped when drawing.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_HeightMax(extCellularFX *Self, double Value)
{
   return update_cellular_range(Self, Self->HeightMax, Value, -CELLULAR_MAX_HEIGHT, CELLULAR_MAX_HEIGHT);
}

/*********************************************************************************************************************

-FIELD-
HeightMin: The lowest seeded feature height, for the `WEIGHTED` and `PEAKS` modes.
Range: [-4,4]

The value must lie in the range [-4, 4] and defaults to 0.  See #HeightMax.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_HeightMin(extCellularFX *Self, double Value)
{
   return update_cellular_range(Self, Self->HeightMin, Value, -CELLULAR_MAX_HEIGHT, CELLULAR_MAX_HEIGHT);
}

/*********************************************************************************************************************

-FIELD-
Jitter: The maximum displacement of each feature from its cell centre, as a fraction of the cell.
Range: [0,1]

A value of 0 places every feature at its cell centre, giving a regular grid of square or rectangular cells.  A value
of 1, the default, allows a feature to lie anywhere within its cell.  The value must lie in the range [0, 1].

*********************************************************************************************************************/

static ERR CELLULARFX_SET_Jitter(extCellularFX *Self, double Value)
{
   return update_cellular_range(Self, Self->Jitter, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Lacunarity: The frequency multiplier between octaves.
Range: [1,8]

Each octave samples the lattice Lacunarity times more finely than the previous one.  The value must lie in the range
[1, 8] and defaults to 2.  A periodic pattern of more than one octave requires an integer value, or the effect will
fail to draw.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_Lacunarity(extCellularFX *Self, double Value)
{
   return update_cellular_range(Self, Self->Lacunarity, Value, 1.0, 8.0);
}

/*********************************************************************************************************************

-FIELD-
Octaves: The number of independently seeded layers.
Range: [1,12]

Each octave is sampled at #Lacunarity times the frequency of the previous one and weighted by #Persistence relative
to it.  The weighted sum is divided by the total weight, so several octaves stay within the range of one.  The value
must lie in the range [1, 12] and defaults to 1.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_Octaves(extCellularFX *Self, int Value)
{
   if ((Value < 1) or (Value > CELLULAR_MAX_OCTAVES)) return ERR::OutOfRange;
   return update_cellular(Self, Self->Octaves, Value);
}

/*********************************************************************************************************************

-FIELD-
OctaveCurve: Provides direct access to the @FilterCurve used by #OctaveProfile.

Assign a shared curve or NULL to clear the profile.

-FIELD-
OctaveProfile: Shapes each cellular noise octave before weighted accumulation.

The curve receives the octave value clamped to the unit interval.  Assign an expression, preset or a
`#name` reference to a filter-owned @FilterCurve.  Reading returns the canonical expression.  Assign an
empty string to restore the original octave values.  Requires scene compliance `NONE`.

-FIELD-
OriginX: The horizontal origin of the lattice, relative to the left edge of the filter region.

A percentage refers to the width of the filter region.  The value must be finite and defaults to 0.  Moving the
origin translates the pattern without changing it, and #Angle rotates the lattice about this point.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_OriginX(extCellularFX *Self, Unit &Value)
{
   return update_cellular_unit(Self, Self->OriginX, Value, false);
}

/*********************************************************************************************************************

-FIELD-
OriginY: The vertical origin of the lattice, relative to the top edge of the filter region.

A percentage refers to the height of the filter region.  The value must be finite and defaults to 0.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_OriginY(extCellularFX *Self, Unit &Value)
{
   return update_cellular_unit(Self, Self->OriginY, Value, false);
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects an image or a floating-point scalar result.
Lookup: FOM

`IMAGE`, the default, draws clamped greyscale or colour-mapped pixels.  `HEIGHT` writes the unclamped field values
to a scalar surface for numerical inputs and ignores the colour ramp.  A height cannot be the final result of a
filter, so a `HEIGHT` effect must be read by a later effect.  `NATIVE` is unsupported.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_OutputMode(extCellularFX *Self, FOM Value)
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
PeriodX: Repeats the pattern horizontally after this number of base cells.
Range: [0,1048576]

The pattern repeats exactly every `PeriodX * CellWidth`, with no seam.  The value must lie in the range [0, 1048576],
and 0, the default, disables horizontal repetition.  A rotated #Angle snaps to an integer lattice while preserving
the axis-aligned repeat distances.  A periodic pattern of several octaves requires an integer #Lacunarity.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_PeriodX(extCellularFX *Self, int Value)
{
   if ((Value < 0) or (Value > CELLULAR_MAX_PERIOD)) return ERR::OutOfRange;
   return update_cellular(Self, Self->PeriodX, Value);
}

/*********************************************************************************************************************

-FIELD-
PeriodY: Repeats the pattern vertically after this number of base cells.
Range: [0,1048576]

The value must lie in the range [0, 1048576], and 0, the default, disables vertical repetition.  See #PeriodX.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_PeriodY(extCellularFX *Self, int Value)
{
   if ((Value < 0) or (Value > CELLULAR_MAX_PERIOD)) return ERR::OutOfRange;
   return update_cellular(Self, Self->PeriodY, Value);
}

/*********************************************************************************************************************

-FIELD-
Persistence: The weight of each octave relative to the previous one.
Range: [0,1]

Octave `k` is weighted by `Persistence^k`.  The value must lie in the range [0, 1] and defaults to 0.5.  A value of 0
leaves only the first octave.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_Persistence(extCellularFX *Self, double Value)
{
   return update_cellular_range(Self, Self->Persistence, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Seed: Selects the feature positions, heights and cell values.

Any 64-bit value is accepted, including 0, which is the default.  The same seed always produces the same pattern.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_Seed(extCellularFX *Self, int64_t Value)
{
   return update_cellular(Self, Self->Seed, Value);
}

/*********************************************************************************************************************

-FIELD-
Smoothness: Softens cellular contours and blends neighbouring cell values.
Range: [0,1]

A value of 0, the default, gives sharp Voronoi cells.  Higher values replace the nearest-feature selection with a
smooth minimum over nearby features, removing the creases where cells meet.  The blending scale grows with the value
and reaches a quarter of a cell at 1.  The value must be finite and lie in [0, 1].  A non-finite value returns
`ERR::InvalidValue` and a finite value outside the range returns `ERR::OutOfRange`.

The effect depends on #WorleyMode.  `F1` and `WEIGHTED` use a smooth minimum, and `PEAKS` a smooth maximum.
Smoothing lowers `F1` and `WEIGHTED` values and raises `PEAKS` values, most noticeably near cell boundaries, so `F1`
can become negative.  `CELL` blends the seeded values of neighbouring cells, giving soft transitions instead of
hard edges.  `EDGE` rounds the junctions where boundaries meet and flattens the profile next to each boundary,
while remaining 0 on the boundary itself.  `F2`, `F2_F1` and `CELL_RADIUS` ignore Smoothness.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_Smoothness(extCellularFX *Self, double Value)
{
   return update_cellular_range(Self, Self->Smoothness, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Stops: Draws `IMAGE` output through a custom colour ramp.

The clamped value of each sample selects a colour from the gradient defined by the stops.  At least two stops are
required, or the setter fails with `ERR::InvalidValue`.

Setting stops replaces any named #ColourMap.  Set an empty array to clear the ramp and draw in greyscale.  `HEIGHT`
output ignores the ramp.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_Stops(extCellularFX *Self, std::span<const GradientStop> &Value)
{
   if (auto error = set_colour_ramp_stops(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
WorleyMetric: Selects the distance metric.
Lookup: WLM

Distances are measured in cell units.  `EUCLIDEAN` is the default and is required by `CELL_RADIUS` and `EDGE`.
`OCTAGONAL` gives regular octagonal contours around each feature when #Anisotropy is 0.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_WorleyMetric(extCellularFX *Self, WLM Value)
{
   if ((int(Value) < int(WLM::EUCLIDEAN)) or (int(Value) > int(WLM::OCTAGONAL))) return ERR::OutOfRange;
   return update_cellular(Self, Self->WorleyMetric, Value);
}

/*********************************************************************************************************************

-FIELD-
WorleyMode: Selects how distances to the nearest features are converted to a value.
Lookup: WLF

Distances are in cell units and are not normalised against the drawn area.  With `F1` the distance to the nearest
feature is used, and with `F2` the distance to the second-nearest.  `F2_F1` is their difference, which is zero on
the boundaries between cells and suits cracks and mortar.  `WEIGHTED` is the minimum over all features of the
distance less the feature's height, and `PEAKS` is the maximum of the height less the distance.  `CELL` gives every
sample the seeded value of its nearest feature in [0, 1), or blends neighbouring values with #Smoothness.
With several octaves, `CELL` averages the independently seeded cell values using the octave weights.

With the default #Jitter of 1, `F1` rarely exceeds 0.8 under the Euclidean metric, and `F2` can exceed 1.  On a
regular isotropic grid with zero #Smoothness, `F1` reaches about 0.707, 1, 0.5 or 0.707 at cell corners under the
Euclidean, Manhattan, Chebyshev and Octagonal metrics, respectively.  `F2` is 1 at a cell centre under every
metric on that grid.  `WEIGHTED`, `PEAKS` and smoothed `F1` can produce negative values.
`IMAGE` output clamps every mode to [0, 1].  Use `HEIGHT` output to work with other ranges.

`CELL_RADIUS` gives 0 at the seed and 1 on its Euclidean Voronoi boundary.  With several octaves the result
is the amplitude-weighted mean of the individual radius fields.

`EDGE` measures the shortest perpendicular distance to a Euclidean cell boundary.  With zero #Smoothness,
combine it with an #OctaveProfile such as `Linear(end=0.12)` to form bevelled cracks of uniform width around flat
cell interiors.  The value is 0 at the boundary for any #Smoothness.

*********************************************************************************************************************/

static ERR CELLULARFX_SET_WorleyMode(extCellularFX *Self, WLF Value)
{
   if ((int(Value) < int(WLF::F1)) or (int(Value) > int(WLF::EDGE))) return ERR::OutOfRange;
   return update_cellular(Self, Self->WorleyMode, Value);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

ERR cellular_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extCellularFX &)Base;
   auto same_length = [](const Unit &A, const Unit &B) {
      return (A.Value IS B.Value) and (A.scaled() IS B.scaled());
   };

   Element.Name = "xvg:feCellular";
   if (Effect.Seed) Element.attribute("seed", Effect.Seed);

   const Unit default_cell(0.125, FD_SCALED);
   if ((not same_length(Effect.CellWidth, default_cell)) or (not same_length(Effect.CellHeight, default_cell))) {
      if (same_length(Effect.CellWidth, Effect.CellHeight)) {
         Element.attribute("cellSize", format_filter_xml_unit(Element, Effect.CellWidth));
      }
      else {
         Element.attribute("cellSize", format_filter_xml_units(Element, Effect.CellWidth, Effect.CellHeight));
      }
   }

   if ((Effect.OriginX.Value != 0) or (Effect.OriginY.Value != 0)) {
      Element.attribute("origin", format_filter_xml_units(Element, Effect.OriginX, Effect.OriginY));
   }

   if (Effect.Angle != 0) Element.attribute("angle", Effect.Angle);
   if (Effect.Jitter != 1.0) Element.attribute("jitter", Effect.Jitter);

   static constexpr std::string_view modes[] = {
      "f1", "f2-f1", "f2", "weighted", "peaks", "cell", "cell-radius", "edge"
   };
   if (Effect.WorleyMode != WLF::F1) Element.attribute("mode", modes[int(Effect.WorleyMode)]);

   static constexpr std::string_view metrics[] = { "euclidean", "manhattan", "chebyshev", "octagonal" };
   if (Effect.WorleyMetric != WLM::EUCLIDEAN) Element.attribute("metric", metrics[int(Effect.WorleyMetric)]);

   if (Effect.HeightMin != 0) Element.attribute("heightMin", Effect.HeightMin);
   if (Effect.HeightMax != 1.0) Element.attribute("heightMax", Effect.HeightMax);
   if (Effect.Octaves != 1) Element.attribute("numOctaves", Effect.Octaves);
   if (Effect.Persistence != 0.5) Element.attribute("persistence", Effect.Persistence);
   if (Effect.Lacunarity != 2.0) Element.attribute("lacunarity", Effect.Lacunarity);
   if (Effect.Smoothness != 0.0) Element.attribute("smoothness", Effect.Smoothness);
   if (Effect.Anisotropy != 0.0) Element.attribute("anisotropy", Effect.Anisotropy);

   if ((Effect.PeriodX != 0) or (Effect.PeriodY != 0)) {
      if (Effect.PeriodX IS Effect.PeriodY) Element.attribute("period", Effect.PeriodX);
      else Element.attribute("period", Element.number(Effect.PeriodX) + ' ' + Element.number(Effect.PeriodY));
   }

   if (Effect.OutputMode IS FOM::HEIGHT) Element.attribute("xvg:outputMode", "height");

   return colour_ramp_xml(Effect, Element);
}

//********************************************************************************************************************

#include "filter_cellular_def.c"

static const FieldArray clCellularFXFields[] = {
   { "ColourMap",    FDF_CPPSTRING|FDF_RW, nullptr, CELLULARFX_SET_ColourMap },
   { "Stops",        FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, CELLULARFX_SET_Stops, "GradientStop" },
   { "Seed",         FDF_INT64|FDF_RW, nullptr, CELLULARFX_SET_Seed },
   { "CellWidth",    FDF_UNIT|FDF_RW, nullptr, CELLULARFX_SET_CellWidth },
   { "CellHeight",   FDF_UNIT|FDF_RW, nullptr, CELLULARFX_SET_CellHeight },
   { "OriginX",      FDF_UNIT|FDF_RW, nullptr, CELLULARFX_SET_OriginX },
   { "OriginY",      FDF_UNIT|FDF_RW, nullptr, CELLULARFX_SET_OriginY },
   { "Angle",        FDF_DOUBLE|FDF_RW, nullptr, CELLULARFX_SET_Angle },
   { "Jitter",       FDF_DOUBLE|FDF_RW, nullptr, CELLULARFX_SET_Jitter },
   { "HeightMin",    FDF_DOUBLE|FDF_RW, nullptr, CELLULARFX_SET_HeightMin },
   { "HeightMax",    FDF_DOUBLE|FDF_RW, nullptr, CELLULARFX_SET_HeightMax },
   { "Persistence",  FDF_DOUBLE|FDF_RW, nullptr, CELLULARFX_SET_Persistence },
   { "Lacunarity",   FDF_DOUBLE|FDF_RW, nullptr, CELLULARFX_SET_Lacunarity },
   { "Smoothness",   FDF_DOUBLE|FDF_RW, nullptr, CELLULARFX_SET_Smoothness },
   { "Anisotropy",   FDF_DOUBLE|FDF_RW, nullptr, CELLULARFX_SET_Anisotropy },
   { "WorleyMode",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLULARFX_SET_WorleyMode, &clCellularFXWLF },
   { "WorleyMetric", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLULARFX_SET_WorleyMetric, &clCellularFXWLM },
   { "Octaves",      FDF_INT|FDF_RW, nullptr, CELLULARFX_SET_Octaves },
   { "PeriodX",      FDF_INT|FDF_RW, nullptr, CELLULARFX_SET_PeriodX },
   { "PeriodY",      FDF_INT|FDF_RW, nullptr, CELLULARFX_SET_PeriodY },
   { "OutputMode",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CELLULARFX_SET_OutputMode, &clCellularFXFOM },
   // Virtual fields
   { "OctaveProfile", FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, CELLULARFX_Profile::get_expression, CELLULARFX_Profile::set_expression },
   { "OctaveCurve",   FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, CELLULARFX_Profile::get_curve, CELLULARFX_Profile::set_curve, CLASSID::FILTERCURVE },
   { "XMLDef",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_cellularfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::CELLULARFX),
      fl::Name("CellularFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clCellularFXActions),
      fl::Fields(clCellularFXFields),
      fl::Size(sizeof(extCellularFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_cellularfx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::GENERATOR,
      .Format = ((const extCellularFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8,
      .LocalCoordinates = true
   };
}
