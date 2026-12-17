/*********************************************************************************************************************

-CLASS-
TransformFX: Applies a spatial transform to a filter input.

TransformFX moves, rotates, scales and shears @FilterEffect.Input with an affine #Matrix.  The matrix can also be set
from an SVG transform list with #Transform, and its translation is available separately as #XOffset and #YOffset.
With the default settings the effect behaves like the SVG `feOffset` primitive, which it implements.

In HDR filters, colour samples retain their linear floating-point range.  Interpolation weights colour by alpha
and returns straight RGBA, so transparent neighbours do not darken highlights.

The transform is applied in the filter's primitive units, about the pivot given by #OriginX and #OriginY.  A source
point `P` is drawn at `Pivot + L(P - Pivot) + Offset`, where `L` is the linear part of the matrix.  With the default
pivot of `(0,0)` this is the standard SVG matrix transform.  If @VectorFilter.PrimitiveUnits is `BOUNDING_BOX`, the
offsets are fractions of the client's bounding box, and so are pivot values that are not percentages.  If
@VectorFilter.AspectRatio is also `NONE`, both offsets are scaled by the normalised diagonal of the bounding box so
that their direction is the same for any shape, which suits drop shadows.

Each output pixel is sampled from the input with the interpolation selected by #ResampleMethod.  Pixels that map
outside the input's subregion are resolved by #EdgeMode.  The output has the same format as the input, including
floating-point scalar and vector fields.  A matrix whose linear part cannot be inverted produces transparent black, or
zero for floating-point inputs.  Normal-map metadata is preserved only by a translation that has no parameter maps.

Parameter maps can be bound to `XOffset`, `YOffset`, `Angle`, `ScaleX` and `ScaleY` through @FilterEffect.SetKey() or
`xvg:param` children, giving each pixel its own transform.  Mapped offsets replace #XOffset and #YOffset, and their
endpoints are in primitive units or percentages of the filter region along their axis.  `Angle`, clockwise in
degrees, and the `ScaleX` and `ScaleY` factors have no field equivalents.  They are applied about the pivot after the
linear part of #Matrix, scaling first and then rotating.  Pixels that a map does not cover use the matrix's
translation, no rotation and a scale of `1`.  A pixel whose mapped scale is zero is transparent.

The effect accepts colour and floating-point inputs.  Anything beyond what `feOffset` can express is an extension:
a linear transform, a non-zero pivot, an #EdgeMode other than `TRANSPARENT`, a parameter map or a floating-point input.
Extensions require a @VectorScene.Compliance of `NONE`, and the filter otherwise fails to render.

SVG documents can use the effect with the `feOffset` element, or with the `xvg:feTransform` element for the extended
features.  Refer to the XVG Reference Manual for their attributes.

-END-

*********************************************************************************************************************/

#include "filter_resample.h"

static constexpr std::array<double, 6> glTransformIdentity { 1, 0, 0, 1, 0, 0 };
static constexpr double glTransformParamLimit = std::numeric_limits<double>::infinity();
static constexpr double glTransformSingularLimit = 1e-12;

enum transform_param : uint16_t {
   TRANSFORM_PARAM_X_OFFSET, TRANSFORM_PARAM_Y_OFFSET, TRANSFORM_PARAM_ANGLE,
   TRANSFORM_PARAM_SCALE_X, TRANSFORM_PARAM_SCALE_Y
};

static constexpr std::array glTransformParams {
   filter_param_desc { "XOffset", "xOffset", TRANSFORM_PARAM_X_OFFSET,
      filter_param_kind::UNIT, filter_param_cadence::PIXEL, -glTransformParamLimit, glTransformParamLimit,
      FEM::TRANSPARENT, "dx" },
   filter_param_desc { "YOffset", "yOffset", TRANSFORM_PARAM_Y_OFFSET,
      filter_param_kind::UNIT, filter_param_cadence::PIXEL, -glTransformParamLimit, glTransformParamLimit,
      FEM::TRANSPARENT, "dy" },
   filter_param_desc { "Angle", "angle", TRANSFORM_PARAM_ANGLE,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -glTransformParamLimit, glTransformParamLimit },
   filter_param_desc { "ScaleX", "scaleX", TRANSFORM_PARAM_SCALE_X,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -glTransformParamLimit, glTransformParamLimit },
   filter_param_desc { "ScaleY", "scaleY", TRANSFORM_PARAM_SCALE_Y,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -glTransformParamLimit, glTransformParamLimit }
};

class extTransformFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::TRANSFORMFX;
   static constexpr CSTRING CLASS_NAME = "TransformFX";
   using create = kt::Create<extTransformFX>;

   // Exported fields follow the field table, with eight-byte fields before four-byte fields.
   Unit OriginX = Unit(0, 0);
   Unit OriginY = Unit(0, 0);
   FEM EdgeMode = FEM::TRANSPARENT;
   VSM ResampleMethod = VSM::NEIGHBOUR;

   std::array<double, 6> Matrix = glTransformIdentity;
   filter_effect_extension Extension { .Params = glTransformParams };

   extTransformFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }

   bool is_pure_translation() const {
      return std::equal(Matrix.begin(), Matrix.begin() + 4, glTransformIdentity.begin());
   }

   bool wraps() const {
      return (EdgeMode IS FEM::REPEAT) or (EdgeMode IS FEM::MIRROR);
   }

   filter_sampling sampling(bool Mapped) const;
};

//********************************************************************************************************************

bool transformfx_svg_compatible(const extFilterEffect *Effect)
{
   const auto self = (const extTransformFX *)Effect;
   return self->is_pure_translation() and
      (self->OriginX.Value IS 0) and (not self->OriginX.scaled()) and
      (self->OriginY.Value IS 0) and (not self->OriginY.scaled()) and
      (self->EdgeMode IS FEM::TRANSPARENT) and (not has_param_maps(Effect));
}

//********************************************************************************************************************
// AGG composes transforms in application order.  Inverse maps absolute scene sample indices, whose pixel centres
// are integers.  ToUser and FromUser map the same indices to and from continuous client coordinates.

struct transform_geometry {
   agg::trans_affine Inverse, ToUser, FromUser, InverseLinear;
   agg::point_d Pivot{}, Offset{}, DeviceOffset{};
   double UnitX = 1, UnitY = 1;
   bool Translation = false, Nearest = false;

   bool init(const extTransformFX &, const filter_render_context &, const agg::trans_affine &, bool Mapped);
};

bool transform_geometry::init(const extTransformFX &Effect, const filter_render_context &Render,
   const agg::trans_affine &ToScene, bool Mapped)
{
   const auto &matrix = Effect.Matrix;
   std::tie(UnitX, UnitY) = Render.primitive_scales(true);
   Offset = { matrix[4] * UnitX, matrix[5] * UnitY };
   Translation = Effect.is_pure_translation() and (not Mapped);
   Nearest = Effect.ResampleMethod IS VSM::NEIGHBOUR;

   if (Translation) {
      if (ToScene.determinant() IS 0) return false;
      DeviceOffset = Offset;
      ToScene.transform_2x2(&DeviceOffset.x, &DeviceOffset.y);
      if (Nearest) {
         DeviceOffset.x = std::round(DeviceOffset.x);
         DeviceOffset.y = std::round(DeviceOffset.y);
      }
      const bool integer = (DeviceOffset.x IS std::trunc(DeviceOffset.x)) and
         (DeviceOffset.y IS std::trunc(DeviceOffset.y));
      Nearest = Nearest or ((Effect.ResampleMethod IS VSM::AUTO) and integer);
      Inverse.translate(-DeviceOffset.x, -DeviceOffset.y);
      return finite_transform(Inverse);
   }

   const auto &region = Render.FilterRegion;
   const auto &bounds = Render.ClientBounds;
   const bool box = Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX;
   if (box and ((UnitX IS 0) or (UnitY IS 0) or (not bounds.valid()))) return false;
   auto resolve = [&](const Unit &Value, double RegionStart, double RegionSize, double BoundsStart,
      double BoundsSize) {
      if (Value.scaled()) return RegionStart + Value.Value * RegionSize;
      return box ? BoundsStart + Value.Value * BoundsSize : Value.Value;
   };
   Pivot = { resolve(Effect.OriginX, region.left, region.width(), bounds.left, bounds.width()),
      resolve(Effect.OriginY, region.top, region.height(), bounds.top, bounds.height()) };

   InverseLinear = { matrix[0], matrix[1] * (UnitY / UnitX), matrix[2] * (UnitX / UnitY), matrix[3], 0, 0 };
   if ((std::abs(InverseLinear.determinant()) < glTransformSingularLimit) or
       (not invert_filter_transform(InverseLinear))) return false;

   FromUser = ToScene;
   FromUser.translate(-0.5, -0.5);
   ToUser = FromUser;
   if (not invert_filter_transform(ToUser)) return false;
   Inverse = ToUser;
   Inverse.translate(-Pivot.x - Offset.x, -Pivot.y - Offset.y);
   Inverse.multiply(InverseLinear);
   Inverse.translate(Pivot.x, Pivot.y);
   Inverse.multiply(FromUser);
   return finite_transform(Inverse);
}

//********************************************************************************************************************

filter_sampling extTransformFX::sampling(bool Mapped) const
{
   if (wraps() or Mapped) {
      return { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED, filter_sampling::UNBOUNDED, true };
   }

   const auto &render = *Filter->Render;
   transform_geometry geometry;
   if (not geometry.init(*this, render, render.ToScene, false)) return { filter_access::FULL_INPUT };
   if (geometry.Translation) {
      return { filter_access::BOUNDED,
         std::ceil(std::abs(geometry.DeviceOffset.x)), std::ceil(std::abs(geometry.DeviceOffset.y)) };
   }

   auto displacement = geometry.Inverse;
   displacement.sx -= 1;
   displacement.sy -= 1;
   auto reach = render.FilterClip;
   if (not transform_filter_region(reach, displacement)) {
      return { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED, filter_sampling::UNBOUNDED, true };
   }
   const double pad = geometry.Nearest ? 0 : 1;
   return { filter_access::BOUNDED, std::ceil(std::max(std::abs(reach.left), std::abs(reach.right))) + pad,
      std::ceil(std::max(std::abs(reach.top), std::abs(reach.bottom))) + pad };
}

//********************************************************************************************************************

struct transform_maps {
   std::array<filter_param_sampler, glTransformParams.size()> Params;

   ERR init(extTransformFX *Effect, const filter_render_context &Render, const transform_geometry &Geometry) {
      const double constants[] = { Geometry.Offset.x, Geometry.Offset.y, 0, 1, 1 };
      const double references[] = { Render.FilterRegion.width(), Render.FilterRegion.height(), 1, 1, 1 };
      const double scales[] = { Geometry.UnitX, Geometry.UnitY, 1, 1, 1 };
      for (const auto &desc : glTransformParams) {
         const auto i = desc.ParamID;
         if (auto error = prepare_param_sampler(Effect, i, constants[i], Params[i], references[i], scales[i]);
             error != ERR::Okay) return error;
      }
      return ERR::Okay;
   }

   bool has_linear_maps() const {
      return Params[TRANSFORM_PARAM_ANGLE].Bound or Params[TRANSFORM_PARAM_SCALE_X].Bound or
         Params[TRANSFORM_PARAM_SCALE_Y].Bound;
   }
};

//********************************************************************************************************************
// Re-anchor the scanline at fixed scene positions, so a smaller capture rectangle gives the same sample
// coordinates.  Each block advances by two additions per pixel.

template<class WRITE>
static void draw_static_transform(const filter_surface_view &Target, const TClipRectangle<int> &Output,
   const transform_geometry &Geometry, const filter_tap_scan_budget &Budget, const WRITE &Write)
{
   const auto &inverse = Geometry.Inverse;
   filter_rows(Output.width(), Output.top, Output.bottom, [&](int Start, int End) {
      for (int y = Start; y < End; y++) {
         if (Budget.exhausted()) break;
         for (int x = Output.left; x < Output.right;) {
            constexpr int block = 64;
            const int scene_x = Target.OriginX + x;
            const int phase = int(uint32_t(scene_x) % block);
            double sx = double(scene_x) - phase, sy = double(Target.OriginY + y);
            inverse.transform(&sx, &sy);
            for (int i = 0; i < phase; i++) {
               sx += inverse.sx;
               sy += inverse.shy;
            }
            const int end = std::min(Output.right, x + block - phase);
            for (; x < end; x++, sx += inverse.sx, sy += inverse.shy) Write(x, y, sx, sy);
         }
      }
   }, Geometry.Nearest ? 1 : 4);
}

//********************************************************************************************************************
// Offset maps alone change the sampling point by a linear displacement.  Angle and scale maps apply their inverse
// in client units before the inverse of the base matrix.

template<bool LinearMaps, class WRITE>
static void draw_mapped_transform(const filter_surface_view &Target, const TClipRectangle<int> &Output,
   const transform_geometry &Geometry, const transform_maps &Maps, const filter_tap_scan_budget &Budget,
   const WRITE &Write)
{
   const auto &params = Maps.Params;
   auto offset_to_sample = Geometry.InverseLinear;
   offset_to_sample.multiply(Geometry.FromUser);
   filter_rows(Output.width(), Output.top, Output.bottom, [&](int Start, int End) {
      for (int y = Start; y < End; y++) {
         if (Budget.exhausted()) break;
         const int scene_y = Target.OriginY + y;
         for (int x = Output.left; x < Output.right; x++) {
            const int scene_x = Target.OriginX + x;
            double sx = scene_x, sy = scene_y;
            double dx = params[TRANSFORM_PARAM_X_OFFSET].sample_pixel(scene_x, scene_y);
            double dy = params[TRANSFORM_PARAM_Y_OFFSET].sample_pixel(scene_x, scene_y);
            if constexpr (LinearMaps) {
               const double scale_x = params[TRANSFORM_PARAM_SCALE_X].sample_pixel(scene_x, scene_y);
               const double scale_y = params[TRANSFORM_PARAM_SCALE_Y].sample_pixel(scene_x, scene_y);
               if ((std::abs(scale_x) < glTransformSingularLimit) or (std::abs(scale_y) < glTransformSingularLimit)) {
                  Write(x, y, INVALID_FILTER_SAMPLE, INVALID_FILTER_SAMPLE);
                  continue;
               }
               const double angle = params[TRANSFORM_PARAM_ANGLE].sample_pixel(scene_x, scene_y);
               const double radians = std::fmod(angle, 360.0) * DEG2RAD;
               const double cosine = std::cos(radians), sine = std::sin(radians);
               Geometry.ToUser.transform(&sx, &sy);
               const double qx = sx - Geometry.Pivot.x - dx, qy = sy - Geometry.Pivot.y - dy;
               sx = (qx * cosine + qy * sine) / scale_x;
               sy = (qy * cosine - qx * sine) / scale_y;
               Geometry.InverseLinear.transform_2x2(&sx, &sy);
               sx += Geometry.Pivot.x;
               sy += Geometry.Pivot.y;
               Geometry.FromUser.transform(&sx, &sy);
            }
            else {
               Geometry.Inverse.transform(&sx, &sy);
               dx -= Geometry.Offset.x;
               dy -= Geometry.Offset.y;
               offset_to_sample.transform_2x2(&dx, &dy);
               sx -= dx;
               sy -= dy;
            }
            Write(x, y, sx, sy);
         }
      }
   }, LinearMaps ? 32 : 8);
}

/*********************************************************************************************************************
-ACTION-
Draw: Renders the transformed input to the effect's result.
-END-
*********************************************************************************************************************/

static ERR TRANSFORMFX_Draw(extTransformFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;
   const bool colour = step->Format IS filter_surface_format::RGBA8;
   filter_surface_view target;
   uint8_t *data;
   if (colour) {
      target = filter_view(render, Self->Target);
      data = Self->Target->Data;
   }
   else {
      float *floats;
      if (auto error = get_filter_float_target(Self, step->Format, target, floats); error != ERR::Okay) return error;
      data = (uint8_t *)floats;
   }
   const auto clear = [&]() { std::memset(data, 0, size_t(target.Stride) * target.Height); };

   transform_geometry geometry;
   const bool mapped = step->Inputs.size() > 1;
   if (not geometry.init(*Self, render, render.ToScene, mapped)) {
      clear();
      return ERR::Okay;
   }

   auto domain = step->Inputs.front().Producer ? step->Inputs.front().Producer->Subregion : render.FilterRegion;
   domain.shrinking(render.FilterRegion);
   if (not domain.valid()) {
      clear();
      return ERR::Okay;
   }

   filter_surface_view source;
   if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;
   if ((source.Format != target.Format) or (source.OriginX != target.OriginX) or (source.OriginY != target.OriginY)) {
      return ERR::InvalidState;
   }
   if (colour) {
      if (not source.Bitmap) return ERR::NoSupport;
      filter_surface_view straight;
      if (auto error = working_input(Self, source, source.Encoding, filter_alpha::STRAIGHT, straight);
          error != ERR::Okay) return error;
      source = straight;
   }

   const auto edge = Self->EdgeMode;
   if (colour and geometry.Translation and (edge IS FEM::TRANSPARENT)) {
      const auto [dx, dy] = geometry.DeviceOffset;
      if ((dx >= target.Width) or (dy >= target.Height) or (dx <= -source.Width) or (dy <= -source.Height)) {
         clear();
         return ERR::Okay;
      }
      if ((dx IS std::trunc(dx)) and (dy IS std::trunc(dy))) {
         clear();
         return copy_filter_bitmap(source.Bitmap, Self->Target, BAF::NIL, 0, 0, source.Width, source.Height,
            int(dx), int(dy));
      }
   }

   auto subregion = step->Subregion;
   subregion.shrinking(render.FilterRegion);
   const auto output = filter_producer_region(render.Transform, subregion, target.Valid);
   const auto valid = (edge IS FEM::TRANSPARENT) ? source.Valid :
      filter_producer_region(render.Transform, domain, source.Valid);
   if ((not output.valid()) or (not valid.valid())) {
      clear();
      return ERR::Okay;
   }
   if (output.as_array() != target.Valid.as_array()) clear();

   // A rotated thin region can require a scan for an in-region tap.  Limit that work across all worker bands.
   filter_tap_scan_budget budget{ 256u * 1024u * 1024u };
   std::optional<filter_tap_resolver> resolver;
   if (filter_resolves_taps(render.Transform, edge)) {
      resolver = filter_region_resolver(render.Transform, domain, 0, 0, edge, source.Format);
      resolver->ScanBudget = &budget;
   }

   auto draw = [&](const auto &Write) -> ERR {
      if (not mapped) draw_static_transform(target, output, geometry, budget, Write);
      else {
         transform_maps maps;
         if (auto error = maps.init(Self, render, geometry); error != ERR::Okay) return error;
         if (maps.has_linear_maps()) draw_mapped_transform<true>(target, output, geometry, maps, budget, Write);
         else draw_mapped_transform<false>(target, output, geometry, maps, budget, Write);
      }
      return budget.exhausted() ? ERR::OutOfRange : ERR::Okay;
   };

   auto sample = [&]<filter_interpolation Interpolation>() -> ERR {
      constexpr bool nearest = Interpolation IS filter_interpolation::NEAREST;
      if (colour) {
         const filter_rgba_sampler input { source.Data, source.Stride, valid.left, valid.top,
            valid.right, valid.bottom };
         const auto alpha = source.Bitmap->ColourFormat->AlphaPos >> 3;
         return draw([&](int X, int Y, double SX, double SY) {
            auto dest = data + std::ptrdiff_t(Y) * target.Stride + std::ptrdiff_t(X) * 4;
            SX -= source.OriginX;
            SY -= source.OriginY;
            if (resolver) input.sample(dest, SX, SY, *resolver, nearest, alpha);
            else input.sample<Interpolation>(dest, SX, SY, edge, alpha);
         });
      }

      const int components = filter_components(source.Format);
      const filter_float_sampler input { source.Data, source.Stride, components, valid.left, valid.top,
         valid.right, valid.bottom };
      return draw([&](int X, int Y, double SX, double SY) {
         auto dest = (float *)(data + std::ptrdiff_t(Y) * target.Stride) + std::ptrdiff_t(X) * components;
         SX -= source.OriginX;
         SY -= source.OriginY;
         const bool found = resolver ? input.sample(dest, SX, SY, *resolver, nearest) :
            input.sample<Interpolation>(dest, SX, SY, edge);
         if (not found) std::fill_n(dest, components, 0.0f);
      });
   };

   if (geometry.Nearest) return sample.operator()<filter_interpolation::NEAREST>();
   return sample.operator()<filter_interpolation::BILINEAR>();
}

//********************************************************************************************************************
// An edit during a draw can invalidate its reserved source footprint and normal-map propagation decision.

static void transform_modified(extTransformFX *Effect)
{
   if (auto filter = Effect->Filter; filter and filter->Render) filter->GraphRevision++;
   effect_modified(Effect);
}

/*********************************************************************************************************************

-FIELD-
EdgeMode: Controls how the transform addresses samples beyond the input region.
Lookup: FEM

The edges are those of the input's subregion, limited to the filter region.  The default of `TRANSPARENT` matches
`feOffset`.  `REPEAT` and `MIRROR` tile the input to cover the whole output.  Values outside the range from
`TRANSPARENT` to `MIRROR` return `ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR TRANSFORMFX_SET_EdgeMode(extTransformFX *Self, FEM Value)
{
   if ((Value < FEM::TRANSPARENT) or (Value > FEM::MIRROR)) return ERR::OutOfRange;
   Self->EdgeMode = Value;
   transform_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Matrix: The six affine coefficients in SVG matrix order.

The matrix is an array of six numbers `(a,b,c,d,e,f)` that maps a point `(x,y)` to `(ax + cy + e, bx + dy + f)`,
relative to the pivot set by #OriginX and #OriginY.  The `e` and `f` translation coefficients are the #XOffset and
#YOffset values.  The default is the identity matrix `(1,0,0,1,0,0)`.

Writing an empty array restores the identity matrix.  Arrays with one to five values return `ERR::Mismatch`, those
with more than six return `ERR::BufferOverflow` and non-finite coefficients return `ERR::InvalidValue`.  If the
`(a,b,c,d)` coefficients form a singular matrix, the effect renders a transparent result.

*********************************************************************************************************************/

static ERR TRANSFORMFX_GET_Matrix(extTransformFX *Self, std::span<double> &Value)
{
   Value = Self->Matrix;
   return ERR::Okay;
}

static ERR TRANSFORMFX_SET_Matrix(extTransformFX *Self, std::span<const double> &Value)
{
   auto matrix = glTransformIdentity;
   if (not Value.empty()) {
      if (Value.size() > matrix.size()) return ERR::BufferOverflow;
      if (Value.size() != matrix.size()) return ERR::Mismatch;
      if (not std::ranges::all_of(Value, [](double Entry) { return std::isfinite(Entry); })) return ERR::InvalidValue;
      std::ranges::copy(Value, matrix.begin());
   }
   Self->Matrix = matrix;
   transform_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
OriginX: The horizontal transform pivot, in primitive units or as a filter-region percentage.

The linear part of #Matrix, and any mapped `Angle`, `ScaleX` and `ScaleY` values, are applied about the point given by
OriginX and #OriginY.  A percentage is relative to the left edge and width of the filter region.  Other values are in
primitive units.  The default is `0`.  The pivot has no effect on a matrix that only translates.  Non-finite values
return `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR TRANSFORMFX_SET_OriginX(extTransformFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   Self->OriginX = Value;
   transform_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
OriginY: The vertical transform pivot, in primitive units or as a filter-region percentage.

A percentage is relative to the top edge and height of the filter region.  Other values are in primitive units.  The
default is `0`.  Non-finite values return `ERR::InvalidValue`.  Refer to #OriginX for more information.

*********************************************************************************************************************/

static ERR TRANSFORMFX_SET_OriginY(extTransformFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   Self->OriginY = Value;
   transform_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ResampleMethod: Controls interpolation between input pixels.
Lookup: VSM

Only `NEIGHBOUR`, `BILINEAR` and `AUTO` are supported, and other values return `ERR::NoSupport`.  The default of
`NEIGHBOUR` selects the nearest input pixel and rounds a pure translation to whole device pixels, matching `feOffset`.
`BILINEAR` interpolates the four neighbouring pixels, weighting colours by alpha.  `AUTO` uses nearest-neighbour
sampling when a translation lands on whole pixels, and bilinear sampling otherwise.

*********************************************************************************************************************/

static ERR TRANSFORMFX_SET_ResampleMethod(extTransformFX *Self, VSM Value)
{
   if ((Value != VSM::AUTO) and (Value != VSM::NEIGHBOUR) and (Value != VSM::BILINEAR)) return ERR::NoSupport;
   Self->ResampleMethod = Value;
   transform_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Transform: Sets the matrix from an SVG transform list.

Parses an SVG transform list such as `rotate(30) scale(2)` and writes the result to #Matrix, replacing the existing
coefficients including #XOffset and #YOffset.  An empty string restores the identity matrix.  A transform that
produces non-finite coefficients returns `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR TRANSFORMFX_SET_Transform(extTransformFX *Self, const std::string_view &Value)
{
   VectorMatrix parsed {};
   if (auto error = vec::ParseTransform(&parsed, Value); error != ERR::Okay) return error;
   const std::array coefficients { parsed.ScaleX, parsed.ShearY, parsed.ShearX, parsed.ScaleY,
      parsed.TranslateX, parsed.TranslateY };
   std::span<const double> matrix = coefficients;
   return TRANSFORMFX_SET_Matrix(Self, matrix);
}

/*********************************************************************************************************************

-FIELD-
XOffset: The horizontal translation of the input.

XOffset is the `e` coefficient of #Matrix, expressed in primitive units.  The default is `0`.

*********************************************************************************************************************/

static ERR TRANSFORMFX_GET_XOffset(extTransformFX *Self, double &Value)
{
   Value = Self->Matrix[4];
   return ERR::Okay;
}

static ERR TRANSFORMFX_SET_XOffset(extTransformFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   Self->Matrix[4] = Value;
   transform_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
YOffset: The vertical translation of the input.

YOffset is the `f` coefficient of #Matrix, expressed in primitive units.  The default is `0`.

*********************************************************************************************************************/

static ERR TRANSFORMFX_GET_YOffset(extTransformFX *Self, double &Value)
{
   Value = Self->Matrix[5];
   return ERR::Okay;
}

static ERR TRANSFORMFX_SET_YOffset(extTransformFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   Self->Matrix[5] = Value;
   transform_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

-END-

*********************************************************************************************************************/

ERR transform_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &effect = (const extTransformFX &)Base;
   if (transformfx_svg_compatible(&Base)) {
      Element.Name = "feOffset";
      Element.attribute("dx", effect.Matrix[4]);
      Element.attribute("dy", effect.Matrix[5]);
      write_filter_xml_resampling(Element, effect.ResampleMethod, VSM::NEIGHBOUR);
      return ERR::Okay;
   }

   Element.Name = "xvg:feTransform";
   if (not effect.is_pure_translation()) Element.list<double>("matrix", effect.Matrix);
   else {
      if (effect.Matrix[4] != 0.0) Element.attribute("dx", effect.Matrix[4]);
      if (effect.Matrix[5] != 0.0) Element.attribute("dy", effect.Matrix[5]);
   }
   if (effect.OriginX.scaled() or (effect.OriginX.Value != 0.0)) {
      write_filter_xml_unit(Element, "originX", effect.OriginX);
   }
   if (effect.OriginY.scaled() or (effect.OriginY.Value != 0.0)) {
      write_filter_xml_unit(Element, "originY", effect.OriginY);
   }
   if (effect.EdgeMode != FEM::TRANSPARENT) Element.attribute("edgeMode", filter_xml_edge_name(effect.EdgeMode));
   write_filter_xml_resample_keyword(Element, effect.ResampleMethod, VSM::NEIGHBOUR);
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_transform_def.c"

static const FieldArray clTransformFXFields[] = {
   { "OriginX",        FDF_UNIT|FDF_RW,           nullptr, TRANSFORMFX_SET_OriginX },
   { "OriginY",        FDF_UNIT|FDF_RW,           nullptr, TRANSFORMFX_SET_OriginY },
   { "EdgeMode",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, TRANSFORMFX_SET_EdgeMode, &clTransformFXFEM },
   { "ResampleMethod", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, TRANSFORMFX_SET_ResampleMethod, &clTransformFXVSM },
   // Virtual fields
   { "Matrix",         FDF_VIRTUAL|FDF_DOUBLE|FDF_ARRAY|FDF_RW|FDF_PURE, TRANSFORMFX_GET_Matrix, TRANSFORMFX_SET_Matrix },
   { "Transform",      FDF_VIRTUAL|FDF_CPPSTRING|FDF_W,        nullptr, TRANSFORMFX_SET_Transform },
   { "XOffset",        FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, TRANSFORMFX_GET_XOffset, TRANSFORMFX_SET_XOffset },
   { "YOffset",        FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, TRANSFORMFX_GET_YOffset, TRANSFORMFX_SET_YOffset },
   { "XMLDef",         FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_transformfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::TRANSFORMFX),
      fl::Name("TransformFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clTransformFXActions),
      fl::Fields(clTransformFXFields),
      fl::Size(sizeof(extTransformFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

TClipRectangle<double> transformfx_source_read(const filter_render_context &Render, const filter_step &Step,
   const TClipRectangle<double> &Output)
{
   const auto &effect = *(const extTransformFX *)Step.Effect;
   const bool mapped = Step.Inputs.size() > 1;
   auto to_scene = Render.ToScene;
   auto limit = Render.FilterClip, output = Output;
   if (Step.Scale != 1.0) {
      to_scene.scale(Step.Scale);
      limit = filter_resample::scaled_grid_bounds(limit, Step.Scale);
      output = filter_resample::scaled_grid_bounds(output, Step.Scale);
   }
   const auto producer = Step.Inputs.front().Producer;
   auto domain = producer ? producer->Subregion : Render.FilterRegion;
   domain.shrinking(Render.FilterRegion);
   const auto source = filter_producer_region(to_scene, domain, limit);
   if ((not source.valid()) or (not output.valid())) return { 0.0 };

   transform_geometry geometry;
   if (not geometry.init(effect, Render, to_scene, mapped)) return { 0.0 };
   auto read = source;
   if ((not mapped) and (not effect.wraps())) {
      auto bounds = output;
      bounds.right -= 1.0;
      bounds.bottom -= 1.0;
      if (transform_filter_region(bounds, geometry.Inverse)) {
         // Include both neighbours at half-pixel ties and provide room for scanline rounding in bilinear draws.
         const double pad = ((not geometry.Translation) and (not geometry.Nearest)) ? 1.0 : 0.0;
         bounds = { std::floor(bounds.left) - pad, std::floor(bounds.top) - pad,
            std::ceil(bounds.right) + 1.0 + pad, std::ceil(bounds.bottom) + 1.0 + pad };
         if (not Step.Operation.ClampsInput(Step.Effect)) read.shrinking(bounds);
         else if (not filter_resolves_taps(to_scene, effect.EdgeMode)) {
            read = { std::clamp(bounds.left, source.left, source.right - 1.0),
               std::clamp(bounds.top, source.top, source.bottom - 1.0),
               std::clamp(bounds.right - 1.0, source.left, source.right - 1.0) + 1.0,
               std::clamp(bounds.bottom - 1.0, source.top, source.bottom - 1.0) + 1.0 };
         }
         else if ((bounds.left >= source.left) and (bounds.right <= source.right) and
                  (bounds.top >= source.top) and (bounds.bottom <= source.bottom)) {
            const auto resolver = filter_region_resolver(to_scene, domain, 0, 0, effect.EdgeMode, Step.Format);
            if (resolver.inside(int64_t(bounds.left), int64_t(bounds.top)) and
                resolver.inside(int64_t(bounds.right - 1), int64_t(bounds.top)) and
                resolver.inside(int64_t(bounds.left), int64_t(bounds.bottom - 1)) and
                resolver.inside(int64_t(bounds.right - 1), int64_t(bounds.bottom - 1))) read = bounds;
         }
      }
   }
   return { read.left / Step.Scale, read.top / Step.Scale, read.right / Step.Scale, read.bottom / Step.Scale };
}

//********************************************************************************************************************

filter_operation describe_transformfx(const extFilterEffect *Effect)
{
   const auto self = (const extTransformFX *)Effect;
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) {
         return ((const extTransformFX *)Step.Effect)->sampling(Step.Inputs.size() > 1);
      },
      .Primary = filter_input_kind::ANY,
      .SupportsHDR = true,
      .InputFormat = true,
      .NumericClipValue = 0.0f,
      .PropagatesNormalMap = self->is_pure_translation() and (not has_param_maps(Effect)),
      .WritesFullTarget = true,
      .ClampsInput = [](const extFilterEffect *Effect) {
         return ((const extTransformFX *)Effect)->EdgeMode IS FEM::CLAMP;
      }
   };
}
