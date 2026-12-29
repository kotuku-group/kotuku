/*********************************************************************************************************************

-CLASS-
RefractionFX: Refracts a colour image through a surface defined by a height map.

RefractionFX models a transparent layer resting on the image supplied by @FilterEffect.Input, viewed from directly
above.  The upper surface of the layer is shaped by the height field selected with #HeightMap or #HeightMapType.  At
each output pixel the slope of the surface bends the viewing ray by Snell's law, according to the ratio of
#OutsideIOR to #InsideIOR.  The ray then travels through the layer to the image beneath, which is sampled where the
ray arrives.  Rays are bent towards higher ground, so a raised dome magnifies like a convex lens and ripples distort
the image like the surface of water.

The depth of the layer at each pixel is #Thickness plus the height sample multiplied by #HeightScale.  Deeper layers
carry the bent ray further, so increasing either field strengthens the effect.  The slope is measured from
neighbouring height samples, spaced by #UnitX and #UnitY.  The input passes through unchanged wherever the surface is
flat, the depth is zero, or the height field has no coverage.

A height map is required, even when the indices are equal.  Floating-point heights, such as those from effects with an
`OutputMode` of `HEIGHT`, are read directly.  Colour height maps are read from the channel selected by
#HeightChannel.

The client's transform applies to the refraction, including rotation and shear.  Bilinear interpolation uses the
colour space selected by @FilterEffect.ColourSpace and weights the colours by alpha.  #EdgeMode controls rays that
leave the input's region and #ResampleMethod selects the interpolation.

#HeightScale, #Thickness and #InsideIOR accept parameter maps through @FilterEffect.SetKey() or `xvg:param`
children.  Height and thickness maps can vary local depth and slope without adding a slope at their edges.
Their endpoints must be non-negative, and percentages refer to the normalised diagonal of the filter region.
Both endpoints of an #InsideIOR map and the fallback field must be at least #OutsideIOR.

SVG documents can use the effect with the `xvg:feRefraction` element.  Refer to the XVG Reference Manual for its
attributes.

-END-

Future work

- Total internal reflection support (`InsideIOR < OutsideIOR`, e.g. looking out from water into air) with a
  configurable fallback policy (grazing clamp, reflection colour, or transparent).
- Chromatic dispersion (wavelength-dependent RGB refractive indices / Abbe number).
- Bounded sampling reach when `HeightMap` has a proven finite height bound.
- Anti-aliased lookup using coordinate Jacobian derivatives (shared with `LookupFX`).
- Optional derivative-kernel selection (`FDM`) or 8-bit height dequantisation shared with `EdgeFX` and `LightingFX`.

*********************************************************************************************************************/

#include "filter_derivatives.h"

enum refraction_param : uint16_t {
   REFRACTION_PARAM_HEIGHT_SCALE, REFRACTION_PARAM_THICKNESS, REFRACTION_PARAM_INSIDE_IOR
};

static constexpr std::array glRefractionParams {
   filter_param_desc { "HeightScale", "heightScale", REFRACTION_PARAM_HEIGHT_SCALE,
      filter_param_kind::UNIT, filter_param_cadence::PIXEL, 0.0, std::numeric_limits<double>::infinity(), FEM::CLAMP },
   filter_param_desc { "Thickness", "thickness", REFRACTION_PARAM_THICKNESS,
      filter_param_kind::UNIT, filter_param_cadence::PIXEL, 0.0, std::numeric_limits<double>::infinity(), FEM::CLAMP },
   filter_param_desc { "InsideIOR", "insideIOR", REFRACTION_PARAM_INSIDE_IOR,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL,
      std::numeric_limits<double>::denorm_min(), std::numeric_limits<double>::infinity(), FEM::CLAMP }
};

class extRefractionFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::REFRACTIONFX;
   static constexpr CSTRING CLASS_NAME = "RefractionFX";
   using create = kt::Create<extRefractionFX>;

   // Exported fields follow the order of the field table.  Eight-byte fields precede four-byte fields.
   Unit HeightScale = Unit(0.1, FD_SCALED);
   Unit Thickness = Unit(0.0);
   Unit UnitX;
   Unit UnitY;
   double OutsideIOR = 1.0;
   double InsideIOR = 1.5;
   MCH HeightChannel = MCH::LUMINANCE;
   FEM HeightEdgeMode = FEM::CLAMP;
   FEM EdgeMode = FEM::TRANSPARENT;
   VSM ResampleMethod = VSM::BILINEAR;

   filter_named_input HeightInput = { "HeightMap", {
      .Kind = filter_input_kind::SCALAR_MAP,
      .ValidateProducerFormat = true
   }, "heightMap" };

   filter_effect_extension Extension = {
      .Inputs = std::span(&HeightInput, 1),
      .Params = glRefractionParams,
      .ValidateParam = [](const extFilterEffect *Effect, uint16_t ParamID, const Unit &Min, const Unit &Max) {
         if (ParamID != REFRACTION_PARAM_INSIDE_IOR) return ERR::Okay;
         const auto self = (const extRefractionFX *)Effect;
         return (std::min({ Min.Value, Max.Value, self->InsideIOR }) < self->OutsideIOR) ?
            ERR::OutOfRange : ERR::Okay;
      }
   };

   extRefractionFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }

   bool identity(double Scale) const {
      double min_ior, max_ior;
      param_range_bounds(this, REFRACTION_PARAM_INSIDE_IOR, InsideIOR, min_ior, max_ior);
      return (max_ior IS OutsideIOR) or ((Scale IS 0.0) and
         (not active_filter_param(this, REFRACTION_PARAM_HEIGHT_SCALE)));
   }

   filter_sampling sampling() const {
      if (identity(HeightScale.Value)) return {};
      return { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED, filter_sampling::UNBOUNDED, true };
   }
};

//********************************************************************************************************************
// Resolve the Z lengths in primitive units for parameter sampling, and the stencil spacing in client user space.

struct refraction_lengths {
   double HeightScale, Thickness, UnitX, UnitY, Diagonal, ScaleZ;
};

static ERR resolve_refraction_lengths(const extRefractionFX &Effect, const filter_render_context &Render,
   refraction_lengths &Lengths)
{
   const bool bounding_box = Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX;
   const double scale_x = bounding_box ? Render.ClientBounds.width() : 1.0;
   const double scale_y = bounding_box ? Render.ClientBounds.height() : 1.0;
   if ((scale_x <= 0) or (scale_y <= 0)) return ERR::NothingDone;

   const double width = Render.FilterRegion.width() / scale_x, height = Render.FilterRegion.height() / scale_y;
   const double diagonal = filter_render_context::normalised_diagonal(width, height);
   const double scale_z = bounding_box ? filter_render_context::normalised_diagonal(scale_x, scale_y) : 1.0;
   Lengths = {
      filter_length(Effect.HeightScale, diagonal, 0.0),
      filter_length(Effect.Thickness, diagonal, 0.0),
      filter_length(Effect.UnitX, width, Effect.UnitX.Value) * scale_x,
      filter_length(Effect.UnitY, height, Effect.UnitY.Value) * scale_y,
      diagonal, scale_z
   };
   if ((not std::isfinite(Lengths.HeightScale * scale_z)) or (not std::isfinite(Lengths.Thickness * scale_z)) or
       (Effect.UnitX.defined() and (not std::isfinite(Lengths.UnitX))) or
       (Effect.UnitY.defined() and (not std::isfinite(Lengths.UnitY)))) return ERR::OutOfRange;
   return ERR::Okay;
}

//********************************************************************************************************************
// Intersect the transmitted ray with the input plane.  The gradient and the displacement are in client user units.

struct refraction_ray {
   double Eta, Complement; // IOR ratio and 1 - Eta squared

   refraction_ray(double OutsideIOR, double InsideIOR) :
      Eta(OutsideIOR / InsideIOR), Complement(((InsideIOR - OutsideIOR) / InsideIOR) * (1.0 + Eta)) { }

   std::pair<double, double> offset(const filter_derivative &Surface, double HeightScale, double Thickness) const
   {
      if ((not Surface.Valid) or (Complement IS 0.0) or (HeightScale IS 0.0) or
          ((Surface.DX IS 0.0) and (Surface.DY IS 0.0))) return {};

      const double depth = std::fma(HeightScale, Surface.Height, Thickness);
      if (depth <= 0.0) return {};

      const double gx = HeightScale * Surface.DX, gy = HeightScale * Surface.DY;

      // Use a scaled length only when squaring the slopes overflows.
      // Rationalise the change in ray direction to keep it accurate as the indices approach each other.

      const double len2 = std::fma(gx, gx, std::fma(gy, gy, 1.0));
      const double nz = std::isfinite(len2) ? 1.0 / std::sqrt(len2) : 0.5 / std::hypot(0.5 * gx, 0.5 * gy, 0.5);
      const double cosine = Eta * nz;
      const double q = Complement / (std::sqrt(Complement + cosine * cosine) + cosine);
      const double bend = q * nz;
      const double weight = (Eta > 0.0) ? bend / (Eta + bend) : 1.0;
      return { depth * (gx * weight), depth * (gy * weight) };
   }
};

//********************************************************************************************************************
// Copy the overlap of the target and source verbatim for a pointwise draw.  The remainder is already clear.

static void copy_refraction_input(objBitmap &Target, TClipRectangle<int> Output, const filter_surface_view &Source,
   int InputX, int InputY)
{
   Output.shrinking({ Source.Valid.left - InputX, Source.Valid.top - InputY,
      Source.Valid.right - InputX, Source.Valid.bottom - InputY });
   if (not Output.valid()) return;

   const size_t bytes = size_t(Output.width()) * 4;
   for (int y = Output.top; y < Output.bottom; y++) {
      const auto dest = Target.Data + std::ptrdiff_t(y) * Target.LineWidth + std::ptrdiff_t(Output.left) * 4;
      const auto src = Source.row(y + InputY) + std::ptrdiff_t(Output.left + InputX) * 4;
      std::memcpy(dest, src, bytes);
   }
}

/*********************************************************************************************************************
-ACTION-
Draw: Render the refracted input to the target bitmap.

-END-
*********************************************************************************************************************/

static ERR REFRACTIONFX_Draw(extRefractionFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   double min_ior, max_ior;
   param_range_bounds(Self, REFRACTION_PARAM_INSIDE_IOR, Self->InsideIOR, min_ior, max_ior);
   if (min_ior < Self->OutsideIOR) return ERR::NoSupport;

   const auto target = Self->Target;
   if ((not target) or (target->BytesPerPixel != 4)) return ERR::InvalidState;

   const auto &render = *Self->Filter->Render;
   refraction_lengths lengths;
   if (auto error = resolve_refraction_lengths(*Self, render, lengths); error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
   }

   filter_derivatives stencil;
   if (auto error = stencil.prepare(render.Transform, lengths.UnitX, lengths.UnitY); error != ERR::Okay) return error;

   const TClipRectangle<int> clip = { target->Clip.Left, target->Clip.Top, target->Clip.Right, target->Clip.Bottom };
   const auto coverage = filter_coverage_region(render, step->Subregion);
   const auto output = filter_producer_region(render.Transform, coverage, clip);
   if (not output.valid()) return ERR::Okay;

   filter_surface_view input_view, source;
   if (auto error = get_source_view(Self, input_view, filter_input_role::INPUT); error != ERR::Okay) return error;
   if (auto error = working_input(Self, input_view, CS::SRGB, filter_alpha::STRAIGHT, source);
       error != ERR::Okay) return error;

   const int input_x = render.VectorClip.left - source.OriginX, input_y = render.VectorClip.top - source.OriginY;
   if (Self->identity(lengths.HeightScale * lengths.ScaleZ)) {
      copy_refraction_input(*target, output, source, input_x, input_y);
   }
   else {
      filter_param_sampler height_scale_map, thickness_map, ior_map;
      auto prepare_length = [&](refraction_param ID, double Constant, filter_param_sampler &Map) {
         if (auto error = prepare_param_sampler(Self, ID, Constant, Map, lengths.Diagonal);
             error != ERR::Okay) return error;
         if (Map.Bound and ((not std::isfinite(Map.Min * lengths.ScaleZ)) or
             (not std::isfinite(Map.Max * lengths.ScaleZ)))) return ERR::OutOfRange;
         return ERR::Okay;
      };
      if (auto error = prepare_length(REFRACTION_PARAM_HEIGHT_SCALE, lengths.HeightScale, height_scale_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_length(REFRACTION_PARAM_THICKNESS, lengths.Thickness, thickness_map);
          error != ERR::Okay) return error;

      if (auto error = prepare_param_sampler(Self, REFRACTION_PARAM_INSIDE_IOR, Self->InsideIOR, ior_map);
          error != ERR::Okay) return error;

      const auto height_input = planned_named_input(Self, Self->HeightInput.Name);
      if (not height_input) return ERR::FieldNotSet;
      filter_surface_view height_view;
      if (auto error = read_filter_input(Self, *height_input, height_view); error != ERR::Okay) return error;

      filter_scalar_source heights;
      if (auto error = heights.prepare(Self, height_view, height_input->Producer, Self->HeightChannel,
          Self->HeightEdgeMode); error != ERR::Okay) return error;

      const int height_x = render.VectorClip.left - height_view.OriginX;
      const int height_y = render.VectorClip.top - height_view.OriginY;
      const auto &transform = render.Transform;
      const auto producer = step->Inputs.front().Producer;
      const auto edge = Self->EdgeMode;
      auto region = producer ? producer->Subregion : render.FilterRegion;
      region.shrinking(render.FilterRegion);
      const auto sample_region = filter_producer_region(transform, region, source.Valid);
      const filter_rgba_sampler sampler { source.Data, source.Stride, sample_region.left, sample_region.top,
         sample_region.right, sample_region.bottom };
      const filter_rgba_sampler original { source.Data, source.Stride, source.Valid.left, source.Valid.top,
         source.Valid.right, source.Valid.bottom };
      const bool resolve_taps = sample_region.valid() and filter_resolves_taps(transform, FEM::CLAMP);
      const auto resolver = filter_region_resolver(transform, region, input_x, input_y, edge, source.Format);
      const bool nearest = Self->ResampleMethod IS VSM::NEIGHBOUR;
      const bool linear = (not nearest) and (effect_colour_space(Self) IS VCS::LINEAR_RGB);
      auto linear_sampler = sampler;
      if (linear) {
         filter_surface_view linear_source;
         if (auto error = working_input(Self, input_view, CS::LINEAR_RGB, filter_alpha::STRAIGHT, linear_source);
             error != ERR::Okay) return error;
         linear_sampler.Data = linear_source.Data;
         linear_sampler.Stride = linear_source.Stride;
      }
      const auto &format = *source.Bitmap->ColourFormat;
      const int alpha = format.AlphaPos >> 3;
      const refraction_ray ray(Self->OutsideIOR, Self->InsideIOR);

      const bool has_param_maps = height_scale_map.Bound or thickness_map.Bound or ior_map.Bound;
      const double const_height_scale = lengths.HeightScale * lengths.ScaleZ;
      const double const_thickness = lengths.Thickness * lengths.ScaleZ;
      auto constant_offset = [&](const filter_derivative &Surface, int, int) {
         return ray.offset(Surface, const_height_scale, const_thickness);
      };
      auto mapped_offset = [&](const filter_derivative &Surface, int X, int Y) {
         const int64_t scene_x = int64_t(render.VectorClip.left) + X;
         const int64_t scene_y = int64_t(render.VectorClip.top) + Y;
         const double height_scale = height_scale_map.sample_pixel(scene_x, scene_y) * lengths.ScaleZ;
         const double thickness = thickness_map.sample_pixel(scene_x, scene_y) * lengths.ScaleZ;
         const auto local_ray = ior_map.Bound ?
            refraction_ray(Self->OutsideIOR, ior_map.sample_pixel(scene_x, scene_y)) : ray;
         return local_ray.offset(Surface, height_scale, thickness);
      };

      constexpr auto kernel = FDM::SOBEL;
      auto render_rows = [&](int StartY, int EndY, auto Offset) {
         for (int y = StartY; y < EndY; y++) {
            const auto row = target->Data + std::ptrdiff_t(y) * target->LineWidth;
            auto draw_pixel = [&](int Index, const filter_derivative &Surface) {
               const int x = output.left + Index;
               const auto [dx, dy] = Offset(Surface, x, y);
               const auto dest = row + std::ptrdiff_t(x) * 4;
               if ((dx IS 0.0) and (dy IS 0.0)) {
                  if (auto pixel = original.pixel(x + input_x, y + input_y)) std::copy_n(pixel, 4, dest);
                  return;
               }

               const double sx = lookup_snap(double(x + input_x) + transform.sx * dx + transform.shx * dy);
               const double sy = lookup_snap(double(y + input_y) + transform.shy * dx + transform.sy * dy);
               // Preserve exact source colours at integer coordinates, even when interpolating in linear light.
               const bool interpolate_linear = linear and ((sx != std::floor(sx)) or (sy != std::floor(sy)));
               const auto &samples = interpolate_linear ? linear_sampler : sampler;
               if (resolve_taps) samples.sample(dest, sx, sy, resolver, nearest, alpha);
               else if (nearest) sampler.sample<filter_interpolation::NEAREST>(dest, sx, sy, edge);
               else samples.sample<filter_interpolation::BILINEAR>(dest, sx, sy, edge, alpha);
               if (not dest[alpha]) std::fill_n(dest, 4, uint8_t(0));
               else if (interpolate_linear) {
                  dest[format.RedPos >> 3] = glLinearRGB.invert(dest[format.RedPos >> 3]);
                  dest[format.GreenPos >> 3] = glLinearRGB.invert(dest[format.GreenPos >> 3]);
                  dest[format.BluePos >> 3] = glLinearRGB.invert(dest[format.BluePos >> 3]);
               }
            };
            stencil.sample_row(heights, output.left + height_x, y + height_y, output.width(), kernel, draw_pixel);
         }
      };

      // Each worker reads the same prepared sources and writes a separate band of the target.

      filter_rows(output.width(), output.top, output.bottom, [&](int Start, int End) {
         if (has_param_maps) render_rows(Start, End, mapped_offset);
         else render_rows(Start, End, constant_offset);
      }, 4);
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
EdgeMode: Controls how @FilterEffect.Input is sampled when a refracted ray leaves its region.
Lookup: FEM

The region is the primitive subregion of @FilterEffect.Input, or the filter region for a standard source.  The
default is `TRANSPARENT`.  When the client is rotated or skewed, `CLAMP`, `REPEAT` and `MIRROR` operate in the
region's own coordinates.

-FIELD-
HeightChannel: Selects the channel of a colour height map that supplies the height.
Lookup: MCH

The default is `LUMINANCE`, which is computed in linear light.  The red, green, blue and alpha channels are read as
stored, in the range 0 to 1.  Fully transparent pixels give a height of zero.  This field is ignored for
floating-point height maps.

-FIELD-
HeightEdgeMode: Controls how slope is measured at the edges of the height field.
Lookup: FEM

The slope at a pixel is measured from its neighbouring height samples.  This field controls neighbours that lie
beyond the height map's subregion, and has no effect on the depth.  `TRANSPARENT` treats a missing neighbour as level
with the pixel being measured.  The default is `CLAMP`.

Pixels that are not themselves covered by the height map are never refracted, whatever the edge mode.

*********************************************************************************************************************/

template<FEM extRefractionFX::*Field>
static ERR REFRACTIONFX_SET_Edge(extRefractionFX *Self, FEM Value)
{
   if ((Value < FEM::TRANSPARENT) or (Value > FEM::MIRROR)) return ERR::OutOfRange;
   return update_effect(Self, Self->*Field, Value);
}

static ERR REFRACTIONFX_SET_HeightChannel(extRefractionFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   return update_effect(Self, Self->HeightChannel, Value);
}

/*********************************************************************************************************************

-FIELD-
HeightMap: Selects an earlier effect in the same filter to supply the height field.

The effect must precede this one in the same @VectorFilter, and must produce either a colour image or a
floating-point scalar result.  Setting this field changes #HeightMapType to `REFERENCE`, and setting it to `NULL`
changes #HeightMapType to `NONE`.  The reference is cleared automatically if the referenced effect is freed.

Use #HeightMapType instead to read the height from a standard source such as `SourceAlpha`.

*********************************************************************************************************************/

static ERR REFRACTIONFX_GET_HeightMap(extRefractionFX *Self, objFilterEffect **Value)
{
   *Value = Self->HeightInput.Reference;
   return ERR::Okay;
}

static ERR REFRACTIONFX_SET_HeightMap(extRefractionFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, Self->HeightInput.Name, Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
HeightMapType: Selects the source of the height field.
Lookup: VSF

Set a standard source of `GRAPHIC`, `ALPHA`, `BKGD` or `BKGD_ALPHA` to read the height from it, or `NONE` to remove
the height field.  A standard source replaces any #HeightMap reference.  The type changes to `REFERENCE` when
#HeightMap is set, and other types return `ERR::NoSupport`.  The default is `NONE`, and the filter cannot be drawn
until a height source is selected.

*********************************************************************************************************************/

static ERR REFRACTIONFX_GET_HeightMapType(extRefractionFX *Self, VSF &Value)
{
   Value = Self->HeightInput.Source;
   return ERR::Okay;
}

static ERR REFRACTIONFX_SET_HeightMapType(extRefractionFX *Self, VSF Value)
{
   if (Value IS VSF::REFERENCE) {
      if (Self->HeightInput.Source != Value) {
         Self->HeightInput.Source = Value;
         if (Self->Filter) Self->Filter->GraphRevision++;
         effect_modified(Self);
      }
      return ERR::Okay;
   }

   if ((Value < VSF::NONE) or (Value > VSF::PREVIOUS)) return ERR::OutOfRange;
   return set_named_filter_input(Self, Self->HeightInput.Name, Value);
}

/*********************************************************************************************************************

-FIELD-
HeightScale: Converts the height sample to a physical height above #Thickness.

A height sample of 1 raises the surface by this distance.  HeightScale multiplies the slope of the surface as well as
its height, so it is the main control of the strength of the refraction.  The value must be finite and not negative.
Unless a parameter map is bound, a value of zero produces a flat surface that leaves the input
unchanged.

The value is expressed in @VectorFilter.PrimitiveUnits, and in bounding box units it is a multiple of the normalised
diagonal of the client's bounding box.  A percentage refers to the normalised diagonal of the filter region.  The
default is `10%`.  This field accepts a parameter map.

-FIELD-
InsideIOR: Sets the refractive index of the transparent layer.

The value must be finite and greater than zero, and defaults to 1.5 (glass).  Water is approximately 1.33.  The
refraction strengthens as the index rises above #OutsideIOR, and equal indices reproduce the input unchanged.  Total
internal reflection is not supported: if InsideIOR is less than #OutsideIOR, drawing fails with `ERR::NoSupport`.

-FIELD-
OutsideIOR: Sets the refractive index of the surrounding medium.

The value must be finite and greater than zero, and defaults to 1 (air).  It must not exceed #InsideIOR when the
effect is drawn.

*********************************************************************************************************************/

template<double extRefractionFX::*Field>
static ERR REFRACTIONFX_SET_IOR(extRefractionFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Value <= 0.0) return ERR::OutOfRange;
   return update_effect(Self, Self->*Field, Value);
}

/*********************************************************************************************************************

-FIELD-
ResampleMethod: Selects the interpolation of the refracted colour image.
Lookup: VSM

Use `NEIGHBOUR` for nearest-neighbour sampling or `BILINEAR` for alpha-weighted bilinear sampling.  The default is
`BILINEAR`, which `AUTO` also selects.  Other values return `ERR::NoSupport`.

*********************************************************************************************************************/

static ERR REFRACTIONFX_SET_ResampleMethod(extRefractionFX *Self, VSM Value)
{
   if ((Value != VSM::AUTO) and (Value != VSM::NEIGHBOUR) and (Value != VSM::BILINEAR)) return ERR::NoSupport;
   return update_effect(Self, Self->ResampleMethod, Value);
}

/*********************************************************************************************************************

-FIELD-
Thickness: Sets the base thickness of the layer before the scaled height is added.

Thickness deepens the layer evenly, so that the slope of the surface displaces the image further without changing the
slope itself.  It has no effect where the surface is flat.  The value must be finite and not negative, and is
measured in the same units as #HeightScale.  The default is zero.  This field accepts a parameter map.

-FIELD-
UnitX: Sets the horizontal spacing between height samples.

The slope is measured from height samples taken this distance either side of each pixel.  Wider spacing smooths the
slope and responds to broader features of the height field.  The value is expressed in @VectorFilter.PrimitiveUnits,
and in bounding box units it is a fraction of the client's bounding box width.  A percentage refers to the width of
the filter region.

The value must be greater than zero.  By default the spacing is undefined and reads as NaN, in which case neighbouring
device pixels are sampled.  Write NaN to restore the default.  If only one axis is defined, the other is sampled at
an interval of one device pixel.

-FIELD-
UnitY: Sets the vertical spacing between height samples.

The value is expressed in @VectorFilter.PrimitiveUnits, and in bounding box units it is a fraction of the client's
bounding box height.  A percentage refers to the height of the filter region.  Refer to #UnitX for further details.

*********************************************************************************************************************/

template<Unit extRefractionFX::*Field, bool Spacing = false>
static ERR REFRACTIONFX_SET_Length(extRefractionFX *Self, Unit &Value)
{
   if constexpr (Spacing) {
      if (Value.defined() and ((not std::isfinite(Value.Value)) or (Value.Value <= 0))) return ERR::OutOfRange;
   }
   else {
      if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
      if (Value.Value < 0) return ERR::OutOfRange;
   }

   auto &field = Self->*Field;
   if ((field.Value != Value.Value) or (field.scaled() != Value.scaled())) {
      field = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feRefraction`, with unprefixed attributes named after the fields.  Fields at their default
values are omitted, and the sample spacing is written as `kernelUnitLength` when both axes are defined.  Use
@VectorFilter.EffectXML to include the `in` and `heightMap` references and any `xvg:param` children.

-END-

*********************************************************************************************************************/

ERR refraction_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extRefractionFX &)Base;
   Element.Name = "xvg:feRefraction";
   write_filter_xml_channel(Element, "heightChannel", Effect.HeightChannel, MCH::LUMINANCE);
   if (Effect.HeightEdgeMode != FEM::CLAMP) {
      Element.attribute("heightEdgeMode", filter_xml_edge_name(Effect.HeightEdgeMode));
   }
   if ((Effect.HeightScale.Value != 0.1) or (not Effect.HeightScale.scaled())) {
      write_filter_xml_unit(Element, "heightScale", Effect.HeightScale);
   }
   if (Effect.Thickness.Value != 0) write_filter_xml_unit(Element, "thickness", Effect.Thickness);
   if (Effect.OutsideIOR != 1.0) Element.attribute("outsideIOR", Effect.OutsideIOR);
   if (Effect.InsideIOR != 1.5) Element.attribute("insideIOR", Effect.InsideIOR);

   if (Effect.UnitX.defined() and Effect.UnitY.defined()) {
      Element.attribute("kernelUnitLength", format_filter_xml_units(Element, Effect.UnitX, Effect.UnitY));
   }
   else {
      write_filter_xml_unit(Element, "unitX", Effect.UnitX);
      write_filter_xml_unit(Element, "unitY", Effect.UnitY);
   }

   if (Effect.EdgeMode != FEM::TRANSPARENT) Element.attribute("edgeMode", filter_xml_edge_name(Effect.EdgeMode));
   if (Effect.ResampleMethod IS VSM::NEIGHBOUR) Element.attribute("image-rendering", "optimizeSpeed");
   else write_filter_xml_resampling(Element, Effect.ResampleMethod);
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_refraction_def.c"

static const FieldArray clRefractionFXFields[] = {
   { "HeightScale",    FDF_UNIT|FDF_RW, nullptr, REFRACTIONFX_SET_Length<&extRefractionFX::HeightScale> },
   { "Thickness",      FDF_UNIT|FDF_RW, nullptr, REFRACTIONFX_SET_Length<&extRefractionFX::Thickness> },
   { "UnitX",          FDF_UNIT|FDF_RW, nullptr, REFRACTIONFX_SET_Length<&extRefractionFX::UnitX, true> },
   { "UnitY",          FDF_UNIT|FDF_RW, nullptr, REFRACTIONFX_SET_Length<&extRefractionFX::UnitY, true> },
   { "OutsideIOR",     FDF_DOUBLE|FDF_RW, nullptr, REFRACTIONFX_SET_IOR<&extRefractionFX::OutsideIOR> },
   { "InsideIOR",      FDF_DOUBLE|FDF_RW, nullptr, REFRACTIONFX_SET_IOR<&extRefractionFX::InsideIOR> },
   { "HeightChannel",  FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, REFRACTIONFX_SET_HeightChannel, &clRefractionFXMCH },
   { "HeightEdgeMode", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, REFRACTIONFX_SET_Edge<&extRefractionFX::HeightEdgeMode>, &clRefractionFXFEM },
   { "EdgeMode",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, REFRACTIONFX_SET_Edge<&extRefractionFX::EdgeMode>, &clRefractionFXFEM },
   { "ResampleMethod", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, REFRACTIONFX_SET_ResampleMethod, &clRefractionFXVSM },
   { "HeightMap",      FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, REFRACTIONFX_GET_HeightMap, REFRACTIONFX_SET_HeightMap, CLASSID::FILTEREFFECT },
   { "HeightMapType",  FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, REFRACTIONFX_GET_HeightMapType, REFRACTIONFX_SET_HeightMapType, &clRefractionFXVSF },
   { "XMLDef",         FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_refractionfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::REFRACTIONFX),
      fl::Name("RefractionFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clRefractionFXActions),
      fl::Fields(clRefractionFXFields),
      fl::Size(sizeof(extRefractionFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_refractionfx(const extFilterEffect *Effect)
{
   return {
      filter_inputs::SINGLE,
      [](const filter_step &Step) { return ((const extRefractionFX *)Step.Effect)->sampling(); }
   };
}

#ifdef UNIT_TESTS
#include "../tests/unit_filter_refraction.cpp"
#endif
