/*********************************************************************************************************************

-CLASS-
LookupFX: Samples its input at coordinates supplied by coordinate maps.

LookupFX samples its @FilterEffect.Input at absolute coordinates that are supplied for each output pixel.  Where
@DisplacementFX offsets the output position, LookupFX replaces it, which makes coordinate remaps such as polar
transforms, swirls and lenses practical.  The coordinates are read from a pair of scalar maps, #XMap and #YMap, or
from the two components of a vector map, #Coordinates.  An axis without a map uses the position of the output pixel,
so a LookupFX without maps resamples its input through #ScaleX, #ScaleY, #OffsetX, #OffsetY and #EdgeMode.

The result has the same data kind as the input, so `SCALAR_F32` and `VECTOR_F32` fields are resampled at full
precision.

<header>Coordinate model</header>

The source region is the primitive subregion of the input's producer, or the filter region for a standard source such
as `SourceGraphic`.  In the default `NORMALISED` #CoordinateMode, (0, 0) is the top-left corner of the source region
and (1, 1) the bottom-right corner.  In `PRIMITIVE` mode, coordinates are in the filter's primitive units, which are
fractions of the client's bounding box when @VectorFilter.PrimitiveUnits is `BOUNDING_BOX`.

For each output pixel, the X and Y coordinates are read from the maps at the pixel's centre.  An axis without a map
uses the coordinate of the pixel centre itself.  Each coordinate is then multiplied by #ScaleX or #ScaleY and #OffsetX
or #OffsetY is added.  With a `REPEAT` or `MIRROR` #EdgeMode the result is wrapped over the source region, and the
input is sampled at the resulting position with #ResampleMethod.

Without maps, at the default scale and offset, every output pixel samples its own position, so the output is an exact
copy of the input whatever the client's transform.  Changing the scale and offset then gives an affine resampler:
`ScaleX = 2` with a `REPEAT` edge mode repeats the input twice across the source region, and `ScaleY = -1` with
`OffsetY = 1` flips it vertically.

<header>Coordinate maps</header>

Map values are read as stored, without colour space conversion, so that a linear ramp gives linear coordinates.
`SCALAR_F32` and `VECTOR_F32` maps, such as those built with @MathFX, supply coordinates at full precision.  An `RGBA8`
map supplies the channels selected by #XChannel and #YChannel in the range 0 to 1, which resolves at most 256 positions
per axis.  Prefer numerical maps when the source spans more than a few hundred pixels.

ST and UV map images normally store X in red and Y in green, which are the defaults.  Maps with a bottom-left origin
need `ScaleY = -1` and `OffsetY = 1`.

A map sample that is not finite, that falls outside the map producer's valid pixels, or that is a fully transparent
`RGBA8` pixel is invalid.  The output pixel is then transparent black, or invalid for a numerical result.  An `ALPHA`
channel selection is the exception: the alpha value is the coordinate, so a transparent pixel gives the coordinate 0.

<header>Sampling</header>

`RGBA8` input is sampled in its own colour encoding with alpha-weighted bilinear interpolation, so the filter's colour
space does not affect the result.  Numerical input is interpolated from its valid samples alone, and is not clamped.
A normal map produced by @LightingFX is still recognised as such after the lookup, but its normals are not rotated, so
lookups that rotate the input, such as swirls and polar remaps, leave them pointing the wrong way.

Lookups that compress the source, such as the centre of a swirl, a polar pole or a large repeat count, can alias
because the input is sampled at a single point per output pixel.

When the client is rotated or skewed, the `CLAMP`, `REPEAT` and `MIRROR` edge modes wrap, mirror or clamp in the
source region's own coordinates, so interpolation continues across its rotated edges as it does for @TileFX.  Output
pixels in the corners of the filter region's bounding box, outside the rotated region, receive the extended content.

Any output pixel can read any part of the input, so the full filter region is processed when it can be allocated.
Otherwise processing is limited to the visible page and a margin, and lookups that land beyond it read as empty.

-END-

*********************************************************************************************************************/

class extLookupFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::LOOKUPFX;
   static constexpr CSTRING CLASS_NAME = "LookupFX";
   using create = kt::Create<extLookupFX>;

   // Exported concrete fields are declared first, in the order of clLookupFXFields, so offsets match.

   double ScaleX = 1.0, ScaleY = 1.0, OffsetX = 0.0, OffsetY = 0.0;
   LCM CoordinateMode = LCM::NORMALISED;
   MCH XChannel = MCH::RED, YChannel = MCH::GREEN;
   FEM EdgeMode = FEM::TRANSPARENT;
   VSM ResampleMethod = VSM::BILINEAR;

   // Coordinate maps.  Colour channels are read as stored.  Invalid, out-of-bounds and transparent map samples
   // read as NaN, which the InvalidFallback flag permits.

   std::array<filter_named_input, 3> MapInputs = {{
      { "XMap", {
         .Kind = filter_input_kind::SCALAR_MAP,
         .Optional = true,
         .XChannel = filter_map_channel::RED,
         .Fallback = { INVALID_FILTER_SAMPLE, 0.0f },
         .TransparentFallback = true,
         .InvalidFallback = true
      } },
      { "YMap", {
         .Kind = filter_input_kind::SCALAR_MAP,
         .Optional = true,
         .XChannel = filter_map_channel::GREEN,
         .Fallback = { INVALID_FILTER_SAMPLE, 0.0f },
         .TransparentFallback = true,
         .InvalidFallback = true
      } },
      { "Coordinates", {
         .Kind = filter_input_kind::VECTOR_MAP,
         .Optional = true,
         .XChannel = filter_map_channel::RED,
         .YChannel = filter_map_channel::GREEN,
         .Fallback = { INVALID_FILTER_SAMPLE, INVALID_FILTER_SAMPLE },
         .TransparentFallback = true,
         .InvalidFallback = true
      } }
   }};

   filter_named_input &XMapInput = MapInputs[0];
   filter_named_input &YMapInput = MapInputs[1];
   filter_named_input &CoordinatesInput = MapInputs[2];

   filter_effect_extension Extension = { std::span(MapInputs) };

   extLookupFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }

   // Any output pixel can read any part of the input, including pixels beyond the page.

   filter_sampling sampling() const {
      return {
         filter_access::FULL_INPUT,
         filter_sampling::UNBOUNDED,
         filter_sampling::UNBOUNDED,
         true
      };
   }
};

//********************************************************************************************************************

static bool lookup_bound(const filter_named_input &Input)
{
   return Input.Source != VSF::NONE;
}

//********************************************************************************************************************
// Assigns or clears a coordinate map.  Coordinates cannot be bound alongside XMap or YMap.

static ERR lookup_set_map(extLookupFX *Self, filter_named_input &Input, objFilterEffect *Value)
{
   if (not Value) {
      if (not lookup_bound(Input)) return ERR::Okay;
      return set_named_filter_input(Self, Input.Name, VSF::NONE, nullptr);
   }

   const bool coordinates = &Input IS &Self->CoordinatesInput;
   const bool conflict = coordinates ?
      (lookup_bound(Self->XMapInput) or lookup_bound(Self->YMapInput)) : lookup_bound(Self->CoordinatesInput);
   if (conflict) {
      kt::Log log(__FUNCTION__);
      log.warning("%s cannot be bound while %s is bound.", Input.Name, coordinates ? "XMap or YMap" : "Coordinates");
      return ERR::InvalidState;
   }

   return set_named_filter_input(Self, Input.Name, VSF::REFERENCE, Value);
}

//********************************************************************************************************************
// Sets one of the double fields.  Values must be finite.

template<double extLookupFX::*Field>
static ERR LOOKUPFX_SET_Double(extLookupFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Self->*Field != Value) {
      Self->*Field = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Sample positions within this distance of a pixel centre, in device pixels, are snapped to it.  Rounding in the
// coordinate transforms would otherwise turn an exact lookup into a bilinear blend with a negligible weight.

constexpr double LOOKUP_SNAP = 1e-6;

static double lookup_snap(double Value)
{
   const double nearest = std::nearbyint(Value);
   return (std::abs(Value - nearest) < LOOKUP_SNAP) ? nearest : Value;
}

//********************************************************************************************************************
// A row of a 2D affine transform: Result = (XX * X) + (XY * Y) + Constant.

struct lookup_affine {
   double XX, XY, Constant;
   double apply(double X, double Y) const { return (XX * X) + (XY * Y) + Constant; }
   bool finite() const { return std::isfinite(XX) and std::isfinite(XY) and std::isfinite(Constant); }
};

//********************************************************************************************************************
// The per-draw coordinate pipeline.  A map value V on one axis becomes the normalised source coordinate
// N = (V * Scale) + Offset, where Scale and Offset fold in the user's scale and offset and the CoordinateMode
// conversion.  An unbound axis computes N directly from the local output pixel centre with Identity.  Normalised
// coordinates are converted to input sample indices with ToSample.

struct lookup_axes {
   double ScaleX, OffsetX, ScaleY, OffsetY;
   lookup_affine IdentityX, IdentityY;
   lookup_affine SampleX, SampleY;

   bool finite() const {
      return std::isfinite(ScaleX) and std::isfinite(OffsetX) and std::isfinite(ScaleY) and std::isfinite(OffsetY) and
         IdentityX.finite() and IdentityY.finite() and SampleX.finite() and SampleY.finite();
   }
};

//********************************************************************************************************************
// Prepares the coordinate pipeline for a draw.  Region is the source region in client user coordinates, and OriginX
// and OriginY convert local target pixel indices to input sample indices.

static lookup_axes lookup_prepare_axes(const extLookupFX *Self, const filter_render_context &Render,
   const TClipRectangle<double> &Region, int OriginX, int OriginY)
{
   // Map coordinates in CoordinateMode units relate to user coordinates as User = Base + (Coordinate * Unit).

   double base_x = Region.left, base_y = Region.top, unit_x = Region.width(), unit_y = Region.height();
   if (Self->CoordinateMode IS LCM::PRIMITIVE) {
      if (Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) {
         base_x = Render.ClientBounds.left;
         base_y = Render.ClientBounds.top;
         unit_x = Render.ClientBounds.width();
         unit_y = Render.ClientBounds.height();
      }
      else {
         base_x = base_y = 0;
         unit_x = unit_y = 1;
      }
   }

   // Normalised = (User - Region.left) / Region.width, after the user's scale and offset are applied.

   const double gain_x = unit_x / Region.width(), gain_y = unit_y / Region.height();
   const double shift_x = (base_x - Region.left) / Region.width(), shift_y = (base_y - Region.top) / Region.height();

   lookup_axes axes;
   axes.ScaleX = Self->ScaleX * gain_x;
   axes.ScaleY = Self->ScaleY * gain_y;
   axes.OffsetX = (Self->OffsetX * gain_x) + shift_x;
   axes.OffsetY = (Self->OffsetY * gain_y) + shift_y;

   // The identity coordinate of an output pixel is its centre in user coordinates, expressed in CoordinateMode units.
   // Coordinate = (User - Base) / Unit, so Normalised = (User * ScaleX / Unit) + OffsetX - (Base * ScaleX / Unit).

   const auto &inv = Render.Inverse;
   const double kx = axes.ScaleX / unit_x, ky = axes.ScaleY / unit_y;
   axes.IdentityX = { kx * inv.sx, kx * inv.shx, (kx * (inv.tx - base_x)) + axes.OffsetX };
   axes.IdentityY = { ky * inv.shy, ky * inv.sy, (ky * (inv.ty - base_y)) + axes.OffsetY };

   // Normalised to user coordinates, then to local pixels, then to sample indices, where pixel centres are integral.

   const auto &t = Render.Transform;
   const double width = Region.width(), height = Region.height();
   axes.SampleX = { t.sx * width, t.shx * height,
      (t.sx * Region.left) + (t.shx * Region.top) + t.tx - 0.5 + OriginX };
   axes.SampleY = { t.shy * width, t.sy * height,
      (t.shy * Region.left) + (t.sy * Region.top) + t.ty - 0.5 + OriginY };
   return axes;
}

/*********************************************************************************************************************

-ACTION-
Draw: Render the effect to the target bitmap.
-END-

*********************************************************************************************************************/

static ERR LOOKUPFX_Draw(extLookupFX *Self, struct acDraw *Args)
{
   kt::Log log;

   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;

   // The source region is the primitive subregion of the producer, or the filter region for a standard source.

   const auto &input = step->Inputs.front();
   const auto region = input.Producer ? input.Producer->Subregion : render.FilterRegion;
   if ((not region.valid()) or (not finite_region(region))) return ERR::Okay;

   filter_map_view x_map, y_map, coordinates;
   if (auto error = get_filter_map(Self, Self->XMapInput.Name, x_map); error != ERR::Okay) return error;
   if (auto error = get_filter_map(Self, Self->YMapInput.Name, y_map); error != ERR::Okay) return error;
   if (auto error = get_filter_map(Self, Self->CoordinatesInput.Name, coordinates); error != ERR::Okay) return error;

   // An unbound map has no data.  A bound map always has data, otherwise get_filter_map() would have failed.

   const bool x_bound = x_map.Source.Data, y_bound = y_map.Source.Data, vector = coordinates.Source.Data;
   if (vector and (x_bound or y_bound)) {
      log.warning("Coordinates cannot be bound alongside XMap or YMap.");
      return ERR::InvalidState;
   }

   filter_surface_view input_view, source;
   if (auto error = get_source_view(Self, input_view, filter_input_role::INPUT); error != ERR::Okay) return error;
   if (input_view.Format != step->Format) return ERR::NoSupport;

   const bool rgba = input_view.Format IS filter_surface_format::RGBA8;
   uint8_t *data;
   int stride;
   TClipRectangle<int> valid;

   if (rgba) {
      // Sample in the input's own encoding, with straight alpha for alpha-weighted interpolation.
      if (auto error = working_input(Self, input_view, input_view.Encoding, filter_alpha::STRAIGHT, source);
          error != ERR::Okay) return error;
      const auto target = Self->Target;
      data = target->Data;
      stride = target->LineWidth;
      valid = { target->Clip.Left, target->Clip.Top, target->Clip.Right, target->Clip.Bottom };
   }
   else {
      source = input_view;
      filter_surface_view layout;
      float *floats;
      if (auto error = get_numeric_target(Self, layout, floats); error != ERR::Okay) return error;
      data = (uint8_t *)floats;
      stride = layout.Stride;
      valid = layout.Valid;
   }

   // Only pixels within the bounds of the subregion are computed.  clip_to_subregion() trims the result precisely.

   auto bounds = step->Subregion;
   if (not transform_filter_region(bounds, render.Transform)) return ERR::Okay;

   const TClipRectangle<int> output = {
      int(std::clamp(std::floor(bounds.left), double(valid.left), double(valid.right))),
      int(std::clamp(std::floor(bounds.top), double(valid.top), double(valid.bottom))),
      int(std::clamp(std::ceil(bounds.right), double(valid.left), double(valid.right))),
      int(std::clamp(std::ceil(bounds.bottom), double(valid.top), double(valid.bottom)))
   };

   if (not output.valid()) return ERR::Okay;

   const auto axes = lookup_prepare_axes(Self, render, region, render.VectorClip.left - source.OriginX,
      render.VectorClip.top - source.OriginY);
   if (not axes.finite()) return ERR::Okay;

   const auto edge = Self->EdgeMode;
   const bool wrap = (edge IS FEM::REPEAT) or (edge IS FEM::MIRROR);
   const bool nearest = Self->ResampleMethod IS VSM::NEIGHBOUR;
   const auto sample_region = filter_input_region(Self, source, input.Producer, edge);

   const filter_rgba_sampler rgba_sampler { source.Data, source.Stride, sample_region.left, sample_region.top,
      sample_region.right, sample_region.bottom };
   const int components = rgba ? 4 : filter_components(source.Format);
   const filter_float_sampler float_sampler { source.Data, source.Stride, components, sample_region.left,
      sample_region.top, sample_region.right, sample_region.bottom };
   const int alpha = rgba ? (source.Bitmap->ColourFormat->AlphaPos >> 3) : 0;

   // Edge modes other than TRANSPARENT resolve their taps in normalised space when the source region is rotated or
   // skewed.  Axis-aligned regions fill their device rectangle, which the samplers address directly.

   const bool resolve_taps = filter_resolves_taps(render.Transform, edge);
   const auto resolver = filter_region_resolver(render.Transform, region, render.VectorClip.left - source.OriginX,
      render.VectorClip.top - source.OriginY, edge);

   // Returns false if a bound map sample is invalid, in which case the output pixel is left empty.

   auto lookup = [&](int X, int Y, double &SampleX, double &SampleY) -> bool {
      const double px = filter_pixel_centre(X), py = filter_pixel_centre(Y);
      const double scene_x = px + render.VectorClip.left, scene_y = py + render.VectorClip.top;
      double nx, ny;
      if (vector) {
         const auto value = coordinates.sample(scene_x, scene_y);
         if ((not std::isfinite(value[0])) or (not std::isfinite(value[1]))) return false;
         nx = (value[0] * axes.ScaleX) + axes.OffsetX;
         ny = (value[1] * axes.ScaleY) + axes.OffsetY;
      }
      else {
         if (x_bound) {
            const auto value = x_map.sample(scene_x, scene_y)[0];
            if (not std::isfinite(value)) return false;
            nx = (value * axes.ScaleX) + axes.OffsetX;
         }
         else nx = axes.IdentityX.apply(px, py);

         if (y_bound) {
            const auto value = y_map.sample(scene_x, scene_y)[0];
            if (not std::isfinite(value)) return false;
            ny = (value * axes.ScaleY) + axes.OffsetY;
         }
         else ny = axes.IdentityY.apply(px, py);
      }

      if (wrap) {
         nx = filter_wrap_normalised(nx, edge);
         ny = filter_wrap_normalised(ny, edge);
      }

      SampleX = lookup_snap(axes.SampleX.apply(nx, ny));
      SampleY = lookup_snap(axes.SampleY.apply(nx, ny));
      return true;
   };

   auto render_rows = [&](int StartY, int EndY) {
      for (int y = StartY; y < EndY; y++) {
         auto row = data + std::ptrdiff_t(y) * stride;
         for (int x = output.left; x < output.right; x++) {
            double sx, sy;
            const bool valid_lookup = lookup(x, y, sx, sy);
            if (rgba) {
               auto dest = row + std::ptrdiff_t(x) * 4;
               if (not valid_lookup) continue; // The target is already clear
               if (resolve_taps) rgba_sampler.sample(dest, sx, sy, resolver, nearest, alpha);
               else if (nearest) rgba_sampler.sample<filter_interpolation::NEAREST>(dest, sx, sy, edge);
               else rgba_sampler.sample<filter_interpolation::BILINEAR>(dest, sx, sy, edge, alpha);
               if (not dest[alpha]) std::fill_n(dest, 4, uint8_t(0));
            }
            else if (valid_lookup) {
               auto dest = (float *)row + std::ptrdiff_t(x) * components;
               if (resolve_taps) float_sampler.sample(dest, sx, sy, resolver, nearest);
               else if (nearest) float_sampler.sample<filter_interpolation::NEAREST>(dest, sx, sy, edge);
               else float_sampler.sample<filter_interpolation::BILINEAR>(dest, sx, sy, edge);
            }
         }
      }
   };

   // Keep small draws on the caller thread to avoid paying for a pool with little work per worker.

   constexpr size_t MIN_PIXELS_PER_WORKER = 32 * 1024;
   constexpr int MIN_ROWS_PER_WORKER = 4;
   const int width = output.width(), height = output.height();
   const size_t thread_count = std::min({ size_t(std::thread::hardware_concurrency()),
      size_t(height / MIN_ROWS_PER_WORKER), (size_t(width) * height) / MIN_PIXELS_PER_WORKER });

   if (thread_count < 2) render_rows(output.top, output.bottom);
   else {
      // The inputs are read-only and each block writes to distinct target rows.
      BS::thread_pool pool(thread_count);
      pool.detach_blocks(output.top, output.bottom, render_rows);
      pool.wait();
   }

   if (rgba) {
      Self->Target->ColourSpace = source.Encoding;
      if (source.Encoding IS CS::LINEAR_RGB) return Self->Target->convertToRGB();
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Coordinates: Optional earlier filter result that supplies both lookup coordinates.

A `VECTOR_F32` producer supplies the X and Y coordinates as its two components.  An `RGBA8` producer supplies them
through the channels selected by #XChannel and #YChannel, which limits the precision to 256 positions per axis.  This
field cannot be set while #XMap or #YMap is bound, and returns `ERR::InvalidState` if attempted.  Set `NULL` to clear
the binding.

*********************************************************************************************************************/

static ERR LOOKUPFX_GET_Coordinates(extLookupFX *Self, objFilterEffect **Value)
{
   *Value = Self->CoordinatesInput.Reference;
   return ERR::Okay;
}

static ERR LOOKUPFX_SET_Coordinates(extLookupFX *Self, objFilterEffect *Value)
{
   return lookup_set_map(Self, Self->CoordinatesInput, Value);
}

/*********************************************************************************************************************

-FIELD-
CoordinateMode: Defines how map coordinates, #OffsetX and #OffsetY are interpreted.
Lookup: LCM

In the default `NORMALISED` mode, (0, 0) and (1, 1) are the top-left and bottom-right corners of the input's
primitive subregion.  In `PRIMITIVE` mode, coordinates are in the primitive units of the filter.

*********************************************************************************************************************/

static ERR LOOKUPFX_SET_CoordinateMode(extLookupFX *Self, LCM Value)
{
   if ((Value < LCM::NORMALISED) or (Value > LCM::PRIMITIVE)) return ERR::OutOfRange;
   if (Self->CoordinateMode != Value) {
      Self->CoordinateMode = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
EdgeMode: Selects how the input is addressed outside of its primitive subregion.
Lookup: FEM

Defaults to `TRANSPARENT`.  `REPEAT` and `MIRROR` repeat the input, so lookup coordinates beyond the range of the
input region select a repeated copy.

*********************************************************************************************************************/

static ERR LOOKUPFX_SET_EdgeMode(extLookupFX *Self, FEM Value)
{
   if ((Value < FEM::TRANSPARENT) or (Value > FEM::MIRROR)) return ERR::OutOfRange;
   if (Self->EdgeMode != Value) {
      Self->EdgeMode = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
OffsetX: Added to the horizontal lookup coordinate after #ScaleX is applied.

The offset is in the units of #CoordinateMode, and must be finite.  The default is 0.

-FIELD-
OffsetY: Added to the vertical lookup coordinate after #ScaleY is applied.

The offset is in the units of #CoordinateMode, and must be finite.  The default is 0.

-FIELD-
ResampleMethod: Selects the method used to sample the input between pixel centres.
Lookup: VSM

`NEIGHBOUR` and `BILINEAR` are supported, and `AUTO` selects `BILINEAR`.  Other values return `ERR::NoSupport`.

*********************************************************************************************************************/

static ERR LOOKUPFX_SET_ResampleMethod(extLookupFX *Self, VSM Value)
{
   if ((Value != VSM::AUTO) and (Value != VSM::NEIGHBOUR) and (Value != VSM::BILINEAR)) return ERR::NoSupport;
   if (Self->ResampleMethod != Value) {
      Self->ResampleMethod = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ScaleX: Multiplies the horizontal lookup coordinate.

The coordinate is scaled before #OffsetX is added.  Scaling also applies when #XMap is not bound, so `ScaleX = 2` with
an #EdgeMode of `REPEAT` repeats the input twice.  Zero and negative values are permitted; non-finite values return
`ERR::InvalidValue`.  The default is 1.

-FIELD-
ScaleY: Multiplies the vertical lookup coordinate.

The coordinate is scaled before #OffsetY is added.  Scaling also applies when #YMap is not bound.  Zero and negative
values are permitted; non-finite values return `ERR::InvalidValue`.  The default is 1.

-FIELD-
XChannel: Selects the channel that supplies X coordinates from `RGBA8` maps.
Lookup: MCH

Applies to #XMap and to the X component of #Coordinates.  Ignored for numerical maps.  Channel values are read as
stored, without colour space conversion.  The default is `RED`.  With `ALPHA` selected, transparent map pixels give
the coordinate 0 rather than an empty output pixel.

*********************************************************************************************************************/

static ERR LOOKUPFX_SET_XChannel(extLookupFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   if (Self->XChannel != Value) {
      Self->XChannel = Value;
      Self->XMapInput.Contract.XChannel = map_channel(Value);
      Self->CoordinatesInput.Contract.XChannel = map_channel(Value);
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMap: Optional earlier filter result that supplies the horizontal lookup coordinate.

A `SCALAR_F32` producer supplies the coordinate directly, and an `RGBA8` producer supplies it through #XChannel.
This field cannot be set while #Coordinates is bound, and returns `ERR::InvalidState` if attempted.  Set `NULL` to
clear the binding.

*********************************************************************************************************************/

static ERR LOOKUPFX_GET_XMap(extLookupFX *Self, objFilterEffect **Value)
{
   *Value = Self->XMapInput.Reference;
   return ERR::Okay;
}

static ERR LOOKUPFX_SET_XMap(extLookupFX *Self, objFilterEffect *Value)
{
   return lookup_set_map(Self, Self->XMapInput, Value);
}

/*********************************************************************************************************************

-FIELD-
YChannel: Selects the channel that supplies Y coordinates from `RGBA8` maps.
Lookup: MCH

Applies to #YMap and to the Y component of #Coordinates.  Ignored for numerical maps.  Channel values are read as
stored, without colour space conversion.  The default is `GREEN`.  With `ALPHA` selected, transparent map pixels give
the coordinate 0 rather than an empty output pixel.

*********************************************************************************************************************/

static ERR LOOKUPFX_SET_YChannel(extLookupFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   if (Self->YChannel != Value) {
      Self->YChannel = Value;
      Self->YMapInput.Contract.XChannel = map_channel(Value);
      Self->CoordinatesInput.Contract.YChannel = map_channel(Value);
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
YMap: Optional earlier filter result that supplies the vertical lookup coordinate.

A `SCALAR_F32` producer supplies the coordinate directly, and an `RGBA8` producer supplies it through #YChannel.
This field cannot be set while #Coordinates is bound, and returns `ERR::InvalidState` if attempted.  Set `NULL` to
clear the binding.

*********************************************************************************************************************/

static ERR LOOKUPFX_GET_YMap(extLookupFX *Self, objFilterEffect **Value)
{
   *Value = Self->YMapInput.Reference;
   return ERR::Okay;
}

static ERR LOOKUPFX_SET_YMap(extLookupFX *Self, objFilterEffect *Value)
{
   return lookup_set_map(Self, Self->YMapInput, Value);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feLookup`.  Only attributes with non-default values are written.  The coordinate maps are
written as `xMap`, `yMap` and `coordinates` references by @VectorFilter.EffectXML.
-END-

*********************************************************************************************************************/

static ERR lookup_xml(const extLookupFX &Effect, filter_xml_element &Element)
{
   static constexpr CSTRING channels[] = { "R", "G", "B", "A", "luminance" };

   Element.Name = "xvg:feLookup";
   if (Effect.XChannel != MCH::RED) Element.attribute("xChannelSelector", channels[int(Effect.XChannel)]);
   if (Effect.YChannel != MCH::GREEN) Element.attribute("yChannelSelector", channels[int(Effect.YChannel)]);
   if (Effect.CoordinateMode IS LCM::PRIMITIVE) Element.attribute("coordinateMode", "primitive");
   if (Effect.ScaleX != 1.0) Element.attribute("scaleX", Effect.ScaleX);
   if (Effect.ScaleY != 1.0) Element.attribute("scaleY", Effect.ScaleY);
   if (Effect.OffsetX != 0.0) Element.attribute("offsetX", Effect.OffsetX);
   if (Effect.OffsetY != 0.0) Element.attribute("offsetY", Effect.OffsetY);

   switch (Effect.EdgeMode) {
      case FEM::CLAMP:  Element.attribute("edgeMode", "clamp"); break;
      case FEM::REPEAT: Element.attribute("edgeMode", "repeat"); break;
      case FEM::MIRROR: Element.attribute("edgeMode", "mirror"); break;
      default: break;
   }

   if (Effect.ResampleMethod IS VSM::NEIGHBOUR) Element.attribute("image-rendering", "optimizeSpeed");
   else write_filter_xml_resampling(Element, Effect.ResampleMethod);
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_lookup_def.c"

static const FieldArray clLookupFXFields[] = {
   { "ScaleX",         FDF_DOUBLE|FDF_RW, nullptr, LOOKUPFX_SET_Double<&extLookupFX::ScaleX> },
   { "ScaleY",         FDF_DOUBLE|FDF_RW, nullptr, LOOKUPFX_SET_Double<&extLookupFX::ScaleY> },
   { "OffsetX",        FDF_DOUBLE|FDF_RW, nullptr, LOOKUPFX_SET_Double<&extLookupFX::OffsetX> },
   { "OffsetY",        FDF_DOUBLE|FDF_RW, nullptr, LOOKUPFX_SET_Double<&extLookupFX::OffsetY> },
   { "CoordinateMode", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, LOOKUPFX_SET_CoordinateMode, &clLookupFXLCM },
   { "XChannel",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, LOOKUPFX_SET_XChannel, &clLookupFXMCH },
   { "YChannel",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, LOOKUPFX_SET_YChannel, &clLookupFXMCH },
   { "EdgeMode",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, LOOKUPFX_SET_EdgeMode, &clLookupFXFEM },
   { "ResampleMethod", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, LOOKUPFX_SET_ResampleMethod, &clLookupFXVSM },
   // Virtual fields
   { "XMap",           FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, LOOKUPFX_GET_XMap, LOOKUPFX_SET_XMap, CLASSID::FILTEREFFECT },
   { "YMap",           FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, LOOKUPFX_GET_YMap, LOOKUPFX_SET_YMap, CLASSID::FILTEREFFECT },
   { "Coordinates",    FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, LOOKUPFX_GET_Coordinates, LOOKUPFX_SET_Coordinates, CLASSID::FILTEREFFECT },
   { "XMLDef",         FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_lookupfx(void)
{
   clLookupFX = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::LOOKUPFX),
      fl::Name("LookupFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clLookupFXActions),
      fl::Fields(clLookupFXFields),
      fl::Size(sizeof(extLookupFX)),
      fl::Path(MOD_PATH));

   return clLookupFX ? ERR::Okay : ERR::AddClass;
}
