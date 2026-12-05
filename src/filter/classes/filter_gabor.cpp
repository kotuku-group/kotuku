/*
-CLASS-
GaborFX: Generates sparse-convolution Gabor textures with a controlled wavelength and orientation.

Each impulse contributes a sinusoid inside a Gaussian window.  #Wavelength sets the spacing between crests and
#KernelCycles sets the window radius in wavelengths.  #Angle sets the direction along the stripes, clockwise
in primitive coordinates.  A fixed #Seed reproduces the same texture.

Use PHASOR mode for full-contrast stripes with forks and endings.  #Profile and #StripeWidth shape each crest.
ANGLE and VECTOR fields steer the stripes at impulse centres.  Parameter maps can vary Angle, Wavelength and
WavelengthJitter at these centres, or Phase at each output pixel.  Static image results are cached.  Lower
#Density reduces the number of kernel evaluations per pixel.

GABOR integrates each Gaussian kernel over a Gaussian screen pixel, then tapers the broadened window to zero
at its support boundary.  PHASOR filters the stripe profile across the pixel.  Between three and two device
pixels per local cycle it fades to the mean height of the selected profile at its current #StripeWidth.

In SVG, use `xvg:feGabor` with optional `xvg:param` or `stop` children.  See @SVG for the element attributes.
-END-
*/

#include "../gabor_noise.h"
#include "gabor_profile.h"
#include "flow_direction_field.h"
#include "../filter_colour_ramp.h"

enum gabor_param : uint16_t { GABOR_ANGLE, GABOR_WAVELENGTH, GABOR_WAVELENGTH_JITTER, GABOR_PHASE };

static constexpr double GABOR_INF = std::numeric_limits<double>::infinity();
static constexpr std::array glGaborParams {
   filter_param_desc{ "Angle", "angle", GABOR_ANGLE, filter_param_kind::DOUBLE, filter_param_cadence::POINT,
      -GABOR_INF, GABOR_INF, FEM::CLAMP },
   filter_param_desc{ "Wavelength", "wavelength", GABOR_WAVELENGTH, filter_param_kind::UNIT,
      filter_param_cadence::POINT, std::numeric_limits<double>::denorm_min(), GABOR_INF, FEM::CLAMP },
   filter_param_desc{ "WavelengthJitter", "wavelengthJitter", GABOR_WAVELENGTH_JITTER, filter_param_kind::DOUBLE,
      filter_param_cadence::POINT, 0, 2, FEM::CLAMP },
   filter_param_desc{ "Phase", "phase", GABOR_PHASE, filter_param_kind::DOUBLE, filter_param_cadence::PIXEL,
      -GABOR_INF, GABOR_INF }
};

class extGaborFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GABORFX;
   static constexpr CSTRING CLASS_NAME = "GaborFX";
   using create = kt::Create<extGaborFX>;

   std::string ColourMap;
   kt::vector<GradientStop> Stops;
   int64_t Seed = 0;
   Unit Wavelength = Unit(0.04, FD_SCALED);
   Unit OriginX = Unit(0.0);
   Unit OriginY = Unit(0.0);
   Unit PeriodX = Unit(0.0);
   Unit PeriodY = Unit(0.0);
   double KernelCycles = 2;
   double Density = 32;
   double Angle = 0;
   double AngleJitter = 0;
   double WavelengthJitter = 0;
   double Phase = 0;
   double StripeWidth = 1;
   double FieldStrength = 1;
   GBF FieldMode = GBF::NONE;
   MCH FieldChannel = MCH::LUMINANCE;
   FLP Profile = FLP::COSINE;
   GBM Mode = GBM::GABOR;
   FOM OutputMode = FOM::IMAGE;

   // The field table follows the storage order above. Private draw state starts here.
   filter_named_input FieldInput{ "Field", { .Kind = filter_input_kind::VECTOR_MAP, .ContributesRegion = false,
      .Optional = true, .XChannel = filter_map_channel::RED, .YChannel = filter_map_channel::GREEN,
      .Interpolation = filter_interpolation::BILINEAR, .Edge = FEM::CLAMP, .WholeProducer = true } };
   filter_effect_extension Extension{
      .Inputs = { &FieldInput, 1 },
      .Active = [](const extFilterEffect *Effect, size_t) {
         return ((const extGaborFX *)Effect)->FieldMode != GBF::NONE;
      },
      .Params = glGaborParams
   };
   std::unique_ptr<GradientColours> Colours;
   objBitmap *Bitmap = nullptr;
   bool Dirty = true;
   agg::trans_affine CacheTransform;
   TClipRectangle<double> CacheRegion = {};
   TClipRectangle<double> CacheDomain = {};
   VCS CacheColourSpace = VCS::INHERIT;

   extGaborFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::NONE;
      FilterExtension = &Extension;
   }

   ~extGaborFX() {
      if (Bitmap) FreeResource(Bitmap);
   }
};

/*
-ACTION-
Draw: Render the texture into an image or scalar surface.
-END-
*/

static ERR GABORFX_Draw(extGaborFX *Self, struct acDraw *Args)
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

   objBitmap *dest_bitmap = Self->Target;
   const bool external = Self->FieldMode != GBF::NONE;
   const bool mapped = not planned_filter_params(Self).empty();
   const bool cache_image = not (scalar or external or mapped);
   if (cache_image) {
      if (auto error = prepare_cache_bitmap(Self->Bitmap, "gabor_bmp", width, height, Self->Dirty);
          error != ERR::Okay) return error;

      if ((not Self->CacheTransform.is_equal(sampling, 0.0)) or (Self->CacheColourSpace != effect_colour_space(Self)) or
          (Self->CacheRegion.as_array() != region.as_array()) or (Self->CacheDomain.as_array() != domain.as_array())) {
         Self->Dirty = true;
      }

      if (not Self->Dirty) return gfx::CopyArea(Self->Bitmap, Self->Target, BAF::NIL, 0, 0, width, height, 0, 0);
      dest_bitmap = Self->Bitmap;
   }

   const double origin_x = domain.left + resolve_unit(Self->OriginX, domain.width());
   const double origin_y = domain.top + resolve_unit(Self->OriginY, domain.height());
   const double diagonal = std::hypot(domain.width(), domain.height()) / std::sqrt(2.0);
   const double wavelength = resolve_unit(Self->Wavelength, diagonal);
   constexpr double radians = std::numbers::pi / 180;
   gabor::lattice lattice{ {}, {}, uint64_t(Self->Seed), wavelength * Self->KernelCycles, wavelength, Self->Density,
      std::remainder(Self->Angle, 360.0) * radians, Self->AngleJitter * radians, Self->WavelengthJitter };
   const double period_x = resolve_unit(Self->PeriodX, domain.width());
   const double period_y = resolve_unit(Self->PeriodY, domain.height());
   if ((Self->Mode IS GBM::GABOR) and
       (not lattice.Pixel.init(lattice.Radius, sampling.sx, sampling.shy, sampling.shx, sampling.sy))) {
      return ERR::OutOfRange;
   }
   if (not lattice.init(samples.left - origin_x, samples.top - origin_y, samples.right - origin_x,
         samples.bottom - origin_y, period_x, period_y)) {
      kt::Log("GaborFX").warning("The impulse lattice exceeds the cell limit.");
      return ERR::OutOfRange;
   }

   uint32_t *starts;
   const size_t entries = lattice.X.Count * lattice.Y.Count + 1;
   if (auto error = get_filter_scratch(Self, entries, starts); error != ERR::Okay) return error;
   const std::span offsets(starts, entries);
   const size_t count = lattice.offsets(offsets);
   if (count > gabor::GABOR_MAX_IMPULSES) {
      kt::Log("GaborFX").warning("The impulse cache exceeds the impulse limit.");
      return ERR::OutOfRange;
   }
   gabor::impulse *points = nullptr;
   if (count) {
      if (auto error = get_filter_scratch(Self, count, points); error != ERR::Okay) return error;
   }
   const std::span impulses(points, count);
   const auto to_scene = frame.transform(render.ToScene);
   filter_map_view field_map;
   flow_direction_field field;
   if (external) {
      const auto input = planned_named_input(Self, "Field");
      if ((not input) or (input->Source IS VSF::NONE)) return kt::Log("GaborFX").warning(ERR::FieldNotSet);
      if (auto error = get_filter_map(Self, "Field", field_map); error != ERR::Okay) return error;
      if (not field_map.Source.Data) return ERR::InvalidState;
      field.Map = &field_map;
      field.ToScene = to_scene;
      field.Angle = Self->FieldMode IS GBF::ANGLE;
      field.Encoded = field_map.Source.Format IS filter_surface_format::RGBA8;
   }
   const std::array constants{ Self->Angle, wavelength, Self->WavelengthJitter, Self->Phase };
   std::array<filter_param_sampler, glGaborParams.size()> maps;
   for (const auto &param : glGaborParams) {
      const auto id = param.ParamID;
      if (mapped) {
         if (auto error = prepare_param_sampler(Self, id, constants[id], maps[id],
               id IS GABOR_WAVELENGTH ? diagonal : 1); error != ERR::Okay) return error;
      }
      else maps[id].Constant = constants[id];
   }
   const auto &wave = maps[GABOR_WAVELENGTH], &jitter = maps[GABOR_WAVELENGTH_JITTER];
   const double shortest = wave.Bound ? std::min({ wavelength, wave.Min, wave.Max }) : wavelength;
   const double octaves = jitter.Bound ? std::max({ Self->WavelengthJitter, jitter.Min, jitter.Max }) :
      Self->WavelengthJitter;
   const double max_frequency = (gabor::TAU / shortest) * std::exp2(octaves);
   if ((shortest <= 0) or not std::isfinite(max_frequency * lattice.Radius)) return ERR::OutOfRange;

   const bool point_maps = maps[GABOR_ANGLE].Bound or wave.Bound or jitter.Bound;
   const bool factored = gabor::can_factor(Self->AngleJitter, Self->WavelengthJitter, external, point_maps);
   if (external or point_maps) {
      lattice.populate(offsets, impulses, false, [&](double X, double Y) {
         const double px = X + origin_x, py = Y + origin_y;
         double sx = px, sy = py;
         to_scene.transform(&sx, &sy);
         double angle = std::remainder(maps[GABOR_ANGLE].sample_point(sx, sy), 360.0) * radians;
         if (external) {
            const auto dir = field(px, py, flow_base_direction(angle), Self->FieldStrength);
            angle = std::atan2(dir.Y, dir.X);
         }
         return gabor::carrier{ angle, wave.sample_point(sx, sy), jitter.sample_point(sx, sy) };
      });
   }
   else lattice.populate(offsets, impulses, factored);
   const auto &phase_map = maps[GABOR_PHASE];
   const int scene_x = render.VectorClip.left, scene_y = render.VectorClip.top;
   const auto rotation = std::polar(1.0, gabor::TAU * std::remainder(Self->Phase, 1.0));
   const double scale = 1 / (3 * gabor::sigma(Self->Density));
   const bool linear_rgb = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   const auto colours = Self->Colours.get();
   filter_rows(width, 0, height, [=, &lattice, &phase_map](int start, int end) {
      // Calls WritePixel(X, Y, Covered, Value) for each pixel in the band.  Value is meaningless when uncovered.
      auto draw_band = [&](auto WritePixel) {
         for (int y=start; y < end; ++y) {
            for (int x=0; x < width; ++x) {
               double px, py;
               map_filter_pixel_centre(sampling, x, y, px, py);
               const bool covered = (px >= region.left) and (px < region.right) and
                  (py >= region.top) and (py < region.bottom);
               double value = 0;
               if (covered) {
                  const int64_t sx = int64_t(scene_x) + x, sy = int64_t(scene_y) + y;
                  const auto pixel_rotation = phase_map.Bound ?
                     std::polar(1.0, gabor::TAU * std::remainder(phase_map.sample_pixel(sx, sy), 1.0)) :
                     rotation;
                  px -= origin_x;
                  py -= origin_y;
                  if (Self->Mode IS GBM::PHASOR) {
                     std::array<double, 2> gradient;
                     const auto sum = factored ? lattice.sample<true>(px, py, offsets, impulses, &gradient) :
                        lattice.sample<false>(px, py, offsets, impulses, &gradient);
                     const auto [gx, gy] = gradient;
                     double dx = gx * sampling.sx + gy * sampling.shy, dy = gx * sampling.shx + gy * sampling.sy;
                     if (phase_map.Bound) {
                        dx += 0.5 * phase_map.sample_pixel(sx + 1, sy) - 0.5 * phase_map.sample_pixel(sx - 1, sy);
                        dy += 0.5 * phase_map.sample_pixel(sx, sy + 1) - 0.5 * phase_map.sample_pixel(sx, sy - 1);
                     }
                     const double footprint = std::hypot(dx, dy);
                     value = gabor::filtered_stripe_height(Self->Profile, Self->StripeWidth,
                        std::arg(sum * pixel_rotation) / gabor::TAU, footprint);
                  }
                  else {
                     const auto sum = factored ? lattice.sample<true>(px, py, offsets, impulses) :
                        lattice.sample<false>(px, py, offsets, impulses);
                     if (Self->Mode IS GBM::AMPLITUDE) value = std::abs(sum) * scale;
                     else if (Self->Mode IS GBM::PHASE) {
                        const double turns = std::arg(sum * pixel_rotation) / gabor::TAU;
                        value = turns - std::floor(turns);
                     }
                     else {
                        value = (sum * pixel_rotation).real() * scale;
                        if (not scalar) value = 0.5 + 0.5 * value;
                     }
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

   if (not cache_image) return ERR::Okay;

   Self->CacheTransform = sampling;
   Self->CacheRegion = region;
   Self->CacheDomain = domain;
   Self->CacheColourSpace = effect_colour_space(Self);
   Self->Dirty = false;
   return gfx::CopyArea(Self->Bitmap, Self->Target, BAF::NIL, 0, 0, width, height, 0, 0);
}

//********************************************************************************************************************
// Field updates invalidate the cached image and notify the scene only when the value changes.

static void gabor_modified(extGaborFX *Self)
{
   Self->Dirty = true;
   effect_modified(Self);
}

template <class T> static ERR update_gabor(extGaborFX *Self, T &Field, T Value)
{
   if (Field != Value) {
      Field = Value;
      gabor_modified(Self);
   }
   return ERR::Okay;
}

static ERR update_gabor_range(extGaborFX *Self, double &Field, double Value, double Min, double Max)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if ((Value < Min) or (Value > Max)) return ERR::OutOfRange;
   return update_gabor(Self, Field, Value);
}

static ERR update_gabor_unit(extGaborFX *Self, Unit &Field, const Unit &Value, bool Positive)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Positive and (Value.Value <= 0)) return ERR::OutOfRange;
   if ((Field.Value != Value.Value) or (Field.scaled() != Value.scaled())) {
      Field = Unit(Value.Value, Value.scaled() ? FD_SCALED : 0);
      gabor_modified(Self);
   }
   return ERR::Okay;
}

/*
-FIELD-
ColourMap: Named colour ramp used for image output, for example cmap:viridis.
-END-
*/

static ERR GABORFX_SET_ColourMap(extGaborFX *Self, const std::string_view &Value)
{
   if (auto error = set_colour_ramp_map(*Self, Value); error != ERR::Okay) return error;
   gabor_modified(Self);
   return ERR::Okay;
}

/*
-FIELD-
Stops: Gradient stops for colouring image output.
-END-
*/

static ERR GABORFX_SET_Stops(extGaborFX *Self, std::span<const GradientStop> &Value)
{
   if (auto error = set_colour_ramp_stops(*Self, Value); error != ERR::Okay) return error;
   gabor_modified(Self);
   return ERR::Okay;
}

/*
-FIELD-
Seed: Signed 64-bit seed for deterministic impulse placement and phase.  Defaults to zero.
-END-
*/

static ERR GABORFX_SET_Seed(extGaborFX *Self, int64_t Value)
{
   return update_gabor(Self, Self->Seed, Value);
}

/*
-FIELD-
Wavelength: Spacing between crests.  A percentage uses the normalised filter-region diagonal.  Defaults to 4%.
-END-
*/

static ERR GABORFX_SET_Wavelength(extGaborFX *Self, Unit &Value)
{
   return update_gabor_unit(Self, Self->Wavelength, Value, true);
}

/*
-FIELD-
OriginX: Horizontal lattice offset from the filter region origin.  Percentages use its width.
-END-
*/

static ERR GABORFX_SET_OriginX(extGaborFX *Self, Unit &Value)
{
   return update_gabor_unit(Self, Self->OriginX, Value, false);
}

/*
-FIELD-
OriginY: Vertical lattice offset from the filter region origin.  Percentages use its height.
-END-
*/

static ERR GABORFX_SET_OriginY(extGaborFX *Self, Unit &Value)
{
   return update_gabor_unit(Self, Self->OriginY, Value, false);
}

/*
-FIELD-
PeriodX: Horizontal repeat length.  Zero disables horizontal wrapping.  Percentages use the filter width.
-END-
*/

static ERR GABORFX_SET_PeriodX(extGaborFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Value.Value < 0) return ERR::OutOfRange;
   return update_gabor_unit(Self, Self->PeriodX, Value, false);
}

/*
-FIELD-
PeriodY: Vertical repeat length.  Zero disables vertical wrapping.  Percentages use the filter height.
-END-
*/

static ERR GABORFX_SET_PeriodY(extGaborFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Value.Value < 0) return ERR::OutOfRange;
   return update_gabor_unit(Self, Self->PeriodY, Value, false);
}

/*
-FIELD-
KernelCycles: Window radius in base wavelengths, from 0.5 to 16.  Defaults to 2.
-END-
*/

static ERR GABORFX_SET_KernelCycles(extGaborFX *Self, double Value)
{
   return update_gabor_range(Self, Self->KernelCycles, Value, 0.5, 16);
}

/*
-FIELD-
Density: Mean number of impulses per kernel disc, from 1 to 256.  Defaults to 32.
-END-
*/

static ERR GABORFX_SET_Density(extGaborFX *Self, double Value)
{
   return update_gabor_range(Self, Self->Density, Value, 1, 256);
}

/*
-FIELD-
Angle: Base stripe direction in degrees clockwise from the positive X axis.
-END-
*/

static ERR GABORFX_SET_Angle(extGaborFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_gabor(Self, Self->Angle, Value);
}

/*
-FIELD-
AngleJitter: Maximum random deviation per impulse in degrees.  Use 90 for isotropic grain.
-END-
*/

static ERR GABORFX_SET_AngleJitter(extGaborFX *Self, double Value)
{
   return update_gabor_range(Self, Self->AngleJitter, Value, 0, 90);
}

/*
-FIELD-
WavelengthJitter: Maximum random wavelength variation per impulse in octaves, from 0 to 2.
-END-
*/

static ERR GABORFX_SET_WavelengthJitter(extGaborFX *Self, double Value)
{
   return update_gabor_range(Self, Self->WavelengthJitter, Value, 0, 2);
}

/*
-FIELD-
Phase: Phase offset in turns.  A change of one turn repeats the pattern.
-END-
*/

static ERR GABORFX_SET_Phase(extGaborFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_gabor(Self, Self->Phase, Value);
}

/*
-FIELD-
Profile: Cross-section of a phasor stripe, with its crest at whole turns. Defaults to COSINE.
Lookup: FLP
*/

static ERR GABORFX_SET_Profile(extGaborFX *Self, FLP Value)
{
   if ((Value < FLP::CYLINDER) or (Value > FLP::FLAT)) return ERR::OutOfRange;
   return update_gabor(Self, Self->Profile, Value);
}

/*
-FIELD-
StripeWidth: Fraction of a phasor period occupied by its raised profile, greater than zero and at most one.
*/

static ERR GABORFX_SET_StripeWidth(extGaborFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if ((Value <= 0) or (Value > 1)) return ERR::OutOfRange;
   return update_gabor(Self, Self->StripeWidth, Value);
}

/*
-FIELD-
Mode: GABOR produces signed noise in height output.  PHASOR shapes stripes with Profile.  PHASE reports the wrapped phase in turns and AMPLITUDE gives the normalised envelope magnitude.
-END-
*/

static ERR GABORFX_SET_Mode(extGaborFX *Self, GBM Value)
{
   if ((Value < GBM::GABOR) or (Value > GBM::AMPLITUDE)) return ERR::OutOfRange;
   return update_gabor(Self, Self->Mode, Value);
}

/*
-FIELD-
OutputMode: IMAGE draws greyscale or a colour ramp.  HEIGHT writes floating-point values for consumers such as @LightingFX.
-END-
*/

static ERR GABORFX_SET_OutputMode(extGaborFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::HEIGHT)) return ERR::OutOfRange;

   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      Self->Extension.Format = (Value IS FOM::HEIGHT) ?
         filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8;
      if (Self->Filter) Self->Filter->GraphRevision++;
      gabor_modified(Self);
   }

   return ERR::Okay;
}

/*
-FIELD-
FieldFilter: Supplies the stripe direction at each impulse in primitive coordinates.
Impulse centres can lie outside the output by the footprint of the filtered kernel. Field samples beyond the producer use its clamped edge.
*/
static ERR GABORFX_GET_FieldFilter(extGaborFX *Self, objFilterEffect **Value)
{
   *Value = Self->FieldInput.Reference;
   return ERR::Okay;
}

static ERR GABORFX_SET_FieldFilter(extGaborFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, "Field", Value ? VSF::REFERENCE : VSF::NONE, Value);
}

static ERR GABORFX_GET_FieldType(extGaborFX *Self, VSF &Value)
{
   Value = Self->FieldInput.Source;
   return ERR::Okay;
}

/*
-FIELD-
FieldType: Selects a standard SVG input or a reference to the producer set through FieldFilter.
-END-
*/

static ERR GABORFX_SET_FieldType(extGaborFX *Self, VSF Value)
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

/*
-FIELD-
FieldChannel: Image channel used by ANGLE fields.  Defaults to luminance.
-END-
*/

static ERR GABORFX_SET_FieldChannel(extGaborFX *Self, MCH Value)
{
   if ((int(Value) < int(MCH::RED)) or (int(Value) > int(MCH::LUMINANCE))) return ERR::OutOfRange;
   if (Self->FieldChannel != Value) {
      Self->FieldChannel = Value;
      set_flow_field_contract(Self->FieldInput.Contract, Self->FieldMode IS GBF::ANGLE, Self->FieldChannel);
      if (Self->Filter) Self->Filter->GraphRevision++;
      gabor_modified(Self);
   }
   return ERR::Okay;
}

/*
-FIELD-
FieldMode: NONE uses the base angle.  VECTOR takes signed XY or encoded red and green.  ANGLE reads a scalar or the selected image channel in turns.
-END-
*/

static ERR GABORFX_SET_FieldMode(extGaborFX *Self, GBF Value)
{
   if ((int(Value) < int(GBF::NONE)) or (int(Value) > int(GBF::ANGLE))) return ERR::OutOfRange;
   if (Self->FieldMode != Value) {
      Self->FieldMode = Value;
      set_flow_field_contract(Self->FieldInput.Contract, Self->FieldMode IS GBF::ANGLE, Self->FieldChannel);
      if (Self->Filter) Self->Filter->GraphRevision++;
      gabor_modified(Self);
   }
   return ERR::Okay;
}

/*
-FIELD-
FieldStrength: Blend from the base direction at zero to the sampled field direction at one.  Defaults to one.
-END-
*/

static ERR GABORFX_SET_FieldStrength(extGaborFX *Self, double Value)
{
   return update_gabor_range(Self, Self->FieldStrength, Value, 0.0, 1.0);
}

#include "filter_gabor_def.c"

/*
-FIELD-
XMLDef: Serialises the primitive as xvg:feGabor with its field reference, parameter maps and colour ramp.
-END-
*/

ERR gabor_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extGaborFX &)Base;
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

   Element.Name = "xvg:feGabor";
   choice("mode", Effect.Mode, GBM::GABOR, clGaborFXGBM);
   choice("profile", Effect.Profile, FLP::COSINE, clGaborFXFLP);
   choice("fieldMode", Effect.FieldMode, GBF::NONE, clGaborFXGBF);
   choice("fieldChannel", Effect.FieldChannel, MCH::LUMINANCE, clGaborFXMCH);
   choice("xvg:outputMode", Effect.OutputMode, FOM::IMAGE, clGaborFXFOM);
   if ((Effect.Wavelength.Value != 0.04) or (not Effect.Wavelength.scaled())) {
      Element.attribute("wavelength", format_filter_xml_unit(Element, Effect.Wavelength));
   }
   auto pair = [&](std::string_view Name, const Unit &X, const Unit &Y) {
      if (X.Value or Y.Value or X.scaled() or Y.scaled()) Element.attribute(Name, format_filter_xml_units(Element, X, Y));
   };
   pair("origin", Effect.OriginX, Effect.OriginY);
   pair("period", Effect.PeriodX, Effect.PeriodY);
   if (Effect.Seed != 0) Element.attribute("seed", Effect.Seed);
   if (Effect.KernelCycles != 2) Element.attribute("kernelCycles", Effect.KernelCycles);
   if (Effect.Density != 32) Element.attribute("density", Effect.Density);
   if (Effect.Angle != 0) Element.attribute("angle", Effect.Angle);
   if (Effect.AngleJitter != 0) Element.attribute("angleJitter", Effect.AngleJitter);
   if (Effect.WavelengthJitter != 0) Element.attribute("wavelengthJitter", Effect.WavelengthJitter);
   if (Effect.Phase != 0) Element.attribute("phase", Effect.Phase);
   if (Effect.StripeWidth != 1) Element.attribute("stripeWidth", Effect.StripeWidth);
   if (Effect.FieldStrength != 1) Element.attribute("fieldStrength", Effect.FieldStrength);
   return colour_ramp_xml(Effect, Element);
}

static const FieldArray clGaborFXFields[] = {
   { "ColourMap", FDF_CPPSTRING|FDF_RW, nullptr, GABORFX_SET_ColourMap },
   { "Stops", FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, GABORFX_SET_Stops, "GradientStop" },
   { "Seed", FDF_INT64|FDF_RW, nullptr, GABORFX_SET_Seed },
   { "Wavelength", FDF_UNIT|FDF_RW, nullptr, GABORFX_SET_Wavelength },
   { "OriginX", FDF_UNIT|FDF_RW, nullptr, GABORFX_SET_OriginX },
   { "OriginY", FDF_UNIT|FDF_RW, nullptr, GABORFX_SET_OriginY },
   { "PeriodX", FDF_UNIT|FDF_RW, nullptr, GABORFX_SET_PeriodX },
   { "PeriodY", FDF_UNIT|FDF_RW, nullptr, GABORFX_SET_PeriodY },
   { "KernelCycles", FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_KernelCycles },
   { "Density", FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_Density },
   { "Angle", FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_Angle },
   { "AngleJitter", FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_AngleJitter },
   { "WavelengthJitter", FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_WavelengthJitter },
   { "Phase", FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_Phase },
   { "StripeWidth", FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_StripeWidth },
   { "FieldStrength", FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_FieldStrength },
   { "FieldMode", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GABORFX_SET_FieldMode, &clGaborFXGBF },
   { "FieldChannel", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GABORFX_SET_FieldChannel, &clGaborFXMCH },
   { "Profile", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GABORFX_SET_Profile, &clGaborFXFLP },
   { "Mode", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GABORFX_SET_Mode, &clGaborFXGBM },
   { "OutputMode", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GABORFX_SET_OutputMode, &clGaborFXFOM },
   { "FieldFilter", FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, GABORFX_GET_FieldFilter,
      GABORFX_SET_FieldFilter, CLASSID::FILTEREFFECT },
   { "FieldType", FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, GABORFX_GET_FieldType,
      GABORFX_SET_FieldType, &clGaborFXVSF },
   { "XMLDef", FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

ERR init_gaborfx(void)
{
   clGaborFX = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::GABORFX),
      fl::Name("GaborFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clGaborFXActions),
      fl::Fields(clGaborFXFields),
      fl::Size(sizeof(extGaborFX)),
      fl::Path(MOD_PATH));

   return clGaborFX ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_gaborfx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::GENERATOR,
      .Sampling = [](const filter_step &Step) {
         const auto &fx = *(const extGaborFX *)Step.Effect;
         // A periodic impulse can project anywhere in the original tile, even on a partial draw.
         const bool periodic = (fx.PeriodX.Value > 0) or (fx.PeriodY.Value > 0);
         const double fringe = ((fx.Mode IS GBM::PHASOR) and active_filter_param(&fx, GABOR_PHASE)) ? 1 : 0;
         const bool whole = periodic and std::ranges::any_of(Step.Inputs, [](const auto &input) {
            return (input.Source != VSF::NONE) and (input.Source != VSF::REFERENCE) and
               ((input.Role IS filter_input_role::NAMED) or ((input.Role IS filter_input_role::PARAMETER) and
                  (input.Contract.Interpolation IS filter_interpolation::BILINEAR)));
         });
         return filter_sampling{ .X = fringe, .Y = fringe, .EntireRegion = whole };
      },
      .Format = ((const extGaborFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8
   };
}

std::pair<double, double> gabor_map_reach(const extFilterEffect *Base, const filter_render_context &Render)
{
   const auto &fx = *(const extGaborFX *)Base;
   primitive_frame frame;
   if (not frame.init(Render)) return {};
   const auto domain = frame.map(Render.FilterRegion);
   const double diagonal = filter_render_context::normalised_diagonal(domain.width(), domain.height());
   const double radius = resolve_unit(fx.Wavelength, diagonal) * fx.KernelCycles;
   const auto transform = frame.transform(Render.ToScene);
   const double pixel = fx.Mode IS GBM::GABOR ? std::sqrt(0.5 * gabor::LOG20) : 0;
   return { std::hypot(radius * std::hypot(transform.sx, transform.shx), pixel) + 1,
      std::hypot(radius * std::hypot(transform.shy, transform.sy), pixel) + 1 };
}
