/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
LookupFX: Samples its input at coordinates supplied by coordinate maps.

LookupFX samples its @FilterEffect.Input at absolute coordinates that are supplied for each output pixel.  Where
@DisplacementFX offsets the output position, LookupFX replaces it, which makes coordinate remaps such as polar
transforms, swirls and lenses practical.  The coordinates are read from a pair of scalar maps, #XMap and #YMap, or
from the two components of a vector map, #Coordinates.  An axis without a map uses the position of the output pixel,
so a LookupFX without maps resamples its input through #ScaleX, #ScaleY, #OffsetX, #OffsetY and #EdgeMode.

In HDR filters, colour samples retain their linear floating-point range.  Interpolation weights colour by alpha
and returns straight RGBA, so transparent neighbours do not darken highlights.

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
Prefer numerical maps for smooth remaps, especially when the source spans more than about 256 pixels.  Use
`SCALAR_F32` results for #XMap and #YMap or a `VECTOR_F32` result for #Coordinates.  @MathFX can build both kinds.

An opaque `RGBA8` ST map stores 256 values per channel.  Adjacent values in a normalised red or green channel are
`1/255` apart.  At unit scale, a 510-pixel source span gives two source pixels between adjacent coordinates.
Bilinear sampling blends the source around each stored coordinate and retains that spacing between coordinates.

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

By default, `BILINEAR` and `AUTO` average several bilinear samples where the lookup compresses the source.  With
#Antialias enabled, LookupFX estimates the source area of each pixel from the scale and neighbouring map values.
This reduces aliasing in swirls, polar remaps and repeated textures.  Sampling is capped, so extreme compression
and abrupt changes in the coordinate maps can still produce artefacts.  `NEIGHBOUR` samples a single point.

The input is sampled at its producer's own @FilterEffect.ResolutionScale rather than being resampled to the
LookupFX's density first.  A lookup that magnifies its source, such as a lens or the projection of a panorama onto a
sphere, can therefore draw on extra detail from a producer with a higher ResolutionScale, while the lookup itself
runs at the composition's density.  With #Antialias enabled, the footprint is measured in the producer's pixels,
so a denser producer is averaged over more samples where the lookup compresses it.

When the client is rotated or skewed, the `CLAMP`, `REPEAT` and `MIRROR` edge modes address samples in the source
region's own coordinates, so interpolation continues across its transformed edges as it does for @TileFX.
The output is clipped to the intersection of the primitive subregion and the filter region in the client's user space.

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
   int Antialias = 1;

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
      }, "xMap", true },
      { "YMap", {
         .Kind = filter_input_kind::SCALAR_MAP,
         .Optional = true,
         .XChannel = filter_map_channel::GREEN,
         .Fallback = { INVALID_FILTER_SAMPLE, 0.0f },
         .TransparentFallback = true,
         .InvalidFallback = true
      }, "yMap", true },
      { "Coordinates", {
         .Kind = filter_input_kind::VECTOR_MAP,
         .Optional = true,
         .XChannel = filter_map_channel::RED,
         .YChannel = filter_map_channel::GREEN,
         .Fallback = { INVALID_FILTER_SAMPLE, INVALID_FILTER_SAMPLE },
         .TransparentFallback = true,
         .InvalidFallback = true
      }, "coordinates", true }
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
// Region is in client user coordinates.  Render.Inverse maps output pixels into that space, and SourceTransform
// maps it to local pixels on the producer's grid.

static lookup_axes lookup_prepare_axes(const extLookupFX *Self, const filter_render_context &Render,
   const TClipRectangle<double> &Region, const agg::trans_affine &SourceTransform)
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

   const auto &t = SourceTransform;
   const double width = Region.width(), height = Region.height();
   axes.SampleX = { t.sx * width, t.shx * height,
      (t.sx * Region.left) + (t.shx * Region.top) + t.tx - 0.5 };
   axes.SampleY = { t.shy * width, t.sy * height,
      (t.shy * Region.left) + (t.sy * Region.top) + t.ty - 0.5 };
   return axes;
}

//********************************************************************************************************************

struct lookup_point {
   double X = 0, Y = 0;
};

// Same-grid numerical maps can be read without converting each neighbour back to scene coordinates.
// A vector with either component invalid rejects the whole pair, as in read_numeric_sample().

struct lookup_map_row {
   const float *Pair = nullptr;
   const float *X = nullptr;
   const float *Y = nullptr;

   lookup_point read(int Index) const {
      if (Pair) {
         const auto p = Pair + std::ptrdiff_t(Index) * 2;
         if (std::isfinite(p[0]) and std::isfinite(p[1])) return { p[0], p[1] };
         return { INVALID_FILTER_SAMPLE, INVALID_FILTER_SAMPLE };
      }
      return { X ? X[Index] : 0.0, Y ? Y[Index] : 0.0 };
   }
};

//********************************************************************************************************************
// Difference of map samples taken one output pixel either side of Centre.  Use a one-sided difference at a map
// boundary and a constant coordinate if neither neighbour is valid.

static double lookup_difference(double Before, double Centre, double After)
{
   if (std::isfinite(Before)) {
      if (std::isfinite(After)) return (After - Before) * 0.5;
      return Centre - Before;
   }
   return std::isfinite(After) ? After - Centre : 0.0;
}

//********************************************************************************************************************
// A column of the local coordinate Jacobian, in normalised source coordinates per output pixel.  The number of
// samples along it depends on its length in source pixels.

struct lookup_footprint_axis {
   static constexpr int MAX_SAMPLES = 8;
   lookup_point Step;
   int Samples = 1;
   bool Capped = false;

   lookup_footprint_axis() = default;

   lookup_footprint_axis(lookup_point Delta, const lookup_axes &Axes) {
      if ((not std::isfinite(Delta.X)) or (not std::isfinite(Delta.Y))) return;
      const double dx = Axes.SampleX.XX * Delta.X + Axes.SampleX.XY * Delta.Y;
      const double dy = Axes.SampleY.XX * Delta.X + Axes.SampleY.XY * Delta.Y;
      const double length_squared = dx * dx + dy * dy;
      // Leave unity-scale float maps on the single-sample path despite coordinate quantisation.
      constexpr double threshold = 1.001;
      if (not (length_squared > threshold * threshold)) return;
      Step = Delta;
      Capped = length_squared > MAX_SAMPLES * MAX_SAMPLES;
      Samples = Capped ? MAX_SAMPLES : int(std::ceil(std::sqrt(length_squared)));
   }

   double offset(int Index) const {
      // Once capped, stagger the sample inside each stratum to reduce phase locking with repeated detail.
      constexpr double phases[MAX_SAMPLES] = { 5, 49, 25, 67, 14, 56, 32, 76 };
      const double phase = Capped ? phases[Index] / 81 : 0.5;
      return (Index + phase) / Samples - 0.5;
   }
};

//********************************************************************************************************************
// Normal components are signed data.  Accumulate the bilinear taps independently of coverage and normalise once
// over the entire footprint, so opposing directions cancel before the flat normal fallback is applied.

struct lookup_normal_sum {
   double X = 0, Y = 0, Z = 0, Alpha = 0;

   void sample(const filter_rgba_sampler &Sampler, const filter_tap_resolver *Resolver, FEM Edge,
      const ColourFormat &Format, lookup_point Position) {
      if (not filter_addressable(Position.X, Position.Y)) return;
      const int64_t x = int64_t(std::floor(Position.X)), y = int64_t(std::floor(Position.Y));
      const double tx = Position.X - double(x), ty = Position.Y - double(y);
      auto add = [&](int64_t PX, int64_t PY, double Weight) {
         if (Weight IS 0.0) return;
         if (Resolver and (not Resolver->resolve(PX, PY, Sampler.Left, Sampler.Top, Sampler.Right, Sampler.Bottom))) {
            return;
         }
         const auto p = Sampler.pixel(PX, PY, Resolver ? FEM::TRANSPARENT : Edge);
         if (not p) return;
         // Clipping clears all four bytes.  Transparent black does not encode a direction.
         if (not (p[0] or p[1] or p[2] or p[3])) return;
         X += Weight * (p[Format.RedPos >> 3] - NORMAL_MAP_CENTRE);
         Y += Weight * (p[Format.GreenPos >> 3] - NORMAL_MAP_CENTRE);
         Z += Weight * (p[Format.BluePos >> 3] - NORMAL_MAP_CENTRE);
         Alpha += Weight * p[Format.AlphaPos >> 3];
      };
      add(x, y, (1 - tx) * (1 - ty));
      add(x + 1, y, tx * (1 - ty));
      add(x, y + 1, (1 - tx) * ty);
      add(x + 1, y + 1, tx * ty);
   }

   void write(uint8_t *Dest, const ColourFormat &Format, int Count) const {
      const double length = std::sqrt(X * X + Y * Y + Z * Z);
      Dest[Format.RedPos >> 3] = encode_normal_channel(length > 0.0 ? X / length : 0.0);
      Dest[Format.GreenPos >> 3] = encode_normal_channel(length > 0.0 ? Y / length : 0.0);
      Dest[Format.BluePos >> 3] = encode_normal_channel(length > 0.0 ? Z / length : 1.0);
      Dest[Format.AlphaPos >> 3] = filter_rgba_sampler::quantise<uint8_t>(Alpha / Count);
   }
};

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
      if (auto error = get_filter_float_target(Self, step->Format, layout, floats); error != ERR::Okay) return error;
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

   // Match step_render_frame exactly.  Scaling the lookup's transform by a ratio can move a boundary just past
   // a pixel centre and include a column that the producer clipped away.

   auto source_transform = render.Plan.Scaled ? render.BaseFrame.ToScene : render.ToScene;
   source_transform.scale(source.Scale);
   source_transform.translate(-double(source.OriginX), -double(source.OriginY));

   const auto axes = lookup_prepare_axes(Self, render, region, source_transform);
   if (not axes.finite()) return ERR::Okay;

   const auto edge = Self->EdgeMode;
   const bool wrap = (edge IS FEM::REPEAT) or (edge IS FEM::MIRROR);
   const bool nearest = Self->ResampleMethod IS VSM::NEIGHBOUR;
   const bool supersample = Self->Antialias and (not nearest);
   const bool resolve_taps = filter_resolves_taps(source_transform, edge);
   auto sample_region = source.Valid;
   if ((edge != FEM::TRANSPARENT) and input.Producer) {
      if (resolve_taps) sample_region = filter_producer_region(source_transform, region, source.Valid);
      else {
         // Use the producer's half-open pixel-centre test even when its inverse rounds differently.
         auto inverse = source_transform;
         if (not invert_filter_transform(inverse)) return ERR::InvalidValue;
         sample_region = intersect_subregion_box(inverse, region, source.Valid);
      }
   }

   const filter_rgba_sampler rgba_sampler { source.Data, source.Stride, sample_region.left, sample_region.top,
      sample_region.right, sample_region.bottom };
   const int components = rgba ? 4 : filter_components(source.Format);
   const filter_float_sampler float_sampler { source.Data, source.Stride, components, sample_region.left,
      sample_region.top, sample_region.right, sample_region.bottom };
   const int alpha = rgba ? (source.Bitmap->ColourFormat->AlphaPos >> 3) : 0;

   // Edge modes other than TRANSPARENT resolve their taps in normalised space when the source region is rotated or
   // skewed.  Axis-aligned regions fill their device rectangle, which the samplers address directly.

   const auto resolver = filter_region_resolver(source_transform, region, 0, 0, edge, source.Format);

   const bool mapped_x = vector or x_bound, mapped_y = vector or y_bound;
   const bool mapped = mapped_x or mapped_y;
   auto read_maps = [&](int X, int Y) -> lookup_point {
      const double scene_x = filter_pixel_centre(X) + render.VectorClip.left;
      const double scene_y = filter_pixel_centre(Y) + render.VectorClip.top;
      if (vector) {
         const auto [x, y] = coordinates.sample(scene_x, scene_y);
         return { x, y };
      }
      return { x_bound ? x_map.sample(scene_x, scene_y)[0] : 0.0, y_bound ? y_map.sample(scene_x, scene_y)[0] : 0.0 };
   };

   auto aligned = [&](const filter_map_view &Map, filter_surface_format Format) {
      const auto &src = Map.Source;
      return (not src.Data) or ((src.Format IS Format) and (src.OriginX IS render.VectorClip.left) and
         (src.OriginY IS render.VectorClip.top) and (src.Valid.as_array() IS valid.as_array()) and
         (Map.Contract.Interpolation IS filter_interpolation::NEAREST));
   };
   const bool direct = mapped and aligned(coordinates, filter_surface_format::VECTOR_F32) and
      aligned(x_map, filter_surface_format::SCALAR_F32) and aligned(y_map, filter_surface_format::SCALAR_F32);

   auto map_row = [&](int Y) -> lookup_map_row {
      if ((not direct) or (Y < valid.top) or (Y >= valid.bottom)) return {};
      if (vector) return { (const float *)coordinates.Source.row(Y) };
      return { nullptr, x_bound ? (const float *)x_map.Source.row(Y) : nullptr,
         y_bound ? (const float *)y_map.Source.row(Y) : nullptr };
   };

   // Estimate the footprint before wrapping so a repeat or mirror seam does not change the sample count.
   const lookup_point affine_x = { axes.IdentityX.XX, axes.IdentityY.XX };
   const lookup_point affine_y = { axes.IdentityX.XY, axes.IdentityY.XY };
   const bool use_neighbours = supersample and mapped;
   lookup_footprint_axis fixed_x, fixed_y;
   if (supersample and (not mapped)) {
      fixed_x = lookup_footprint_axis(affine_x, axes);
      fixed_y = lookup_footprint_axis(affine_y, axes);
   }
   auto derivative = [&](lookup_point Before, lookup_point Centre, lookup_point After, lookup_point Affine) {
      return lookup_point{
         mapped_x ? axes.ScaleX * lookup_difference(Before.X, Centre.X, After.X) : Affine.X,
         mapped_y ? axes.ScaleY * lookup_difference(Before.Y, Centre.Y, After.Y) : Affine.Y
      };
   };

   // Select the common bilinear edge modes once per draw.  Keep the resolver and nearest paths together.
   auto draw = [&]<FEM Edge, int Channels, bool General = false>() {
      const bool point = General and nearest;
      auto sample_position = [&](lookup_point Position) -> lookup_point {
         if constexpr ((not General) and ((Edge IS FEM::REPEAT) or (Edge IS FEM::MIRROR))) {
            // Most taps are already in the first period.
            auto repeat = [](double Value) {
               if ((Value >= 0) and (Value < 1)) return Value + 0.0;
               if constexpr (Edge IS FEM::REPEAT) {
                  if ((Value >= 1) and (Value < 2)) return Value - 1;
                  if ((Value >= -1) and (Value < 0)) return (Value + 1 < 1) ? Value + 1 : 0;
               }
               return filter_wrap_normalised(Value, Edge);
            };
            Position.X = repeat(Position.X);
            Position.Y = repeat(Position.Y);
         }
         else if (General and wrap) {
            Position.X = filter_wrap_normalised(Position.X, edge);
            Position.Y = filter_wrap_normalised(Position.Y, edge);
         }
         return { lookup_snap(axes.SampleX.apply(Position.X, Position.Y)),
            lookup_snap(axes.SampleY.apply(Position.X, Position.Y)) };
      };

      auto sample_rgba = [&](auto *Dest, lookup_point Position) {
         const auto [sx, sy] = Position;
         if constexpr (not General) {
            rgba_sampler.sample<filter_interpolation::BILINEAR, Edge>(Dest, sx, sy, Edge, alpha);
         }
         else if (resolve_taps) rgba_sampler.sample(Dest, sx, sy, resolver, nearest, alpha);
         else if (nearest) rgba_sampler.sample<filter_interpolation::NEAREST>(Dest, sx, sy, edge);
         else rgba_sampler.sample<filter_interpolation::BILINEAR>(Dest, sx, sy, edge, alpha);
      };

      auto sample_float = [&](float *Dest, lookup_point Position) {
         const auto [sx, sy] = Position;
         if constexpr (not General) return float_sampler.bilinear<Edge, Channels>(Dest, sx, sy);
         if (resolve_taps) return float_sampler.sample(Dest, sx, sy, resolver, nearest);
         if (nearest) return float_sampler.sample<filter_interpolation::NEAREST>(Dest, sx, sy, edge);
         return float_sampler.sample<filter_interpolation::BILINEAR>(Dest, sx, sy, edge);
      };

      auto render_rows = [&](int StartY, int EndY) {
         for (int y = StartY; y < EndY; y++) {
            auto row = data + std::ptrdiff_t(y) * stride;
            const auto current = map_row(y);
            auto read = [&](const lookup_map_row &Row, int X, int Y) {
               if (direct and valid.hit_test(X, Y)) return Row.read(X);
               return read_maps(X, Y);
            };

            // Advance the window even when the centre is invalid.  Border taps use the map's edge contract.
            lookup_map_row above, below;
            lookup_point left, map_centre, right;
            if (use_neighbours) {
               above = map_row(y - 1);
               below = map_row(y + 1);
               map_centre = read(current, output.left - 1, y);
               right = read(current, output.left, y);
            }

            for (int x = output.left; x < output.right; x++) {
               if (use_neighbours) {
                  left = map_centre;
                  map_centre = right;
                  right = read(current, x + 1, y);
               }
               else if (mapped) map_centre = read(current, x, y);

               const double px = filter_pixel_centre(x), py = filter_pixel_centre(y);
               const lookup_point centre = {
                  mapped_x ? map_centre.X * axes.ScaleX + axes.OffsetX : axes.IdentityX.apply(px, py),
                  mapped_y ? map_centre.Y * axes.ScaleY + axes.OffsetY : axes.IdentityY.apply(px, py)
               };
               if ((not std::isfinite(centre.X)) or (not std::isfinite(centre.Y))) continue;

               auto across = fixed_x, down = fixed_y;
               if (use_neighbours) {
                  across = lookup_footprint_axis(derivative(left, map_centre, right, affine_x), axes);
                  down = lookup_footprint_axis(
                     derivative(read(above, x, y - 1), map_centre, read(below, x, y + 1), affine_y), axes);
               }

               auto visit_samples = [&](auto Sample) {
                  // Preserve the order of the two additions even at a period seam.  Reuse column offsets and
                  // bypass wrapping for footprints wholly inside the first period.
                  lookup_point columns[lookup_footprint_axis::MAX_SAMPLES];
                  for (int i = 0; i < across.Samples; i++) {
                     const double u = across.offset(i);
                     columns[i] = { centre.X + u * across.Step.X, centre.Y + u * across.Step.Y };
                  }
                  // In a Y-only lookup the same sample column is visited on every row of the footprint.
                  if constexpr (not General) {
                     if ((down.Samples > 1) and (down.Step.X IS 0) and (axes.SampleX.XY IS 0) and
                         (axes.SampleY.XX IS 0)) {
                        for (int i = 0; i < across.Samples; i++) {
                           columns[i].X = sample_position({ columns[i].X, 0 }).X;
                        }
                        for (int j = 0; j < down.Samples; j++) {
                           const double dy = down.offset(j) * down.Step.Y;
                           for (int i = 0; i < across.Samples; i++) {
                              const double sy = sample_position({ 0, columns[i].Y + dy }).Y;
                              Sample(lookup_point{ columns[i].X, sy });
                           }
                        }
                        return;
                     }
                  }
                  bool inside = false;
                  if constexpr (not General) {
                     auto interior = [](double A, double B, double Delta) {
                        const double reach = std::abs(Delta) * 0.5;
                        return (std::min(A, B) - reach >= 0) and (std::max(A, B) + reach < 1);
                     };
                     const auto last = columns[across.Samples - 1];
                     inside = (not wrap) or (interior(columns[0].X, last.X, down.Step.X) and
                        interior(columns[0].Y, last.Y, down.Step.Y));
                  }
                  for (int j = 0; j < down.Samples; j++) {
                     const double v = down.offset(j);
                     const double dx = v * down.Step.X, dy = v * down.Step.Y;
                     for (int i = 0; i < across.Samples; i++) {
                        const lookup_point p = { columns[i].X + dx, columns[i].Y + dy };
                        if (inside) {
                           Sample(lookup_point{ lookup_snap(axes.SampleX.apply(p.X, p.Y)),
                              lookup_snap(axes.SampleY.apply(p.X, p.Y)) });
                        }
                        else Sample(sample_position(p));
                     }
                  }
               };
               const int count = across.Samples * down.Samples;
               if constexpr (Channels IS 4) {
                  if (not rgba) {
                     auto out = (float *)row + std::ptrdiff_t(x) * 4;
                     if (count IS 1) sample_float(out, sample_position(centre));
                     else {
                        filter_hdr_sum sum;
                        visit_samples([&](lookup_point Position) {
                           float value[4];
                           if (sample_float(value, Position)) sum.add(value, 1);
                        });
                        sum.store(out, 1.0 / count);
                     }
                     continue;
                  }
                  auto dest = row + std::ptrdiff_t(x) * 4;
                  const auto position = (count IS 1) ? sample_position(centre) : lookup_point{};
                  if ((count IS 1) and (point or (not source.NormalMap) or
                      ((position.X IS std::floor(position.X)) and (position.Y IS std::floor(position.Y))))) {
                     // Preserve the encoded bytes of an exact sample, including quantised unit normals.
                     sample_rgba(dest, position);
                  }
                  else if (source.NormalMap) {
                     lookup_normal_sum normal;
                     const auto &format = *source.Bitmap->ColourFormat;
                     auto accumulate = [&](lookup_point Position) {
                        normal.sample(rgba_sampler, resolve_taps ? &resolver : nullptr, edge, format, Position);
                     };
                     if (count IS 1) accumulate(position);
                     else visit_samples(accumulate);
                     normal.write(dest, format, count);
                  }
                  else {
                     double sum[4] = {}, coverage = 0;
                     visit_samples([&](lookup_point Position) {
                        double value[4];
                        sample_rgba(value, Position);
                        coverage += value[alpha];
                        for (int c = 0; c < 4; c++) sum[c] += value[c] * value[alpha];
                     });
                     dest[alpha] = filter_rgba_sampler::quantise<uint8_t>(coverage / count);
                     if (dest[alpha]) {
                        for (int c = 0; c < 4; c++) {
                           if (c != alpha) dest[c] = filter_rgba_sampler::quantise<uint8_t>(sum[c] / coverage);
                        }
                     }
                  }
                  if (not dest[alpha]) std::fill_n(dest, 4, uint8_t(0));
               }
               else {
                  auto dest = (float *)row + std::ptrdiff_t(x) * Channels;
                  if (count IS 1) sample_float(dest, sample_position(centre));
                  else {
                     double sum[2] = {};
                     int valid_samples = 0;
                     visit_samples([&](lookup_point Position) {
                        float value[2];
                        if (not sample_float(value, Position)) return;
                        valid_samples++;
                        for (int c = 0; c < Channels; c++) sum[c] += value[c];
                     });
                     if (valid_samples) {
                        for (int c = 0; c < Channels; c++) dest[c] = float(sum[c] / valid_samples) + 0.0f;
                     }
                  }
               }
            }
         }
      };

      const bool multiple = (fixed_x.Samples > 1) or (fixed_y.Samples > 1);
      const auto cost = (use_neighbours or multiple) ? PROCEDURAL_PIXEL_COST : 1;
      filter_rows(output.width(), output.top, output.bottom, render_rows, cost);
   };

   auto dispatch = [&]<int Channels>() {
      if (nearest or resolve_taps) draw.operator()<FEM::TRANSPARENT, Channels, true>();
      else if (edge IS FEM::REPEAT) draw.operator()<FEM::REPEAT, Channels>();
      else if (edge IS FEM::MIRROR) draw.operator()<FEM::MIRROR, Channels>();
      else if (edge IS FEM::CLAMP) draw.operator()<FEM::CLAMP, Channels>();
      else draw.operator()<FEM::TRANSPARENT, Channels>();
   };
   if (components IS 4) dispatch.operator()<4>();
   else if (components IS 2) dispatch.operator()<2>();
   else dispatch.operator()<1>();

   if (rgba) {
      Self->Target->ColourSpace = source.Encoding;
      if (source.Encoding IS CS::LINEAR_RGB) return Self->Target->convertToRGB();
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Antialias: Enables extra bilinear samples where the lookup compresses the source.

Enabled by default.  Set to 0 to take one bilinear sample at the mapped pixel centre without consulting neighbouring
coordinates.  This is useful for intermediate height or mask lookups where adjacent pixels can follow unrelated
paths.  #ResampleMethod values of `BILINEAR` and `AUTO` honour this setting.  `NEIGHBOUR` always takes one sample.

*********************************************************************************************************************/

static ERR LOOKUPFX_SET_Antialias(extLookupFX *Self, int Value)
{
   return update_effect(Self, Self->Antialias, Value ? 1 : 0);
}

/*********************************************************************************************************************

-FIELD-
Coordinates: Optional earlier filter result that supplies both lookup coordinates.

A `VECTOR_F32` producer supplies the X and Y coordinates as its two Channels.  An `RGBA8` producer supplies them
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
See #Antialias for control over the number of bilinear samples.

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

ERR lookup_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extLookupFX &)Base;

   Element.Name = "xvg:feLookup";
   write_filter_xml_channel(Element, "xChannelSelector", Effect.XChannel);
   write_filter_xml_channel(Element, "yChannelSelector", Effect.YChannel, MCH::GREEN);
   if (Effect.CoordinateMode IS LCM::PRIMITIVE) Element.attribute("coordinateMode", "primitive");
   if (Effect.ScaleX != 1.0) Element.attribute("scaleX", Effect.ScaleX);
   if (Effect.ScaleY != 1.0) Element.attribute("scaleY", Effect.ScaleY);
   if (Effect.OffsetX != 0.0) Element.attribute("offsetX", Effect.OffsetX);
   if (Effect.OffsetY != 0.0) Element.attribute("offsetY", Effect.OffsetY);

   if (Effect.EdgeMode != FEM::TRANSPARENT) Element.attribute("edgeMode", filter_xml_edge_name(Effect.EdgeMode));

   if (Effect.ResampleMethod IS VSM::NEIGHBOUR) Element.attribute("image-rendering", "optimizeSpeed");
   else write_filter_xml_resampling(Element, Effect.ResampleMethod);
   if (not Effect.Antialias) Element.attribute("antialias", "false");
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
   { "Antialias",      FDF_INT|FDF_RW, nullptr, LOOKUPFX_SET_Antialias },
   // Virtual fields
   { "XMap",           FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, LOOKUPFX_GET_XMap, LOOKUPFX_SET_XMap, CLASSID::FILTEREFFECT },
   { "YMap",           FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, LOOKUPFX_GET_YMap, LOOKUPFX_SET_YMap, CLASSID::FILTEREFFECT },
   { "Coordinates",    FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, LOOKUPFX_GET_Coordinates, LOOKUPFX_SET_Coordinates, CLASSID::FILTEREFFECT },
   { "XMLDef",         FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_lookupfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::LOOKUPFX),
      fl::Name("LookupFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clLookupFXActions),
      fl::Fields(clLookupFXFields),
      fl::Size(sizeof(extLookupFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_lookupfx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) { return ((const extLookupFX *)Step.Effect)->sampling(); },
      .SupportsHDR = true,
      .InputFormat = true,
      .InputRegion = false,
      .PrimaryNativeGrid = true,
      .PropagatesNormalMap = true
   };
}

#ifdef UNIT_TESTS
#include "../tests/unit_filter_lookup.cpp"
#endif
