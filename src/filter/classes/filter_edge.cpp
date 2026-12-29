/*********************************************************************************************************************

-CLASS-
EdgeFX: Measures the slope of a height field to detect edges or produce derivative and normal maps.

EdgeFX treats @FilterEffect.Input as a height field and measures how steeply it rises at each pixel.  A floating-point
input, such as the output of an effect with an `OutputMode` of `HEIGHT`, is read directly.  For a colour input,
#Channel selects the component that supplies the height.  The slope is measured with the kernel selected by #Method,
from neighbouring samples spaced by #UnitX and #UnitY, and multiplied by #Strength.

#OutputMode selects what is produced from the slope:

<list type="bullet">
<li>`MAGNITUDE` outputs the steepness of the slope as a floating-point scalar map, for edge detection, outlines and
wear masks.</li>
<li>`DIRECTIONAL` outputs the signed slope in the direction of #Angle as a floating-point scalar map.  Positive values
rise in that direction.  This is useful for directional relief and for masks such as snow on upward-facing
slopes.</li>
<li>`GRADIENT` outputs the slope as a floating-point vector map, for use as a direction field or displacement map.</li>
<li>`NORMAL` outputs the surface normal of the height field as a colour image, scaling heights by #HeightScale.  The
result can be supplied to the normal map inputs of @LightingFX and @DisplacementFX.</li>
</list>

Floating-point maps cannot be the final effect of a filter.  Feed them to an effect such as @GradientMapFX to
visualise them.

Floating-point outputs measure the slope in client user coordinates, so the client's transform, including rotation and
shear, does not change them.  Normal maps are oriented to the scene, as @LightingFX stores them, so that they shade
correctly when the client is transformed.  When @VectorFilter.PrimitiveUnits is `BOUNDING_BOX`, the slope is measured
per normalised diagonal of the client's bounding box.

#EdgeMode controls samples beyond the input's region.  The default of `CLAMP` extends the edge of the input, so that a
constant height has no slope.  `TRANSPARENT` reads zero outside the input, so that the boundary of the input is
detected as an edge.

#Strength, #Angle, #HeightScale, #UnitX and #UnitY accept parameter maps through @FilterEffect.SetKey() or
`xvg:param` children.  A mapped value scales or orients the local slope without adding slope at the edges of the map.

SVG documents can use the effect with the `xvg:feEdge` element.  Refer to the XVG Reference Manual for its attributes.

-END-

TODO: Shared 8-bit height dequantisation with `LightingFX` and `RefractionFX` for smoother normals from 8-bit images.

*********************************************************************************************************************/

#include "filter_derivatives.h"

enum edge_param : uint16_t {
   EDGE_PARAM_STRENGTH, EDGE_PARAM_ANGLE, EDGE_PARAM_HEIGHT_SCALE, EDGE_PARAM_UNIT_X, EDGE_PARAM_UNIT_Y
};

static constexpr double EDGE_INFINITY = std::numeric_limits<double>::infinity();

static constexpr std::array glEdgeParams {
   filter_param_desc { "Strength", "strength", EDGE_PARAM_STRENGTH,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, EDGE_INFINITY, FEM::CLAMP },
   filter_param_desc { "Angle", "angle", EDGE_PARAM_ANGLE,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -EDGE_INFINITY, EDGE_INFINITY, FEM::CLAMP },
   filter_param_desc { "HeightScale", "heightScale", EDGE_PARAM_HEIGHT_SCALE,
      filter_param_kind::UNIT, filter_param_cadence::PIXEL, 0.0, EDGE_INFINITY, FEM::CLAMP },
   filter_param_desc { "UnitX", "unitX", EDGE_PARAM_UNIT_X,
      filter_param_kind::UNIT, filter_param_cadence::PIXEL,
      std::numeric_limits<double>::denorm_min(), EDGE_INFINITY, FEM::CLAMP },
   filter_param_desc { "UnitY", "unitY", EDGE_PARAM_UNIT_Y,
      filter_param_kind::UNIT, filter_param_cadence::PIXEL,
      std::numeric_limits<double>::denorm_min(), EDGE_INFINITY, FEM::CLAMP }
};

static filter_surface_format edge_output_format(EOM Mode)
{
   switch (Mode) {
      case EOM::GRADIENT: return filter_surface_format::VECTOR_F32;
      case EOM::NORMAL:   return filter_surface_format::RGBA8;
      default:            return filter_surface_format::SCALAR_F32;
   }
}

class extEdgeFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::EDGEFX;
   static constexpr CSTRING CLASS_NAME = "EdgeFX";
   using create = kt::Create<extEdgeFX>;

   // Exported fields follow the order of the field table.  Eight-byte fields precede four-byte fields.
   Unit UnitX;
   Unit UnitY;
   Unit HeightScale = Unit(1.0);
   double Strength = 1.0;
   double Angle = 0.0;
   MCH Channel = MCH::LUMINANCE;
   FDM Method = FDM::SOBEL;
   EOM OutputMode = EOM::MAGNITUDE;
   FEM EdgeMode = FEM::CLAMP;

   filter_effect_extension Extension = {
      .Format = filter_surface_format::SCALAR_F32,
      .Params = glEdgeParams,
      .ParamActive = [](const extFilterEffect *Effect, uint16_t ParamID) {
         const auto mode = ((const extEdgeFX *)Effect)->OutputMode;
         return (ParamID IS EDGE_PARAM_STRENGTH) or (ParamID >= EDGE_PARAM_UNIT_X) or
            ((ParamID IS EDGE_PARAM_ANGLE) and (mode IS EOM::DIRECTIONAL)) or
            ((ParamID IS EDGE_PARAM_HEIGHT_SCALE) and (mode IS EOM::NORMAL));
      }
   };

   extEdgeFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }

   // True if every output pixel is flat, so that no neighbouring samples are needed.

   bool flat() const {
      if ((Strength IS 0.0) and (not active_filter_param(this, EDGE_PARAM_STRENGTH))) return true;
      return (OutputMode IS EOM::NORMAL) and (HeightScale.Value IS 0.0) and
         (not active_filter_param(this, EDGE_PARAM_HEIGHT_SCALE));
   }

   filter_sampling sampling() const;
};

//********************************************************************************************************************
// Resolve HeightScale in primitive units for parameter sampling, and the stencil spacing in client user space.
// ScaleZ converts slopes in client user units to slopes per primitive unit.

struct edge_lengths {
   double HeightScale, UnitX, UnitY, Diagonal, ScaleZ;
   double RefX, RefY, ScaleX, ScaleY;
};

static ERR resolve_edge_lengths(const extEdgeFX &Effect, const filter_render_context &Render, edge_lengths &Lengths)
{
   const bool bounding_box = Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX;
   const double scale_x = bounding_box ? Render.ClientBounds.width() : 1.0;
   const double scale_y = bounding_box ? Render.ClientBounds.height() : 1.0;
   if ((scale_x <= 0) or (scale_y <= 0)) return ERR::NothingDone;

   const double width = Render.FilterRegion.width() / scale_x, height = Render.FilterRegion.height() / scale_y;
   const double diagonal = filter_render_context::normalised_diagonal(width, height);
   const double scale_z = bounding_box ? filter_render_context::normalised_diagonal(scale_x, scale_y) : 1.0;
   Lengths = {
      (Effect.OutputMode IS EOM::NORMAL) ? filter_length(Effect.HeightScale, diagonal, 0.0) : 0.0,
      filter_length(Effect.UnitX, width, Effect.UnitX.Value) * scale_x,
      filter_length(Effect.UnitY, height, Effect.UnitY.Value) * scale_y,
      diagonal, scale_z, width * scale_x, height * scale_y, scale_x, scale_y
   };
   if ((not std::isfinite(scale_z)) or (not std::isfinite(Lengths.HeightScale * scale_z)) or
       (Effect.UnitX.defined() and (not std::isfinite(Lengths.UnitX))) or
       (Effect.UnitY.defined() and (not std::isfinite(Lengths.UnitY)))) return ERR::OutOfRange;
   return ERR::Okay;
}

//********************************************************************************************************************
// Wrapping edge modes read the opposite borders, so they need the whole input.  Other modes read the stencil's
// reach.  An invalid reach is reported as NaN so that planning fails.

filter_sampling extEdgeFX::sampling() const
{
   constexpr double invalid = std::numeric_limits<double>::quiet_NaN();
   if ((EdgeMode IS FEM::REPEAT) or (EdgeMode IS FEM::MIRROR)) {
      return { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED, filter_sampling::UNBOUNDED, true };
   }

   if (flat()) return {};
   if ((not Filter) or (not Filter->Render)) return { filter_access::BOUNDED, invalid, invalid };

   const auto &render = *Filter->Render;
   edge_lengths lengths;
   if (auto error = resolve_edge_lengths(*this, render, lengths); error != ERR::Okay) {
      if (error IS ERR::NothingDone) return {};
      return { filter_access::BOUNDED, invalid, invalid };
   }

   filter_derivatives stencil;
   if (stencil.prepare(render.ToScene, lengths.UnitX, lengths.UnitY) != ERR::Okay) {
      return { filter_access::BOUNDED, invalid, invalid };
   }

   const auto x_map = active_filter_param(this, EDGE_PARAM_UNIT_X);
   const auto y_map = active_filter_param(this, EDGE_PARAM_UNIT_Y);
   if (x_map or y_map) {
      const auto max_spacing = [](const filter_param_binding *Map, double Constant, double Scale,
         double Reference, double Default) {
         double max = std::isnan(Constant) ? Default : Constant;
         if (Map) {
            for (const auto &bound : { Map->Min, Map->Max }) {
               const double value = bound.Value * (bound.scaled() ? Reference : Scale);
               if ((not std::isfinite(value)) or (value <= 0.0)) return std::numeric_limits<double>::infinity();
               max = std::max(max, value);
            }
         }
         return max;
      };
      const auto &m = render.ToScene;
      const double max_x = max_spacing(x_map, lengths.UnitX, lengths.ScaleX, lengths.RefX,
         1.0 / std::hypot(m.sx, m.shy));
      const double max_y = max_spacing(y_map, lengths.UnitY, lengths.ScaleY, lengths.RefY,
         1.0 / std::hypot(m.shx, m.sy));
      if (auto error = stencil.prepare(m, max_x, max_y); error != ERR::Okay) {
         return { filter_access::BOUNDED, invalid, invalid, false, error };
      }
      // A smaller spacing than the maximum can require bilinear interpolation even when the maximum is integral.
      stencil.IntegerGrid = false;
   }

   const auto [x, y] = stencil.reach(Method);
   return { filter_access::BOUNDED, x, y };
}

//********************************************************************************************************************
// Converts a numerical result to a stored sample.  Results that overflow a float are invalid, and negative zero is
// stored as zero.

static float edge_sample(double Value)
{
   if ((not std::isfinite(Value)) or (std::abs(Value) > double(std::numeric_limits<float>::max()))) {
      return INVALID_FILTER_SAMPLE;
   }
   const auto sample = float(Value);
   return (sample IS 0.0f) ? 0.0f : sample;
}

//********************************************************************************************************************
// The upward unit normal of the surface z = K * h, given the gradient (DX, DY) of h.  Scaling by the largest
// component keeps the result exact for any finite gradient, and for K from the smallest positive value to infinity.

static std::array<double, 3> edge_normal(double DX, double DY, double K)
{
   if ((not (K > 0.0)) or ((DX IS 0.0) and (DY IS 0.0))) return { 0.0, 0.0, 1.0 };
   const double inv_k = 1.0 / K;
   if (not std::isfinite(inv_k)) return { 0.0, 0.0, 1.0 };

   const double m = std::max({ std::abs(DX), std::abs(DY), inv_k });
   const double x = DX / m, y = DY / m, z = inv_k / m;
   const double length = std::hypot(x, y, z);
   return { -x / length, -y / length, z / length };
}

/*********************************************************************************************************************
-ACTION-
Draw: Render the slope of the input to the effect's result.

-END-
*********************************************************************************************************************/

static ERR EDGEFX_Draw(extEdgeFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;
   const auto mode = Self->OutputMode;

   // Both targets use local coordinates positioned at the processing rectangle.

   objBitmap *bitmap = nullptr;
   filter_surface_view numeric;
   float *numeric_data = nullptr;
   TClipRectangle<int> clip;
   if (mode IS EOM::NORMAL) {
      bitmap = Self->Target;
      if ((not bitmap) or (bitmap->BytesPerPixel != 4)) return ERR::InvalidState;
      clip = { bitmap->Clip.Left, bitmap->Clip.Top, bitmap->Clip.Right, bitmap->Clip.Bottom };
   }
   else {
      if (auto error = get_numeric_target(Self, numeric, numeric_data); error != ERR::Okay) return error;
      if (numeric.Format != edge_output_format(mode)) return ERR::InvalidState;
      clip = numeric.Valid;
   }

   edge_lengths lengths;
   if (auto error = resolve_edge_lengths(*Self, render, lengths); error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
   }

   filter_derivatives stencil;
   if (auto error = stencil.prepare(render.Transform, lengths.UnitX, lengths.UnitY); error != ERR::Okay) return error;

   const auto coverage = filter_coverage_region(render, step->Subregion);
   const auto output = filter_producer_region(render.Transform, coverage, clip);
   if (not output.valid()) return ERR::Okay;

   filter_surface_view source;
   if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;
   if (source.Format IS filter_surface_format::VECTOR_F32) return ERR::NoSupport;

   filter_scalar_source heights;
   if (auto error = heights.prepare(Self, source, step->Inputs.front().Producer, Self->Channel, Self->EdgeMode);
       error != ERR::Okay) return error;

   // Only the parameters that apply to the output mode are sampled.

   filter_param_sampler strength_map, angle_map, height_scale_map, unit_x_map, unit_y_map;
   if (auto error = prepare_param_sampler(Self, EDGE_PARAM_UNIT_X, lengths.UnitX, unit_x_map,
       lengths.RefX, lengths.ScaleX); error != ERR::Okay) return error;
   if (auto error = prepare_param_sampler(Self, EDGE_PARAM_UNIT_Y, lengths.UnitY, unit_y_map,
       lengths.RefY, lengths.ScaleY); error != ERR::Okay) return error;
   const bool mapped_spacing = unit_x_map.Bound or unit_y_map.Bound;
   std::atomic_bool invalid_spacing = false;
   if (auto error = prepare_param_sampler(Self, EDGE_PARAM_STRENGTH, Self->Strength, strength_map);
       error != ERR::Okay) return error;

   if (mode IS EOM::DIRECTIONAL) {
      if (auto error = prepare_param_sampler(Self, EDGE_PARAM_ANGLE, Self->Angle, angle_map); error != ERR::Okay) {
         return error;
      }
   }
   else if (mode IS EOM::NORMAL) {
      if (auto error = prepare_param_sampler(Self, EDGE_PARAM_HEIGHT_SCALE, lengths.HeightScale, height_scale_map,
          lengths.Diagonal); error != ERR::Okay) return error;
      if (height_scale_map.Bound and ((not std::isfinite(height_scale_map.Min * lengths.ScaleZ)) or
          (not std::isfinite(height_scale_map.Max * lengths.ScaleZ)))) return ERR::OutOfRange;
   }

   if (not active_filter_step(Self)) return ERR::InvalidState;

   const int input_x = render.VectorClip.left - source.OriginX, input_y = render.VectorClip.top - source.OriginY;
   const auto kernel = Self->Method;
   const auto boundary = (Self->EdgeMode IS FEM::TRANSPARENT) ?
      filter_derivative_boundary::ZERO : filter_derivative_boundary::FLAT;
   const double scale_z = lengths.ScaleZ;
   const bool angle_mapped = angle_map.Bound;
   const auto [fixed_cos, fixed_sin] = ((mode IS EOM::DIRECTIONAL) and (not angle_mapped)) ?
      filter_direction(Self->Angle) : std::pair { 0.0, 0.0 };

   // Normal maps are oriented to the scene, as LightingFX stores them.  The inverse transpose of the client's linear
   // transform takes the gradient to device axes, and heights are scaled by the client's uniform scale.  The
   // adjugate is applied here and the determinant is folded into the slope multiplier, so that neither can
   // overflow the gradient.

   const auto &transform = render.Transform;
   const double det = transform.determinant();
   const double orientation = (det < 0) ? -1.0 : 1.0;
   const double normal_xx = orientation * transform.sy, normal_xy = -orientation * transform.shy;
   const double normal_yx = -orientation * transform.shx, normal_yy = orientation * transform.sx;
   const double normal_scale = scale_z * (render.uniform_scale() / std::abs(det));

   int out_r = 0, out_g = 0, out_b = 0, out_a = 0;
   if (bitmap) {
      out_r = bitmap->ColourFormat->RedPos >> 3;
      out_g = bitmap->ColourFormat->GreenPos >> 3;
      out_b = bitmap->ColourFormat->BluePos >> 3;
      out_a = bitmap->ColourFormat->AlphaPos >> 3;
   }
   const auto float_stride = std::ptrdiff_t(numeric.Stride / sizeof(float));

   // The output mode is a template parameter so that the pixel loop does not branch on it.

   auto render_rows = [&]<EOM Mode>(int StartY, int EndY) {
      auto local_stencil = stencil;
      auto last_x = lengths.UnitX, last_y = lengths.UnitY;
      for (int y = StartY; y < EndY; y++) {
         const int64_t scene_y = int64_t(render.VectorClip.top) + y;
         uint8_t *byte_row = bitmap ? bitmap->Data + std::ptrdiff_t(y) * bitmap->LineWidth : nullptr;
         float *float_row = bitmap ? nullptr : numeric_data + std::ptrdiff_t(y) * float_stride;
         for (int x = output.left; x < output.right; x++) {
            const int64_t scene_x = int64_t(render.VectorClip.left) + x;
            if (mapped_spacing) {
               const double ux = unit_x_map.sample_pixel(scene_x, scene_y);
               const double uy = unit_y_map.sample_pixel(scene_x, scene_y);
               const auto changed = [](double Value, double Last) {
                  return (Value != Last) and (not (std::isnan(Value) and std::isnan(Last)));
               };
               if (changed(ux, last_x) or changed(uy, last_y)) {
                  if (local_stencil.prepare(transform, ux, uy) != ERR::Okay) {
                     invalid_spacing.store(true, std::memory_order_relaxed);
                     return;
                  }
                  last_x = ux;
                  last_y = uy;
               }
            }
            const auto slope = local_stencil.sample(heights, x + input_x, y + input_y, kernel, boundary, true);
            const double strength = strength_map.sample_pixel(scene_x, scene_y);

            if constexpr (Mode IS EOM::NORMAL) {
               const auto dest = byte_row + std::ptrdiff_t(x) * 4;
               if (not slope.Valid) {
                  ((uint32_t *)dest)[0] = 0;
                  continue;
               }
               const double k = strength * height_scale_map.sample_pixel(scene_x, scene_y) * normal_scale;
               const auto normal = edge_normal((normal_xx * slope.DX) + (normal_xy * slope.DY),
                  (normal_yx * slope.DX) + (normal_yy * slope.DY), k);
               dest[out_r] = encode_normal_channel(normal[0]);
               dest[out_g] = encode_normal_channel(normal[1]);
               dest[out_b] = encode_normal_channel(normal[2]);
               dest[out_a] = 255;
            }
            else if constexpr (Mode IS EOM::GRADIENT) {
               const auto dest = float_row + std::ptrdiff_t(x) * 2;
               float gx = INVALID_FILTER_SAMPLE, gy = INVALID_FILTER_SAMPLE;
               if (slope.Valid) {
                  gx = edge_sample(strength * (slope.DX * scale_z));
                  gy = edge_sample(strength * (slope.DY * scale_z));
                  if ((not std::isfinite(gx)) or (not std::isfinite(gy))) gx = gy = INVALID_FILTER_SAMPLE;
               }
               dest[0] = gx;
               dest[1] = gy;
            }
            else {
               double value = std::numeric_limits<double>::quiet_NaN();
               if (slope.Valid) {
                  const double dx = slope.DX * scale_z, dy = slope.DY * scale_z;
                  if constexpr (Mode IS EOM::DIRECTIONAL) {
                     auto [c, s] = std::pair(fixed_cos, fixed_sin);
                     if (angle_mapped) std::tie(c, s) = filter_direction(angle_map.sample_pixel(scene_x, scene_y));
                     value = strength * ((dx * c) + (dy * s));
                  }
                  else value = strength * std::hypot(dx, dy);
               }
               float_row[x] = edge_sample(value);
            }
         }
      }
   };

   auto render_band = [&](int StartY, int EndY) {
      switch (mode) {
         case EOM::DIRECTIONAL: render_rows.template operator()<EOM::DIRECTIONAL>(StartY, EndY); break;
         case EOM::GRADIENT:    render_rows.template operator()<EOM::GRADIENT>(StartY, EndY); break;
         case EOM::NORMAL:      render_rows.template operator()<EOM::NORMAL>(StartY, EndY); break;
         default:               render_rows.template operator()<EOM::MAGNITUDE>(StartY, EndY); break;
      }
   };

   // Each worker reads the same prepared sources and writes a separate band of the target.

   filter_rows(output.width(), output.top, output.bottom, render_band);

   return invalid_spacing.load(std::memory_order_relaxed) ? ERR::OutOfRange : ERR::Okay;
}

//********************************************************************************************************************

template<class T>
static ERR update_edge(extEdgeFX *Self, T &Field, T Value)
{
   if (Field != Value) {
      Field = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Angle: Sets the direction of the slope measured by the `DIRECTIONAL` output mode.

The angle is in degrees, measured clockwise from the positive X axis of the client's user space: 0 points right, 90
points down, 180 points left and 270 points up.  The output is positive where the height rises in this direction.
The value must be finite and defaults to zero.  It is ignored by other output modes.  This field accepts a parameter
map.

*********************************************************************************************************************/

static ERR EDGEFX_SET_Angle(extEdgeFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_edge(Self, Self->Angle, Value);
}

/*********************************************************************************************************************

-FIELD-
Channel: Selects the channel of a colour input that supplies the height.
Lookup: MCH

The default is `LUMINANCE`, which is computed in linear light.  The red, green, blue and alpha channels are read as
stored, in the range 0 to 1.  Fully transparent pixels give a height of zero.  Use `ALPHA` to detect the smooth outline
of an anti-aliased shape on a transparent background, and the colour channels to detect edges within it.  This field
is ignored for floating-point inputs.

*********************************************************************************************************************/

static ERR EDGEFX_SET_Channel(extEdgeFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   return update_edge(Self, Self->Channel, Value);
}

/*********************************************************************************************************************

-FIELD-
EdgeMode: Controls samples that lie beyond the input's region.
Lookup: FEM

The region is the primitive subregion of @FilterEffect.Input, or the filter region for a standard source.  The
default is `CLAMP`, which extends the edge of the input so that a constant height has no slope at its boundary.
`TRANSPARENT` reads a height of zero outside the input, so that the boundary of a raised input is detected as an edge.
`REPEAT` and `MIRROR` tile the input, which requires the input's whole region to be processed.

If the primitive subregion of this effect is larger than its input's, pixels beyond the input are measured from the
extended input.  Under modes other than `TRANSPARENT`, pixels whose own height is missing are left uncovered.

*********************************************************************************************************************/

static ERR EDGEFX_SET_EdgeMode(extEdgeFX *Self, FEM Value)
{
   if ((Value < FEM::TRANSPARENT) or (Value > FEM::MIRROR)) return ERR::OutOfRange;
   return update_edge(Self, Self->EdgeMode, Value);
}

/*********************************************************************************************************************

-FIELD-
HeightScale: Converts the height sample to a physical height for the `NORMAL` output mode.

A height sample of 1 raises the surface by this distance, so larger values steepen the surface and tilt its normals
further from the viewer.  The value must be finite and not negative, and zero produces a flat normal map.  It is
ignored by other output modes.

The value is expressed in @VectorFilter.PrimitiveUnits, and in bounding box units it is a multiple of the normalised
diagonal of the client's bounding box.  A percentage refers to the normalised diagonal of the filter region.  The
default is 1.  This field accepts a parameter map.

*********************************************************************************************************************/

template<Unit extEdgeFX::*Field, bool Spacing = false>
static ERR EDGEFX_SET_Length(extEdgeFX *Self, Unit &Value)
{
   if constexpr (Spacing) {
      if (Value.defined() and ((not std::isfinite(Value.Value)) or (Value.Value <= 0))) return ERR::OutOfRange;
   }
   else {
      if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
      if (Value.Value < 0) return ERR::OutOfRange;
   }

   auto &field = Self->*Field;
   if ((field.Value != Value.Value) or (field.scaled() != Value.scaled()) or
       (field.defined() != Value.defined())) {
      field = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Method: Selects the kernel that measures the slope.
Lookup: FDM

The default is `SOBEL`.  `SCHARR` responds more evenly to edges at different angles, and `CENTRAL` reads only the four
neighbours on the axes, giving the sharpest response to fine detail.  All three are exact on a linear slope.

*********************************************************************************************************************/

static ERR EDGEFX_SET_Method(extEdgeFX *Self, FDM Value)
{
   if ((Value < FDM::SOBEL) or (Value > FDM::CENTRAL)) return ERR::OutOfRange;
   return update_edge(Self, Self->Method, Value);
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects what the effect produces from the measured slope.
Lookup: EOM

The default is `MAGNITUDE`.  `MAGNITUDE` and `DIRECTIONAL` produce floating-point scalar maps and `GRADIENT` produces a
floating-point vector map, none of which can be the final effect of a filter.  `NORMAL` produces a normal map with Y
pointing down, as stored by @LightingFX in its `NORMAL` mode.  Its X and Y axes are those of the scene rather than the
client, and heights are scaled with the client.  A flat surface is encoded as `(128, 128, 255)`.  With an untransformed
client, the result matches that of @LightingFX for a #HeightScale of twice its `Scale`.

Pixels whose height is missing are invalid in floating-point maps, and transparent in a normal map.

*********************************************************************************************************************/

static ERR EDGEFX_SET_OutputMode(extEdgeFX *Self, EOM Value)
{
   if ((Value < EOM::MAGNITUDE) or (Value > EOM::NORMAL)) return ERR::OutOfRange;
   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      Self->Extension.Format = edge_output_format(Value);
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Strength: Multiplies the measured slope.
Range: [0,)

The value must be finite and not negative, and defaults to 1.  Zero gives a flat result everywhere the input is
covered.  This field accepts a parameter map.

*********************************************************************************************************************/

static ERR EDGEFX_SET_Strength(extEdgeFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Value < 0) return ERR::OutOfRange;
   return update_edge(Self, Self->Strength, Value);
}

/*********************************************************************************************************************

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

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feEdge`, with unprefixed attributes named after the fields.  Fields at their default values are
omitted, and the sample spacing is written as `kernelUnitLength` when both axes are defined.  Use
@VectorFilter.EffectXML to include the `in` reference and any `xvg:param` children.

-END-

*********************************************************************************************************************/

ERR edge_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extEdgeFX &)Base;
   static constexpr CSTRING methods[] = { "sobel", "scharr", "central" };
   static constexpr CSTRING modes[] = { "magnitude", "directional", "gradient", "normal" };

   Element.Name = "xvg:feEdge";
   if (Effect.OutputMode != EOM::MAGNITUDE) Element.attribute("outputMode", modes[int(Effect.OutputMode)]);
   write_filter_xml_channel(Element, "channel", Effect.Channel, MCH::LUMINANCE);
   if (Effect.Method != FDM::SOBEL) Element.attribute("method", methods[int(Effect.Method)]);
   if (Effect.Strength != 1.0) Element.attribute("strength", Effect.Strength);
   if (Effect.Angle != 0.0) Element.attribute("angle", Effect.Angle);
   if ((Effect.HeightScale.Value != 1.0) or Effect.HeightScale.scaled()) {
      write_filter_xml_unit(Element, "heightScale", Effect.HeightScale);
   }

   if (Effect.UnitX.defined() and Effect.UnitY.defined()) {
      Element.attribute("kernelUnitLength", format_filter_xml_units(Element, Effect.UnitX, Effect.UnitY));
   }
   else {
      write_filter_xml_unit(Element, "unitX", Effect.UnitX);
      write_filter_xml_unit(Element, "unitY", Effect.UnitY);
   }

   if (Effect.EdgeMode != FEM::CLAMP) Element.attribute("edgeMode", filter_xml_edge_name(Effect.EdgeMode));
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_edge_def.c"

static const FieldArray clEdgeFXFields[] = {
   { "UnitX",       FDF_UNIT|FDF_RW, nullptr, EDGEFX_SET_Length<&extEdgeFX::UnitX, true> },
   { "UnitY",       FDF_UNIT|FDF_RW, nullptr, EDGEFX_SET_Length<&extEdgeFX::UnitY, true> },
   { "HeightScale", FDF_UNIT|FDF_RW, nullptr, EDGEFX_SET_Length<&extEdgeFX::HeightScale> },
   { "Strength",    FDF_DOUBLE|FDF_RW, nullptr, EDGEFX_SET_Strength },
   { "Angle",       FDF_DOUBLE|FDF_RW, nullptr, EDGEFX_SET_Angle },
   { "Channel",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, EDGEFX_SET_Channel, &clEdgeFXMCH },
   { "Method",      FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, EDGEFX_SET_Method, &clEdgeFXFDM },
   { "OutputMode",  FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, EDGEFX_SET_OutputMode, &clEdgeFXEOM },
   { "EdgeMode",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, EDGEFX_SET_EdgeMode, &clEdgeFXFEM },
   { "XMLDef",      FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_edgefx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::EDGEFX),
      fl::Name("EdgeFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clEdgeFXActions),
      fl::Fields(clEdgeFXFields),
      fl::Size(sizeof(extEdgeFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_edgefx(const extFilterEffect *Effect)
{
   const auto mode = ((const extEdgeFX *)Effect)->OutputMode;
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) { return ((const extEdgeFX *)Step.Effect)->sampling(); },
      .Primary = filter_input_kind::SCALAR_MAP,
      .Format = edge_output_format(mode),
      .NormalMap = (mode IS EOM::NORMAL),
      .ClampsInput = [](const extFilterEffect *Effect) {
         const auto effect = (const extEdgeFX *)Effect;
         return (effect->EdgeMode IS FEM::CLAMP) and
            (active_filter_param(Effect, EDGE_PARAM_UNIT_X) or active_filter_param(Effect, EDGE_PARAM_UNIT_Y));
      }
   };
}

//********************************************************************************************************************
// Returns the physical height scale of an EdgeFX normal map derived directly from Bump, when constant and unscaled.

std::optional<double> edge_normal_height_scale(const extFilterEffect *Effect, const extFilterEffect *Bump)
{
   const auto edge = (const extEdgeFX *)Effect;
   if ((edge->OutputMode != EOM::NORMAL) or (edge->SourceType != VSF::REFERENCE) or (edge->Input != Bump)) {
      return std::nullopt;
   }
   if (edge->HeightScale.scaled() or active_filter_param(Effect, EDGE_PARAM_HEIGHT_SCALE)) return std::nullopt;
   if (not std::isfinite(edge->HeightScale.Value)) return std::nullopt;

   // BUMP reads alpha from images.  Only a native scalar field ignores the EdgeFX channel selector.
   if (edge->Channel != MCH::ALPHA) {
      const filter_input_contract scalar { .Kind = filter_input_kind::SCALAR_MAP, .NativeOnly = true };
      if (validate_filter_input_format(Effect, scalar, edge->Input) != ERR::Okay) return std::nullopt;
   }

   // A filter can serve clients of different sizes.  Only the current draw supplies the bounding box needed
   // to convert a non-zero height to user units.
   if ((edge->Filter->PrimitiveUnits IS VUNIT::BOUNDING_BOX) and (edge->HeightScale.Value > 0.0)) {
      const auto render = edge->Filter->Render;
      if (not render) return std::nullopt;
      edge_lengths lengths;
      if (resolve_edge_lengths(*edge, *render, lengths) != ERR::Okay) return std::nullopt;
      return lengths.HeightScale * lengths.ScaleZ;
   }
   return std::max(0.0, edge->HeightScale.Value);
}

#ifdef UNIT_TESTS
#include "unit_filter_scene.h"
#include "../tests/unit_filter_edge.cpp"
#endif
