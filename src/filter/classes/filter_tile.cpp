/*********************************************************************************************************************

-CLASS-
TileFX: A filter effect that repeats its input to fill the primitive subregion.

TileFX takes a rectangle of its @FilterEffect.Input as a tile and repeats it across its own primitive subregion.  With
its fields at their defaults it implements the SVG `feTile` element: the tile is the primitive subregion of the input,
and the copies are aligned to the tile's own position, so the tile appears where it was drawn and the copies extend
from it in every direction.  Kōtuku extensions select an explicit tile, move the lattice of copies and reflect
alternate copies, so that TileFX can also repeat texture patches that were not prepared as tiles.

In HDR filters, colour samples retain their linear floating-point range.  Interpolation weights colour by alpha
and returns straight RGBA, so transparent neighbours do not darken highlights.

Unlike other effects, the default primitive subregion of a TileFX is the full filter region rather than the subregion
of its input, so that a TileFX without an explicit subregion fills the filter region.  Set @FilterEffect.X,
@FilterEffect.Y, @FilterEffect.Width and @FilterEffect.Height to limit the area that is filled.

<header>Source tile</header>

By default the tile is the primitive subregion of the input's producer, typically set with @FilterEffect.X,
@FilterEffect.Y, @FilterEffect.Width and @FilterEffect.Height on a @FloodFX, @ImageFX or @TransformFX that is limited to
a small rectangle.  A standard source such as `SourceGraphic` covers the filter region, so tiling it has no visible
effect unless a tile is selected.

#TileX, #TileY, #TileWidth and #TileHeight select a different rectangle, so that part of a producer or a patch of a
standard source can be repeated directly.  Each of them falls back independently to the default rectangle, and they
are interpreted as for @FilterEffect.X, including fractions of the bounding box when @VectorFilter.PrimitiveUnits is
`BOUNDING_BOX`.  A patch of a standard source is rendered for the tile even when it lies outside of the visible page.
Parts of the tile that lie outside of the input's subregion, or outside of the filter region for a standard source,
are transparent black (or invalid for numerical data), and repeat as gaps.

<header>Lattice</header>

The copies are laid out on a lattice whose period is the size of the tile.  #OriginX and #OriginY give the position
of a lattice point, at which an unshifted copy of the tile starts, and default to the top-left corner of the tile.
For a user-space position `p` on one axis, with the tile starting at `t`, of size `w`, and the origin at `o`, the
source position is `t + ((p - o) mod w)`.  Moving the origin moves the copies without changing which pixels are read.
The lattice is fixed in user space, so limiting the TileFX's own subregion does not move it.

With a #RepeatMode of `MIRROR`, alternate copies are reflected horizontally and vertically, so that tiles whose
opposite edges do not match still join continuously.  The copy at the origin is unreflected, and in a tile of whole
pixels the edge pixel is repeated on both sides of each join.  `REPEAT` does not repair discontinuities that are
already present between opposite edges of the tile.

<header>Data kinds</header>

The result has the same data kind as the input.  Colour images are copied without colour conversion, so a tiled
normal map produced by a @LightingFX of type `NORMAL` or an @EdgeFX of output mode `NORMAL` is still recognised as a
normal map.  Scalar heights produced
in the `HEIGHT` output mode of @ImageFX, @TurbulenceFX or @BlurFX remain floating-point values, so they can be tiled
at full precision before they are lit.

Mirrored copies of directional data are reflected with the image: vectors and normal maps point the way that the
reflected surface faces, as described for #RepeatMode.  To mirror a height field, tile the height and derive normals
or lighting from the result.  To mirror a normal map that is already available, tile the normal map itself.

<header>Sampling</header>

If the tile covers a whole number of device pixels and the lattice is offset from it by a whole number of pixels,
every pixel of the output is an exact copy of a pixel in the tile.  Otherwise, for example when the client is scaled
or rotated, the tile is resampled as set by #ResampleMethod.  Bilinear interpolation wraps (or reflects) across the
edges of the tile in the tile's own coordinates, so the copies join without seams under any transform.

When the client is rotated or skewed, the output is clipped to the intersection of the primitive subregion and
the filter region in the client's user space.  The clip tests pixel centres.

<header>SVG</header>

The extension fields are written to `feTile` as `xvg:` attributes, which renderers without Kōtuku extensions ignore.
See #XMLDef and the XVG Reference Manual.  This example repeats a mirrored 32 x 32 patch of the source graphic:

<pre>
&lt;feTile in="SourceGraphic" xvg:tileX="40" xvg:tileY="40" xvg:tileWidth="32" xvg:tileHeight="32"
  xvg:repeatMode="mirror"/&gt;
</pre>

-END-

*********************************************************************************************************************/

class extTileFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::TILEFX;
   static constexpr CSTRING CLASS_NAME = "TileFX";
   using create = kt::Create<extTileFX>;

   // The exported fields are declared in the order of the field table, so that their offsets match it.  Undefined
   // values fall back to the input's subregion (tile) or the resolved tile corner (origin).
   Unit TileX, TileY, TileWidth, TileHeight;
   Unit OriginX, OriginY;
   FEM RepeatMode = FEM::REPEAT;
   VSM ResampleMethod = VSM::BILINEAR;

   extTileFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) { }
};

//********************************************************************************************************************
// Up to four weighted source pixels that contribute to an output pixel.  A single tap is an exact copy.

// Flip records whether the output pixel lies in a copy that is reflected horizontally (TILE_FLIP_X) and/or
// vertically (TILE_FLIP_Y).

struct tile_taps {
   std::array<int, 4> X, Y;
   std::array<double, 4> Weight;
   int Count;
   uint8_t Flip = 0;
};

constexpr uint8_t TILE_FLIP_X = 1;
constexpr uint8_t TILE_FLIP_Y = 2;

// Fractional positions within this distance of a pixel centre are treated as exact, so that rounding in the
// coordinate transforms cannot turn a whole-pixel tile into an interpolated one.

constexpr double TILE_SNAP = 1e-6;

// Tiles beyond this coordinate magnitude in device pixels are not repeated.

constexpr double TILE_LIMIT = 0x1p40;

//********************************************************************************************************************
// Returns Value modulo Period in the range [0, Period).

static double tile_wrap(double Value, double Period)
{
   auto result = std::fmod(Value, Period);
   if (result < 0) result += Period;
   return (result < Period) ? result : 0.0;
}

//********************************************************************************************************************
// Maps Value, measured from a lattice point, to an offset in the tile for alternately reflected copies.  Copy 0 starts
// at the lattice point and is unreflected; odd copies are reflected so that each join repeats the edge.  Reflected is
// set for odd copies.  The result lies in [0, Period], where Period itself is the far edge seen from a reflected copy.

static double tile_mirror(double Value, double Period, bool &Reflected)
{
   const double offset = tile_wrap(Value, Period);
   const double copy = std::round((Value - offset) / Period);
   Reflected = std::fmod(copy, 2.0) != 0;
   return Reflected ? Period - offset : offset;
}

//********************************************************************************************************************
// Reflects Value, measured from the tile start, back into [0, Period] across the nearest tile edges.  Used to read
// taps beyond the edges of a mirrored tile, so that a tap past an edge reads the edge region again.

static double tile_reflect(double Value, double Period)
{
   const double offset = tile_wrap(Value, 2.0 * Period);
   return (offset >= Period) ? (2.0 * Period) - offset : offset;
}

//********************************************************************************************************************
// Returns the lattice offset Offset modulo Period, snapping values within rounding distance of either end to zero so
// that origins congruent with the tile corner leave the lattice unshifted.

static double tile_shift(double Offset, double Period)
{
   const auto shift = tile_wrap(Offset, Period);
   const double epsilon = Period * 1e-9;
   return ((shift < epsilon) or (Period - shift < epsilon)) ? 0.0 : shift;
}

//********************************************************************************************************************
// Resolves the source tile and lattice origin of a TileFX step in client user coordinates.  Each of TileX, TileY,
// TileWidth and TileHeight falls back independently to the producer's subregion, or the filter region for a standard
// source, with the units of the primitive subregion.  An undefined origin is the resolved tile corner.  For MIRROR the
// shift is taken modulo two tiles, so that it also selects whether the copy at the tile corner is reflected.  Returns
// false if the tile is empty or not finite.

bool resolve_tile_geometry(const filter_render_context &Render, const filter_step &Step, tile_geometry &Out)
{
   const auto &effect = *(const extTileFX *)Step.Effect;
   Out.Mirror = effect.RepeatMode IS FEM::MIRROR;
   const auto producer = Step.Inputs.empty() ? nullptr : Step.Inputs.front().Producer;
   Out.Available = producer ? producer->Subregion : Render.FilterRegion;
   const auto &region = Out.Available;
   const bool bounding_box = Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX;

   // Resolves one axis.  The far edge is copied rather than recomputed when neither field is defined, so that the
   // default tile matches the input subregion exactly.

   auto axis = [&](const Unit &Position, const Unit &Size, const Unit &Origin, double Near, double Far,
         double BoundsNear, double BoundsSize, double ViewportSize, double &Start, double &End, double &OriginOut) {
      auto resolve = [&](const Unit &Length, double Default, double Offset) {
         if (not Length.defined()) return Default;
         return bounding_box ? Offset + (Length * BoundsSize) : filter_length(Length, ViewportSize, Default);
      };
      Start = resolve(Position, Near, BoundsNear);
      if (Size.defined()) End = Start + resolve(Size, Far - Near, 0);
      else End = Position.defined() ? Start + (Far - Near) : Far;
      OriginOut = resolve(Origin, Start, BoundsNear);
   };

   const auto &bounds = Render.ClientBounds;
   double origin_x, origin_y;
   axis(effect.TileX, effect.TileWidth, effect.OriginX, region.left, region.right, bounds.left, bounds.width(),
      Render.ViewportWidth, Out.Tile.left, Out.Tile.right, origin_x);
   axis(effect.TileY, effect.TileHeight, effect.OriginY, region.top, region.bottom, bounds.top, bounds.height(),
      Render.ViewportHeight, Out.Tile.top, Out.Tile.bottom, origin_y);

   if ((not Out.Tile.valid()) or (not finite_region(Out.Tile))) return false;
   if ((not std::isfinite(origin_x)) or (not std::isfinite(origin_y))) return false;
   // The pattern of mirrored copies repeats every two tiles.

   const double cycle = Out.Mirror ? 2.0 : 1.0;
   Out.ShiftX = tile_shift(origin_x - Out.Tile.left, cycle * Out.Tile.width());
   Out.ShiftY = tile_shift(origin_y - Out.Tile.top, cycle * Out.Tile.height());
   return true;
}

//********************************************************************************************************************
// Returns a pixel index as an int, or -1 if it is out of range.  Valid surface indexes are never negative.

static int tile_index(int64_t Index)
{
   return ((Index >= 0) and (Index <= std::numeric_limits<int>::max())) ? int(Index) : -1;
}

//********************************************************************************************************************
// Returns the range of pixels whose centres lie in a device-space span along one axis.  Start is included and End is
// excluded, even for a reflected axis where Start > End.  The range is empty if Last < First.

static void tile_pixel_span(double Start, double End, double &First, double &Last)
{
   if (Start > End) {
      First = std::floor(End - 0.5) + 1;
      Last = std::floor(Start - 0.5);
   }
   else {
      First = std::ceil(Start - 0.5);
      Last = std::ceil(End - 0.5) - 1;
   }
}

//********************************************************************************************************************
// Computes the source taps for one axis of an axis-aligned transform.  Start is included and End is excluded in
// device space, even for a reflected axis.  Shift is the distance in device pixels from Start to the first
// unreflected copy, measured in the direction of the tile.  Sample the original pixel grid and wrap taps across the
// tile edges.
//
// If Mirror is true, alternate copies are reflected.  Reflection is applied to pixel centres, so in a whole-pixel
// tile output pixel j of a reflected copy reads tile pixel n - 1 - j and the edge pixel repeats across each join.
// Taps beyond the tile are reflected back into it.  Flip is set for outputs in reflected copies.  If Nearest is true,
// each output reads the single pixel nearest to its source position.

struct tile_axis {
   std::vector<int> First, Second;
   std::vector<double> Weight;
   std::vector<uint8_t> Flip;
};

static bool tile_axis_taps(double Start, double End, double Shift, int From, int To, tile_axis &Axis,
   bool Mirror = false, bool Nearest = false)
{
   if ((not (std::abs(Start) < TILE_LIMIT)) or (not (std::abs(End) < TILE_LIMIT))) return false;
   const bool reflected = Start > End;
   double first_pixel, last_pixel;
   tile_pixel_span(Start, End, first_pixel, last_pixel);
   const auto first = int64_t(first_pixel), last = int64_t(last_pixel);
   if (last < first) return false;

   const double direction = reflected ? -1.0 : 1.0;
   const double period = std::abs(End - Start);
   const double cycle = Mirror ? 2.0 * period : period;
   if ((not (Shift >= TILE_SNAP)) or (cycle - Shift < TILE_SNAP)) Shift = 0;

   // Source positions wrap (or reflect) at the tile edges, while output positions are first offset to the lattice.

   auto wrap = [&](double Position) {
      const double offset = (Position - Start) * direction;
      return Start + direction * (Mirror ? tile_reflect(offset, period) : tile_wrap(offset, period));
   };
   auto lattice = [&](double Position, bool &Flip) {
      Flip = false;
      const double offset = ((Position - Start) * direction) - Shift;
      if (Mirror) return Start + direction * tile_mirror(offset, period, Flip);
      if (Shift IS 0.0) return wrap(Position);
      return Start + direction * tile_wrap(offset, period);
   };
   auto wrapped_tap = [&](int64_t Index) {
      if ((Index >= first) and (Index <= last)) return tile_index(Index);
      const auto wrapped = int64_t(std::floor(wrap(double(Index) + 0.5)));
      return tile_index(std::clamp(wrapped, first, last));
   };

   const auto size = size_t(To - From);
   Axis.First.resize(size);
   Axis.Second.resize(size);
   Axis.Weight.resize(size);
   Axis.Flip.assign(size, 0);

   for (int i = From; i < To; i++) {
      const auto offset = i - From;

      // The copy at the lattice point is the tile itself, so its pixels read themselves.

      if ((Shift IS 0.0) and (i >= first) and (i <= last)) {
         Axis.First[offset] = Axis.Second[offset] = i;
         Axis.Weight[offset] = 0;
         continue;
      }

      bool flip;
      const double position = lattice(filter_pixel_centre(i), flip) - 0.5;
      auto index = int64_t(std::floor(position));
      double weight = position - double(index);
      if (weight < TILE_SNAP) weight = 0;
      else if (weight > 1.0 - TILE_SNAP) {
         weight = 0;
         index++;
      }

      if (Nearest and (weight > 0)) {
         if (weight >= 0.5) index++;
         weight = 0;
      }

      Axis.First[offset] = wrapped_tap(index);
      Axis.Second[offset] = weight > 0 ? wrapped_tap(index + 1) : Axis.First[offset];
      Axis.Weight[offset] = weight;
      Axis.Flip[offset] = flip;
   }

   return true;
}

//********************************************************************************************************************
// Linear maps that reflect the (X, Y) components of directional data in mirrored copies, indexed by the flip mask.
// Entry 0 is the identity.  Each map is { xx, xy, yx, yy }, so that x' = xx * x + xy * y.

struct tile_flips {
   std::array<std::array<double, 4>, 4> Matrix;
   std::array<bool, 4> Renormalise = { false, false, false, false };

   void apply(uint8_t Flip, double &X, double &Y) const {
      const auto &m = Matrix[Flip];
      const double x = X;
      X = (m[0] * x) + (m[1] * Y);
      Y = (m[2] * x) + (m[3] * Y);
   }
};

// User-space vectors, as stored in VECTOR_F32 results, are reflected by negating the mirrored component.

static tile_flips user_space_flips()
{
   return { { { { 1, 0, 0, 1 }, { -1, 0, 0, 1 }, { 1, 0, 0, -1 }, { -1, 0, 0, -1 } } } };
}

// Normal maps are stored in bitmap axes.  A mirror R in user space is M = A R A^-1 in bitmap space, where A is the
// linear part of Transform, and gradient-derived normals transform by M^T.  For axis-aligned clients this negates the
// mirrored component; under rotation it reflects about the bitmap image of the mirror axis.  Shearing and unequal
// scales can change the length of (x, y), so non-orthogonal reflections renormalise the whole normal to unit length.

static tile_flips bitmap_space_flips(const agg::trans_affine &Transform)
{
   const double a = Transform.sx, b = Transform.shx, c = Transform.shy, d = Transform.sy;
   const double det = (a * d) - (b * c);
   tile_flips result = user_space_flips();
   for (uint8_t flip = 1; flip < 4; flip++) {
      const double rx = (flip & TILE_FLIP_X) ? -1.0 : 1.0, ry = (flip & TILE_FLIP_Y) ? -1.0 : 1.0;
      // M = A * diag(rx, ry) * A^-1, with A^-1 = [d, -b; -c, a] / det.
      const double m00 = ((a * rx * d) - (b * ry * c)) / det;
      const double m01 = ((b * ry * a) - (a * rx * b)) / det;
      const double m10 = ((c * rx * d) - (d * ry * c)) / det;
      const double m11 = ((d * ry * a) - (c * rx * b)) / det;
      result.Matrix[flip] = { m00, m10, m01, m11 }; // Transposed
      const double row0 = (m00 * m00) + (m10 * m10);
      const double row1 = (m01 * m01) + (m11 * m11);
      const double dot = (m00 * m01) + (m10 * m11);
      result.Renormalise[flip] = (std::abs(row0 - 1.0) > 1e-6) or (std::abs(row1 - 1.0) > 1e-6) or
         (std::abs(dot) > 1e-6);
   }
   return result;
}

//********************************************************************************************************************
// Writes interpolated RGBA8 pixels.  Colour is weighted by alpha so that transparent taps do not darken the result.
// If Flips is set, the pixels are normal map components that are reflected in mirrored copies.

static void tile_rgba_pixel(const filter_surface_view &Source, const ColourFormat &Format, uint8_t *Dest,
   const tile_taps &Taps, const tile_flips *Flips)
{
   const int alpha_index = Format.AlphaPos >> 3;
   auto reflect = [&]() {
      if ((not Flips) or (not Taps.Flip) or (not Dest[alpha_index])) return;
      const int red = Format.RedPos >> 3, green = Format.GreenPos >> 3, blue = Format.BluePos >> 3;
      double x = Dest[red] - NORMAL_MAP_CENTRE, y = Dest[green] - NORMAL_MAP_CENTRE;
      Flips->apply(Taps.Flip, x, y);

      // A sheared or unequally scaled reflection changes the normal length.  Renormalise to unit length so both
      // LightingFX and DisplacementFX read consistent components.
      if (Flips->Renormalise[Taps.Flip] or (std::abs(x) > NORMAL_MAP_RANGE) or (std::abs(y) > NORMAL_MAP_RANGE)) {
         const double z = Dest[blue] - NORMAL_MAP_CENTRE;
         const double length = std::hypot(x, y, z);
         if (length > 0.0) {
            const double scale = NORMAL_MAP_RANGE / length;
            x *= scale;
            y *= scale;
            Dest[blue] = uint8_t(std::clamp(std::lround(z * scale) + NORMAL_MAP_CENTRE, 0L, 255L));
         }
      }
      Dest[red] = uint8_t(std::clamp(std::lround(x) + NORMAL_MAP_CENTRE, 0L, 255L));
      Dest[green] = uint8_t(std::clamp(std::lround(y) + NORMAL_MAP_CENTRE, 0L, 255L));
   };

   auto read = [&](int X, int Y) -> const uint8_t * {
      if ((X < Source.Valid.left) or (X >= Source.Valid.right) or
          (Y < Source.Valid.top) or (Y >= Source.Valid.bottom)) return nullptr;
      return Source.row(Y) + std::ptrdiff_t(X) * 4;
   };

   if (Taps.Count IS 1) {
      if (auto pixel = read(Taps.X[0], Taps.Y[0]); pixel) copymem(pixel, Dest, 4);
      else std::memset(Dest, 0, 4);
      reflect();
      return;
   }

   double alpha = 0, colour[4] = { 0, 0, 0, 0 };
   for (int i = 0; i < Taps.Count; i++) {
      if (Taps.Weight[i] <= 0) continue;
      const auto pixel = read(Taps.X[i], Taps.Y[i]);
      if (not pixel) continue;
      const double weight = Taps.Weight[i] * pixel[alpha_index];
      alpha += weight;
      for (int c = 0; c < 4; c++) colour[c] += weight * pixel[c];
   }

   for (int c = 0; c < 4; c++) {
      if (c IS alpha_index) Dest[c] = uint8_t(std::clamp(std::lround(alpha), 0L, 255L));
      else Dest[c] = (alpha > 0) ? uint8_t(std::clamp(std::lround(colour[c] / alpha), 0L, 255L)) : 0;
   }
   reflect();
}

//********************************************************************************************************************
// Writes interpolated numerical samples.  Invalid taps are excluded and the remaining weights renormalised.  If no
// valid tap remains, the output keeps its invalid initial value.  If Flips is set, vectors in mirrored copies are
// reflected.

static void tile_numeric_pixel(const filter_surface_view &Source, int Components, float *Dest, const tile_taps &Taps,
   const tile_flips *Flips)
{
   auto reflect = [&]() {
      if ((not Flips) or (not Taps.Flip) or (Components != 2)) return;
      if ((not std::isfinite(Dest[0])) or (not std::isfinite(Dest[1]))) return;
      double x = Dest[0], y = Dest[1];
      Flips->apply(Taps.Flip, x, y);
      Dest[0] = float(x);
      Dest[1] = float(y);
   };

   auto read = [&](int X, int Y) -> const float * {
      if ((X < Source.Valid.left) or (X >= Source.Valid.right) or
          (Y < Source.Valid.top) or (Y >= Source.Valid.bottom)) return nullptr;
      return (const float *)Source.row(Y) + std::ptrdiff_t(X) * Components;
   };

   if (Taps.Count IS 1) {
      if (auto sample = read(Taps.X[0], Taps.Y[0]); sample) {
         std::copy_n(sample, Components, Dest);
         reflect();
      }
      return;
   }

   if (Components IS 4) {
      filter_hdr_sum sum;
      for (int i=0; i < Taps.Count; ++i) sum.add(read(Taps.X[i], Taps.Y[i]), Taps.Weight[i]);
      sum.store(Dest);
      return;
   }

   double total = 0, value[2] = { 0, 0 };
   for (int i = 0; i < Taps.Count; i++) {
      if (Taps.Weight[i] <= 0) continue;
      const auto sample = read(Taps.X[i], Taps.Y[i]);
      if (not sample) continue;
      bool finite = true;
      for (int c = 0; c < Components; c++) finite = finite and std::isfinite(sample[c]);
      if (not finite) continue;
      total += Taps.Weight[i];
      for (int c = 0; c < Components; c++) value[c] += Taps.Weight[i] * sample[c];
   }

   if (total > 0) {
      for (int c = 0; c < Components; c++) Dest[c] = float(value[c] / total);
      reflect();
   }
}

//********************************************************************************************************************
// Fills the output region with taps for each pixel.  Tiling preserves the input format, so the writer is selected by
// the format of the source.  When only part of the tile has content, discard taps outside the source region.

template<class TapFunction>
static void tile_region(const filter_surface_view &Source, const TClipRectangle<int> &Region, uint8_t *Data,
   int Stride, const ColourFormat *Format, const tile_flips *Flips, const TClipRectangle<double> *Available,
   const agg::trans_affine &Inverse, TapFunction &&GetTaps)
{
   tile_taps taps;
   const int components = (Source.Format IS filter_surface_format::RGBA8) ? 4 : filter_components(Source.Format);
   for (int y = Region.top; y < Region.bottom; y++) {
      auto row = Data + std::ptrdiff_t(y) * Stride;
      for (int x = Region.left; x < Region.right; x++) {
         GetTaps(x, y, taps);
         if (Available) {
            for (int i = 0; i < taps.Count; i++) {
               if ((taps.X[i] < 0) or (taps.Y[i] < 0) or (taps.Weight[i] <= 0)) continue;
               double ux, uy;
               map_filter_pixel_centre(Inverse, taps.X[i], taps.Y[i], ux, uy);
               if (not Available->hit_test(ux, uy)) taps.X[i] = -1;
            }
         }
         if (Format) tile_rgba_pixel(Source, *Format, row + std::ptrdiff_t(x) * 4, taps, Flips);
         else tile_numeric_pixel(Source, components, (float *)row + std::ptrdiff_t(x) * components, taps, Flips);
      }
   }
}

//********************************************************************************************************************

static ERR TILEFX_Draw(extTileFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;

   // The tile defaults to the primitive subregion of the producer.  Standard sources cover the filter region.

   tile_geometry geometry;
   if (not resolve_tile_geometry(render, *step, geometry)) return ERR::Okay;
   const auto &tile = geometry.Tile;

   auto readable = tile;
   readable.shrinking(geometry.Available);
   if (not readable.valid()) return ERR::Okay;
   const auto available = (readable.as_array() != tile.as_array()) ? &geometry.Available : nullptr;

   filter_surface_view input_view, source;
   if (auto error = get_source_view(Self, input_view, filter_input_role::INPUT); error != ERR::Okay) return error;
   if (input_view.Format != step->Format) return ERR::NoSupport;

   // The output is bound to the effect's subregion, which clip_to_subregion() applies precisely after drawing.

   uint8_t *data;
   int stride;
   TClipRectangle<int> valid;
   const ColourFormat *format = nullptr;

   if (input_view.Format IS filter_surface_format::RGBA8) {
      // Results are stored as straight sRGB.  Standard sources are converted if necessary.
      if (auto error = working_input(Self, input_view, CS::SRGB, filter_alpha::STRAIGHT, source);
          error != ERR::Okay) return error;
      const auto target = Self->Target;
      data = target->Data;
      stride = target->LineWidth;
      valid = { target->Clip.Left, target->Clip.Top, target->Clip.Right, target->Clip.Bottom };
      format = target->ColourFormat;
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

   auto bounds = step->Subregion;
   if (not transform_filter_region(bounds, render.Transform)) return ERR::Okay;
   const TClipRectangle<int> region = {
      int(std::clamp(std::floor(bounds.left), double(valid.left), double(valid.right))),
      int(std::clamp(std::floor(bounds.top), double(valid.top), double(valid.bottom))),
      int(std::clamp(std::ceil(bounds.right), double(valid.left), double(valid.right))),
      int(std::clamp(std::ceil(bounds.bottom), double(valid.top), double(valid.bottom)))
   };
   if (not region.valid()) return ERR::Okay;

   const auto &transform = render.Transform;
   const bool axis_aligned = (std::abs(transform.shx) < 1e-9) and (std::abs(transform.shy) < 1e-9);
   const bool nearest = Self->ResampleMethod IS VSM::NEIGHBOUR;

   // Mirrored copies of directional data are reflected: vectors in user space, and normal maps in bitmap space.

   tile_flips flip_maps;
   const tile_flips *flips = nullptr;
   if (geometry.Mirror) {
      const auto producer = step->Inputs.front().Producer;
      if (source.Format IS filter_surface_format::VECTOR_F32) {
         flip_maps = user_space_flips();
         flips = &flip_maps;
      }
      else if (format and producer and producer->Result.NormalMap) {
         flip_maps = bitmap_space_flips(transform);
         flips = &flip_maps;
      }
   }

   if (axis_aligned) {
      // Each axis is independent, so the taps are computed once per column and once per row.

      tile_axis columns, rows;
      if (not tile_axis_taps(transform.sx * tile.left + transform.tx, transform.sx * tile.right + transform.tx,
          geometry.ShiftX * std::abs(transform.sx), region.left, region.right, columns, geometry.Mirror,
          nearest)) return ERR::Okay;
      if (not tile_axis_taps(transform.sy * tile.top + transform.ty, transform.sy * tile.bottom + transform.ty,
          geometry.ShiftY * std::abs(transform.sy), region.top, region.bottom, rows, geometry.Mirror,
          nearest)) return ERR::Okay;

      auto get_taps = [&](int X, int Y, tile_taps &Taps) {
         const auto cx = size_t(X - region.left), cy = size_t(Y - region.top);
         const double wx = columns.Weight[cx], wy = rows.Weight[cy];
         const int x0 = columns.First[cx], x1 = columns.Second[cx];
         const int y0 = rows.First[cy], y1 = rows.Second[cy];
         Taps.Flip = (columns.Flip[cx] ? TILE_FLIP_X : 0) | (rows.Flip[cy] ? TILE_FLIP_Y : 0);
         if ((wx IS 0.0) and (wy IS 0.0)) {
            Taps.X[0] = x0;
            Taps.Y[0] = y0;
            Taps.Weight[0] = 1.0;
            Taps.Count = 1;
         }
         else {
            Taps.X = { x0, x1, x0, x1 };
            Taps.Y = { y0, y0, y1, y1 };
            Taps.Weight = { (1.0 - wx) * (1.0 - wy), wx * (1.0 - wy), (1.0 - wx) * wy, wx * wy };
            Taps.Count = 4;
         }
      };
      tile_region(source, region, data, stride, format, flips, available, render.Inverse, get_taps);
      return ERR::Okay;
   }

   // Rotated and skewed clients.  Each output pixel centre is mapped through the lattice into the tile in user space
   // and sampled bilinearly.  A tap whose centre lies outside of the tile is wrapped (or reflected) at the tile edges
   // and read from the nearest pixel, so that interpolation continues across the tile edge.

   const double tile_width = tile.width(), tile_height = tile.height();
   auto wrap = [&](double &X, double &Y) {
      if (geometry.Mirror) {
         X = tile.left + tile_reflect(X - tile.left, tile_width);
         Y = tile.top + tile_reflect(Y - tile.top, tile_height);
      }
      else {
         X = tile.left + tile_wrap(X - tile.left, tile_width);
         Y = tile.top + tile_wrap(Y - tile.top, tile_height);
      }
   };

   auto lattice = [&](double &X, double &Y, uint8_t &Flip) {
      if (geometry.Mirror) {
         bool flip_x, flip_y;
         X = tile.left + tile_mirror(X - tile.left - geometry.ShiftX, tile_width, flip_x);
         Y = tile.top + tile_mirror(Y - tile.top - geometry.ShiftY, tile_height, flip_y);
         Flip = (flip_x ? TILE_FLIP_X : 0) | (flip_y ? TILE_FLIP_Y : 0);
      }
      else {
         X = tile.left + tile_wrap(X - tile.left - geometry.ShiftX, tile_width);
         Y = tile.top + tile_wrap(Y - tile.top - geometry.ShiftY, tile_height);
         Flip = 0;
      }
   };

   auto inside_tile = [&](int64_t X, int64_t Y) {
      double ux = double(X) + 0.5, uy = double(Y) + 0.5;
      render.Inverse.transform(&ux, &uy);
      return tile.hit_test(ux, uy);
   };

   // The tile's pixels are those whose centres lie inside it, which under rotation is not the pixel containing every
   // point of the tile.  A wrapped tap reads the nearest pixel with its centre in the tile.

   auto wrapped_pixel = [&](int64_t X, int64_t Y, int &PX, int &PY) {
      if (not inside_tile(X, Y)) {
         double ux = double(X) + 0.5, uy = double(Y) + 0.5;
         render.Inverse.transform(&ux, &uy);
         wrap(ux, uy);
         transform.transform(&ux, &uy);
         const auto cx = int64_t(std::floor(ux)), cy = int64_t(std::floor(uy));
         X = Y = -1; // The tile can be too narrow to contain any nearby pixel centres.
         double nearest = std::numeric_limits<double>::max();
         for (int64_t ny = cy - 1; ny <= cy + 1; ny++) {
            for (int64_t nx = cx - 1; nx <= cx + 1; nx++) {
               const double ex = double(nx) + 0.5 - ux, ey = double(ny) + 0.5 - uy;
               const double distance = (ex * ex) + (ey * ey);
               if ((distance < nearest) and inside_tile(nx, ny)) {
                  nearest = distance;
                  X = nx;
                  Y = ny;
               }
            }
         }
      }
      PX = tile_index(X);
      PY = tile_index(Y);
   };

   auto get_taps = [&](int X, int Y, tile_taps &Taps) {
      double ux, uy;
      map_filter_pixel_centre(render.Inverse, X, Y, ux, uy);
      lattice(ux, uy, Taps.Flip);
      transform.transform(&ux, &uy);
      if ((not (std::abs(ux) < TILE_LIMIT)) or (not (std::abs(uy) < TILE_LIMIT))) {
         Taps.X[0] = Taps.Y[0] = -1;
         Taps.Weight[0] = 1.0;
         Taps.Count = 1;
         return;
      }

      if (nearest) {
         wrapped_pixel(int64_t(std::floor(ux)), int64_t(std::floor(uy)), Taps.X[0], Taps.Y[0]);
         Taps.Weight[0] = 1.0;
         Taps.Count = 1;
         return;
      }

      const double sx = ux - 0.5, sy = uy - 0.5;
      const auto ix = int64_t(std::floor(sx)), iy = int64_t(std::floor(sy));
      double wx = sx - double(ix), wy = sy - double(iy);
      if (wx < TILE_SNAP) wx = 0;
      if (wy < TILE_SNAP) wy = 0;

      if ((wx IS 0.0) and (wy IS 0.0)) {
         wrapped_pixel(ix, iy, Taps.X[0], Taps.Y[0]);
         Taps.Weight[0] = 1.0;
         Taps.Count = 1;
         return;
      }

      for (int i = 0; i < 4; i++) wrapped_pixel(ix + (i & 1), iy + (i >> 1), Taps.X[i], Taps.Y[i]);
      Taps.Weight = { (1.0 - wx) * (1.0 - wy), wx * (1.0 - wy), (1.0 - wx) * wy, wx * wy };
      Taps.Count = 4;
   };
   tile_region(source, region, data, stride, format, flips, available, render.Inverse, get_taps);

   return ERR::Okay;
}

//********************************************************************************************************************
// Stores a tile or origin length.  An undefined (NaN) value restores the fallback.  Sizes must be greater than zero.

static ERR update_tile_unit(extTileFX *Self, Unit &Field, const Unit &Value, bool Size)
{
   if (not Value.defined()) Field = Unit();
   else if (Size and ((not std::isfinite(Value.Value)) or (Value.Value <= 0))) return ERR::OutOfRange;
   else if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   else Field = Unit(Value.Value, Value.scaled() ? FD_SCALED : 0);
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
OriginX: The horizontal position of a lattice point, at which an unshifted copy of the tile starts.

The copies of the tile are laid out on a lattice whose period is the size of the tile.  OriginX moves the lattice
horizontally without changing which pixels are read: the copy whose left edge lies at OriginX shows the tile from its
left edge.  Origins that differ by a whole number of tile widths give the same output.

Lengths and percentages are interpreted as for @FilterEffect.X.  If undefined, the origin is the left edge of the
resolved tile, so that the tile appears at its own position.  An undefined value reads as NaN; set NaN to restore
the default.  Infinite values are rejected with `ERR::InvalidValue`.

If the origin's offset from the tile is not a whole number of device pixels, the output is resampled according to
#ResampleMethod.  If #RepeatMode is `MIRROR`, the lattice repeats every two tiles, so moving the origin by one tile
width swaps the reflected and unreflected copies.

*********************************************************************************************************************/

static ERR TILEFX_SET_OriginX(extTileFX *Self, Unit &Value)
{
   return update_tile_unit(Self, Self->OriginX, Value, false);
}

/*********************************************************************************************************************

-FIELD-
OriginY: The vertical position of a lattice point, at which an unshifted copy of the tile starts.

The vertical counterpart of #OriginX.  If undefined, the origin is the top edge of the resolved tile.

*********************************************************************************************************************/

static ERR TILEFX_SET_OriginY(extTileFX *Self, Unit &Value)
{
   return update_tile_unit(Self, Self->OriginY, Value, false);
}

/*********************************************************************************************************************

-FIELD-
RepeatMode: Selects ordinary or mirrored repetition of the tile.

`REPEAT` (the default) places identical copies of the tile on the lattice.  `MIRROR` reflects alternate copies
horizontally and vertically, so that every join between copies is a reflection of the tile's edge and the copies join
continuously even when opposite edges of the tile do not match.  The copy that starts at #OriginX and #OriginY is
unreflected.  In a tile of whole pixels, the edge pixel is repeated on both sides of each join.

Mirrored copies of directional data are reflected with the image.  Vectors in `VECTOR_F32` results have their X
component negated in horizontally reflected copies and their Y component negated in vertically reflected copies.
Normal maps written by @LightingFX with type `NORMAL` or @EdgeFX with output mode `NORMAL` are reflected in the same
way about the neutral value of 128, taking account of the client's transform.  Scalar data and ordinary colour images
are copied unchanged.

Other @FEM values return `ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR TILEFX_SET_RepeatMode(extTileFX *Self, FEM Value)
{
   if ((Value != FEM::REPEAT) and (Value != FEM::MIRROR)) return ERR::OutOfRange;
   Self->RepeatMode = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ResampleMethod: Controls interpolation when the tile does not map to whole pixels.

The tile is resampled when its copies do not fall on the pixel grid, for example when the client is scaled or rotated,
or when the tile or the lattice origin has fractional pixel dimensions.  `BILINEAR` (the default) interpolates between
the four nearest pixels and wraps or reflects across the tile edges, so that the copies join without seams.  `AUTO`
is equivalent to `BILINEAR`.  `NEIGHBOUR` reads the single pixel nearest to each sample position, so the output
contains only values that are present in the tile.

Tiles of whole pixels at a whole-pixel origin are copied exactly with either method.  Setting any other value returns
`ERR::NoSupport`.

*********************************************************************************************************************/

static ERR TILEFX_SET_ResampleMethod(extTileFX *Self, VSM Value)
{
   if ((Value != VSM::AUTO) and (Value != VSM::NEIGHBOUR) and (Value != VSM::BILINEAR)) return ERR::NoSupport;
   Self->ResampleMethod = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
TileHeight: The height of the source tile, and the vertical period of the lattice.
Range: (0,)

The vertical counterpart of #TileWidth.  If undefined, the height of the input's subregion is used.

*********************************************************************************************************************/

static ERR TILEFX_SET_TileHeight(extTileFX *Self, Unit &Value)
{
   return update_tile_unit(Self, Self->TileHeight, Value, true);
}

/*********************************************************************************************************************

-FIELD-
TileWidth: The width of the source tile, and the horizontal period of the lattice.
Range: (0,)

TileWidth sets the width of the rectangle that is read from the input, which is also the horizontal distance between
copies.  Lengths and percentages are interpreted as for @FilterEffect.Width.  If undefined, the width of the input's
subregion is used, or the width of the filter region for a standard source.

The value must be finite and greater than zero, otherwise `ERR::OutOfRange` is returned.  An undefined value reads
as NaN; set NaN to restore the default.  A tile that resolves to an empty rectangle at draw time, e.g. a percentage of an empty bounding box,
produces no output.

*********************************************************************************************************************/

static ERR TILEFX_SET_TileWidth(extTileFX *Self, Unit &Value)
{
   return update_tile_unit(Self, Self->TileWidth, Value, true);
}

/*********************************************************************************************************************

-FIELD-
TileX: The left edge of the source tile.

The source tile is the rectangle of the input that is repeated.  By default it is the primitive subregion of the
@FilterEffect.Input, or the filter region for a standard source such as `SourceGraphic`.  Setting TileX, #TileY,
#TileWidth and #TileHeight selects a different rectangle, so that part of a producer or a patch of a standard source
can be repeated without first limiting it with an @TransformFX.

Each of the four fields falls back independently to the corresponding edge or size of the default rectangle, in the
same way as @FilterEffect.X falls back to the input's subregion.  Setting TileWidth alone narrows the period while
keeping the left edge of the input.

Lengths and percentages are interpreted as for @FilterEffect.X: in user units, with percentages of the viewport, or
as fractions of the bounding box if @VectorFilter.PrimitiveUnits is `BOUNDING_BOX`.  An undefined value reads as
NaN; set NaN to restore the default.  Infinite values are rejected with `ERR::InvalidValue`.

Parts of the tile that lie outside of the input's subregion, or outside of the filter region for a standard source,
are transparent black (or invalid for numerical data), and repeat as gaps.

*********************************************************************************************************************/

static ERR TILEFX_SET_TileX(extTileFX *Self, Unit &Value)
{
   return update_tile_unit(Self, Self->TileX, Value, false);
}

/*********************************************************************************************************************

-FIELD-
TileY: The top edge of the source tile.

The vertical counterpart of #TileX.  If undefined, the top edge of the input's subregion is used.

*********************************************************************************************************************/

static ERR TILEFX_SET_TileY(extTileFX *Self, Unit &Value)
{
   return update_tile_unit(Self, Self->TileY, Value, false);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The primitive is written as a standard `feTile` element.  Fields that differ from their defaults are written as
Kōtuku extension attributes: `xvg:tileX`, `xvg:tileY`, `xvg:tileWidth`, `xvg:tileHeight`, `xvg:originX`,
`xvg:originY`, `xvg:repeatMode` and `xvg:resampleMethod`.  SVG renderers that do not recognise them repeat the input's
subregion as for plain `feTile`.

-END-

*********************************************************************************************************************/

ERR tile_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extTileFX &)Base;
   Element.Name = "feTile";
   write_filter_xml_unit(Element, "xvg:tileX", Effect.TileX);
   write_filter_xml_unit(Element, "xvg:tileY", Effect.TileY);
   write_filter_xml_unit(Element, "xvg:tileWidth", Effect.TileWidth);
   write_filter_xml_unit(Element, "xvg:tileHeight", Effect.TileHeight);
   write_filter_xml_unit(Element, "xvg:originX", Effect.OriginX);
   write_filter_xml_unit(Element, "xvg:originY", Effect.OriginY);
   if (Effect.RepeatMode IS FEM::MIRROR) Element.attribute("xvg:repeatMode", "mirror");
   write_filter_xml_resampling(Element, Effect.ResampleMethod);
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_tile_def.c"

static const FieldArray clTileFXFields[] = {
   { "TileX",      FDF_UNIT|FDF_RW, nullptr, TILEFX_SET_TileX },
   { "TileY",      FDF_UNIT|FDF_RW, nullptr, TILEFX_SET_TileY },
   { "TileWidth",  FDF_UNIT|FDF_RW, nullptr, TILEFX_SET_TileWidth },
   { "TileHeight", FDF_UNIT|FDF_RW, nullptr, TILEFX_SET_TileHeight },
   { "OriginX",    FDF_UNIT|FDF_RW, nullptr, TILEFX_SET_OriginX },
   { "OriginY",    FDF_UNIT|FDF_RW, nullptr, TILEFX_SET_OriginY },
   { "RepeatMode", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, TILEFX_SET_RepeatMode, &clTileFXFEM },
   { "ResampleMethod", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, TILEFX_SET_ResampleMethod, &clTileFXVSM },
   { "XMLDef",     FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_tilefx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::TILEFX),
      fl::Name("TileFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clTileFXActions),
      fl::Fields(clTileFXFields),
      fl::Size(sizeof(extTileFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

#ifdef UNIT_TESTS
#include "../tests/unit_filter_tile.cpp"
#endif
