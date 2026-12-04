/*********************************************************************************************************************

Unit tests for TileFX: lattice shift normalisation, axis-aligned tap computation with and without a lattice shift,
reflected axes, mirrored repetition, nearest-neighbour sampling, directional flips, and resolution of the tile
rectangle and origin in user-space and bounding-box units.  Included by classes/filter_tile.cpp and run through
MODTest() with the option "filter:tile".

*********************************************************************************************************************/

namespace tile_tests {

#define CHECK(Condition, Format, ...) \
   if (not (Condition)) { Log.error("Line %d: " Format, __LINE__ __VA_OPT__(,) __VA_ARGS__); return false; }

// Value modulo Period in [0, Period), computed independently of tile_wrap() for reference values.

double positive_mod(double Value, double Period)
{
   return Value - (Period * std::floor(Value / Period));
}

bool same_rect(const TClipRectangle<double> &A, const TClipRectangle<double> &B)
{
   return (A.left IS B.left) and (A.top IS B.top) and (A.right IS B.right) and (A.bottom IS B.bottom);
}

//********************************************************************************************************************

bool test_shift(kt::Log &Log)
{
   CHECK(tile_shift(0, 8) IS 0.0, "A zero offset must not shift");
   CHECK(tile_shift(24, 8) IS 0.0, "Whole periods must not shift");
   CHECK(tile_shift(-8, 8) IS 0.0, "Negative whole periods must not shift");
   CHECK(tile_shift(3, 8) IS 3.0, "Shift of 3 gave %g", tile_shift(3, 8));
   CHECK(tile_shift(-3, 8) IS 5.0, "Shift of -3 must wrap to 5, gave %g", tile_shift(-3, 8));
   CHECK(tile_shift(19, 8) IS 3.0, "Shift of 19 must wrap to 3, gave %g", tile_shift(19, 8));
   CHECK(tile_shift(8.0 - 1e-12, 8) IS 0.0, "Rounding below a period must snap to zero");
   CHECK(tile_shift(1e-12, 8) IS 0.0, "Rounding above zero must snap to zero");
   CHECK(tile_shift(0.5, 8) IS 0.5, "Fractional shifts must be kept");
   return true;
}

//********************************************************************************************************************
// Without a shift, pixels inside the tile map to themselves and every other pixel to the copy at the same phase.

bool test_axis_default(kt::Log &Log)
{
   tile_axis axis;
   CHECK(tile_axis_taps(4, 12, 0, -10, 30, axis), "Taps failed");
   for (int i = -10; i < 30; i++) {
      const auto o = size_t(i + 10);
      const int expected = 4 + int(positive_mod(i - 4, 8));
      CHECK((axis.First[o] IS expected) and (axis.Weight[o] IS 0.0),
         "Pixel %d read %d (weight %g), expected %d", i, axis.First[o], axis.Weight[o], expected);
   }
   return true;
}

//********************************************************************************************************************
// A whole-pixel shift moves the lattice exactly.  The copy that starts at Start + Shift shows the tile's first pixel.

bool test_axis_shift(kt::Log &Log)
{
   tile_axis axis;
   CHECK(tile_axis_taps(4, 12, 3, -10, 30, axis), "Taps failed");
   for (int i = -10; i < 30; i++) {
      const auto o = size_t(i + 10);
      const int expected = 4 + int(positive_mod(i - 7, 8));
      CHECK((axis.First[o] IS expected) and (axis.Weight[o] IS 0.0),
         "Shifted pixel %d read %d (weight %g), expected %d", i, axis.First[o], axis.Weight[o], expected);
   }
   CHECK((axis.First[17] IS 4) and (axis.First[16] IS 11), "The copy must start at pixel 7");

   // A shift within rounding distance of the period is no shift at all.

   tile_axis snapped, plain;
   CHECK(tile_axis_taps(4, 12, 8.0 - 1e-9, -10, 30, snapped) and tile_axis_taps(4, 12, 0, -10, 30, plain),
      "Taps failed");
   CHECK((snapped.First IS plain.First) and (snapped.Weight IS plain.Weight),
      "A shift of one period less rounding must match the unshifted lattice");
   return true;
}

//********************************************************************************************************************
// A reflected axis (Start > End).  With the tile at user [0, 8) under x' = 20 - x, the tile covers pixels 12 to 19.
// A user-space origin of 3 places the start of a copy at user 3, which is device pixel 16.

bool test_axis_reflected_shift(kt::Log &Log)
{
   tile_axis axis;
   CHECK(tile_axis_taps(20, 12, 3, 0, 32, axis), "Taps failed");
   for (int i = 0; i < 32; i++) {
      const double user = 20.0 - (i + 0.5);
      const double source = positive_mod(user - 3, 8);
      const int expected = int(std::floor(20.0 - source));
      CHECK((axis.First[size_t(i)] IS expected) and (axis.Weight[size_t(i)] IS 0.0),
         "Reflected pixel %d read %d (weight %g), expected %d", i, axis.First[size_t(i)], axis.Weight[size_t(i)],
         expected);
   }
   CHECK((axis.First[16] IS 19) and (axis.First[17] IS 12), "The reflected copy must start at pixel 16");
   return true;
}

//********************************************************************************************************************
// A half-pixel shift interpolates every pixel equally between neighbours, wrapping at the tile edges.

bool test_axis_fractional_shift(kt::Log &Log)
{
   tile_axis axis;
   CHECK(tile_axis_taps(4, 12, 0.5, 0, 24, axis), "Taps failed");
   for (int i = 0; i < 24; i++) {
      const int first = 4 + int(positive_mod(i - 5, 8));
      const int second = 4 + int(positive_mod(i - 4, 8));
      CHECK((axis.First[size_t(i)] IS first) and (axis.Second[size_t(i)] IS second) and
         (std::abs(axis.Weight[size_t(i)] - 0.5) < 1e-12),
         "Pixel %d read %d/%d (weight %g), expected %d/%d at 0.5", i, axis.First[size_t(i)],
         axis.Second[size_t(i)], axis.Weight[size_t(i)], first, second);
   }
   return true;
}

//********************************************************************************************************************
// Tile and origin resolution against a producer subregion, the filter region, and the bounding box.

bool test_geometry(kt::Log &Log)
{
   extVectorScene::create scene({ fl::PageWidth(16), fl::PageHeight(16) });
   CHECK(scene.ok(), "Scene creation failed");
   auto filter = extVectorFilter::create::local(fl::Owner(scene->UID));
   CHECK(filter, "Filter creation failed");
   struct release { OBJECTPTR Object; ~release() { FreeResource(Object); } } release_filter { filter };
   auto tile = extTileFX::create::local(fl::Owner(filter->UID));
   CHECK(tile, "TileFX creation failed");

   filter_step producer {};
   producer.Subregion = { 0.1, 0.2, 0.7, 1.3 };
   filter_input input {};
   input.Producer = &producer;
   filter_step step {};
   step.Effect = tile;
   step.Inputs = std::span<const filter_input>(&input, 1);

   filter_render_context render {};
   render.PrimitiveUnits = VUNIT::USERSPACE;
   render.FilterRegion = { -2.5, -1.5, 30.25, 20.75 };
   render.ClientBounds = { 2, 3, 12, 9 };
   render.ViewportWidth = 40;
   render.ViewportHeight = 20;

   // Defaults copy the producer's subregion exactly, and the origin is its corner.

   tile_geometry g;
   CHECK(resolve_tile_geometry(render, step, g), "Default geometry failed");
   CHECK(same_rect(g.Tile, producer.Subregion) and same_rect(g.Available, producer.Subregion),
      "The default tile must be the producer subregion");
   CHECK(g.aligned(), "The default tile must be aligned");

   input.Producer = nullptr;
   CHECK(resolve_tile_geometry(render, step, g), "Standard source geometry failed");
   CHECK(same_rect(g.Tile, render.FilterRegion) and same_rect(g.Available, render.FilterRegion),
      "A standard source must default to the filter region");
   input.Producer = &producer;

   // Fields fall back independently.

   producer.Subregion = { 1, 2, 9, 8 };
   Unit width(4.0);
   CHECK(TILEFX_SET_TileWidth(tile, width) IS ERR::Okay, "TileWidth failed");
   CHECK(resolve_tile_geometry(render, step, g), "Width geometry failed");
   CHECK(same_rect(g.Tile, { 1, 2, 5, 8 }), "TileWidth alone must keep the producer's left edge: %g,%g,%g,%g",
      g.Tile.left, g.Tile.top, g.Tile.right, g.Tile.bottom);

   Unit undefined;
   CHECK(TILEFX_SET_TileWidth(tile, undefined) IS ERR::Okay, "Clearing TileWidth failed");
   Unit tile_x(3.0);
   CHECK(TILEFX_SET_TileX(tile, tile_x) IS ERR::Okay, "TileX failed");
   CHECK(resolve_tile_geometry(render, step, g), "TileX geometry failed");
   CHECK(same_rect(g.Tile, { 3, 2, 11, 8 }), "TileX alone must keep the producer's width: %g,%g,%g,%g",
      g.Tile.left, g.Tile.top, g.Tile.right, g.Tile.bottom);
   CHECK(g.aligned(), "An undefined origin must follow TileX");

   // Percentages refer to the viewport in user space.

   Unit percent(0.25, FD_SCALED);
   CHECK(TILEFX_SET_TileX(tile, percent) IS ERR::Okay, "TileX percentage failed");
   Unit origin(13.0);
   CHECK(TILEFX_SET_OriginX(tile, origin) IS ERR::Okay, "OriginX failed");
   CHECK(resolve_tile_geometry(render, step, g), "Percentage geometry failed");
   CHECK((g.Tile.left IS 10.0) and (g.Tile.right IS 18.0), "25%% of a 40 unit viewport must be 10, got %g",
      g.Tile.left);
   CHECK((g.ShiftX IS 3.0) and (g.ShiftY IS 0.0), "OriginX of 13 must shift the lattice by 3, got %g", g.ShiftX);

   Unit congruent(-14.0);
   CHECK(TILEFX_SET_OriginX(tile, congruent) IS ERR::Okay, "OriginX failed");
   CHECK(resolve_tile_geometry(render, step, g) and g.aligned(), "An origin a whole number of periods away must align");

   // Bounding box units are fractions of the client bounds, as for the primitive subregion.

   render.PrimitiveUnits = VUNIT::BOUNDING_BOX;
   Unit box_x(0.5), box_width(0.25), box_origin(0.1);
   CHECK((TILEFX_SET_TileX(tile, box_x) IS ERR::Okay) and (TILEFX_SET_TileWidth(tile, box_width) IS ERR::Okay) and
      (TILEFX_SET_OriginX(tile, box_origin) IS ERR::Okay), "Bounding box fields failed");
   CHECK(resolve_tile_geometry(render, step, g), "Bounding box geometry failed");
   CHECK((g.Tile.left IS 7.0) and (g.Tile.right IS 9.5), "Bounding box tile must be 7 to 9.5, got %g to %g",
      g.Tile.left, g.Tile.right);
   CHECK(std::abs(g.ShiftX - 1.0) < 1e-12, "Bounding box origin of 3 must shift by 1, got %g", g.ShiftX);

   render.ClientBounds = { 2, 3, 2, 9 };
   CHECK(not resolve_tile_geometry(render, step, g), "An empty bounding box must produce no tile");
   render.PrimitiveUnits = VUNIT::USERSPACE;

   // Validation.

   Unit zero(0.0), negative(-1.0), infinite(std::numeric_limits<double>::infinity());
   CHECK(TILEFX_SET_TileWidth(tile, zero) IS ERR::OutOfRange, "A zero width must be rejected");
   CHECK(TILEFX_SET_TileHeight(tile, negative) IS ERR::OutOfRange, "A negative height must be rejected");
   CHECK(TILEFX_SET_TileHeight(tile, infinite) IS ERR::OutOfRange, "An infinite height must be rejected");
   CHECK(TILEFX_SET_TileY(tile, infinite) IS ERR::InvalidValue, "An infinite TileY must be rejected");
   CHECK(TILEFX_SET_OriginY(tile, infinite) IS ERR::InvalidValue, "An infinite OriginY must be rejected");
   CHECK(tile->TileWidth IS 0.25, "A rejected value must not replace the field");

   CHECK(TILEFX_SET_RepeatMode(tile, FEM::TRANSPARENT) IS ERR::OutOfRange, "TRANSPARENT must be rejected");
   CHECK(TILEFX_SET_RepeatMode(tile, FEM::CLAMP) IS ERR::OutOfRange, "CLAMP must be rejected");
   CHECK(TILEFX_SET_ResampleMethod(tile, VSM::BICUBIC) IS ERR::NoSupport, "BICUBIC must be rejected");
   CHECK(TILEFX_SET_ResampleMethod(tile, VSM::AUTO) IS ERR::Okay, "AUTO must be accepted");
   CHECK((tile->RepeatMode IS FEM::REPEAT) and (tile->ResampleMethod IS VSM::AUTO), "Field values mismatch");

   // A mirrored lattice repeats every two tiles, so an origin one tile from the corner reflects the copy there.

   render.ClientBounds = { 2, 3, 12, 9 };
   Unit cleared;
   CHECK((TILEFX_SET_TileX(tile, cleared) IS ERR::Okay) and (TILEFX_SET_TileWidth(tile, cleared) IS ERR::Okay),
      "Clearing fields failed");
   CHECK(TILEFX_SET_RepeatMode(tile, FEM::MIRROR) IS ERR::Okay, "MIRROR must be accepted");
   Unit one_tile(9.0), two_tiles(17.0);
   CHECK(TILEFX_SET_OriginX(tile, one_tile) IS ERR::Okay, "OriginX failed");
   CHECK(resolve_tile_geometry(render, step, g) and g.Mirror, "Mirror geometry failed");
   CHECK((g.ShiftX IS 8.0) and (not g.aligned()), "One tile from the corner must shift by a tile, got %g", g.ShiftX);
   CHECK(TILEFX_SET_OriginX(tile, two_tiles) IS ERR::Okay, "OriginX failed");
   CHECK(resolve_tile_geometry(render, step, g) and g.aligned(), "Two tiles from the corner must align");
   return true;
}

//********************************************************************************************************************

bool test_mirror_helpers(kt::Log &Log)
{
   bool reflected;
   CHECK((tile_mirror(2.5, 8, reflected) IS 2.5) and (not reflected), "Copy 0 must be unreflected");
   CHECK((tile_mirror(10.5, 8, reflected) IS 5.5) and reflected, "Copy 1 must be reflected");
   CHECK((tile_mirror(18.5, 8, reflected) IS 2.5) and (not reflected), "Copy 2 must be unreflected");
   CHECK((tile_mirror(-0.5, 8, reflected) IS 0.5) and reflected, "Copy -1 must be reflected");
   CHECK((tile_mirror(-8.5, 8, reflected) IS 7.5) and (not reflected), "Copy -2 must be unreflected");

   CHECK(tile_reflect(3, 8) IS 3.0, "Inside the tile must be unchanged");
   CHECK(tile_reflect(8.5, 8) IS 7.5, "Beyond the far edge must reflect");
   CHECK(tile_reflect(-0.5, 8) IS 0.5, "Before the near edge must reflect");
   CHECK(tile_reflect(16.5, 8) IS 0.5, "Two tiles on must match the tile");
   return true;
}

//********************************************************************************************************************
// Mirrored whole-pixel tiles read the mirrored pixel index, so each join repeats the edge pixel.

int mirror_index(int Offset, int Size, bool &Flip)
{
   const int copy = int(std::floor(double(Offset) / Size));
   const int j = Offset - (copy * Size);
   Flip = (copy & 1) != 0;
   return Flip ? Size - 1 - j : j;
}

bool test_axis_mirror(kt::Log &Log)
{
   for (double shift : { 0.0, 3.0, 11.0 }) {
      tile_axis axis;
      CHECK(tile_axis_taps(4, 12, shift, -20, 40, axis, true), "Taps failed");
      for (int i = -20; i < 40; i++) {
         const auto o = size_t(i + 20);
         bool flip;
         const int expected = 4 + mirror_index(i - 4 - int(shift), 8, flip);
         CHECK((axis.First[o] IS expected) and (axis.Weight[o] IS 0.0) and (bool(axis.Flip[o]) IS flip),
            "Shift %g pixel %d read %d (weight %g, flip %d), expected %d (flip %d)", shift, i, axis.First[o],
            axis.Weight[o], int(axis.Flip[o]), expected, int(flip));
      }
   }

   // The edge pixel repeats on both sides of the join at pixel 12.

   tile_axis axis;
   CHECK(tile_axis_taps(4, 12, 0, 0, 24, axis, true), "Taps failed");
   CHECK((axis.First[11] IS 11) and (axis.First[12] IS 11) and (axis.First[3] IS 4) and (axis.First[4] IS 4),
      "Joins must repeat the edge pixels");
   return true;
}

//********************************************************************************************************************
// A reflected device axis mirrors in user space.  With the tile at user [0, 8) under x' = 20 - x and the origin at
// user 3, pixel 16 starts the unreflected copy and pixel 17 is the first pixel of the reflected copy to its left in
// user space, which repeats the tile's first pixel (pixel 19).

bool test_axis_mirror_reflected(kt::Log &Log)
{
   tile_axis axis;
   CHECK(tile_axis_taps(20, 12, 3, 0, 32, axis, true), "Taps failed");
   for (int i = 0; i < 32; i++) {
      const int user = int(std::floor(20.0 - (i + 0.5))); // User pixel index
      bool flip;
      const int expected = 19 - mirror_index(user - 3, 8, flip);
      CHECK((axis.First[size_t(i)] IS expected) and (bool(axis.Flip[size_t(i)]) IS flip),
         "Reflected pixel %d read %d (flip %d), expected %d (flip %d)", i, axis.First[size_t(i)],
         int(axis.Flip[size_t(i)]), expected, int(flip));
   }
   CHECK((axis.First[16] IS 19) and (axis.First[17] IS 19), "The join must repeat the edge pixel");
   return true;
}

//********************************************************************************************************************
// A half-pixel shift interpolates symmetrically about each join, where both taps read the edge pixel.

bool test_axis_mirror_fractional(kt::Log &Log)
{
   tile_axis axis;
   CHECK(tile_axis_taps(4, 12, 0.5, 0, 24, axis, true), "Taps failed");
   // The join between copy 0 (starting at 4.5) and copy 1 is at 12.5, inside pixel 12.
   CHECK((axis.First[12] IS 11) and (axis.Second[12] IS 11), "Pixel 12 must read the edge pixel twice: %d/%d",
      axis.First[12], axis.Second[12]);
   for (int d = 1; d < 4; d++) {
      const auto a = size_t(12 - d), b = size_t(12 + d);
      const bool same_pair = ((axis.First[a] IS axis.First[b]) and (axis.Second[a] IS axis.Second[b])) or
         ((axis.First[a] IS axis.Second[b]) and (axis.Second[a] IS axis.First[b]));
      CHECK(same_pair and (std::abs(axis.Weight[a] - 0.5) < 1e-12) and (std::abs(axis.Weight[b] - 0.5) < 1e-12),
         "Pixels %d and %d must interpolate the same pair", int(a), int(b));
      CHECK((axis.Flip[a] IS 0) and (axis.Flip[b] IS 1), "Only the copy after the join is reflected");
   }
   return true;
}

//********************************************************************************************************************
// Nearest-neighbour sampling reads one tap; a tie at the half-pixel rounds up.

bool test_axis_nearest(kt::Log &Log)
{
   for (bool mirror : { false, true }) {
      tile_axis bilinear, nearest;
      CHECK(tile_axis_taps(4, 12, 0.25, 0, 24, bilinear, mirror) and
         tile_axis_taps(4, 12, 0.25, 0, 24, nearest, mirror, true), "Taps failed");
      for (size_t i = 0; i < 24; i++) {
         const int expected = (bilinear.Weight[i] >= 0.5) ? bilinear.Second[i] : bilinear.First[i];
         CHECK((nearest.Weight[i] IS 0.0) and (nearest.First[i] IS nearest.Second[i]) and
            (nearest.First[i] IS expected), "Nearest pixel %d read %d, expected %d (mirror %d)", int(i),
            nearest.First[i], expected, int(mirror));
      }
   }

   tile_axis tie;
   CHECK(tile_axis_taps(4, 12, 0.5, 0, 24, tie, false, true), "Taps failed");
   CHECK(tie.First[4] IS 4, "A tie must round up to pixel 4, got %d", tie.First[4]);
   return true;
}

//********************************************************************************************************************
// Directional flips.  Bitmap-space maps are involutions that negate the mirrored axis's image under the transform.

bool test_flips(kt::Log &Log)
{
   auto close = [](const std::array<double, 4> &A, const std::array<double, 4> &B) {
      for (int i = 0; i < 4; i++) if (std::abs(A[i] - B[i]) > 1e-12) return false;
      return true;
   };

   const auto user = user_space_flips();
   CHECK(close(user.Matrix[TILE_FLIP_X], { -1, 0, 0, 1 }) and close(user.Matrix[TILE_FLIP_Y], { 1, 0, 0, -1 }) and
      close(user.Matrix[TILE_FLIP_X | TILE_FLIP_Y], { -1, 0, 0, -1 }), "User-space flips must negate components");

   CHECK(close(bitmap_space_flips(agg::trans_affine(-2, 0, 0, 3, 5, 7)).Matrix[TILE_FLIP_X], { -1, 0, 0, 1 }),
      "Axis-aligned bitmap flips must negate X");

   // A quarter turn maps the user X axis to the bitmap Y axis.
   const auto quarter = bitmap_space_flips(agg::trans_affine(0, 1, -1, 0, 0, 0));
   CHECK(close(quarter.Matrix[TILE_FLIP_X], { 1, 0, 0, -1 }) and close(quarter.Matrix[TILE_FLIP_Y], { -1, 0, 0, 1 }),
      "A quarter turn must swap the flipped bitmap axes");

   const auto turned = bitmap_space_flips(agg::trans_affine_rotation(agg::deg2rad(30)) *
      agg::trans_affine_scaling(1.5));
   for (uint8_t flip = 1; flip < 4; flip++) {
      double x = 0.3, y = -0.7;
      turned.apply(flip, x, y);
      const double length = std::hypot(x, y);
      turned.apply(flip, x, y);
      CHECK((std::abs(x - 0.3) < 1e-12) and (std::abs(y + 0.7) < 1e-12), "Flip %d must be an involution", flip);
      CHECK(std::abs(length - std::hypot(0.3, 0.7)) < 1e-12, "Flip %d must preserve length under rotation", flip);
   }
   double x = 1, y = 0;
   turned.apply(TILE_FLIP_X | TILE_FLIP_Y, x, y);
   CHECK((std::abs(x + 1) < 1e-12) and (std::abs(y) < 1e-12), "Flipping both axes must negate the vector");
   return true;
}

#undef CHECK

} // namespace tile_tests

//********************************************************************************************************************

void filter_tile_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterTileTests");
   log.branch("Running TileFX unit tests...");

   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "shift", tile_tests::test_shift },
      { "axis_default", tile_tests::test_axis_default },
      { "axis_shift", tile_tests::test_axis_shift },
      { "axis_reflected_shift", tile_tests::test_axis_reflected_shift },
      { "axis_fractional_shift", tile_tests::test_axis_fractional_shift },
      { "geometry", tile_tests::test_geometry },
      { "mirror_helpers", tile_tests::test_mirror_helpers },
      { "axis_mirror", tile_tests::test_axis_mirror },
      { "axis_mirror_reflected", tile_tests::test_axis_mirror_reflected },
      { "axis_mirror_fractional", tile_tests::test_axis_mirror_fractional },
      { "axis_nearest", tile_tests::test_axis_nearest },
      { "flips", tile_tests::test_flips }
   };

   for (const auto &[name, test] : tests) {
      Total++;
      if (test(log)) Passed++;
      else log.error("Test '%s' failed.", name);
   }

   log.msg("Passed %d of %d TileFX tests.", Passed, Total);
}
