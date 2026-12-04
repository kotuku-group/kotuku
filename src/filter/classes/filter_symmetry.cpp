/*********************************************************************************************************************

-CLASS-
SymmetryFX: Folds its input into kaleidoscopic reflection patterns.

SymmetryFX forms kaleidoscopic textures by reflecting a fragment of its @FilterEffect.Input across a lattice of
mirrors.  The output plane is folded onto a single fundamental chamber of the lattice, and every output pixel samples
the input at the corresponding position within that chamber.  Every crossing of a mirror is an exact reflection, so
the pattern is continuous across mirror lines whatever the content of the input.

The #Shape selects one of the four Euclidean reflection groups, which are the only lattices of mirrors that fold the
plane continuously:

<types type="Shape">
<type name="TRIANGLE">Equilateral triangles with 6-fold rosettes at their vertices (`p3m1`, `*333`).</>
<type name="SQUARE">Squares divided into eight right isosceles triangles, with 8-fold rosettes (`p4m`, `*442`).</>
<type name="RHOMBUS">Diamonds with mirrors along both 45 degree diagonals (`pmm` rotated by 45 degrees, `*2222`).</>
<type name="HEXAGON">Point-up hexagons divided into twelve 30-60-90 triangles, with 12-fold rosettes (`p6m`, `*632`).</>
</types>

The result has the same data kind as the input, so `SCALAR_F32` height fields and `VECTOR_F32` fields are folded at
full precision.  Vector components are repeated as stored and are not rotated or reflected with their chambers, and
a normal map is not recognised as such after folding.  Fold height fields before generating normals from them, for
instance with @LightingFX.

<header>Lattice geometry</header>

#CellWidth sets the horizontal spacing of the lattice.  #CellHeight is normally left undefined, in which case the
height required by the shape is used: equal to the width for `SQUARE` and `RHOMBUS`, and `sqrt(3)/2` times the width
for `TRIANGLE` and `HEXAGON`.  A defined #CellHeight must match the required height within a relative tolerance of
`0.001`, otherwise drawing fails with `ERR::InvalidValue`.  Percentages in #CellWidth and #CellHeight refer to
different axes of the filter region, so omit #CellHeight in a rectangular filter region.

#OriginX and #OriginY position the lattice relative to the top-left corner of the filter region.  The origin is a
mirror vertex: the centre of an 8-fold rosette for `SQUARE`, a 6-fold vertex for `TRIANGLE`, a 4-fold vertex for
`RHOMBUS` and the centre of a hexagon for `HEXAGON`.

The lattice repeats along two primitive translation vectors.  The pattern also repeats over an axis-aligned rectangle,
which can be extracted and repeated seamlessly with @TileFX.  For a cell width `W`:

<types type="Shape">
<type name="TRIANGLE">Repeats along `(1.5W, 0.866W)` and `(0, 1.732W)`.  Seamless tile `3W` by `1.732W`.</>
<type name="SQUARE">Repeats along `(W, 0)` and `(0, W)`.  Seamless tile `W` by `W`.</>
<type name="RHOMBUS">Repeats along `(W, W)` and `(W, -W)`.  Seamless tile `2W` by `2W`.</>
<type name="HEXAGON">Repeats along `(W, 0)` and `(0.5W, 0.866W)`.  Seamless tile `W` by `1.732W`.</>
</types>

<header>Source fragment</header>

Positions inside the fundamental chamber are measured from the chamber's centroid.  The input is sampled around the
point given by #SourceCX and #SourceCY, which defaults to the centre of the input's subregion.  #SourceScale
magnifies the fragment, so `2` doubles the size of the motif and `0.5` shows twice as much of the input in each
chamber.  #Angle rotates the fragment clockwise within the chamber.  Rotating the lattice itself is achieved with the
transform of the client.

#EdgeMode selects how the input is addressed when the folded fragment extends beyond the input's subregion.
`REPEAT` and `MIRROR` wrap continuously over the subregion.

<header>Sampling</header>

`RGBA8` input is sampled in its own colour encoding with alpha-weighted bilinear interpolation.  When the fragment is
minified, because #SourceScale is less than 1 or the client's transform is anisotropic, `BILINEAR` and `AUTO`
sampling fold a stratified grid of up to 8 by 8 sub-pixel positions per output pixel, which avoids aliasing within the
chambers and along their mirror lines.  `NEIGHBOUR` always samples a single point.

Any output pixel can read any part of the input, so the full filter region is processed when it can be allocated.
Otherwise processing is limited to the visible page and a margin, and samples that land beyond it read as empty.

-END-

Future work:

- Fragment-bounded off-page capture: when `EdgeMode` is `TRANSPARENT` or `CLAMP`, compute the tight bounding box
  of the fundamental domain's circumcircle ($R_{\mathcal{D}} / \text{SourceScale}$ around `(SourceCX, SourceCY)`)
  and reserve only that source region in `include_whole_inputs()` rather than requesting `EntireRegion = true`.

- Vector-field / normal-map orientation transform mode: an optional mode that applies each chamber's exact $2
  \times 2$ orthogonal reflection/rotation matrix to `VECTOR_F32` directions and `NormalMap` normals (preserving
  physical lighting and flow direction across kaleidoscope folds).

- Lattice rotation (`LatticeAngle`): rotating the output symmetry lattice independently of the source fragment
  `Angle` (currently `Angle` rotates the source fragment within the fixed lattice; rotating the whole lattice is
  achieved via the client transform).

- Additional wallpaper groups: rotational-only (`p3`, `p4`, `p6`) or rectangular (`pmm`) arrangements if authoring
  workflows request non-reflective kaleidoscopes.

*********************************************************************************************************************/

#include "../symmetry_fold.h"

class extSymmetryFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::SYMMETRYFX;
   static constexpr CSTRING CLASS_NAME = "SymmetryFX";
   using create = kt::Create<extSymmetryFX>;

   // Exported concrete fields are declared first, in the order of clSymmetryFXFields, so offsets match.

   Unit CellWidth = Unit(0.25, FD_SCALED);
   Unit CellHeight;
   Unit OriginX = Unit(0.0);
   Unit OriginY = Unit(0.0);
   Unit SourceCX, SourceCY;
   double SourceScale = 1.0, Angle = 0.0;
   SYM Shape = SYM::TRIANGLE;
   FEM EdgeMode = FEM::CLAMP;
   VSM ResampleMethod = VSM::BILINEAR;

   extSymmetryFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) { }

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
// The lattice and source fragment in client user coordinates, resolved for one draw.

struct symmetry_geometry {
   double Width;              // Cell width W
   double OriginX, OriginY;   // Lattice origin
   double CentreX, CentreY;   // Centre of the source fragment
   double Cos, Sin;           // Inverse clockwise rotation of the fragment
   double Scale;              // SourceScale
};

// Device pixels below which a cell is too small to resolve.

constexpr double SYMMETRY_MIN_DEVICE_WIDTH = 1e-6;

// Relative tolerance for a defined CellHeight against the height required by the shape.

constexpr double SYMMETRY_HEIGHT_TOLERANCE = 1e-3;

//********************************************************************************************************************
// Resolves the lattice and source fragment for a draw.  Source is the input's region in client user coordinates.
// Returns ERR::NothingDone if the client's bounding box is empty in BOUNDING_BOX primitive units.

static ERR resolve_symmetry_geometry(const extSymmetryFX *Self, const filter_render_context &Render,
   const TClipRectangle<double> &Source, symmetry_geometry &Out)
{
   kt::Log log(__FUNCTION__);

   // Unscaled lengths are multiples of the client's bounding box in BOUNDING_BOX primitive units.

   const bool bounding_box = Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX;
   double unit_w = 1, unit_h = 1;
   if (bounding_box) {
      unit_w = Render.ClientBounds.width();
      unit_h = Render.ClientBounds.height();
      if ((not (unit_w > 0)) or (not (unit_h > 0))) return ERR::NothingDone;
   }

   const auto &region = Render.FilterRegion;
   auto length = [](const Unit &Value, double Reference, double Unscaled) {
      return Value.scaled() ? Value.Value * Reference : Value.Value * Unscaled;
   };

   const double width = length(Self->CellWidth, region.width(), unit_w);
   const auto [scale_x, scale_y] = Render.axis_scales();
   if ((not std::isfinite(width)) or (not (width > 0)) or
       (not (width * std::max(scale_x, scale_y) >= SYMMETRY_MIN_DEVICE_WIDTH))) {
      log.warning("CellWidth resolves to %g, which cannot be drawn.", width);
      return ERR::InvalidValue;
   }

   if (Self->CellHeight.defined()) {
      const double required = symmetry_height_ratio(Self->Shape) * width;
      const double height = length(Self->CellHeight, region.height(), unit_h);
      if ((not std::isfinite(height)) or (not (height > 0)) or
          (not (std::abs(height - required) <= SYMMETRY_HEIGHT_TOLERANCE * required))) {
         log.warning("CellHeight %g is incompatible with this shape, which requires %s * CellWidth = %g.", height,
            (Self->Shape IS SYM::SQUARE) or (Self->Shape IS SYM::RHOMBUS) ? "1" : "sqrt(3)/2", required);
         return ERR::InvalidValue;
      }
   }

   // The origin is relative to the filter region; the source centre defaults to the centre of the input region.

   Out.Width = width;
   Out.OriginX = region.left + length(Self->OriginX, region.width(), unit_w);
   Out.OriginY = region.top + length(Self->OriginY, region.height(), unit_h);

   auto centre = [&](const Unit &Value, double Near, double Far, double BoundsNear, double BoundsSize) {
      if (not Value.defined()) return (Near + Far) * 0.5;
      if (Value.scaled()) return Near + Value.Value * (Far - Near);
      return bounding_box ? BoundsNear + Value.Value * BoundsSize : Value.Value;
   };

   Out.CentreX = centre(Self->SourceCX, Source.left, Source.right, Render.ClientBounds.left, unit_w);
   Out.CentreY = centre(Self->SourceCY, Source.top, Source.bottom, Render.ClientBounds.top, unit_h);

   const auto rotation = symmetry_rotation(Self->Angle);
   Out.Cos = rotation.Cos;
   Out.Sin = rotation.Sin;
   Out.Scale = Self->SourceScale;

   if ((not std::isfinite(Out.OriginX)) or (not std::isfinite(Out.OriginY)) or
       (not std::isfinite(Out.CentreX)) or (not std::isfinite(Out.CentreY))) return ERR::InvalidValue;
   return ERR::Okay;
}

//********************************************************************************************************************
// Number of sub-pixel samples along each axis.  Every chamber is an isometry of user space, so the source footprint
// of an output pixel is the same everywhere: its stretch is bounded by the condition number of the client's transform
// divided by SourceScale.

constexpr int SYMMETRY_MAX_SAMPLES = 8;

static int symmetry_samples(const filter_render_context &Render, double SourceScale, bool Nearest)
{
   if (Nearest) return 1;
   const auto &t = Render.ToScene;
   const double ratio = symmetry_condition_number(t.sx, t.shx, t.shy, t.sy) / SourceScale;
   constexpr double threshold = 1.001;
   if (not (ratio > threshold)) return 1;
   if (ratio >= SYMMETRY_MAX_SAMPLES) return SYMMETRY_MAX_SAMPLES;
   return int(std::ceil(ratio));
}

// Offset of sample Index of Count across an output pixel, in [-0.5, 0.5).  At the cap, the sample is staggered within
// its stratum to reduce phase locking with repeated detail, as for LookupFX.

static double symmetry_sample_offset(int Index, int Count)
{
   constexpr double phases[SYMMETRY_MAX_SAMPLES] = { 5, 49, 25, 67, 14, 56, 32, 76 };
   const double phase = (Count IS SYMMETRY_MAX_SAMPLES) ? phases[Index] / 81 : 0.5;
   return (Index + phase) / Count - 0.5;
}

/*********************************************************************************************************************

-ACTION-
Draw: Render the effect to the target bitmap.
-END-

*********************************************************************************************************************/

static ERR SYMMETRYFX_Draw(extSymmetryFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;

   // The source region is the primitive subregion of the producer, or the filter region for a standard source.

   const auto &input = step->Inputs.front();
   const auto region = input.Producer ? input.Producer->Subregion : render.FilterRegion;
   if ((not region.valid()) or (not finite_region(region))) return ERR::Okay;

   symmetry_geometry geometry;
   if (auto error = resolve_symmetry_geometry(Self, render, region, geometry); error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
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

   // Normalised source coordinates, where the source region spans 0 to 1, to input sample indices, where pixel
   // centres are integral.

   const int origin_dx = render.VectorClip.left - source.OriginX;
   const int origin_dy = render.VectorClip.top - source.OriginY;
   const auto &t = render.Transform;
   const double region_w = region.width(), region_h = region.height();
   const lookup_affine sample_x = { t.sx * region_w, t.shx * region_h,
      (t.sx * region.left) + (t.shx * region.top) + t.tx - 0.5 + origin_dx };
   const lookup_affine sample_y = { t.shy * region_w, t.sy * region_h,
      (t.shy * region.left) + (t.sy * region.top) + t.ty - 0.5 + origin_dy };
   if ((not sample_x.finite()) or (not sample_y.finite())) return ERR::Okay;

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
   const auto resolver = filter_region_resolver(render.Transform, region, origin_dx, origin_dy, edge);

   const auto shape = Self->Shape;
   const auto &inv = render.Inverse;

   // Folds a local bitmap position and returns the input sample index that it reads.

   auto sample_position = [&](double PX, double PY) -> symmetry_point {
      const double ux = (inv.sx * PX) + (inv.shx * PY) + inv.tx;
      const double uy = (inv.shy * PX) + (inv.sy * PY) + inv.ty;
      const auto folded = symmetry_fold(shape, ux - geometry.OriginX, uy - geometry.OriginY, geometry.Width);
      const double sx = geometry.CentreX + ((geometry.Cos * folded.X) + (geometry.Sin * folded.Y)) / geometry.Scale;
      const double sy = geometry.CentreY + ((geometry.Cos * folded.Y) - (geometry.Sin * folded.X)) / geometry.Scale;
      double nx = (sx - region.left) / region_w, ny = (sy - region.top) / region_h;
      if (wrap) {
         nx = filter_wrap_normalised(nx, edge);
         ny = filter_wrap_normalised(ny, edge);
      }
      return { lookup_snap(sample_x.apply(nx, ny)), lookup_snap(sample_y.apply(nx, ny)) };
   };

   auto sample_rgba = [&](auto *Dest, double PX, double PY) {
      const auto [sx, sy] = sample_position(PX, PY);
      if (resolve_taps) rgba_sampler.sample(Dest, sx, sy, resolver, nearest, alpha);
      else if (nearest) rgba_sampler.sample<filter_interpolation::NEAREST>(Dest, sx, sy, edge);
      else rgba_sampler.sample<filter_interpolation::BILINEAR>(Dest, sx, sy, edge, alpha);
   };

   auto sample_float = [&](float *Dest, double PX, double PY) {
      const auto [sx, sy] = sample_position(PX, PY);
      if (resolve_taps) return float_sampler.sample(Dest, sx, sy, resolver, nearest);
      if (nearest) return float_sampler.sample<filter_interpolation::NEAREST>(Dest, sx, sy, edge);
      return float_sampler.sample<filter_interpolation::BILINEAR>(Dest, sx, sy, edge);
   };

   const int samples = symmetry_samples(render, geometry.Scale, nearest);
   const int count = samples * samples;
   std::array<double, SYMMETRY_MAX_SAMPLES> offsets;
   for (int i = 0; i < samples; i++) offsets[i] = symmetry_sample_offset(i, samples);

   auto render_rows = [&](int StartY, int EndY) {
      for (int y = StartY; y < EndY; y++) {
         auto row = data + std::ptrdiff_t(y) * stride;
         const double py = filter_pixel_centre(y);
         for (int x = output.left; x < output.right; x++) {
            const double px = filter_pixel_centre(x);
            if (rgba) {
               auto dest = row + std::ptrdiff_t(x) * 4;
               if (count IS 1) sample_rgba(dest, px, py);
               else {
                  double sum[4] = {}, coverage = 0;
                  for (int j = 0; j < samples; j++) {
                     for (int i = 0; i < samples; i++) {
                        double value[4];
                        sample_rgba(value, px + offsets[i], py + offsets[j]);
                        coverage += value[alpha];
                        for (int c = 0; c < 4; c++) sum[c] += value[c] * value[alpha];
                     }
                  }
                  dest[alpha] = uint8_t(std::lrint(coverage / count));
                  if (dest[alpha]) {
                     for (int c = 0; c < 4; c++) {
                        if (c != alpha) dest[c] = uint8_t(std::lrint(sum[c] / coverage));
                     }
                  }
               }
               if (not dest[alpha]) std::fill_n(dest, 4, uint8_t(0));
            }
            else {
               auto dest = (float *)row + std::ptrdiff_t(x) * components;
               if (count IS 1) sample_float(dest, px, py);
               else {
                  double sum[2] = {};
                  int valid_samples = 0;
                  for (int j = 0; j < samples; j++) {
                     for (int i = 0; i < samples; i++) {
                        float value[2];
                        if (not sample_float(value, px + offsets[i], py + offsets[j])) continue;
                        valid_samples++;
                        for (int c = 0; c < components; c++) sum[c] += value[c];
                     }
                  }
                  if (valid_samples) {
                     for (int c = 0; c < components; c++) dest[c] = float(sum[c] / valid_samples) + 0.0f;
                  }
                  else std::fill_n(dest, components, std::numeric_limits<float>::quiet_NaN());
               }
            }
         }
      }
   };

   // Keep small draws on the caller thread to avoid paying for a pool with little work per worker.

   constexpr size_t MIN_PIXELS_PER_WORKER = 32 * 1024;
   constexpr int MIN_ROWS_PER_WORKER = 4;
   const int width = output.width(), height = output.height();
   const size_t thread_count = std::min({ size_t(std::thread::hardware_concurrency()),
      size_t(height / MIN_ROWS_PER_WORKER), (size_t(width) * height * count) / MIN_PIXELS_PER_WORKER });

   if (thread_count < 2) render_rows(output.top, output.bottom);
   else {
      // The input is read-only and each block writes to distinct target rows.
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
Angle: Clockwise rotation of the source fragment, in degrees.

Rotates the fragment of the input about #SourceCX and #SourceCY within each chamber.  The lattice itself is not
rotated.  Multiples of 90 degrees are applied exactly.  The value must be finite and defaults to 0.

*********************************************************************************************************************/

static ERR SYMMETRYFX_SET_Angle(extSymmetryFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;

   if (Self->Angle != Value) {
      Self->Angle = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
CellHeight: Optional vertical spacing of the symmetry lattice.

The height of a regular lattice is fixed by its width, so CellHeight is normally left undefined and the required
height is derived from #CellWidth: equal to the width for `SQUARE` and `RHOMBUS`, and `sqrt(3)/2` times the width for
`TRIANGLE` and `HEXAGON`.  A defined value is checked when drawing, and must lie within a relative tolerance of
`0.001` of the required height, otherwise drawing fails with `ERR::InvalidValue`.  The geometry is always derived
from #CellWidth.

A percentage refers to the height of the filter region.  The value must be greater than zero, and an undefined (NaN)
value restores the default.

-FIELD-
CellWidth: Horizontal spacing of the symmetry lattice.

The width of a cell is the horizontal period of the `SQUARE` and `HEXAGON` lattices, which is the flat-to-flat width
of a hexagon, the side of a triangle for `TRIANGLE`, and the width of a diamond for `RHOMBUS`.  A percentage refers to
the width of the filter region.  In `BOUNDING_BOX` primitive units, other values are fractions of the client's width.

The value must be finite and greater than zero, and defaults to `25%`.

-FIELD-
EdgeMode: Selects how the input is addressed outside of its primitive subregion.
Lookup: FEM

Defaults to `CLAMP`, which extends the edges of the input.  `TRANSPARENT` leaves samples beyond the input empty, and
`REPEAT` and `MIRROR` wrap the folded fragment continuously over the input's subregion.

*********************************************************************************************************************/

static ERR SYMMETRYFX_SET_EdgeMode(extSymmetryFX *Self, FEM Value)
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
OriginX: Horizontal position of the lattice origin, relative to the left edge of the filter region.

The origin is a mirror vertex of the lattice.  A percentage refers to the width of the filter region.  In
`BOUNDING_BOX` primitive units, other values are fractions of the client's width.  The value must be finite and
defaults to 0.

-FIELD-
OriginY: Vertical position of the lattice origin, relative to the top edge of the filter region.

A percentage refers to the height of the filter region.  In `BOUNDING_BOX` primitive units, other values are
fractions of the client's height.  The value must be finite and defaults to 0.

-FIELD-
ResampleMethod: Selects the method used to sample the input between pixel centres.
Lookup: VSM

`NEIGHBOUR` and `BILINEAR` are supported, and `AUTO` selects `BILINEAR`.  Bilinear sampling folds multiple sub-pixel
samples where the fragment is minified.  Other values return `ERR::NoSupport`.

*********************************************************************************************************************/

static ERR SYMMETRYFX_SET_ResampleMethod(extSymmetryFX *Self, VSM Value)
{
   if ((Value < VSM::AUTO) or (Value > VSM::BLACKMAN)) return ERR::OutOfRange;
   if ((Value != VSM::AUTO) and (Value != VSM::NEIGHBOUR) and (Value != VSM::BILINEAR)) return ERR::NoSupport;

   if (Self->ResampleMethod != Value) {
      Self->ResampleMethod = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Shape: Selects the reflection lattice.
Lookup: SYM

The default is `TRIANGLE`.  Values outside of the `SYM` range return `ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR SYMMETRYFX_SET_Shape(extSymmetryFX *Self, SYM Value)
{
   if ((Value < SYM::TRIANGLE) or (Value > SYM::HEXAGON)) return ERR::OutOfRange;

   if (Self->Shape != Value) {
      Self->Shape = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
SourceCX: Horizontal centre of the source fragment.

The centroid of each chamber samples the input at this position.  If undefined, the centre of the input's subregion
is used.  A percentage refers to the input's subregion, so `50%` is its centre.  Other values are user coordinates,
or fractions of the client's bounding box in `BOUNDING_BOX` primitive units.  Infinite values return
`ERR::InvalidValue`, and an undefined (NaN) value restores the default.

-FIELD-
SourceCY: Vertical centre of the source fragment.

The vertical counterpart of #SourceCX.

-FIELD-
SourceScale: Magnification of the source fragment.

A value of 2 doubles the size of the motif in each chamber, and 0.5 shows twice as much of the input.  The value must
be finite and greater than zero, and defaults to 1.

*********************************************************************************************************************/

static ERR SYMMETRYFX_SET_SourceScale(extSymmetryFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Value <= 0) return ERR::OutOfRange;

   if (Self->SourceScale != Value) {
      Self->SourceScale = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feSymmetry`.  Only attributes with non-default values are written.
-END-

*********************************************************************************************************************/

ERR symmetry_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extSymmetryFX &)Base;
   static constexpr CSTRING shapes[] = { "triangle", "square", "rhombus", "hexagon" };
   static constexpr CSTRING edges[] = { "transparent", "clamp", "repeat", "mirror" };

   Element.Name = "xvg:feSymmetry";
   if (Effect.Shape != SYM::TRIANGLE) Element.attribute("shape", shapes[int(Effect.Shape)]);
   if ((Effect.CellWidth.Value != 0.25) or (not Effect.CellWidth.scaled())) {
      write_filter_xml_unit(Element, "cellWidth", Effect.CellWidth);
   }
   write_filter_xml_unit(Element, "cellHeight", Effect.CellHeight);
   if (Effect.OriginX.Value != 0) write_filter_xml_unit(Element, "originX", Effect.OriginX);
   if (Effect.OriginY.Value != 0) write_filter_xml_unit(Element, "originY", Effect.OriginY);
   write_filter_xml_unit(Element, "sourceCX", Effect.SourceCX);
   write_filter_xml_unit(Element, "sourceCY", Effect.SourceCY);
   if (Effect.SourceScale != 1.0) Element.attribute("sourceScale", Effect.SourceScale);
   if (Effect.Angle != 0.0) Element.attribute("angle", Effect.Angle);
   if (Effect.EdgeMode != FEM::CLAMP) Element.attribute("edgeMode", edges[int(Effect.EdgeMode)]);

   if (Effect.ResampleMethod IS VSM::NEIGHBOUR) Element.attribute("image-rendering", "optimizeSpeed");
   else write_filter_xml_resampling(Element, Effect.ResampleMethod);
   return ERR::Okay;
}

//********************************************************************************************************************
// Stores a length.  Required lengths reject an undefined (NaN) value with ERR::InvalidValue, while optional lengths
// are cleared by it.  Positive lengths reject zero and negative values with ERR::OutOfRange.

template<Unit extSymmetryFX::*Field, bool Optional, bool Positive>
static ERR SYMMETRYFX_SET_Unit(extSymmetryFX *Self, Unit &Value)
{
   if (not Value.defined()) {
      if (not Optional) return ERR::InvalidValue;
   }
   else if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   else if (Positive and (Value.Value <= 0)) return ERR::OutOfRange;

   auto &field = Self->*Field;
   if ((field.defined() != Value.defined()) or
       (Value.defined() and ((field.Value != Value.Value) or (field.scaled() != Value.scaled())))) {
      field = Value.defined() ? Unit(Value.Value, Value.scaled() ? FD_SCALED : 0) : Unit();
      effect_modified(Self);
   }
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_symmetry_def.c"

static const FieldArray clSymmetryFXFields[] = {
   { "CellWidth",      FDF_UNIT|FDF_RW, nullptr, SYMMETRYFX_SET_Unit<&extSymmetryFX::CellWidth, false, true> },
   { "CellHeight",     FDF_UNIT|FDF_RW, nullptr, SYMMETRYFX_SET_Unit<&extSymmetryFX::CellHeight, true, true> },
   { "OriginX",        FDF_UNIT|FDF_RW, nullptr, SYMMETRYFX_SET_Unit<&extSymmetryFX::OriginX, false, false> },
   { "OriginY",        FDF_UNIT|FDF_RW, nullptr, SYMMETRYFX_SET_Unit<&extSymmetryFX::OriginY, false, false> },
   { "SourceCX",       FDF_UNIT|FDF_RW, nullptr, SYMMETRYFX_SET_Unit<&extSymmetryFX::SourceCX, true, false> },
   { "SourceCY",       FDF_UNIT|FDF_RW, nullptr, SYMMETRYFX_SET_Unit<&extSymmetryFX::SourceCY, true, false> },
   { "SourceScale",    FDF_DOUBLE|FDF_RW, nullptr, SYMMETRYFX_SET_SourceScale },
   { "Angle",          FDF_DOUBLE|FDF_RW, nullptr, SYMMETRYFX_SET_Angle },
   { "Shape",          FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SYMMETRYFX_SET_Shape, &clSymmetryFXSYM },
   { "EdgeMode",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SYMMETRYFX_SET_EdgeMode, &clSymmetryFXFEM },
   { "ResampleMethod", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SYMMETRYFX_SET_ResampleMethod, &clSymmetryFXVSM },
   // Virtual fields
   { "XMLDef",         FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_symmetryfx(void)
{
   clSymmetryFX = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::SYMMETRYFX),
      fl::Name("SymmetryFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clSymmetryFXActions),
      fl::Fields(clSymmetryFXFields),
      fl::Size(sizeof(extSymmetryFX)),
      fl::Path(MOD_PATH));

   return clSymmetryFX ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_symmetryfx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) { return ((const extSymmetryFX *)Step.Effect)->sampling(); },
      .InputFormat = true,
      .InputRegion = false
   };
}

#ifdef UNIT_TESTS
#include "../tests/unit_filter_symmetry.cpp"
#endif
