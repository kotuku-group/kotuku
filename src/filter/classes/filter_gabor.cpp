/*********************************************************************************************************************

-CLASS-
GaborFX: Generates sparse-convolution Gabor noise for grain, brushed metal, wood, fingerprints and similar textures.

GaborFX is a source effect that takes no input.  It scatters random impulses across the primitive and places a Gabor
kernel at each one: a sinusoid of a set wavelength and direction inside a Gaussian window.  The sum of the kernels is
band-limited noise with a controlled frequency and orientation.  For a given #Seed and scene time, clipped,
partial and full redraws produce identical samples at the same position in primitive units.

#Wavelength sets the spacing between crests and #Angle sets the direction along the stripes, in degrees clockwise
from the positive X axis.  #KernelCycles sets the radius of each window in wavelengths: low values give short,
broken grain and high values give long, coherent stripes.  #Density is the mean number of kernels that overlap each
point.  #AngleJitter and #WavelengthJitter vary the direction and frequency of each impulse, and #Phase shifts every
crest along its wave.  Set #PhaseRate to move the crests as scene time advances.  The impulses are positioned
relative to #OriginX and #OriginY, and #PeriodX and #PeriodY make the pattern tile seamlessly.

#Mode selects the value that is derived from the sum.  `GABOR`, the default, produces signed noise with a mean of
zero.  `PHASOR` follows the phase of the sum instead, which gives stripes of full contrast that fork and end where the
kernels cancel.  #Profile and #StripeWidth shape the cross-section of each `PHASOR` stripe.  `PHASE` outputs the phase
itself and `AMPLITUDE` outputs the strength of the local envelope.  The range of each mode is described in #Mode.

To steer the stripes, set #FieldMode to `VECTOR` or `ANGLE` and supply a direction field through #FieldFilter or
#FieldType.  The field is sampled once at the centre of each impulse, so the stripes bend smoothly between impulses.
#FieldStrength blends the field with the base #Angle.

In `IMAGE` mode, values are clamped to [0, 1] and drawn as opaque greyscale, or through the colour ramp of
#ColourMap or #Stops.  Set #OutputMode to `HEIGHT` to produce an unclamped floating-point scalar field for numerical
inputs, such as the height map of an enhanced @LightingFX or the amount mask of a @CompositeFX.  Prefer `HEIGHT` for
lighting, because the 8-bit greyscale of `IMAGE` output produces visible terraces.

Greyscale output is written in the effect's colour space.  In a linear RGB filter, which is the SVG default, values
are therefore treated as linear light and appear brighter once they are converted for display.  Draw the effect in
an sRGB filter to display values directly.  Colour ramps are drawn as authored in either colour space.

The output is filtered against the size of a device pixel so that fine patterns do not alias.  `GABOR` integrates
each kernel over a Gaussian pixel footprint, so wavelengths near the pixel size fade towards the mean.  `PHASOR`
averages the stripe profile across the pixel, and between three and two device pixels per cycle it fades to the mean
height of the #Profile at its current #StripeWidth.  `PHASE` and `AMPLITUDE` are sampled once at each pixel centre.

The cost of a pixel is roughly proportional to #Density and does not depend on #Wavelength.  #AngleJitter,
#WavelengthJitter, a direction field and the Angle and Wavelength parameter maps each require a slower evaluation of
every impulse.

SVG documents can use the effect with the `xvg:feGabor` element.  Refer to the XVG Reference Manual for its attributes.
#Angle, #Wavelength and #WavelengthJitter can be varied through parameter maps configured with @FilterEffect.SetKey() or
`xvg:param` child elements, and are sampled once at the centre of each impulse.  A #Phase map is sampled at every pixel.

-END-

Future work:

- Gabor noise by example (Galerne, Lagae, Lefebvre and Drettakis, SIGGRAPH 2012): fit a weighted set of bands to the
  power spectrum of a sample image.

- Analytic phase gradients, to output the local stripe direction as `VECTOR_F32` for chaining into `FlowFX`, and
  analytic normals for lighting.

- Several bands in one effect, as a list of `{ Wavelength, Angle, Weight }` records, without stacking effects.

*********************************************************************************************************************/

#include "gabor_noise.h"
#include "gabor_profile.h"
#include "flow_direction_field.h"
#include "filter_colour_ramp.h"

enum gabor_param : uint16_t { GABOR_ANGLE, GABOR_WAVELENGTH, GABOR_WAVELENGTH_JITTER, GABOR_PHASE };

static constexpr double GABOR_INF = std::numeric_limits<double>::infinity();

static constexpr std::array glGaborParams {
   filter_param_desc { "Angle", "angle", GABOR_ANGLE, filter_param_kind::DOUBLE, filter_param_cadence::POINT,
      -GABOR_INF, GABOR_INF, FEM::CLAMP },
   filter_param_desc { "Wavelength", "wavelength", GABOR_WAVELENGTH, filter_param_kind::UNIT,
      filter_param_cadence::POINT, std::numeric_limits<double>::denorm_min(), GABOR_INF, FEM::CLAMP },
   filter_param_desc { "WavelengthJitter", "wavelengthJitter", GABOR_WAVELENGTH_JITTER, filter_param_kind::DOUBLE,
      filter_param_cadence::POINT, 0, 2, FEM::CLAMP },
   filter_param_desc { "Phase", "phase", GABOR_PHASE, filter_param_kind::DOUBLE, filter_param_cadence::PIXEL,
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
   double PhaseRate = 0;
   double StripeWidth = 1;
   double FieldStrength = 1;
   GBF FieldMode = GBF::NONE;
   MCH FieldChannel = MCH::LUMINANCE;
   FLP Profile = FLP::COSINE;
   GBM Mode = GBM::GABOR;
   FOM OutputMode = FOM::IMAGE;

   // The field table follows the storage order above.  Private draw state starts here.

   filter_named_input FieldInput { "Field", { .Kind = filter_input_kind::VECTOR_MAP, .ContributesRegion = false,
      .Optional = true, .XChannel = filter_map_channel::RED, .YChannel = filter_map_channel::GREEN,
      .Interpolation = filter_interpolation::BILINEAR, .Edge = FEM::CLAMP, .WholeProducer = true }, "field" };

   filter_effect_extension Extension {
      .Inputs = { &FieldInput, 1 },
      .Active = [](const extFilterEffect *Effect, size_t) {
         return ((const extGaborFX *)Effect)->FieldMode != GBF::NONE;
      },
      .Params = glGaborParams
   };

   std::unique_ptr<GradientColours> Colours;

   double effective_phase(double Advance) const { return std::remainder(Phase + Advance, 1.0); }

   extGaborFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::NONE;
      FilterExtension = &Extension;
   }
};

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.

Draw fails with `ERR::OutOfRange` and logs a warning if the drawn area needs more than 2^20 kernel cells or more than
2^22 impulses.  Each cell measures one kernel radius (`Wavelength * KernelCycles`) across, so a short wavelength
over a large area can exceed these limits.  It also fails with `ERR::OutOfRange` if the wavelengths are too small to
be represented, and with `ERR::FieldNotSet` if #FieldMode is set without a field source.
-END-
*********************************************************************************************************************/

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
   const auto region = frame.map(filter_coverage_region(render, step->Subregion));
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

   const bool external = Self->FieldMode != GBF::NONE;
   const bool mapped = not planned_filter_params(Self).empty();

   // Build the impulse lattice around the sampled area.

   const double origin_x = domain.left + resolve_unit(Self->OriginX, domain.width());
   const double origin_y = domain.top + resolve_unit(Self->OriginY, domain.height());
   const double diagonal = std::hypot(domain.width(), domain.height()) / std::sqrt(2.0);
   const double wavelength = resolve_unit(Self->Wavelength, diagonal);
   constexpr double radians = std::numbers::pi / 180;
   gabor::lattice lattice { {}, {}, uint64_t(Self->Seed), wavelength * Self->KernelCycles, wavelength, Self->Density,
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

   // Prepare the direction field and parameter maps that are sampled at the impulse centres.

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
      field.Encoded = is_colour_format(field_map.Source.Format);
   }

   const std::array constants { Self->Angle, wavelength, Self->WavelengthJitter, Self->Phase };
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
         return gabor::carrier { angle, wave.sample_point(sx, sy), jitter.sample_point(sx, sy) };
      });
   }
   else lattice.populate(offsets, impulses, factored);

   // Evaluate the sum at each pixel centre, in bands.

   const auto &phase_map = maps[GABOR_PHASE];
   const int scene_x = render.VectorClip.left, scene_y = render.VectorClip.top;
   const double advance = render.scene_time() * Self->PhaseRate;
   const double phase = Self->effective_phase(advance);
   if (not std::isfinite(phase)) return ERR::OutOfRange;
   if (phase_map.Bound and (not std::isfinite(phase_map.Min + advance) or
       not std::isfinite(phase_map.Max + advance))) return ERR::OutOfRange;
   const auto rotation = std::polar(1.0, gabor::TAU * phase);
   const double scale = 1 / (3 * gabor::sigma(Self->Density));
   const auto target = Self->Target;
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
                     std::polar(1.0, gabor::TAU * std::remainder(phase_map.sample_pixel(sx, sy) + advance, 1.0)) :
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

template <class T> static ERR update_gabor(extGaborFX *Self, T &Field, T Value)
{
   if (Field != Value) {
      Field = Value;
      effect_modified(Self);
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
      effect_modified(Self);
   }
   return ERR::Okay;
}

// Field setters that also change the input contract or output format of the effect.

static void gabor_graph_modified(extGaborFX *Self)
{
   if (Self->Filter) Self->Filter->GraphRevision++;
   effect_modified(Self);
}

/*********************************************************************************************************************

-FIELD-
Angle: The direction along the stripes, in degrees clockwise from the positive X axis.

An Angle of 0, the default, gives horizontal stripes.  The value must be finite, and any multiple of 180 degrees
gives the same orientation.  #AngleJitter varies the direction of each impulse around this value, and a direction
field set through #FieldMode is blended with it by #FieldStrength.

This field accepts a parameter map, which is sampled once at the centre of each impulse.

*********************************************************************************************************************/

static ERR GABORFX_SET_Angle(extGaborFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_gabor(Self, Self->Angle, Value);
}

/*********************************************************************************************************************

-FIELD-
AngleJitter: The maximum random deviation of each impulse from the base direction, in degrees.
Range: [0,90]

Each impulse is rotated by a random amount of up to AngleJitter degrees either side of #Angle.  The value must lie
in the range [0, 90] and defaults to 0.  Low values give a natural variation to grain and brushed finishes, and 90
covers every orientation, which gives isotropic noise.

*********************************************************************************************************************/

static ERR GABORFX_SET_AngleJitter(extGaborFX *Self, double Value)
{
   return update_gabor_range(Self, Self->AngleJitter, Value, 0, 90);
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

static ERR GABORFX_SET_ColourMap(extGaborFX *Self, const std::string_view &Value)
{
   if (auto error = set_colour_ramp_map(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Density: The mean number of kernels that overlap each point.
Range: [1,256]

The value must lie in the range [1, 256] and defaults to 32.  `GABOR` and `AMPLITUDE` output is normalised against
the density, so changing it does not change the contrast.  Low values give a sparse texture in which individual
kernels can be seen, and high values give a more uniform texture.  The cost of each pixel is roughly proportional to
the density.

*********************************************************************************************************************/

static ERR GABORFX_SET_Density(extGaborFX *Self, double Value)
{
   return update_gabor_range(Self, Self->Density, Value, 1, 256);
}

/*********************************************************************************************************************

-FIELD-
FieldChannel: Selects the channel read as an angle from an image field.
Lookup: MCH

Used when #FieldMode is `ANGLE` and the field is an `RGBA8` image.  Accepts `RED`, `GREEN`, `BLUE`, `ALPHA` and
`LUMINANCE` (the default).  The channel value in [0, 1) maps to [0, 360) degrees.  Ignored for `SCALAR_F32` fields and
in other field modes.

*********************************************************************************************************************/

static ERR GABORFX_SET_FieldChannel(extGaborFX *Self, MCH Value)
{
   if ((int(Value) < int(MCH::RED)) or (int(Value) > int(MCH::LUMINANCE))) return ERR::OutOfRange;
   if (Self->FieldChannel != Value) {
      Self->FieldChannel = Value;
      set_flow_field_contract(Self->FieldInput.Contract, Self->FieldMode IS GBF::ANGLE, Self->FieldChannel);
      gabor_graph_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FieldFilter: Optional earlier effect that supplies the direction field.

Bind an earlier effect in the same filter to steer the stripes when #FieldMode is `VECTOR` or `ANGLE`.  The whole
result of the producer is computed, even when only part of the GaborFX is drawn.  Setting a non-null producer sets
#FieldType to `REFERENCE`, and setting `NULL` sets it to `NONE`.

The field is sampled at impulse centres in primitive coordinates.  A kernel can reach the drawn area from a centre
that lies outside it, by up to one kernel radius, and samples beyond the edge of the producer read its clamped edge.
The field does not contribute to the default primitive subregion.

*********************************************************************************************************************/

static ERR GABORFX_GET_FieldFilter(extGaborFX *Self, objFilterEffect **Value)
{
   *Value = Self->FieldInput.Reference;
   return ERR::Okay;
}

static ERR GABORFX_SET_FieldFilter(extGaborFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, "Field", Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
FieldMode: Selects how a direction field steers the stripes.
Lookup: GBF

`NONE`, the default, uses #Angle alone.  `VECTOR` reads a `VECTOR_F32` direction, or the red and green channels of
an `RGBA8` image decoded as `(2R - 1, 2G - 1)`.  `ANGLE` reads a `SCALAR_F32` value, or the #FieldChannel of an
image, as an angle in turns: [0, 1) covers [0, 360) degrees clockwise from the positive X axis.  Vectors are
sampled bilinearly, and angles are interpolated as unit vectors so that they do not sweep across the 0/360 degree
wrap.

In either mode the field gives the direction along the stripes, in the same sense as #Angle, and is blended with the
base direction by #FieldStrength.  Set the field source with #FieldFilter or #FieldType.

*********************************************************************************************************************/

static ERR GABORFX_SET_FieldMode(extGaborFX *Self, GBF Value)
{
   if ((int(Value) < int(GBF::NONE)) or (int(Value) > int(GBF::ANGLE))) return ERR::OutOfRange;
   if (Self->FieldMode != Value) {
      Self->FieldMode = Value;
      set_flow_field_contract(Self->FieldInput.Contract, Self->FieldMode IS GBF::ANGLE, Self->FieldChannel);
      gabor_graph_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FieldStrength: Blends the field direction with the base #Angle.
Range: [0,1]

A value of 1, the default, follows the field, and 0 ignores it and gives the straight stripes of #Angle.  The value
must lie in the range [0, 1].

Intermediate values add the field to the base direction in proportion to the field's local strength.  A `VECTOR`
field pulls in proportion to its length, so a unit vector pulls as strongly as the base direction.  Angles read in
`ANGLE` mode are unit vectors.

*********************************************************************************************************************/

static ERR GABORFX_SET_FieldStrength(extGaborFX *Self, double Value)
{
   return update_gabor_range(Self, Self->FieldStrength, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
FieldType: Selects a standard source or earlier effect as the direction field.
Lookup: VSF

Defaults to `NONE`.  Setting a standard source (`GRAPHIC`, `ALPHA`, `BKGD` or `BKGD_ALPHA`) reads the field from that
source and clears #FieldFilter.  Setting `REFERENCE` requires #FieldFilter to be bound before drawing.  Other values
fail with `ERR::NoSupport`.  Only used when #FieldMode is `VECTOR` or `ANGLE`.

*********************************************************************************************************************/

static ERR GABORFX_GET_FieldType(extGaborFX *Self, VSF &Value)
{
   Value = Self->FieldInput.Source;
   return ERR::Okay;
}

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

/*********************************************************************************************************************

-FIELD-
KernelCycles: The radius of each kernel's window, in base wavelengths.
Range: [0.5,16]

The value must lie in the range [0.5, 16] and defaults to 2.  Each kernel is a sinusoid inside a Gaussian window that
falls to zero at this radius.  Low values hold few crests per kernel and give short, broken grain with a broad range
of frequencies.  High values give long, coherent stripes with a narrow range of frequencies.

The lattice cells that hold the impulses measure one radius across, so the cost of a pixel does not depend on this
value.  A large radius does increase the area around the drawn region that must be considered, and the margin that
parameter maps and direction fields are read from.

*********************************************************************************************************************/

static ERR GABORFX_SET_KernelCycles(extGaborFX *Self, double Value)
{
   return update_gabor_range(Self, Self->KernelCycles, Value, 0.5, 16);
}

/*********************************************************************************************************************

-FIELD-
Mode: Selects the value that is derived from the sum of the kernels.
Lookup: GBM

`GABOR`, the default, gives the real part of the sum: signed noise with a mean of zero, normalised so that three
standard deviations reach plus or minus 1.  `IMAGE` output maps [-1, 1] to [0, 1], so the mean is mid-grey, and `HEIGHT`
output writes the signed value.  Values occasionally exceed this range.

`PHASOR` follows the phase of the sum and draws a stripe at each whole turn, shaped by #Profile and #StripeWidth.  The
stripes keep full contrast everywhere and fork or end where the kernels cancel, which suits fingerprints, wood grain
and zebra patterns.  Values lie in [0, 1].

`PHASE` outputs the phase in turns, in the range [0, 1), as a sawtooth that wraps at each crest.  `AMPLITUDE` outputs
the magnitude of the sum with the same normalisation as `GABOR`, which is non-negative and is not affected by #Phase.

*********************************************************************************************************************/

static ERR GABORFX_SET_Mode(extGaborFX *Self, GBM Value)
{
   if ((Value < GBM::GABOR) or (Value > GBM::AMPLITUDE)) return ERR::OutOfRange;
   return update_gabor(Self, Self->Mode, Value);
}

/*********************************************************************************************************************

-FIELD-
OriginX: The horizontal origin of the impulse lattice, relative to the left edge of the filter region.

A percentage refers to the width of the filter region.  The value must be finite and defaults to 0.  Moving the
origin translates the pattern without changing it, and a periodic pattern repeats from this point.

*********************************************************************************************************************/

static ERR GABORFX_SET_OriginX(extGaborFX *Self, Unit &Value)
{
   return update_gabor_unit(Self, Self->OriginX, Value, false);
}

/*********************************************************************************************************************

-FIELD-
OriginY: The vertical origin of the impulse lattice, relative to the top edge of the filter region.

A percentage refers to the height of the filter region.  The value must be finite and defaults to 0.  See #OriginX.

*********************************************************************************************************************/

static ERR GABORFX_SET_OriginY(extGaborFX *Self, Unit &Value)
{
   return update_gabor_unit(Self, Self->OriginY, Value, false);
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects an image or a floating-point scalar result.
Lookup: FOM

`IMAGE`, the default, draws clamped greyscale or colour-mapped pixels.  `HEIGHT` writes the unclamped values to a
scalar surface for numerical inputs, such as @LightingFX, and ignores the colour ramp.  A height cannot be the final
result of a filter, so a `HEIGHT` effect must be read by a later effect.  Other values fail with `ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR GABORFX_SET_OutputMode(extGaborFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::HEIGHT)) return ERR::OutOfRange;

   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      Self->Extension.Format = (Value IS FOM::HEIGHT) ?
         filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8;
      gabor_graph_modified(Self);
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
PeriodX: Repeats the pattern horizontally after this distance.
Range: [0,)

The pattern repeats exactly every PeriodX from #OriginX, with no seam, at any #Angle.  A percentage refers to the
width of the filter region.  The value must be finite and not negative, and 0, the default, disables horizontal
repetition.

Parameter maps and direction fields are sampled within the first tile, so every copy of an impulse matches the
original.  If a periodic pattern reads a field or a bilinear parameter map from a standard source, the whole filter
region is computed on each draw.

*********************************************************************************************************************/

static ERR GABORFX_SET_PeriodX(extGaborFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Value.Value < 0) return ERR::OutOfRange;
   return update_gabor_unit(Self, Self->PeriodX, Value, false);
}

/*********************************************************************************************************************

-FIELD-
PeriodY: Repeats the pattern vertically after this distance.
Range: [0,)

A percentage refers to the height of the filter region.  The value must be finite and not negative, and 0, the
default, disables vertical repetition.  See #PeriodX.

*********************************************************************************************************************/

static ERR GABORFX_SET_PeriodY(extGaborFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Value.Value < 0) return ERR::OutOfRange;
   return update_gabor_unit(Self, Self->PeriodY, Value, false);
}

/*********************************************************************************************************************

-FIELD-
Phase: Shifts every crest along its wave, in turns.

The value must be finite and defaults to 0.  A change of one turn reproduces the same pattern, so animating the
phase makes the stripes travel continuously across the texture.  It affects the `GABOR`, `PHASOR` and `PHASE` modes,
and has no effect on `AMPLITUDE`.

This field accepts a parameter map, which is sampled at every pixel.  In `PHASOR` mode, the gradient of a mapped
phase is included when the stripe profile is filtered against the pixel size.

*********************************************************************************************************************/

static ERR GABORFX_SET_Phase(extGaborFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_gabor(Self, Self->Phase, Value);
}

/*********************************************************************************************************************

-FIELD-
PhaseRate: Advances #Phase in turns per second.

Each draw adds `PhaseRate * Time` to the constant or mapped #Phase.  An unset @VectorScene.Time counts as zero.
The default rate is zero.  Negative rates reverse the motion.

*********************************************************************************************************************/

static ERR GABORFX_SET_PhaseRate(extGaborFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_gabor(Self, Self->PhaseRate, Value);
}

/*********************************************************************************************************************

-FIELD-
Profile: Selects the cross-section of each `PHASOR` stripe.
Lookup: FLP

The crest of the profile lies at each whole turn of the phase, and its width is set by #StripeWidth.  `COSINE`, the
default, gives a smooth raised cosine.  `CYLINDER` gives a semicircular ridge with natural highlights under
@LightingFX, `PARABOLA` gives a smooth arch, `LINEAR` gives a triangular ridge, and `FLAT` gives a constant height
with an anti-aliased edge, which suits masks.  Ignored in other modes.

*********************************************************************************************************************/

static ERR GABORFX_SET_Profile(extGaborFX *Self, FLP Value)
{
   if ((Value < FLP::CYLINDER) or (Value > FLP::FLAT)) return ERR::OutOfRange;
   return update_gabor(Self, Self->Profile, Value);
}

/*********************************************************************************************************************

-FIELD-
Seed: Selects the positions, phases and jitter of the impulses.

Any 64-bit value is accepted, including 0, which is the default.  The same seed always produces the same pattern.

*********************************************************************************************************************/

static ERR GABORFX_SET_Seed(extGaborFX *Self, int64_t Value)
{
   return update_gabor(Self, Self->Seed, Value);
}

/*********************************************************************************************************************

-FIELD-
Stops: Draws `IMAGE` output through a custom colour ramp.

The clamped value of each sample selects a colour from the gradient defined by the stops.  At least two stops are
required, or the setter fails with `ERR::InvalidValue`.

Setting stops replaces any named #ColourMap.  Set an empty array to clear the ramp and draw in greyscale.  `HEIGHT`
output ignores the ramp.

*********************************************************************************************************************/

static ERR GABORFX_SET_Stops(extGaborFX *Self, std::span<const GradientStop> &Value)
{
   if (auto error = set_colour_ramp_stops(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
StripeWidth: The fraction of each `PHASOR` period that is covered by the raised #Profile.
Range: (0,1]

The value must be greater than 0 and no more than 1, and defaults to 1.  The rest of each period has a height of 0,
so lower values give narrow stripes separated by flat gaps.  With the `FLAT` profile the value is the fraction of
the area that is covered.  Ignored in other modes.

*********************************************************************************************************************/

static ERR GABORFX_SET_StripeWidth(extGaborFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if ((Value <= 0) or (Value > 1)) return ERR::OutOfRange;
   return update_gabor(Self, Self->StripeWidth, Value);
}

/*********************************************************************************************************************

-FIELD-
Wavelength: The base spacing between crests.
Range: (0,)

The value must be finite and greater than zero.  A percentage refers to the normalised diagonal of the filter region,
`sqrt((width^2 + height^2) / 2)`.  The default is 4%.  #WavelengthJitter varies the wavelength of each impulse around
this value.

This field accepts a parameter map, which is sampled once at the centre of each impulse.  Percentages in a mapped
wavelength also refer to the normalised diagonal.

*********************************************************************************************************************/

static ERR GABORFX_SET_Wavelength(extGaborFX *Self, Unit &Value)
{
   return update_gabor_unit(Self, Self->Wavelength, Value, true);
}

/*********************************************************************************************************************

-FIELD-
WavelengthJitter: The maximum random variation of each impulse's wavelength, in octaves.
Range: [0,2]

Each impulse scales #Wavelength by `2^u`, where `u` is chosen at random in the range [-WavelengthJitter,
WavelengthJitter].  The value must lie in the range [0, 2] and defaults to 0.  A jitter of 1 allows wavelengths
from half to double the base value.

This field accepts a parameter map, which is sampled once at the centre of each impulse.

*********************************************************************************************************************/

static ERR GABORFX_SET_WavelengthJitter(extGaborFX *Self, double Value)
{
   return update_gabor_range(Self, Self->WavelengthJitter, Value, 0, 2);
}

//********************************************************************************************************************

#include "filter_gabor_def.c"

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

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

   auto pair = [&](std::string_view Name, const Unit &X, const Unit &Y) {
      if (X.Value or Y.Value or X.scaled() or Y.scaled()) {
         Element.attribute(Name, format_filter_xml_units(Element, X, Y));
      }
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

   pair("origin", Effect.OriginX, Effect.OriginY);
   pair("period", Effect.PeriodX, Effect.PeriodY);

   if (Effect.Seed != 0) Element.attribute("seed", Effect.Seed);
   if (Effect.KernelCycles != 2) Element.attribute("kernelCycles", Effect.KernelCycles);
   if (Effect.Density != 32) Element.attribute("density", Effect.Density);
   if (Effect.Angle != 0) Element.attribute("angle", Effect.Angle);
   if (Effect.AngleJitter != 0) Element.attribute("angleJitter", Effect.AngleJitter);
   if (Effect.WavelengthJitter != 0) Element.attribute("wavelengthJitter", Effect.WavelengthJitter);
   if (Effect.Phase != 0) Element.attribute("phase", Effect.Phase);
   if (Effect.PhaseRate != 0) Element.attribute("phaseRate", Effect.PhaseRate);
   if (Effect.StripeWidth != 1) Element.attribute("stripeWidth", Effect.StripeWidth);
   if (Effect.FieldStrength != 1) Element.attribute("fieldStrength", Effect.FieldStrength);

   return colour_ramp_xml(Effect, Element);
}

//********************************************************************************************************************

static const FieldArray clGaborFXFields[] = {
   { "ColourMap",        FDF_CPPSTRING|FDF_RW, nullptr, GABORFX_SET_ColourMap },
   { "Stops",            FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, GABORFX_SET_Stops, "GradientStop" },
   { "Seed",             FDF_INT64|FDF_RW, nullptr, GABORFX_SET_Seed },
   { "Wavelength",       FDF_UNIT|FDF_RW, nullptr, GABORFX_SET_Wavelength },
   { "OriginX",          FDF_UNIT|FDF_RW, nullptr, GABORFX_SET_OriginX },
   { "OriginY",          FDF_UNIT|FDF_RW, nullptr, GABORFX_SET_OriginY },
   { "PeriodX",          FDF_UNIT|FDF_RW, nullptr, GABORFX_SET_PeriodX },
   { "PeriodY",          FDF_UNIT|FDF_RW, nullptr, GABORFX_SET_PeriodY },
   { "KernelCycles",     FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_KernelCycles },
   { "Density",          FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_Density },
   { "Angle",            FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_Angle },
   { "AngleJitter",      FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_AngleJitter },
   { "WavelengthJitter", FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_WavelengthJitter },
   { "Phase",            FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_Phase },
   { "PhaseRate",        FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_PhaseRate },
   { "StripeWidth",      FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_StripeWidth },
   { "FieldStrength",    FDF_DOUBLE|FDF_RW, nullptr, GABORFX_SET_FieldStrength },
   { "FieldMode",        FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GABORFX_SET_FieldMode, &clGaborFXGBF },
   { "FieldChannel",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GABORFX_SET_FieldChannel, &clGaborFXMCH },
   { "Profile",          FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GABORFX_SET_Profile, &clGaborFXFLP },
   { "Mode",             FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GABORFX_SET_Mode, &clGaborFXGBM },
   { "OutputMode",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GABORFX_SET_OutputMode, &clGaborFXFOM },
   { "FieldFilter",      FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, GABORFX_GET_FieldFilter, GABORFX_SET_FieldFilter, CLASSID::FILTEREFFECT },
   { "FieldType",        FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, GABORFX_GET_FieldType, GABORFX_SET_FieldType, &clGaborFXVSF },
   { "XMLDef",           FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_gaborfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::GABORFX),
      fl::Name("GaborFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clGaborFXActions),
      fl::Fields(clGaborFXFields),
      fl::Size(sizeof(extGaborFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************
// Distance in scene pixels by which a parameter map must extend beyond the drawn area to reach every impulse centre.

static std::pair<double, double> gabor_map_reach(const extFilterEffect *Base,
   const filter_render_context &Render, bool, bool)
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

//********************************************************************************************************************

static double gabor_time_key(const extFilterEffect *Effect, double Time)
{
   const auto fx = (const extGaborFX *)Effect;
   const double advance = Time * fx->PhaseRate;
   return active_filter_param(fx, GABOR_PHASE) ? advance : fx->effective_phase(advance);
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
         return filter_sampling { .X = fringe, .Y = fringe, .EntireRegion = whole };
      },
      .Format = ((const extGaborFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8,
      .TimeKey = ((const extGaborFX *)Effect)->PhaseRate != 0 ? gabor_time_key : nullptr,
      .LocalCoordinates = true,
      .PointReach = gabor_map_reach
   };
}
