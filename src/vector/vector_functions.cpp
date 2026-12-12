/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-MODULE-
Vector: Create, manipulate and draw vector graphics to bitmaps.

The Vector module exports a small number of functions to assist the @Vector class, as well as some primitive
functions for creating paths and rendering them to bitmaps.

-END-

*********************************************************************************************************************/

//#include "vector.h"
//#include "font.h"
#include "colours.cpp"
#include "font_def.h"
#include "path_commands.h"
#include "opentype.h"
#include "oklab_gamut.h"

#include <charconv>

#include "text_coverage.cpp"

// Resource management for the SimpleVector follows.

static ERR simplevector_free(ResourceRecord &Resource, APTR Address) {
   if (Address) ((SimpleVector *)Address)->~SimpleVector();
   return ERR::Terminate;
}

static ResourceManager glResourceSimpleVector = { "SimpleVector", &simplevector_free, false };

static SimpleVector * new_simplevector(void)
{
   APTR memory;
   if (AllocResource(sizeof(SimpleVector), MEM::NIL, &memory, &glResourceSimpleVector) != ERR::Okay) return nullptr;
   return new (memory) SimpleVector;
}

namespace vec {

/*********************************************************************************************************************

-FUNCTION-
InterpolatePath: Interpolates between two compatible canonical paths.

This function blends two paths produced by ~ParsePath(), writing the path at `Progress` to `Output`.  A `Progress` of
0 yields `From` and 1 yields `To`.  Values outside of this range extrapolate.

The paths must be compatible: they need the same number of commands, and the commands at each index must be of the
same type.  Coordinates, control points, arc radii and arc angles are interpolated linearly.  The large-arc and sweep
flags of arcs cannot be blended, so they are taken from `From` while `Progress` is below 0.5, and from `To` otherwise.

`Output` may refer to the same memory as either input.  It is not modified if an error is returned.

-INPUT-
array(struct(PathCommand)) From: The path at a `Progress` of 0.
array(struct(PathCommand)) To: The path at a `Progress` of 1.
double Progress: The interpolation position.
^array(struct(PathCommand)) Output: Receives the interpolated path.  Must have at least as many entries as `From`.

-ERRORS-
Okay
InvalidData: The paths are incompatible, not canonical, or `Output` is too small.

-TAGS-
thread-safe, mutates-input
-END-

*********************************************************************************************************************/

ERR InterpolatePath(const std::span<const PathCommand> &From, const std::span<const PathCommand> &To,
   double Progress, const std::span<PathCommand> &Output)
{
   return interpolate_path(From, To, Progress, Output);
}

/*********************************************************************************************************************

-FUNCTION-
ParsePath: Parses SVG path data into a canonical list of path commands.

This function parses a string of SVG path data, as used by the `d` attribute of SVG paths, and normalises it to a
canonical form that is suitable for comparison and interpolation with ~InterpolatePath().

In the canonical form all coordinates are absolute, and only `Move`, `Line`, `Curve`, `QuadCurve`, `Arc` and
`ClosePath` commands are used.  Horizontal and vertical lines are converted to lines, and the implicit control points of
smooth curves are made explicit.  The rendered shape of the path is unchanged.

Edge offset commands are not supported.

-INPUT-
strview Sequence: The SVG path data.
^&vector(struct(PathCommand)) Commands: Receives the canonical path commands.  Existing content is replaced.

-ERRORS-
Okay
NullArgs
Syntax: The path data is malformed.
InvalidValue: The path data contains an unsupported command or a non-finite number.
InvalidData: The path data contains a command that cannot be normalised.

-TAGS-
thread-safe, mutates-input
-END-

*********************************************************************************************************************/

ERR ParsePath(const std::string_view &Sequence, kt::vector<PathCommand> *Commands)
{
   if (not Commands) return ERR::NullArgs;

   std::vector<PathCommand> parsed;
   if (auto error = read_path(parsed, Sequence, false); error != ERR::Okay) return error;
   return normalise_path(parsed, *Commands);
}

//********************************************************************************************************************

inline void mark_matrix_dirty(VectorMatrix *Matrix)
{
   if (Matrix->Vector) mark_dirty(Matrix->Vector, RC::TRANSFORM);
}

static void multiply_values(VectorMatrix &Matrix, double ScaleX, double ShearY, double ShearX, double ScaleY,
   double TranslateX, double TranslateY)
{
   double t0       = (Matrix.ScaleX * ScaleX) + (Matrix.ShearY * ShearX);
   double t2       = (Matrix.ShearX * ScaleX) + (Matrix.ScaleY * ShearX);
   double t4       = (Matrix.TranslateX * ScaleX) + (Matrix.TranslateY * ShearX) + TranslateX;
   Matrix.ShearY     = (Matrix.ScaleX * ShearY) + (Matrix.ShearY * ScaleY);
   Matrix.ScaleY     = (Matrix.ShearX * ShearY) + (Matrix.ScaleY * ScaleY);
   Matrix.TranslateY = (Matrix.TranslateX * ShearY) + (Matrix.TranslateY * ScaleY) + TranslateY;
   Matrix.ScaleX     = t0;
   Matrix.ShearX     = t2;
   Matrix.TranslateX = t4;
}

inline void multiply_matrix(VectorMatrix &Target, const VectorMatrix &Source)
{
   multiply_values(Target, Source.ScaleX, Source.ShearY, Source.ShearX, Source.ScaleY,
      Source.TranslateX, Source.TranslateY);
}

inline void scale_matrix(VectorMatrix &Matrix, double X, double Y)
{
   Matrix.ScaleX     *= X;
   Matrix.ShearX     *= X;
   Matrix.TranslateX *= X;
   Matrix.ShearY     *= Y;
   Matrix.ScaleY     *= Y;
   Matrix.TranslateY *= Y;
}

static void rotate_matrix(VectorMatrix &Matrix, double Angle, double CenterX, double CenterY)
{
   Matrix.TranslateX -= CenterX;
   Matrix.TranslateY -= CenterY;

   double ca = cos(Angle * DEG2RAD);
   double sa = sin(Angle * DEG2RAD);
   double t0 = (Matrix.ScaleX * ca) - (Matrix.ShearY * sa);
   double t2 = (Matrix.ShearX * ca) - (Matrix.ScaleY * sa);
   double t4 = (Matrix.TranslateX * ca) - (Matrix.TranslateY * sa);
   Matrix.ShearY     = (Matrix.ScaleX * sa) + (Matrix.ShearY * ca);
   Matrix.ScaleY     = (Matrix.ShearX * sa) + (Matrix.ScaleY * ca);
   Matrix.TranslateY = (Matrix.TranslateX * sa) + (Matrix.TranslateY * ca);
   Matrix.ScaleX     = t0;
   Matrix.ShearX     = t2;
   Matrix.TranslateX = t4;

   Matrix.TranslateX += CenterX;
   Matrix.TranslateY += CenterY;
}

static ERR skew_matrix(VectorMatrix &Matrix, double X, double Y)
{
   if ((X > -90) and (X < 90)) {
      VectorMatrix skew;
      skew.ShearX = tan(X * DEG2RAD);
      multiply_matrix(Matrix, skew);
   }
   else return ERR::OutOfRange;

   if ((Y > -90) and (Y < 90)) {
      VectorMatrix skew;
      skew.ShearY = tan(Y * DEG2RAD);
      multiply_matrix(Matrix, skew);
   }
   else return ERR::OutOfRange;

   return ERR::Okay;
}

//********************************************************************************************************************

static ERR convert_simple_path(const SimpleVector *Vector, std::vector<PathCommand> &Commands)
{
   const auto &source = Vector->mPath;
   const unsigned total_vertices = source.total_vertices();

   Commands.clear();
   Commands.reserve(total_vertices);

   double current_x = 0;
   double current_y = 0;
   double start_x = 0;
   double start_y = 0;
   double control_x = 0;
   double control_y = 0;
   bool has_current = false;
   bool previous_curve = false;

   auto reflect_control = [&]() {
      if (previous_curve) return agg::point_d { (current_x * 2.0) - control_x, (current_y * 2.0) - control_y };
      else return agg::point_d { current_x, current_y };
   };

   auto append_quadratic = [&](double CtrlX, double CtrlY, double EndX, double EndY) {
      PathCommand path = {};
      path.Type = PE::QuadCurve;
      path.X = EndX;
      path.Y = EndY;
      path.AbsX = EndX;
      path.AbsY = EndY;
      path.X2 = CtrlX;
      path.Y2 = CtrlY;
      Commands.push_back(path);

      current_x = EndX;
      current_y = EndY;
      control_x = CtrlX;
      control_y = CtrlY;
      has_current = true;
      previous_curve = true;
   };

   auto append_cubic = [&](double CtrlX1, double CtrlY1, double CtrlX2, double CtrlY2, double EndX, double EndY) {
      PathCommand path = {};
      path.Type = PE::Curve;
      path.X = EndX;
      path.Y = EndY;
      path.AbsX = EndX;
      path.AbsY = EndY;
      path.X2 = CtrlX1;
      path.Y2 = CtrlY1;
      path.X3 = CtrlX2;
      path.Y3 = CtrlY2;
      Commands.push_back(path);

      current_x = EndX;
      current_y = EndY;
      control_x = CtrlX2;
      control_y = CtrlY2;
      has_current = true;
      previous_curve = true;
   };

   for (unsigned i=0; i < total_vertices; i++) {
      double x = 0;
      double y = 0;
      const unsigned cmd = source.vertex(i, &x, &y);

      if (agg::is_move_to(cmd)) {
         PathCommand path = {};
         path.Type = PE::Move;
         path.X = x;
         path.Y = y;
         path.AbsX = x;
         path.AbsY = y;
         Commands.push_back(path);
         current_x = x;
         current_y = y;
         start_x = x;
         start_y = y;
         has_current = true;
         previous_curve = false;
      }
      else if (agg::is_line_to(cmd)) {
         PathCommand path = {};
         path.Type = PE::Line;
         path.X = x;
         path.Y = y;
         path.AbsX = x;
         path.AbsY = y;
         Commands.push_back(path);
         current_x = x;
         current_y = y;
         has_current = true;
         previous_curve = false;
      }
      else if (agg::is_curve3(cmd)) {
         if (i + 1 >= total_vertices) {
            if (not has_current) return ERR::InvalidData;
            const auto control = reflect_control();
            append_quadratic(control.x, control.y, x, y);
            continue;
         }

         double end_x = 0;
         double end_y = 0;
         const unsigned end_cmd = source.vertex(i + 1, &end_x, &end_y);
         if (not agg::is_curve3(end_cmd)) {
            if (not has_current) return ERR::InvalidData;
            const auto control = reflect_control();
            append_quadratic(control.x, control.y, x, y);
            continue;
         }

         append_quadratic(x, y, end_x, end_y);
         i++;
      }
      else if (agg::is_curve4(cmd)) {
         if (i + 1 >= total_vertices) return ERR::InvalidData;

         double ctrl2_x = 0;
         double ctrl2_y = 0;
         double end_x = 0;
         double end_y = 0;
         const unsigned ctrl2_cmd = source.vertex(i + 1, &ctrl2_x, &ctrl2_y);
         if (not agg::is_curve4(ctrl2_cmd)) return ERR::InvalidData;

         if (i + 2 >= total_vertices) {
            if (not has_current) return ERR::InvalidData;
            const auto control = reflect_control();
            append_cubic(control.x, control.y, x, y, ctrl2_x, ctrl2_y);
            i++;
            continue;
         }

         const unsigned end_cmd = source.vertex(i + 2, &end_x, &end_y);
         if (not agg::is_curve4(end_cmd)) {
            if (not has_current) return ERR::InvalidData;
            const auto control = reflect_control();
            append_cubic(control.x, control.y, x, y, ctrl2_x, ctrl2_y);
            i++;
            continue;
         }

         append_cubic(x, y, ctrl2_x, ctrl2_y, end_x, end_y);
         i += 2;
      }
      else if (agg::is_close(cmd)) {
         PathCommand path = {};
         path.Type = PE::ClosePath;
         Commands.push_back(path);
         current_x = start_x;
         current_y = start_y;
         previous_curve = false;
      }
      else if (agg::is_stop(cmd) or agg::is_end_poly(cmd)) {
         previous_curve = false;
      }
      else return ERR::InvalidData;
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
ApplyPath: Applies a generated path resource to a VectorPath object.

Any path originating from ~GeneratePath(), ~GenerateEllipse() or ~GenerateRectangle() can be applied to a VectorPath
object by calling ApplyPath().  The source `Path` can then be deallocated with ~Core.FreeResource() if it is no longer
required.

This function is intended for paths that are generated or changed at run-time, where converting the path back to a
string would add unnecessary processing overhead.

-INPUT-
ptr Path: The source path to be copied.
obj(VectorPath) VectorPath: The target VectorPath object.

-ERRORS-
Okay
NullArgs
WrongClass
InvalidData

-TAGS-
copies-input, mutates-object

*********************************************************************************************************************/

ERR ApplyPath(APTR Vector, objVectorPath *VectorPath)
{
   if ((not Vector) or (not VectorPath)) return ERR::NullArgs;
   if (VectorPath->classID() != CLASSID::VECTORPATH) return ERR::WrongClass;

   std::vector<PathCommand> paths;
   if (auto error = convert_simple_path((SimpleVector *)Vector, paths); error != ERR::Okay) return error;

   auto path = (extVectorPath *)VectorPath;
   path->Commands = std::move(paths);
   path->CommandsChanged = true;
   reset_path(VectorPath);
   path->modified();

   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
ArcTo: Appends an arc command to a generated path.

This function appends an arc segment from the current point to `X`,`Y`.  The `LARGE` and `SWEEP` values in `Flags`
control which of the possible arcs is selected.

-INPUT-
ptr Path: The vector path to modify.
double RX: The horizontal radius of the arc.
double RY: The vertical radius of the arc.
double Angle: The angle of the arc, expressed in radians.
double X: The horizontal end point for the arc command.
double Y: The vertical end point for the arc command.
int(ARC) Flags: Optional flags.

-TAGS-
mutates-input

*********************************************************************************************************************/

void ArcTo(APTR Vector, double RX, double RY, double Angle, double X, double Y, ARC Flags)
{
   ((SimpleVector *)Vector)->mPath.arc_to(RX, RY, Angle, ((Flags & ARC::LARGE) != ARC::NIL) ? 1 : 0, ((Flags & ARC::SWEEP) != ARC::NIL) ? 1 : 0, X, Y);
}

/*********************************************************************************************************************

-FUNCTION-
CharWidth: Returns the rendered width of a single character.

This function returns the pixel width of a font character.  The character is specified as a Unicode value in the `Char`
parameter.  Kerning can also be returned for positioning the character against a preceding character.  Pass the
preceding character in `KChar` and a `Kerning` pointer to receive the horizontal adjustment.  If kerning information is
not required, set `KChar` to zero and `Kerning` to `NULL`.

The kerning value is the font's pair adjustment for the active style instance, scaled from font units without
rounding.  It is typically negative and is zero for pairs that the font does not kern.

For scalable fonts the width is the glyph's unhinted advance, which is fractional.  The font's glyph spacing value is
not used in calculating the character width.

-INPUT-
ptr FontHandle: The font to use for calculating the character width.
uint Char: A 32-bit unicode character.
uint KChar: A unicode character to use for calculating the font kerning (optional).
&double Kerning: The resulting kerning value (optional).

-RESULT-
double: The pixel width of the character, or `0` if `FontHandle` is `NULL`.

-TAGS-
blocking, pure-query

*********************************************************************************************************************/

double CharWidth(APTR Handle, uint32_t Char, uint32_t KChar, double *Kerning)
{
   if (not Handle) return 0;

   const std::lock_guard lock(glFontMutex);

   if (((common_font *)Handle)->type IS CF_FREETYPE) {
      auto pt = (freetype_font::ft_point *)Handle;
      FT_Activate_Size(pt->ft_size);

      auto &cache = pt->get_glyph(Char);
      if (Kerning) {
         if (KChar) *Kerning = pt->kerning(FT_Get_Char_Index(pt->font->face, KChar), cache.glyph_index);
         else *Kerning = 0;
      }
      return cache.adv_x;
   }
   else {
      if (Kerning) *Kerning = 0;
      return fnt::CharWidth(((bmp_font *)Handle)->font, Char);
   }
}

/*********************************************************************************************************************

-FUNCTION-
ClosePath: Closes the current sub-path.

This function appends a close-path command that connects the current point to the beginning of the current sub-path.

Closing a path does not terminate the path resource.  Further sub-paths can be added to the sequence, and fill rules
can then be used to control how overlapping areas are rendered.

-INPUT-
ptr Path: The vector path to modify.

-TAGS-
mutates-input

*********************************************************************************************************************/

void ClosePath(APTR Vector)
{
   ((SimpleVector *)Vector)->mPath.close_polygon();
}

/*********************************************************************************************************************

-FUNCTION-
Curve3: Appends a quadratic Bezier curve to a generated path.

This function appends a quadratic Bezier segment from the current point to `X`,`Y` using `CtrlX`,`CtrlY` as the control
point.

-INPUT-
ptr Path: The vector path to modify.
double CtrlX: Control point horizontal coordinate.
double CtrlY: Control point vertical coordinate.
double X: The horizontal end point for the curve3 command.
double Y: The vertical end point for the curve3 command.

-TAGS-
mutates-input

*********************************************************************************************************************/

void Curve3(APTR Vector, double CtrlX, double CtrlY, double X, double Y)
{
   ((SimpleVector *)Vector)->mPath.curve3(CtrlX, CtrlY, X, Y);
}

/*********************************************************************************************************************

-FUNCTION-
Curve4: Appends a cubic Bezier curve to a generated path.

This function appends a cubic Bezier segment from the current point to `X`,`Y` using two control points.

-INPUT-
ptr Path: The vector path to modify.
double CtrlX1: Control point 1 horizontal coordinate.
double CtrlY1: Control point 1 vertical coordinate.
double CtrlX2: Control point 2 horizontal coordinate.
double CtrlY2: Control point 2 vertical coordinate.
double X: The horizontal end point for the curve4 command.
double Y: The vertical end point for the curve4 command.

-TAGS-
mutates-input

*********************************************************************************************************************/

void Curve4(APTR Vector, double CtrlX1, double CtrlY1, double CtrlX2, double CtrlY2, double X, double Y)
{
   ((SimpleVector *)Vector)->mPath.curve4(CtrlX1, CtrlY1, CtrlX2, CtrlY2, X, Y);
}

/*********************************************************************************************************************

-FUNCTION-
DrawPath: Draws a generated vector path to a target bitmap.

Use DrawPath() to draw a generated path to a @Bitmap, using customised fill and stroke definitions.  This
functionality provides an effective alternative to configuring vector scenes for situations where only
simple vector shapes are required.  However, it is limited in that advanced rendering options and effects are not
available to the client.

At least one of `StrokeStyle` or `FillStyle` is required to render visible output.  Valid styles are allocated and
configured using recognised vector style objects, specifically @VectorImage, @VectorPattern and @Gradient.  If a
fill or stroke operation is not required, set the relevant parameter to `NULL`.  Stroke rendering is also disabled when
`StrokeWidth` is less than `0.001`.

-INPUT-
obj(Bitmap) Bitmap: Pointer to a target @Bitmap object.
ptr Path: The vector path to render.
double StrokeWidth: The width of the stroke.  Set to 0 if no stroke is required.
obj StrokeStyle: Pointer to a valid object for stroke definition, or `NULL` if none required.
obj FillStyle: Pointer to a valid object for fill definition, or `NULL` if none required.

-ERRORS-
Okay
NullArgs

-TAGS-
mutates-object, blocking

*********************************************************************************************************************/

ERR DrawPath(objBitmap *Bitmap, APTR Path, double StrokeWidth, OBJECTPTR StrokeStyle, OBJECTPTR FillStyle)
{
   kt::Log log(__FUNCTION__);

   if ((not Bitmap) or (not Path)) return log.warning(ERR::NullArgs);
   if (StrokeWidth < 0.001) StrokeStyle = nullptr;

   if ((not StrokeStyle) and (not FillStyle)) {
      log.traceWarning("No Stroke or Fill parameter provided.");
      return ERR::Okay;
   }

   ((SimpleVector *)Path)->DrawPath(Bitmap, StrokeWidth, StrokeStyle, FillStyle);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
DrawText: Draws a single UTF-8 string directly into a bitmap.

Draws using a font handle returned by ~GetFontHandle().  X and Y specify the first glyph's baseline origin in bitmap
pixels.  Scalable fonts preserve fractional coordinates and use the same cached outlines and kerning as @VectorText.
Missing characters use the face's missing-glyph outline; no fallback face is selected.  The string must contain no
line breaks.  An empty string draws nothing and returns an advance of zero.

FillStyle accepts the same @VectorColour, @VectorImage, @Gradient and @VectorPattern objects as ~DrawPath().
Bitmap fonts accept only @VectorColour and round the origin to whole pixels.  Drawing respects @Bitmap.Clip.
The optional Advance result includes kerning and equals ~StringWidth() for the same single-line run.

Solid scalable text reuses an LRU cache of 8-bit glyph coverage, with a shared 4 MB resident budget.  Colour,
opacity, clipping and pixel format are applied when the cached coverage is drawn.

Concurrent calls must use separate Bitmap objects.  Their pixel memory may be shared provided their Clip regions do
not overlap.  Fills that maintain rendering state, such as gradients and patterns, require separate fill objects for
concurrent calls.

-INPUT-
obj(Bitmap) Bitmap: Target bitmap.
ptr FontHandle: Font handle returned by ~GetFontHandle().
double X: Horizontal baseline origin in bitmap pixels.
double Y: Vertical baseline origin in bitmap pixels.
strview String: Single-line UTF-8 text to draw.
obj FillStyle: Fill object accepted by ~DrawPath(); bitmap fonts require @VectorColour.
&double Advance: Receives the run's advance in pixels, or NULL if not required.  Cleared on error.

-ERRORS-
Okay
NullArgs: Bitmap, FontHandle or FillStyle is NULL.
Args: Unsupported fill or font type, non-finite origin, or a run containing a line break.

-TAGS-
mutates-input, blocking, thread-safe
-END-

*********************************************************************************************************************/

ERR DrawText(objBitmap *Bitmap, APTR FontHandle, double X, double Y, const std::string_view &String,
   OBJECTPTR FillStyle, double *Advance)
{
   if (Advance) *Advance = 0;
   if ((not Bitmap) or (not FontHandle) or (not FillStyle)) return ERR::NullArgs;
   if ((not std::isfinite(X)) or (not std::isfinite(Y)) or
       (String.find_first_of("\r\n") != std::string_view::npos)) return ERR::Args;

   const auto fill_class = FillStyle->classID();
   if ((fill_class != CLASSID::VECTORCOLOUR) and (fill_class != CLASSID::VECTORIMAGE) and
       (fill_class != CLASSID::VECTORPATTERN) and (FillStyle->baseClassID() != CLASSID::GRADIENT)) {
      return ERR::Args;
   }

   if (((common_font *)FontHandle)->type IS CF_BITMAP) {
      if (fill_class != CLASSID::VECTORCOLOUR) return ERR::Args;
      const std::lock_guard lock(glFontMutex);
      auto font = ((bmp_font *)FontHandle)->font;
      auto colour = (objVectorColour *)FillStyle;
      if (auto error = font->setString(String); error != ERR::Okay) return error;
      font->Bitmap = Bitmap;
      font->X = std::round(X);
      font->Y = std::round(Y) - font->Ascent + font->Leading;
      font->Colour = RGB8(FRGB(colour->Red, colour->Green, colour->Blue, colour->Alpha));
      const double advance = fnt::StringWidth(font, String, -1);
      const auto wrap_edge = font->WrapEdge;
      font->WrapEdge = 0; // Scene text may have enabled wrapping on this shared font.
      const auto error = acDraw(font);
      font->WrapEdge = wrap_edge;
      font->Bitmap = nullptr;
      if ((error IS ERR::Okay) and Advance) *Advance = advance;
      return error;
   }
   else if (((common_font *)FontHandle)->type != CF_FREETYPE) return ERR::Args;

   if (fill_class IS CLASSID::VECTORCOLOUR) {
      double advance;
      if (draw_covered_text(Bitmap, (freetype_font::ft_point *)FontHandle, X, Y, String,
            (objVectorColour *)FillStyle, advance)) {
         if (Advance) *Advance = advance;
         return ERR::Okay;
      }
   }

   thread_local SimpleVector text;
   text.mPath.remove_all();
   text.mRaster.gamma(((freetype_font::ft_point *)FontHandle)->increase_contrast() ? small_text_gamma() : nullptr);
   double pen_x = 0;
   double pen_y = 0;
   {
      const std::lock_guard lock(glFontMutex);
      auto pt = (freetype_font::ft_point *)FontHandle;
      FT_Activate_Size(pt->ft_size);
      int prev_glyph = 0;
      for (size_t i = 0; i < String.size();) {
         uint32_t unicode;
         i += get_utf8(String, unicode, i);
         auto &glyph = pt->get_glyph(unicode);
         auto adjustment = pt->positioning(prev_glyph, glyph.glyph_index);
         pen_x += adjustment.first_advance;
         const double placement = adjustment.second_placement +
            pt->first_placement(glyph.glyph_index, String.substr(i));
         agg::trans_affine_translation transform(X + pen_x + placement, Y + pen_y);
         agg::conv_transform<agg::path_storage, agg::trans_affine> path(glyph.path, transform);
         text.mPath.concat_path(path);
         pen_x += glyph.adv_x + adjustment.second_advance;
         pen_y += glyph.adv_y;
         prev_glyph = glyph.glyph_index;
      }
   }

   if (not text.mPath.empty()) text.DrawPath(Bitmap, 0, nullptr, FillStyle);
   if (Advance) *Advance = pen_x;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
FlushMatrix: Marks a vector transform as changed after direct matrix edits.

If a vector's matrix values have been modified directly by the client, call FlushMatrix() before the next draw cycle so
the owning vector is marked for transform recalculation.

Note that if the client uses API functions to modify a !VectorMatrix, a call to FlushMatrix() is unnecessary as the
vector will have already been marked for an update.

-INPUT-
struct(*VectorMatrix) Matrix: The matrix to be flushed.

-ERRORS-
Okay
NullArgs

-TAGS-
mutates-input, mutates-object

*********************************************************************************************************************/

ERR FlushMatrix(VectorMatrix *Matrix)
{
   if (not Matrix) return kt::Log(__FUNCTION__).warning(ERR::NullArgs);

   if (Matrix->Vector) mark_dirty(Matrix->Vector, RC::TRANSFORM);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
GetFilter: Private.  Returns a precomputed image resampling filter for a given sampling method.

This function returns the weight lookup table for the sampling method in `Method`, for use when transforming bitmap
images.  `VSM::AUTO` resolves to bilinear sampling, and unrecognised values fall back to bicubic.

The `SX` and `SY` scale factors and the `Kernel` value apply only to `VSM::SINC`, `VSM::LANCZOS` and `VSM::BLACKMAN`.
For these methods, a `Kernel` of zero or less selects a radius automatically from the scale factors.  A base radius of
`3.0` is used, increasing as the image is reduced in size.  The kernel radius is clamped to the range `2.0` to `8.0`
and rounded to the nearest `0.25`.

Tables are cached per thread and are computed only once for each combination of method and kernel radius.  The
returned table remains valid for the lifetime of the calling thread and must not be freed by the caller.

-INPUT-
int(VSM) Method: The sampling method to use.
double SX: The horizontal scale factor of the transform, where `1.0` is unscaled.
double SY: The vertical scale factor of the transform, where `1.0` is unscaled.
double Kernel: The kernel radius for SINC, LANCZOS and BLACKMAN filters.  Set to zero to compute it from `SX` and `SY`.

-RESULT-
ptr: A reference to an `agg::image_filter_lut` class is returned.

-TAGS-
private, non-null-result

*********************************************************************************************************************/

APTR GetFilter(VSM Method, double SX, double SY, double Kernel)
{
   if ((Method < VSM::AUTO) or (Method > VSM::BLACKMAN) or (Method IS VSM::NEIGHBOUR)) Method = VSM::BICUBIC;

   double kernel = 0;

   if ((Method IS VSM::SINC) or (Method IS VSM::LANCZOS) or (Method IS VSM::BLACKMAN)) {
      // For auto kernel calculation, use larger kernel sizes when shrinking.  A base-level of 3.0 is used so that
      // the use of advanced filter algorithms is justified for the client.

      double k;
      if (Kernel > 0.0) k = Kernel;
      else k = 3.0 + (1.0 / svg_diag(SX, SY));

      // Quantised to 0.25 steps; visually indistinguishable and it bounds the cache size.
      kernel = std::round(std::clamp(k, 2.0, 8.0) * 4.0) * 0.25;
   }

   // LUT construction is deterministic for a given method and kernel, so tables are computed once and
   // cached.  Thread-local storage keeps the cache lock-free

   thread_local std::unordered_map<int, agg::image_filter_lut> cache;
   const int key = (int(Method) << 8) | int(kernel * 4.0);
   if (auto it = cache.find(key); it != cache.end()) return (agg::image_filter_lut *)&it->second;

   auto &filter = cache[key];
   switch(Method) {
      case VSM::AUTO:
      case VSM::BILINEAR:  filter.calculate(agg::image_filter_bilinear(), true); break;
      case VSM::BICUBIC:   filter.calculate(agg::image_filter_bicubic(), true); break;
      case VSM::SPLINE16:  filter.calculate(agg::image_filter_spline16(), true); break;
      case VSM::KAISER:    filter.calculate(agg::image_filter_kaiser(), true); break;
      case VSM::QUADRIC:   filter.calculate(agg::image_filter_quadric(), true); break;
      case VSM::GAUSSIAN:  filter.calculate(agg::image_filter_gaussian(), true); break;
      case VSM::BESSEL:    filter.calculate(agg::image_filter_bessel(), true); break;
      case VSM::MITCHELL:  filter.calculate(agg::image_filter_mitchell(), true); break;
      case VSM::SINC:      filter.calculate(agg::image_filter_sinc(kernel), true); break;
      case VSM::LANCZOS:   filter.calculate(agg::image_filter_lanczos(kernel), true); break;
      case VSM::BLACKMAN:  filter.calculate(agg::image_filter_blackman(kernel), true); break;
      default:             filter.calculate(agg::image_filter_bicubic(), true); break;
   }
   return (agg::image_filter_lut *)&filter;
}

/*********************************************************************************************************************

-FUNCTION-
GetVertex: Retrieves the next vertex from a generated path.

The coordinates of the next vertex are returned in `X` and `Y`.  The return value is the internal command value for
that vertex, or the path stop command when there are no more vertices to read.

-INPUT-
ptr Path: The vector path to query.
&double X: Pointer to a double that will receive the X coordinate value.
&double Y: Pointer to a double that will receive the Y coordinate value.

-RESULT-
int: The internal command value for the vertex will be returned.

-TAGS-
updates-seek-index

*********************************************************************************************************************/

int GetVertex(APTR Vector, double *X, double *Y)
{
   return ((SimpleVector *)Vector)->mPath.vertex(X, Y);
}

/*********************************************************************************************************************

-FUNCTION-
GenerateEllipse: Generates an elliptical path resource.

Use GenerateEllipse() to create an elliptical path suitable for passing to vector functions that receive a Path
parameter.  The path must be manually deallocated with ~Core.FreeResource() once it is no longer required.

-INPUT-
double CX: Horizontal centre point of the ellipse.
double CY: Vertical centre point of the ellipse.
double RX: Horizontal radius of the ellipse.
double RY: Vertical radius of the ellipse.
int Vertices: Optional.  If this is `3` or greater, the ellipse will be generated with exactly this many vertices.
&ptr Path: A pointer variable that will receive the resulting path.

-ERRORS-
Okay
NullArgs
CreateResource

-TAGS-
caller-owns-result, creates-resource

*********************************************************************************************************************/

ERR GenerateEllipse(double CX, double CY, double RX, double RY, int Vertices, APTR *Path)
{
   kt::Log log(__FUNCTION__);

   if (not Path) return log.warning(ERR::NullArgs);

   auto vector = new_simplevector();
   if (not vector) return log.warning(ERR::CreateResource);

   uint32_t steps;

   if (Vertices >= 3) steps = Vertices;
   else {
      const double ra = (fabs(RX) + fabs(RY)) * 0.5;
      const double da = acos(ra / (ra + 0.125)) * 2.0;
      steps = agg::uround(2.0 * agg::pi / da);
      if (steps < 3) steps = 3; // Because you need at least 3 vertices to create a shape.
   }

   const double angle_step = 2.0 * agg::pi / double(steps);
   const double cos_step = cos(angle_step);
   const double sin_step = sin(angle_step);
   double cos_angle = 1.0;
   double sin_angle = 0;

   for (uint32_t step=0; step < steps; step++) {
      const double x = CX + cos_angle * RX;
      const double y = CY + sin_angle * RY;
      if (step IS 0) vector->mPath.move_to(x, y);
      else vector->mPath.line_to(x, y);

      const double next_cos_angle = (cos_angle * cos_step) - (sin_angle * sin_step);
      sin_angle = (sin_angle * cos_step) + (cos_angle * sin_step);
      cos_angle = next_cos_angle;
   }
   vector->mPath.close_polygon();

   *Path = vector;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
GenerateRectangle: Generates a rectangular path resource.

Use GenerateRectangle() to create a rectangular path suitable for passing to vector functions that receive a Path
parameter.  The path must be manually deallocated with ~Core.FreeResource() once it is no longer required.

-INPUT-
double X: The horizontal position of the rectangle.
double Y: The vertical position of the rectangle.
double Width: The width of the rectangle.
double Height: The height of the rectangle.
&ptr Path: A pointer variable that will receive the resulting path.

-ERRORS-
Okay
NullArgs
CreateResource

-TAGS-
caller-owns-result, creates-resource

*********************************************************************************************************************/

ERR GenerateRectangle(double X, double Y, double Width, double Height, APTR *Path)
{
   kt::Log log(__FUNCTION__);

   if (not Path) return log.warning(ERR::NullArgs);

   auto vector = new_simplevector();
   if (not vector) return log.warning(ERR::CreateResource);

   vector->mPath.move_to(X, Y);
   vector->mPath.line_to(X+Width, Y);
   vector->mPath.line_to(X+Width, Y+Height);
   vector->mPath.line_to(X, Y+Height);
   vector->mPath.close_polygon();
   *Path = vector;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
GeneratePath: Generates a path resource from an SVG path command sequence.

This function generates a vector path from a sequence of coordinates and path instructions.  The resulting path can
then be passed to vector functions that receive a Path parameter.  The path must be manually
deallocated with ~Core.FreeResource() once it is no longer required.

The `Sequence` string is based on the SVG `path` element's `d` attribute.  Uppercase commands use absolute coordinates;
lowercase commands use coordinates relative to the previous command.

The following commands are supported:

<pre>
M: Move To
L: Line To
V: Vertical Line To
H: Horizontal Line To
Q: Quadratic Curve To
T: Quadratic Smooth Curve To
C: Curve To
S: Smooth Curve To
A: Arc
Z: Close Path
</pre>

Parent-edge `~` operands are a @VectorPath.Sequence extension and return InvalidValue here because this resource
has no parent layout context.  Numeric SVG paths retain their ordinary absolute and relative coordinate semantics.

If `Sequence` is empty, an empty path resource will be generated.  This path can be populated with functions such as
~MoveTo() and ~LineTo().

-INPUT-
strview Sequence: The command sequence to process.  If no sequence is specified then the path will be empty.
&ptr Path: A pointer variable that will receive the resulting path.

-ERRORS-
Okay
NullArgs
AllocMemory
InvalidValue
InvalidData
BufferOverflow

-TAGS-
caller-owns-result, creates-resource

*********************************************************************************************************************/

ERR GeneratePath(const std::string_view &Sequence, APTR *Path)
{
   if (not Path) return ERR::NullArgs;

   ERR error = ERR::Okay;

   if (Sequence.empty()) {
      auto vector = new_simplevector();
      if (vector) *Path = vector;
      else error = ERR::AllocMemory;
   }
   else {
      std::vector<PathCommand> paths;
      if (!(error = read_path(paths, Sequence, false))) {
         auto vector = new_simplevector();
         if (vector) {
            error = convert_to_aggpath(nullptr, paths, vector->mPath);
            if (error IS ERR::Okay) *Path = vector;
            else FreeResource(vector);
         }
         else error = ERR::AllocMemory;
      }
   }

   return error;
}

/*********************************************************************************************************************

-FUNCTION-
GetFontHandle: Returns a cached handle for a font family, style and size.

For a given font family, style and size, this function returns a `Handle` that can be passed to font querying
functions.

The `Style` accepts the same style names and descriptors as the @VectorText.FontStyle field, e.g. `Bold` or
`weight=Medium;width=Condensed`.  Invalid descriptors are logged and ignored rather than returning an error.  Style
strings that resolve to the same variable font coordinates, such as `weight=700` and `Bold`, return the same handle.

A complete font definition (see ~NormaliseTextStyle()) is also a valid `Style`.  Only its style keys select the font,
so a change to a key such as `fill` returns the same handle.  If `Family` is empty or `Size` is zero then the
definition's `face` and `size` are used in their place, and `ERR::Syntax` is returned if the definition is malformed.

The handle is deterministic and permanent, remaining valid for the lifetime of the program.

-INPUT-
strview Family: The name of the font family to access.  If empty, the `face` key of a font definition in `Style` is used.
strview Style: The preferred style name, style descriptors or a font definition.  Use `Regular` or `NULL` for the default.
int Weight: Equivalent to CSS font-weight, from 1 to 1000; a value of 400 or 0 is treated as unset.  A `weight` descriptor in the `Style` takes precedence.
int Size: The em size of the font in pixels, equivalent to the VectorText FontSize.  Use `pt * 96 / 72` to convert from points.  If zero, the `size` key of a font definition in `Style` is used.
&ptr Handle: The resulting font handle is returned here.

-ERRORS-
Okay
Args
AccessObject
AllocMemory
CreateObject
Failed
File
ResolvePath
Search
Syntax: `Family` or `Size` is unset and `Style` is a malformed font definition.

-TAGS-
api-owns-result, non-null-result, blocking
-END-

*********************************************************************************************************************/

ERR GetFontHandle(const std::string_view &Family, const std::string_view &Style, int Weight, int Size, APTR *Handle)
{
   kt::Log log(__FUNCTION__);

   std::string_view family(Family);
   font_def def;

   if ((family.empty() or (Size IS 0)) and kt::font_traits::is_descriptor_string(Style)) {
      if (auto error = parse_font_def(log, Style, def); error != ERR::Okay) return log.warning(error);
      if (family.empty() and def.face) family = *def.face;
      if ((Size IS 0) and def.size) Size = int(std::lround(def.size->pixels(0)));
   }

   if (Size < 1) return log.warning(ERR::Args);

   common_font *handle;
   if (auto error = get_font(log, family, Style.empty() ? "Regular" : Style, Weight, Size, &handle); !error) {
      *Handle = handle;
      return ERR::Okay;
   }
   else return error;
}

/*********************************************************************************************************************

-FUNCTION-
NormaliseTextStyle: Validates a font definition and returns its canonical form.

A font definition is a single-line string of `key=value` pairs that describes a complete font selection, such as
`face=Noto Sans; size=15px; weight=650; fill=#1d2433`.  The keys are listed in the Font Definitions manual.

The result contains the declared keys only, in a fixed order and with normalised values.  Definitions that are
equivalent therefore produce identical strings, which allows a change to be detected by comparing them.  Later keys
replace earlier ones, so a partial override is applied by appending it to a definition and normalising the result.

Unknown keys are logged and skipped so that a definition saved by a newer build remains readable.  A malformed value
for a known key fails the whole definition.

-INPUT-
strview String: The font definition.
^&string Result: The canonical form of the definition.

-ERRORS-
Okay
NullArgs
Syntax: A known key has a malformed value.

-TAGS-
thread-safe
-END-

*********************************************************************************************************************/

ERR NormaliseTextStyle(const std::string_view &String, std::string *Result)
{
   kt::Log log(__FUNCTION__);

   if (not Result) return log.warning(ERR::NullArgs);

   font_def def;
   if (auto error = parse_font_def(log, String, def); error != ERR::Okay) return log.warning(error);
   *Result = def.serialise();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
ReadTextStyle: Returns the keys and normalised values of a font definition.

ReadTextStyle() validates a font definition in the same way as ~NormaliseTextStyle() and returns its declared keys, by
their canonical names, with their normalised values.  Keys that are not declared are absent from the result.  Tiri
clients receive the result as a table.

The result is owned by the function and is valid until the next call to ReadTextStyle() on the same thread.  C++
clients should cast the result to `KEYVALUE *`.

-INPUT-
strview String: The font definition.
&struct(*KeyValue) Result: Receives a pointer to the key-value map.

-ERRORS-
Okay
NullArgs
Syntax: A known key has a malformed value.

-TAGS-
api-owns-result, thread-safe
-END-

*********************************************************************************************************************/

ERR ReadTextStyle(const std::string_view &String, KeyValue **Result)
{
   kt::Log log(__FUNCTION__);

   if (not Result) return log.warning(ERR::NullArgs);
   *Result = nullptr;

   font_def def;
   if (auto error = parse_font_def(log, String, def); error != ERR::Okay) return log.warning(error);

   static thread_local KEYVALUE tlEntries;
   tlEntries.clear();
   for (auto & [ key, value ] : def.entries()) tlEntries[key] = value;
   *Result = (KeyValue *)&tlEntries;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
GetFontMetrics: Returns display metrics for a font handle.

Call GetFontMetrics() to retrieve the font height, line spacing, ascent and descent values for a font handle.  The
values are measured in the same pixel units as the `Size` given to ~GetFontHandle(), and do not account for the
display density.

-INPUT-
ptr Handle: A font handle obtained from ~GetFontHandle().
struct(*FontMetrics) Info: The font metrics for the `Handle` will be stored here.

-ERRORS-
Okay
NullArgs

-TAGS-
mutates-input, pure-query
-END-

*********************************************************************************************************************/

ERR GetFontMetrics(APTR Handle, struct FontMetrics *Metrics)
{
   if ((not Handle) or (not Metrics)) return ERR::NullArgs;

   if (((common_font *)Handle)->type IS CF_FREETYPE) {
      auto pt = (freetype_font::ft_point *)Handle;
      Metrics->Height      = pt->height;
      Metrics->LineSpacing = pt->line_spacing;
      Metrics->Ascent      = pt->ascent;
      Metrics->Descent     = pt->descent;
      return ERR::Okay;
   }
   else {
      auto font = ((bmp_font *)Handle)->font;
      Metrics->Height      = font->MaxHeight;
      Metrics->LineSpacing = font->LineSpacing;
      Metrics->Ascent      = font->Ascent;
      Metrics->Descent     = std::max(0, font->MaxHeight - font->Ascent);
      return ERR::Okay;
   }
}

/*********************************************************************************************************************

-FUNCTION-
GetFontFeatures: Lists the OpenType features that VectorText can apply for a font.

GetFontFeatures() returns the OpenType layout features of a font that have an effect when the font is drawn by
@VectorText, as a sorted, comma-separated list of tags such as `calt,ccmp,kern,liga,mark,tnum`.  The tags are
suitable for the `features` key of a font definition (see ~NormaliseTextStyle()), and can be used to offer only the
features that a font supports, as the font dialog does.

A substitution feature is listed if the font's Latin, Greek or Cyrillic script, or its default script, references
it in the default language system and at least one of its lookups is of a supported type.  Features that are only
defined for other scripts, or that use unsupported lookups such as reverse chaining substitution, are not listed.
`mark` is listed if the font provides mark-to-base positioning, and `kern` if it provides pair kerning that has not
been disabled in the font configuration.  The list therefore includes the features that are applied by default, such
as `liga` and `ccmp`, if the font defines them.

The features are a property of the font file, so every size and variable instance of a face returns the same list.
A bitmap font returns an empty string.

-INPUT-
ptr Handle: A font handle obtained from ~GetFontHandle().
^&string Result: The comma-separated feature tags.

-ERRORS-
Okay
NullArgs

-TAGS-
pure-query, thread-safe
-END-

*********************************************************************************************************************/

ERR GetFontFeatures(APTR Handle, std::string *Result)
{
   if ((not Handle) or (not Result)) return ERR::NullArgs;

   Result->clear();
   if (((common_font *)Handle)->type != CF_FREETYPE) return ERR::Okay;

   const std::lock_guard lock(glFontMutex);

   auto pt = (freetype_font::ft_point *)Handle;
   auto font = pt->font;
   static constexpr uint32_t SCRIPTS[] = {
      ot_reader::tag('l','a','t','n'), ot_reader::tag('g','r','e','k'), ot_reader::tag('c','y','r','l')
   };

   std::vector<uint32_t> tags;
   font->get_gsub().feature_tags(SCRIPTS, tags);
   auto &gpos = font->get_gpos();
   if (gpos.marks_enabled()) tags.push_back(ot_reader::tag('m','a','r','k'));
   if (pt->kerning_enabled and (gpos.enabled() or FT_HAS_KERNING(font->face))) {
      tags.push_back(ot_reader::tag('k','e','r','n'));
   }

   std::vector<std::string> names;
   for (auto tag : tags) {
      std::string name = { char(tag>>24), char((tag>>16) & 0xff), char((tag>>8) & 0xff), char(tag & 0xff) };
      if (std::ranges::find(names, name) IS names.end()) names.push_back(std::move(name));
   }
   std::ranges::sort(names);
   for (auto &name : names) {
      if (not Result->empty()) Result->push_back(',');
      Result->append(name);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
SetFontHinting: Overrides the hinting mode of a scalable font family.

SetFontHinting() changes the hinting mode that is applied when glyphs are loaded from a scalable font family.  It is
intended for diagnostics and for tuning the `Hinting` option of a font's configuration, as the change applies to
every user of the family in the process.

The `Hint` value is a `HINT` constant from the Font module.  `HINT::NORMAL` gives preference to the hinting
instructions in the font, `HINT::LIGHT` imposes the light FreeType auto-hinter, and `HINT::INTERNAL` imposes the
normal FreeType auto-hinter.  Set `Hint` to zero to remove the override and revert to the font's configured
`Hinting` option.

The override persists for the lifetime of the process and also applies to the family if it is loaded later.  Glyph
caches for the family are cleared so that new font handles and text layouts reflect the change.  Existing
@VectorText objects keep their current layout until they are next laid out, e.g. after a change to their
@VectorText.String.  Bitmap fonts are not affected.

-INPUT-
strview Family: The name of the font family.  Aliases are resolved to the family that they refer to.
int Hint: A `HINT` value, or zero to restore the configured hinting.

-ERRORS-
Okay
Args: `Hint` is not a valid `HINT` value.
Search: The `Family` is not recognised.

-TAGS-
blocking, idempotent, thread-safe
-END-

*********************************************************************************************************************/

ERR SetFontHinting(const std::string_view &Family, int Hint)
{
   kt::Log log(__FUNCTION__);

   if ((Hint < int(HINT::NIL)) or (Hint > int(HINT::LIGHT))) return log.warning(ERR::Args);

   std::string_view name;
   if (fnt::ResolveFamilyName(Family, &name, nullptr) != ERR::Okay) return log.warning(ERR::Search);

   log.branch("%.*s: %d", int(name.size()), name.data(), Hint);

   const std::lock_guard lock{glFontMutex};

   const auto family_hash = strihash(name);
   if (Hint IS int(HINT::NIL)) glHintOverrides.erase(family_hash);
   else glHintOverrides[family_hash] = HINT(Hint);

   for (auto & [key, font] : glFreetypeFonts) {
      if (font->family_hash != family_hash) continue;
      font->set_hinting(HINT(Hint));
      font->clear_glyphs();
   }

   glTextCoverageCache.clear(); // Coverage keys do not identify the hinting mode
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
TracePath: Calls a function for each traced coordinate in a generated path.

Any generated path can be traced by calling this function.  Tracing allows the caller to follow the `Path`
point-by-point as it would be rendered with a stroke.  The `Callback` function signature is
`ERR Function(*Path, INT Index, INT Command, DOUBLE X, DOUBLE Y, *Meta)`.

The `Index` is an incrementing counter for each plotted point.  The `Command` value identifies the internal path
command, and `X`,`Y` are the traced coordinates.

If the `Callback` returns `ERR::Terminate`, processing stops and the function returns immediately.

-INPUT-
ptr Path:      The vector path to trace.
ptr(func) Callback: A function to call with the path coordinates.
double Scale:  Set to 1.0 (recommended) to trace the path at a scale of 1 to 1.

-ERRORS-
Okay
NullArgs
Function
Terminate

-TAGS-
callback-inlines, updates-seek-index

*********************************************************************************************************************/

ERR TracePath(APTR Path, FUNCTION *Callback, double Scale)
{
   auto consume_callback = kt::Defer([&]() {
      if (Callback) Callback->consume();
   });

   if ((not Path) or (not Callback)) return ERR::NullArgs;

   auto vector = (SimpleVector *)Path;
   auto &path = vector->mPath;
   path.rewind(0);
   path.approximation_scale(Scale);

   double x, y;
   int cmd = -1;
   int index = 0;

   if (Callback->isC()) {
      auto routine = ((ERR (*)(SimpleVector *, int, int, double, double, APTR))(Callback->Routine));

      kt::SwitchContext context(ParentContext());

      do {
         cmd = path.vertex(&x, &y);
         if (agg::is_vertex(cmd)) {
            if (routine(vector, index++, cmd, x, y, Callback->Meta) IS ERR::Terminate) {
               return ERR::Okay;
            }
         }
      } while (cmd != agg::path_cmd_stop);
   }
   else if (Callback->isScript()) {
      std::array<ScriptArg, 5> args {{
         { "Path",    Path },
         { "Index",   int(0) },
         { "Command", int(0) },
         { "X",       double(0) },
         { "Y",       double(0) }
      }};
      args[0].Address = Path;

      ERR result;
      do {
         cmd = path.vertex(&x, &y);
         if (agg::is_vertex(cmd)) {
            args[1].Int = index++;
            args[2].Int = cmd;
            args[3].Double = x;
            args[4].Double = y;
            if (sc::Call(*Callback, args, result) != ERR::Okay) return ERR::Function;
            if (result IS ERR::Terminate) return ERR::Okay;
         }
      } while (cmd != agg::path_cmd_stop);
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
LineTo: Appends a line segment to a generated path.

This function appends a straight line from the current point to `X`,`Y`.

-INPUT-
ptr Path: The vector path to modify.
double X: The line end point on the horizontal plane.
double Y: The line end point on the vertical plane.

-TAGS-
mutates-input

*********************************************************************************************************************/

void LineTo(APTR Vector, double X, double Y)
{
   ((SimpleVector *)Vector)->mPath.line_to(X, Y);
}

/*********************************************************************************************************************

-FUNCTION-
MoveTo: Moves the current point in a generated path.

This function appends a move command.  The current point is moved to `X`,`Y` without drawing a line.

-INPUT-
ptr Path: The vector path to modify.
double X: The horizontal end point for the command.
double Y: The vertical end point for the command.

-TAGS-
mutates-input

*********************************************************************************************************************/

void MoveTo(APTR Vector, double X, double Y)
{
   ((SimpleVector *)Vector)->mPath.move_to(X, Y);
}

/*********************************************************************************************************************

-FUNCTION-
Multiply: Multiplies a matrix by explicit affine transform values.

This function multiplies the target !VectorMatrix by the supplied affine transform values.

-INPUT-
struct(*VectorMatrix) Matrix: The target transformation matrix.
double ScaleX: Matrix value A.
double ShearY: Matrix value B.
double ShearX: Matrix value C.
double ScaleY: Matrix value D.
double TranslateX: Matrix value E.
double TranslateY: Matrix value F.

-ERRORS-
Okay
NullArgs

-TAGS-
mutates-input, mutates-object
-END-

*********************************************************************************************************************/

ERR Multiply(VectorMatrix *Matrix, double ScaleX, double ShearY, double ShearX, double ScaleY,
   double TranslateX, double TranslateY)
{
   if (not Matrix) return kt::Log(__FUNCTION__).warning(ERR::NullArgs);

   multiply_values(*Matrix, ScaleX, ShearY, ShearX, ScaleY, TranslateX, TranslateY);
   mark_matrix_dirty(Matrix);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
MultiplyMatrix: Multiplies a target matrix by a source matrix.

This function multiplies `Target` by `Source` and stores the result in `Target`.

-INPUT-
struct(*VectorMatrix) Target: The target transformation matrix.
struct(*VectorMatrix) Source: The source transformation matrix.

-ERRORS-
Okay
NullArgs

-TAGS-
mutates-input, mutates-object
-END-

*********************************************************************************************************************/

ERR MultiplyMatrix(VectorMatrix *Target, VectorMatrix *Source)
{
   if ((not Target) or (not Source)) return kt::Log(__FUNCTION__).warning(ERR::NullArgs);

   multiply_matrix(*Target, *Source);
   mark_matrix_dirty(Target);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
ParseTransform: Parses an SVG transform string and applies it to a matrix.

This function parses a sequence of SVG transform instructions and applies them to a matrix.

The string must be written using SVG transform attribute syntax.  For example, `skewX(20) rotate(45 50 50)` is valid.
Transform instructions are applied in reverse order, as required by the SVG transform model.  Unsupported transform
text is skipped.

Any existing values in `Matrix` are reset before the parsed transforms are applied.  If existing matrix values need to
be retained, parse into a separate matrix and use ~MultiplyMatrix() to combine the result.

-INPUT-
struct(*VectorMatrix) Matrix: The target transformation matrix.
strview Transform: The transform to apply, expressed as a string instruction.

-ERRORS-
Okay
NullArgs

-TAGS-
mutates-input, mutates-object
-END-

*********************************************************************************************************************/

ERR ParseTransform(VectorMatrix *Matrix, const std::string_view &Transform)
{
   if (not Matrix) return kt::Log(__FUNCTION__).warning(ERR::NullArgs);

   enum { M_MUL, M_TRANSLATE, M_ROTATE, M_SCALE, M_SKEW };
   class cmd {
      public:
      int8_t type;
      double sx, sy, shx, shy, tx, ty;
      double angle;
      cmd(int8_t pType) : type(pType), sx(0), sy(0), shx(0), shy(0), tx(0), ty(0), angle(0) {};
   };

   std::vector<cmd> list;
   list.reserve(4);

   std::string_view str(Transform);
   while (not str.empty()) {
      if ((str.front() >= 'a') and (str.front() <= 'z')) {
         if (str.starts_with("matrix")) {
            cmd m(M_MUL);
            str.remove_prefix(6);
            read_numseq(str, { &m.sx, &m.shy, &m.shx, &m.sy, &m.tx, &m.ty });
            list.push_back(std::move(m));
         }
         else if (str.starts_with("translate")) {
            cmd m(M_TRANSLATE);
            str.remove_prefix(9);
            next_value(str);
            read_transform_unit(str, m.tx);
            next_value(str);
            read_transform_unit(str, m.ty);
            list.push_back(std::move(m));
         }
         else if (str.starts_with("rotate")) {
            cmd m(M_ROTATE);
            str.remove_prefix(6);
            read_numseq(str, { &m.angle, &m.tx, &m.ty });
            list.push_back(std::move(m));
         }
         else if (str.starts_with("scale")) {
            cmd m(M_SCALE);
            m.tx = 1.0;
            m.ty = DBL_EPSILON;
            str.remove_prefix(5);
            read_numseq(str, { &m.tx, &m.ty });
            if (m.ty IS DBL_EPSILON) m.ty = m.tx;
            list.push_back(std::move(m));
         }
         else if (str.starts_with("skewX")) {
            cmd m(M_SKEW);
            m.ty = 0;
            str.remove_prefix(5);
            read_numseq(str, { &m.tx });
            list.push_back(std::move(m));
         }
         else if (str.starts_with("skewY")) {
            cmd m(M_SKEW);
            m.tx = 0;
            str.remove_prefix(5);
            read_numseq(str, { &m.ty });
            list.push_back(std::move(m));
         }
         else str.remove_prefix(1);
      }
      else str.remove_prefix(1);
   }

   Matrix->ScaleX = 1.0;
   Matrix->ShearY = 0;
   Matrix->ShearX = 0;
   Matrix->ScaleY = 1.0;
   Matrix->TranslateX = 0;
   Matrix->TranslateY = 0;

   for (auto it = list.rbegin(); it != list.rend(); it++) {
      const auto &m = *it;
      switch (m.type) {
         case M_MUL:
            multiply_values(*Matrix, m.sx, m.shy, m.shx, m.sy, m.tx, m.ty);
            break;

         case M_TRANSLATE:
            Matrix->TranslateX += m.tx;
            Matrix->TranslateY += m.ty;
            break;

         case M_ROTATE:
            rotate_matrix(*Matrix, m.angle, m.tx, m.ty);
            break;

         case M_SCALE:
            scale_matrix(*Matrix, m.tx, m.ty);
            break;

         case M_SKEW:
            skew_matrix(*Matrix, m.tx, m.ty);
            break;
      }
   }

   mark_matrix_dirty(Matrix);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
ResetMatrix: Resets a transformation matrix to the identity transform.

Call ResetMatrix() to clear all scaling, skewing, rotation and translation from a !VectorMatrix.

-INPUT-
struct(*VectorMatrix) Matrix: The target transformation matrix.

-ERRORS-
Okay
NullArgs

-TAGS-
mutates-input, mutates-object

*********************************************************************************************************************/

ERR ResetMatrix(VectorMatrix *Matrix)
{
   if (not Matrix) return kt::Log(__FUNCTION__).warning(ERR::NullArgs);

   Matrix->ScaleX     = 1.0;
   Matrix->ScaleY     = 1.0;
   Matrix->ShearX     = 0;
   Matrix->ShearY     = 0;
   Matrix->TranslateX = 0;
   Matrix->TranslateY = 0;

   if (Matrix->Vector) mark_dirty(Matrix->Vector, RC::TRANSFORM);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
RewindPath: Resets path iteration to the first vertex.

Rewinding a path resets its internal vertex iterator to the first vertex.  The next call to ~GetVertex() will read from
the start of the path.

If the referenced `Path` is empty, this function does nothing.

-INPUT-
ptr Path: The vector path to rewind.

-TAGS-
updates-seek-index

*********************************************************************************************************************/

void RewindPath(APTR Vector)
{
   if (Vector) ((SimpleVector *)Vector)->mPath.rewind(0);
}

/*********************************************************************************************************************

-FUNCTION-
Rotate: Applies a rotation transform to a matrix.

This function rotates a matrix by `Angle` degrees.  Rotation occurs around `(0, 0)` unless `CenterX` and `CenterY`
specify another centre point.

-INPUT-
struct(*VectorMatrix) Matrix: The target transformation matrix.
double Angle: Angle of rotation, in degrees.
double CenterX: Centre of rotation on the horizontal axis.
double CenterY: Centre of rotation on the vertical axis.

-ERRORS-
Okay
NullArgs

-TAGS-
mutates-input, mutates-object

*********************************************************************************************************************/

ERR Rotate(VectorMatrix *Matrix, double Angle, double CenterX, double CenterY)
{
   if (not Matrix) {
      kt::Log log(__FUNCTION__);
      return log.warning(ERR::NullArgs);
   }

   rotate_matrix(*Matrix, Angle, CenterX, CenterY);
   mark_matrix_dirty(Matrix);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
Scale: Applies a scale transform to a matrix.

This function scales a matrix on the x and y axes.  Values less than `1.0` shrink the affected vector path, while
values greater than `1.0` enlarge it.

Scaling is relative to position `(0, 0)`.  If the width and height of the vector path needs to be transformed without
affecting its top-left position, the client must translate the path to `(0, 0)` around its centre point.  The path
should then be scaled before being transformed back to its original top-left coordinate.

The scale operation can also be used to flip a vector path if negative values are used.  For instance, a value of
`-1.0` on the x axis results in a `1:1` horizontal flip.

-INPUT-
struct(*VectorMatrix) Matrix: The target transformation matrix.
double X: The scale factor on the x-axis.
double Y: The scale factor on the y-axis.

-ERRORS-
Okay
NullArgs

-TAGS-
mutates-input, mutates-object

*********************************************************************************************************************/

ERR Scale(VectorMatrix *Matrix, double X, double Y)
{
   if (not Matrix) return kt::Log(__FUNCTION__).warning(ERR::NullArgs);

   scale_matrix(*Matrix, X, Y);
   mark_matrix_dirty(Matrix);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
Skew: Applies a skew transform to a matrix.

The Skew function applies a skew transformation to the horizontal and/or vertical axis of the matrix.  Valid `X` and
`Y` values are in the range `-90 < Angle < 90`.

If `X` is valid and `Y` is outside the valid range, the horizontal skew is applied before `ERR::OutOfRange` is
returned.

-INPUT-
struct(*VectorMatrix) Matrix: The target transformation matrix.
double X: The angle to skew along the horizontal.
double Y: The angle to skew along the vertical.

-ERRORS-
Okay
NullArgs
OutOfRange: At least one of the angles is out of the allowable range.

-TAGS-
mutates-input, mutates-object
-END-

*********************************************************************************************************************/

ERR Skew(VectorMatrix *Matrix, double X, double Y)
{
   kt::Log log(__FUNCTION__);

   if (not Matrix) return log.warning(ERR::NullArgs);

   if (auto error = skew_matrix(*Matrix, X, Y); !error) {
      mark_matrix_dirty(Matrix);
      return ERR::Okay;
   }
   else {
      if ((X > -90) and (X < 90)) mark_matrix_dirty(Matrix);
      return log.warning(error);
   }
}

/*********************************************************************************************************************

-FUNCTION-
Smooth3: Appends a smooth quadratic Bezier curve to a generated path.

This function appends a quadratic Bezier segment from the current point to `X`,`Y`.  The control point is reflected
from the previous curve command.

-INPUT-
ptr Path: The vector path to modify.
double X: The horizontal end point for the smooth3 command.
double Y: The vertical end point for the smooth3 command.

-TAGS-
mutates-input

*********************************************************************************************************************/

void Smooth3(APTR Vector, double X, double Y)
{
   if (not Vector) return;
   ((SimpleVector *)Vector)->mPath.curve3(X, Y);
}

/*********************************************************************************************************************

-FUNCTION-
Smooth4: Appends a smooth cubic Bezier curve to a generated path.

This function appends a cubic Bezier segment from the current point to `X`,`Y`.  The previous curve command supplies
the reflected first control point, and `CtrlX`,`CtrlY` supply the second control point.

-INPUT-
ptr Path: The vector path to modify.
double CtrlX: Control point horizontal coordinate.
double CtrlY: Control point vertical coordinate.
double X: The horizontal end point for the smooth4 instruction.
double Y: The vertical end point for the smooth4 instruction.

-TAGS-
mutates-input

*********************************************************************************************************************/

void Smooth4(APTR Vector, double CtrlX, double CtrlY, double X, double Y)
{
   if (not Vector) return;
   ((SimpleVector *)Vector)->mPath.curve4(CtrlX, CtrlY, X, Y);
}

/*********************************************************************************************************************

-FUNCTION-
StringWidth: Calculates the rendered width of a UTF-8 string.

This function calculates the pixel width of `String` for a known font.  Line-feeds are treated as line breaks, so for
multi-line strings the width of the longest line is returned.

For scalable fonts, the pair kerning defined by the font is included when computing the distance between glyphs.  The
result is fractional because the glyph advances and kerning are scaled from font units without rounding.  Kerning does
not apply across a line-feed.  Fonts that have `Kerning = No` in `fonts:options.cfg` are not kerned.

-INPUT-
ptr FontHandle: A font handle obtained from ~GetFontHandle().
strview String: Pointer to a null-terminated string.
int Chars: Maximum number of bytes to process from `String`.  Set to `-1` for the full string.

-RESULT-
double: The pixel width of the string, or `0` if `FontHandle` or `String` is `NULL`.

-TAGS-
blocking, pure-query
-END-

*********************************************************************************************************************/

double StringWidth(APTR Handle, const std::string_view &String, int Chars)
{
   kt::Log log(__FUNCTION__);

   if ((not Handle) or (String.empty())) { log.warning(ERR::NullArgs); return 0; }

   const std::lock_guard lock(glFontMutex);

   if (((common_font *)Handle)->type IS CF_FREETYPE) {
      auto pt = (freetype_font::ft_point *)Handle;
      FT_Activate_Size(pt->ft_size);

      if (Chars IS -1) Chars = 0x7fffffff;

      double len     = 0;
      double widest  = 0;
      int prev_glyph = 0;
      int i = 0;
      const size_t end = std::min(size_t(Chars), String.size());
      const auto limited_string = String.substr(0, end);
      while (i < std::ssize(limited_string)) {
         if (limited_string[i] IS '\n') {
            if (widest < len) widest = len;
            len = 0;
            prev_glyph = 0; // Kerning does not apply across lines
            i++;
         }
         else {
            uint32_t unicode;
            auto charlen = get_utf8(limited_string, unicode, i);
            auto &glyph  = pt->get_glyph(unicode);
            len += glyph.adv_x + pt->kerning(prev_glyph, glyph.glyph_index);
            prev_glyph = glyph.glyph_index;
            i += charlen;
         }
      }

      if (widest > len) return widest;
      else return len;
   }
   else return fnt::StringWidth(((bmp_font *)Handle)->font, String, Chars);
}

/*********************************************************************************************************************

-FUNCTION-
Translate: Applies a translation transform to a matrix.

This function adds the supplied x and y offsets to the matrix translation values.

-INPUT-
struct(*VectorMatrix) Matrix: The target transformation matrix.
double X: Translation along the x-axis.
double Y: Translation along the y-axis.

-ERRORS-
Okay
NullArgs

-TAGS-
mutates-input, mutates-object
-END-

*********************************************************************************************************************/

ERR Translate(VectorMatrix *Matrix, double X, double Y)
{
   if (not Matrix) {
      kt::Log log(__FUNCTION__);
      return log.warning(ERR::NullArgs);
   }

   Matrix->TranslateX += X;
   Matrix->TranslateY += Y;

   if (Matrix->Vector) mark_dirty(Matrix->Vector, RC::TRANSFORM);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FUNCTION-
TranslatePath: Translates every vertex in a generated path.

This function offsets all vertices in `Path` by `X`,`Y`.  If `Path` is `NULL`, the call is ignored.

-INPUT-
ptr Path: Pointer to a generated path.
double X: Horizontal offset.
double Y: Vertical offset.

-TAGS-
mutates-input

-END-

*********************************************************************************************************************/

void TranslatePath(APTR Vector, double X, double Y)
{
   if (not Vector) return;
   ((SimpleVector *)Vector)->mPath.translate_all_paths(X, Y);
}

#include "vector_readpainter.cpp"

} // namespace

//********************************************************************************************************************

#include "module_def.c"

//********************************************************************************************************************

ERR MODOpen(OBJECTPTR Module)
{
   ((objModule *)Module)->setFunctionList(glFunctions);
   return ERR::Okay;
}
