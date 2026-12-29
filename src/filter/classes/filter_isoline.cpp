/*********************************************************************************************************************

-CLASS-
IsoLineFX: Draws vector contour lines and filled iso-bands from a scalar field.

IsoLineFX traces the scalar field in @FilterEffect.Input at one or more levels and draws the resulting contours as
anti-aliased vector geometry.  Unlike a threshold ramp from @GradientMapFX, whose bands grow thin where the field is
steep and wide where it is flat, the contour lines drawn by IsoLineFX keep a constant width, can be dashed and can be
filled as clean, nested regions.

The input is normally a floating-point scalar field, such as the output of @ContourFX, @TurbulenceFX or @MathFX in a
scalar output mode.  For a colour input, #Channel selects the component that supplies the field.

Levels are listed explicitly in #Levels, or are generated as #Count evenly spaced values between #LevelMin and
#LevelMax.  #Mode selects whether each level is stroked as a contour line, filled as the region where the field is at
or above the level, or both.  Contour lines are drawn with #StrokeWidth, #DashArray, #LineCap and #LineJoin, which are
measured in @VectorFilter.PrimitiveUnits.  Colours can be fixed with #StrokeColour and #FillColour, or vary by level
through #ColourMap or #Stops.  The result is drawn over #BackgroundColour.

Contours are traced with Marching Squares on the pixel centres of the field, with saddle points resolved by the
asymptotic decider. #Tolerance controls polyline simplification, and positive #Smoothness fits cubic Bezier curves
before they are drawn. The whole field is traced on every draw, so contours, fills and dash patterns do not move
between partial redraws.

-END-

*********************************************************************************************************************/

#include "marching_squares.h"
#include "filter_derivatives.h"
#include "filter_colour_ramp.h"

#include "agg_conv_curve.h"

// The total number of contour vertices that a draw can trace, over all levels and both passes.

static constexpr size_t ISOLINE_MAX_VERTICES = 2'000'000;
static constexpr size_t ISOLINE_MAX_LEVELS = 256;
static constexpr size_t ISOLINE_MAX_DASHES = 32; // AGG capacity, including repetition of odd-length patterns.

class extIsoLineFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::ISOLINEFX;
   static constexpr CSTRING CLASS_NAME = "IsoLineFX";
   using create = kt::Create<extIsoLineFX>;

   // Exported fields follow the order of the field table.  Eight-byte fields precede four-byte fields.
   std::string ColourMap;
   kt::vector<GradientStop> Stops;
   Unit StrokeWidth = Unit(1.0);
   Unit DashOffset = Unit(0.0);
   double LevelMin = 0.0;
   double LevelMax = 1.0;
   double MiterLimit = 4.0;
   double Tolerance = 0.25;
   double Smoothness = 0.0;
   FRGB StrokeColour = { 0, 0, 0, 1 };
   FRGB FillColour = { 0, 0, 0, 0 };
   FRGB BackgroundColour = { 0, 0, 0, 0 };
   int Count = 5;
   ILM Mode = ILM::STROKE;
   MCH Channel = MCH::LUMINANCE;
   VLC LineCap = VLC::ROUND;
   VLJ LineJoin = VLJ::ROUND;

   // Private state starts here.

   std::vector<double> Levels;
   std::vector<double> DashArray;
   std::unique_ptr<GradientColours> Colours;

   extIsoLineFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) { }

   // Every pixel can depend on any part of the field, so the whole input is traced on every draw.

   filter_sampling sampling() const {
      return { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED, filter_sampling::UNBOUNDED, true };
   }

   // Returns the explicit levels, or Count levels at the centres of equal divisions of [LevelMin, LevelMax].

   ERR resolve_levels(std::vector<double> &Output) const {
      if (not Levels.empty()) {
         Output = Levels;
         return ERR::Okay;
      }

      if ((LevelMin IS LevelMax) and (Count > 1)) return ERR::InvalidValue;
      Output.clear();
      Output.reserve(Count);
      for (int i = 0; i < Count; i++) {
         Output.push_back(LevelMin + (double(i) + 0.5) / double(Count) * (LevelMax - LevelMin));
      }
      return ERR::Okay;
   }
};

//********************************************************************************************************************
// A straight colour in the working colour space, and a premultiplied pixel of the composition buffer.

struct isoline_colour {
   float Red = 0, Green = 0, Blue = 0, Alpha = 0;
};

struct isoline_pixel {
   float Red, Green, Blue, Alpha;
};

static isoline_colour isoline_working(double Red, double Green, double Blue, double Alpha, bool Linear)
{
   const auto working = [Linear](double Value) { return float(Linear ? filter_srgb_to_linear(Value) : Value); };
   return { working(Red), working(Green), working(Blue), float(std::clamp(Alpha, 0.0, 1.0)) };
}

static isoline_colour isoline_working(const FRGB &Colour, bool Linear)
{
   return isoline_working(Colour.Red, Colour.Green, Colour.Blue, Colour.Alpha, Linear);
}

//********************************************************************************************************************
// Composites anti-aliased coverage onto a premultiplied float buffer that covers Clip.  Layers are blended with
// source-over in the working colour space, so that quantisation does not accumulate between levels.

struct isoline_canvas {
   isoline_pixel *Pixels;
   TClipRectangle<int> Clip;
   agg::rasterizer_scanline_aa<> Raster;
   agg::scanline_u8 Scanline;

   template <class VertexSource> void paint(VertexSource &Path, const isoline_colour &Colour) {
      if (Colour.Alpha <= 0) return;

      Raster.reset();
      Raster.filling_rule(agg::fill_non_zero);
      Raster.clip_box(Clip.left, Clip.top, Clip.right, Clip.bottom);
      Raster.add_path(Path);
      if (not Raster.rewind_scanlines()) return;

      const int width = Clip.width();
      Scanline.reset(Raster.min_x(), Raster.max_x());
      while (Raster.sweep_scanline(Scanline)) {
         const int y = Scanline.y();
         if ((y < Clip.top) or (y >= Clip.bottom)) continue;
         auto row = Pixels + std::ptrdiff_t(y - Clip.top) * width;

         auto span = Scanline.begin();
         for (unsigned spans = Scanline.num_spans(); spans; --spans, ++span) {
            const bool solid = span->len < 0;
            const int length = solid ? -span->len : span->len;
            for (int i = 0, x = span->x; i < length; i++, x++) {
               if ((x < Clip.left) or (x >= Clip.right)) continue;
               const float alpha = Colour.Alpha * float(span->covers[solid ? 0 : i]) * (1.0f / 255.0f);
               const float inverse = 1.0f - alpha;
               auto &pixel = row[x - Clip.left];
               pixel.Red   = Colour.Red * alpha + pixel.Red * inverse;
               pixel.Green = Colour.Green * alpha + pixel.Green * inverse;
               pixel.Blue  = Colour.Blue * alpha + pixel.Blue * inverse;
               pixel.Alpha = alpha + pixel.Alpha * inverse;
            }
         }
      }
   }
};

//********************************************************************************************************************
// The scalar field, padded by one replicated sample on every side.  Padding extends contours that meet the edge of the
// field by half a pixel, so that fills and lines reach the edge pixels in full rather than stopping at their centres.

struct isoline_field {
   std::span<const float> Samples;
   int Width = 0, Height = 0;
   double OriginX = 0, OriginY = 0; // Local bitmap position of the padded grid's (0,0) pixel

   ERR prepare(extIsoLineFX *Self, const filter_step &Step) {
      filter_surface_view source;
      if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;
      if (source.Format IS filter_surface_format::VECTOR_F32) return ERR::NoSupport;

      filter_scalar_source field;
      if (auto error = field.prepare(Self, source, Step.Inputs.front().Producer, Self->Channel, FEM::TRANSPARENT);
          error != ERR::Okay) return error;
      if (not active_filter_step(Self)) return ERR::InvalidState;

      const auto &pixels = field.Pixels;
      if (not pixels.Data) return ERR::Okay;
      const int width = pixels.Right - pixels.Left, height = pixels.Bottom - pixels.Top;
      if ((width < 1) or (height < 1)) return ERR::Okay;
      if ((width > 0xffff - 2) or (height > 0xffff - 2)) return ERR::OutOfRange;

      Width = width + 2;
      Height = height + 2;
      float *grid;
      if (auto error = get_filter_scratch(Self, size_t(Width) * Height, grid); error != ERR::Okay) return error;

      for (int y = 0; y < Height; y++) {
         const int sy = std::clamp(y - 1, 0, height - 1) + pixels.Top;
         const auto src = (const float *)(pixels.Data + std::ptrdiff_t(sy) * pixels.Stride) + pixels.Left;
         float *dest = grid + std::ptrdiff_t(y) * Width;
         dest[0] = src[0];
         std::memcpy(dest + 1, src, size_t(width) * sizeof(float));
         dest[Width - 1] = src[width - 1];
      }

      const auto &render = *Self->Filter->Render;
      Samples = { grid, size_t(Width) * Height };
      OriginX = double(field.Left + pixels.Left - 1 + source.OriginX - render.VectorClip.left);
      OriginY = double(field.Top + pixels.Top - 1 + source.OriginY - render.VectorClip.top);
      return ERR::Okay;
   }

   // Traces one level in local bitmap coordinates.  Budget is the number of vertices that can still be traced.

   ERR extract(extIsoLineFX *Self, double Level, marching_squares::boundary_policy Boundary, size_t &Budget,
      std::vector<marching_squares::curve_segment> &Output) const
   {
      Output.clear();
      if (Samples.empty()) return ERR::Okay;

      const marching_squares::extract_options options = {
         .OriginX = OriginX, .OriginY = OriginY, .Tolerance = Self->Tolerance,
         .Smoothness = Self->Smoothness, .Boundary = Boundary,
         .MaxVertices = Budget
      };

      switch (marching_squares::extract_curves(Samples, Width, Height, size_t(Width), Level, options, Output)) {
         case marching_squares::status::OKAY: break;
         case marching_squares::status::BUFFER_OVERFLOW:
            kt::Log("IsoLineFX").warning("The contours exceed the limit of %zu vertices.", ISOLINE_MAX_VERTICES);
            return ERR::BufferOverflow;
         case marching_squares::status::NO_SUPPORT: return ERR::NoSupport;
         default: return ERR::InvalidState;
      }

      Budget -= Output.size();
      return ERR::Okay;
   }
};

static void isoline_path(const std::vector<marching_squares::curve_segment> &Segments, agg::path_storage &Path)
{
   Path.remove_all();
   for (const auto &segment : Segments) {
      switch (segment.Type) {
         case marching_squares::segment_type::MOVE: Path.move_to(segment.X, segment.Y); break;
         case marching_squares::segment_type::LINE: Path.line_to(segment.X, segment.Y); break;
         case marching_squares::segment_type::CUBIC:
            Path.curve4(segment.X2, segment.Y2, segment.X3, segment.Y3, segment.X, segment.Y);
            break;
         case marching_squares::segment_type::CLOSE: Path.close_polygon(); break;
      }
   }
}

//********************************************************************************************************************
// Stroke geometry in primitive units.  Paths are traced in local bitmap coordinates, mapped to primitive units for
// dashing and stroking, and mapped back for rasterisation, so that non-uniform transforms shape the line as they
// would a stroked vector.

struct isoline_stroke {
   agg::trans_affine ToLocal, ToPrimitive;
   std::vector<double> Dashes;
   double Width = 0, DashStart = 0, ApproximationScale = 1;

   bool init(const extIsoLineFX &Effect, const filter_render_context &Render) {
      primitive_frame frame;
      if (not frame.init(Render)) return false;
      const auto domain = frame.map(Render.FilterRegion);
      const double diagonal = filter_render_context::normalised_diagonal(domain.width(), domain.height());

      Width = resolve_unit(Effect.StrokeWidth, diagonal);
      if ((not std::isfinite(Width)) or (Width <= 0)) return false;

      ToLocal = frame.transform(Render.Transform);
      ToPrimitive = ToLocal;
      if ((not finite_transform(ToLocal)) or (not invert_filter_transform(ToPrimitive))) return false;
      ApproximationScale = filter_render_context::uniform_scale(ToLocal);

      // An odd number of values is repeated to form an even pattern.  A pattern without length draws solid lines.

      double total = 0;
      for (auto value : Effect.DashArray) total += value;
      if (total > 0) {
         Dashes = Effect.DashArray;
         if (Dashes.size() & 1) Dashes.insert(Dashes.end(), Effect.DashArray.begin(), Effect.DashArray.end());
         total *= (Dashes.size() IS Effect.DashArray.size()) ? 1.0 : 2.0;
         DashStart = std::fmod(resolve_unit(Effect.DashOffset, diagonal), total);
         if (DashStart < 0) DashStart += total;
         if (not std::isfinite(DashStart)) DashStart = 0;
      }
      return true;
   }

   template <class VertexSource> void configure(agg::conv_stroke<VertexSource> &Stroke, const extIsoLineFX &Effect) {
      Stroke.width(Width);
      Stroke.line_cap(Effect.LineCap);
      Stroke.line_join(Effect.LineJoin);
      Stroke.miter_limit(Effect.MiterLimit);
      Stroke.approximation_scale(ApproximationScale);
   }

   void paint(agg::path_storage &Path, const extIsoLineFX &Effect, isoline_canvas &Canvas,
      const isoline_colour &Colour)
   {
      agg::conv_curve<agg::path_storage> curves(Path);
      agg::conv_transform<decltype(curves)> primitive(curves, ToPrimitive);
      if (Dashes.empty()) {
         agg::conv_stroke<decltype(primitive)> stroke(primitive);
         configure(stroke, Effect);
         agg::conv_transform<decltype(stroke)> local(stroke, ToLocal);
         Canvas.paint(local, Colour);
      }
      else {
         agg::conv_dash<decltype(primitive)> dash(primitive);
         for (size_t i = 0; i + 1 < Dashes.size(); i += 2) dash.add_dash(Dashes[i], Dashes[i + 1]);
         dash.dash_start(DashStart);
         agg::conv_stroke<decltype(dash)> stroke(dash);
         configure(stroke, Effect);
         agg::conv_transform<decltype(stroke)> local(stroke, ToLocal);
         Canvas.paint(local, Colour);
      }
   }
};

/*********************************************************************************************************************
-ACTION-
Draw: Render the contours of the input to the effect's result.

-END-
*********************************************************************************************************************/

static ERR ISOLINEFX_Draw(extIsoLineFX *Self, struct acDraw *Args)
{
   kt::Log log("IsoLineFX");

   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   auto bitmap = Self->Target;
   if ((not bitmap) or (bitmap->BytesPerPixel != 4)) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;

   std::vector<double> levels;
   if (auto error = Self->resolve_levels(levels); error != ERR::Okay) {
      log.warning("LevelMin and LevelMax are equal (%.6g) for %d generated levels.", Self->LevelMin, Self->Count);
      return error;
   }

   const auto coverage = filter_coverage_region(render, step->Subregion);
   auto clip = filter_producer_region(render.Transform, coverage, render.scratch_clip());
   clip.shrinking(TClipRectangle<int> { bitmap->Clip.Left, bitmap->Clip.Top, bitmap->Clip.Right,
      bitmap->Clip.Bottom });
   if (not clip.valid()) return ERR::Okay;

   const bool linear = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   const int width = clip.width(), height = clip.height();
   isoline_pixel *pixels;
   if (auto error = get_filter_scratch(Self, size_t(width) * height, pixels); error != ERR::Okay) return error;

   const auto background = isoline_working(Self->BackgroundColour, linear);
   std::fill_n(pixels, size_t(width) * height, isoline_pixel { background.Red * background.Alpha,
      background.Green * background.Alpha, background.Blue * background.Alpha, background.Alpha });

   isoline_field field;
   if (auto error = field.prepare(Self, *step); error != ERR::Okay) return error;

   // The ramp spans the active levels.  A single level uses the generator range, if it has one.

   const auto [low_level, high_level] = std::minmax_element(levels.begin(), levels.end());
   double low = *low_level, high = *high_level;

   if ((high <= low) and (Self->LevelMin != Self->LevelMax)) {
      low = std::min(Self->LevelMin, Self->LevelMax);
      high = std::max(Self->LevelMin, Self->LevelMax);
   }

   const auto ramp_colour = [&](double Level) {
      const double t = (high > low) ? std::clamp((Level - low) / (high - low), 0.0, 1.0) : 0.5;
      const auto &rgb = Self->Colours->table[uint8_t(std::lround(t * 255.0))];
      return isoline_working(rgb.r / 255.0, rgb.g / 255.0, rgb.b / 255.0, rgb.a / 255.0, linear);
   };

   const bool ramp = Self->Colours != nullptr;
   const bool fill = (Self->Mode IS ILM::FILL) or (Self->Mode IS ILM::BOTH);
   const bool stroke = (Self->Mode IS ILM::STROKE) or (Self->Mode IS ILM::BOTH);
   isoline_canvas canvas { pixels, clip };
   agg::path_storage path;
   std::vector<marching_squares::curve_segment> contours;
   size_t budget = ISOLINE_MAX_VERTICES;

   // Higher regions are filled over lower ones, so that each band shows the colour of the level beneath it.

   if (fill and (not field.Samples.empty())) {
      auto sorted = levels;
      std::sort(sorted.begin(), sorted.end());
      const auto fill_colour = isoline_working(Self->FillColour, linear);
      for (auto level : sorted) {
         const auto colour = ramp ? ramp_colour(level) : fill_colour;
         if (colour.Alpha <= 0) continue;

         if (auto error = field.extract(Self, level, marching_squares::boundary_policy::CLOSE_BELOW, budget,
             contours); error != ERR::Okay) return error;

         isoline_path(contours, path);
         agg::conv_curve<agg::path_storage> curves(path);
         canvas.paint(curves, colour);
      }
   }

   // Lines stay open where they leave the field, so that the edge of the region is never outlined.

   isoline_stroke geometry;
   if (stroke and (not field.Samples.empty()) and geometry.init(*Self, render)) {
      const auto stroke_colour = isoline_working(Self->StrokeColour, linear);
      for (auto level : levels) {
         const auto colour = (ramp and (Self->Mode IS ILM::STROKE)) ? ramp_colour(level) : stroke_colour;
         if (colour.Alpha <= 0) continue;

         if (auto error = field.extract(Self, level, marching_squares::boundary_policy::OPEN, budget, contours);
             error != ERR::Okay) return error;

         if (contours.empty()) continue;
         isoline_path(contours, path);
         geometry.paint(path, *Self, canvas, colour);
      }
   }

   // Store straight sRGB-encoded pixels, as expected of RGBA8 results.

   const auto &format = *bitmap->ColourFormat;
   const uint8_t r = format.RedPos >> 3, g = format.GreenPos >> 3, b = format.BluePos >> 3, a = format.AlphaPos >> 3;
   const auto encode = [linear](float Value) {
      const double value = linear ? filter_linear_to_srgb(Value) : std::clamp(double(Value), 0.0, 1.0);
      return uint8_t(std::lround(value * 255.0));
   };

   filter_rows(width, 0, height, [&](int Start, int End) {
      for (int y = Start; y < End; y++) {
         const auto src = pixels + std::ptrdiff_t(y) * width;
         auto dest = bitmap->Data + std::ptrdiff_t(clip.top + y) * bitmap->LineWidth + std::ptrdiff_t(clip.left) * 4;
         for (int x = 0; x < width; x++, dest += 4) {
            const auto &pixel = src[x];
            const auto alpha = uint8_t(std::lround(std::clamp(pixel.Alpha, 0.0f, 1.0f) * 255.0f));
            if (not alpha) {
               dest[r] = dest[g] = dest[b] = dest[a] = 0;
               continue;
            }

            dest[r] = encode(pixel.Red / pixel.Alpha);
            dest[g] = encode(pixel.Green / pixel.Alpha);
            dest[b] = encode(pixel.Blue / pixel.Alpha);
            dest[a] = alpha;
         }
      }
   });

   return ERR::Okay;
}

//********************************************************************************************************************

template<class T> static ERR update_isoline(extIsoLineFX *Self, T &Field, T Value)
{
   return update_effect(Self, Field, Value);
}

/*********************************************************************************************************************

-FIELD-
BackgroundColour: The colour beneath the contours.

The primitive subregion is filled with this colour before any level is drawn.  The colour is straight sRGB with
components from 0 to 1, and defaults to transparent.  Components are clamped to that range, and non-finite values are
rejected with `ERR::InvalidValue`.

-FIELD-
Channel: Selects the component of a colour input that supplies the field.
Lookup: MCH

The default is `LUMINANCE`, which is computed in linear light.  The red, green and blue channels are read as stored,
in the range 0 to 1.  This field is ignored for floating-point inputs.

*********************************************************************************************************************/

template<auto Field> static ERR ISOLINEFX_SET_Colour(extIsoLineFX *Self, FRGB *Value)
{
   FRGB colour = { 0, 0, 0, 0 };
   if (Value) {
      if (auto error = filter_clamp_colour(*Value, colour); error != ERR::Okay) return error;
   }
   return update_isoline(Self, Self->*Field, colour);
}

static ERR ISOLINEFX_SET_Channel(extIsoLineFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   return update_isoline(Self, Self->Channel, Value);
}

/*********************************************************************************************************************

-FIELD-
ColourMap: Colours each level from a pre-defined colour ramp.

Each level selects a colour from the named colourmap by its position between the lowest and highest active levels.  A
single level uses the middle of the ramp, or its position between #LevelMin and #LevelMax if they differ.

In `STROKE` mode the ramp colours the lines.  In `FILL` and `BOTH` modes it colours the filled regions, and lines are
drawn in #StrokeColour.  Setting a colourmap replaces custom #Stops.  Set an empty string to clear the ramp.  Unknown
names fail with `ERR::NotFound`.

*********************************************************************************************************************/

static ERR ISOLINEFX_SET_ColourMap(extIsoLineFX *Self, const std::string_view &Value)
{
   if (auto error = set_colour_ramp_map(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Count: The number of levels generated when #Levels is empty.
Range: [1,256]

The levels are placed at the centres of `Count` equal divisions of the range from #LevelMin to #LevelMax, so that the
level `i` is `LevelMin + (i + 0.5) / Count * (LevelMax - LevelMin)`.  The default is 5.

*********************************************************************************************************************/

static ERR ISOLINEFX_SET_Count(extIsoLineFX *Self, int Value)
{
   if ((Value < 1) or (Value > int(ISOLINE_MAX_LEVELS))) return ERR::OutOfRange;
   return update_isoline(Self, Self->Count, Value);
}

/*********************************************************************************************************************

-FIELD-
DashArray: Alternating dash and gap lengths for contour lines.

The lengths are measured in @VectorFilter.PrimitiveUnits along each contour, as for a stroked vector.  An array with
an odd number of values is repeated to form an even pattern.  An empty array, or one whose values are all zero, draws
solid lines.  Values must be finite and non-negative, and the pattern must fit within 32 entries after repetition:
even arrays may contain up to 32 values, and odd arrays up to 15.

Each contour starts at the beginning of the pattern, offset by #DashOffset.

*********************************************************************************************************************/

static ERR ISOLINEFX_GET_DashArray(extIsoLineFX *Self, std::span<double> &Array)
{
   Array = std::span<double>(Self->DashArray.data(), Self->DashArray.size());
   return ERR::Okay;
}

static ERR ISOLINEFX_SET_DashArray(extIsoLineFX *Self, std::span<const double> &Array)
{
   const size_t limit = (Array.size() & 1) ? ISOLINE_MAX_DASHES / 2 : ISOLINE_MAX_DASHES;
   if (Array.size() > limit) return ERR::OutOfRange;
   for (auto value : Array) {
      if (not std::isfinite(value)) return ERR::InvalidValue;
      if (value < 0) return ERR::OutOfRange;
   }

   std::vector<double> dashes(Array.begin(), Array.end());
   if (dashes != Self->DashArray) {
      Self->DashArray = std::move(dashes);
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
DashOffset: The distance into the #DashArray pattern at which each contour starts.

The offset is expressed in @VectorFilter.PrimitiveUnits, and a percentage refers to the normalised diagonal of the
filter region.  A negative offset shifts the pattern in the opposite direction.  The default is 0.  Non-finite values
are rejected with `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR ISOLINEFX_SET_DashOffset(extIsoLineFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   return update_isoline(Self, Self->DashOffset, Value);
}

/*********************************************************************************************************************

-FIELD-
FillColour: The colour of filled regions when no colour ramp is set.

In `FILL` and `BOTH` modes, the region where the field is at or above each level is filled with this colour, unless
#ColourMap or #Stops is set.  The regions are nested, so a translucent colour builds up towards higher levels.  The
colour is straight sRGB with components from 0 to 1, and defaults to transparent.  Components are clamped to that
range, and non-finite values are rejected with `ERR::InvalidValue`.

-FIELD-
LevelMax: The upper bound of the levels generated by #Count.

The default is 1.  Non-finite values are rejected with `ERR::InvalidValue`.  If #Levels is empty and #Count is greater
than 1, a draw fails with `ERR::InvalidValue` when LevelMax equals #LevelMin.

-FIELD-
LevelMin: The lower bound of the levels generated by #Count.

The default is 0.  Non-finite values are rejected with `ERR::InvalidValue`.

*********************************************************************************************************************/

template<auto Field> static ERR ISOLINEFX_SET_Finite(extIsoLineFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_isoline(Self, Self->*Field, Value);
}

/*********************************************************************************************************************

-FIELD-
Levels: The field values at which contours are traced.

Up to 256 finite values are accepted.  Strokes are drawn in the order given, and fills from the lowest level to the
highest.  When the array is empty, #Count levels are generated between #LevelMin and #LevelMax.  The default is an
empty array.

A pixel is inside the region of a level if its value is at or above the level.  Contours pass between pixel centres,
with positions interpolated linearly from the field values.  Pixels outside the input's region, and NaN or infinite
values, are treated as missing: lines stop at them and filled regions are closed against them.

*********************************************************************************************************************/

static ERR ISOLINEFX_GET_Levels(extIsoLineFX *Self, std::span<double> &Array)
{
   Array = std::span<double>(Self->Levels.data(), Self->Levels.size());
   return ERR::Okay;
}

static ERR ISOLINEFX_SET_Levels(extIsoLineFX *Self, std::span<const double> &Array)
{
   if (Array.size() > ISOLINE_MAX_LEVELS) return ERR::OutOfRange;

   for (auto value : Array) {
      if (not std::isfinite(value)) return ERR::InvalidValue;
   }

   std::vector<double> levels(Array.begin(), Array.end());
   if (levels != Self->Levels) {
      Self->Levels = std::move(levels);
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
LineCap: The cap style at the ends of open contour lines and dashes.
Lookup: VLC

The default is `ROUND`.  `BUTT` and `SQUARE` are also supported.

*********************************************************************************************************************/

static ERR ISOLINEFX_SET_LineCap(extIsoLineFX *Self, VLC Value)
{
   return update_isoline(Self, Self->LineCap, Value);
}

/*********************************************************************************************************************

-FIELD-
LineJoin: The join style at the vertices of contour lines.
Lookup: VLJ

The default is `ROUND`.  `MITER`, `MITER_SMART`, `BEVEL` and `MITER_ROUND` are also supported.

*********************************************************************************************************************/

static ERR ISOLINEFX_SET_LineJoin(extIsoLineFX *Self, VLJ Value)
{
   return update_isoline(Self, Self->LineJoin, Value);
}

/*********************************************************************************************************************

-FIELD-
MiterLimit: Limits the length of miter joins.
Range: [1,)

The ratio of the miter length to the line width at which a miter join is replaced by the fallback of #LineJoin.  The
default is 4.  Values below 1 fail with `ERR::OutOfRange`, and non-finite values with `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR ISOLINEFX_SET_MiterLimit(extIsoLineFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Value < 1.0) return ERR::OutOfRange;
   return update_isoline(Self, Self->MiterLimit, Value);
}

/*********************************************************************************************************************

-FIELD-
Mode: Selects whether levels are stroked, filled or both.
Lookup: ILM

`STROKE`, the default, draws a contour line at each level.  `FILL` fills the region where the field is at or above
each level, from the lowest level to the highest, so that each band between two levels shows the colour of the lower
one.  `BOTH` fills the regions and then strokes the lines on top.

*********************************************************************************************************************/

static ERR ISOLINEFX_SET_Mode(extIsoLineFX *Self, ILM Value)
{
   return update_isoline(Self, Self->Mode, Value);
}

/*********************************************************************************************************************

-FIELD-
Smoothness: Fits contours with cubic Bezier curves.
Range: [0,1]

Zero draws simplified polylines. Positive values fit cubic Bezier curves, with an error budget in render pixels of
`max(Tolerance, 0.05) * (1 + 3 * Smoothness)`. Higher values allow fewer curves with a looser fit. Turns over 60
degrees remain sharp, and smooth closed loops have matching first derivatives at their seam. Fitting uses the traced
vertices before Douglas-Peucker simplification.

*********************************************************************************************************************/

static ERR ISOLINEFX_SET_Smoothness(extIsoLineFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0.0, 1.0); error != ERR::Okay) return error;
   return update_isoline(Self, Self->Smoothness, Value);
}

/*********************************************************************************************************************

-FIELD-
Stops: Colours each level from a custom colour ramp.

The stops define a gradient that is sampled as described for #ColourMap.  At least two stops are required, or the
setter fails with `ERR::InvalidValue`.  Setting stops replaces any named #ColourMap.  Set an empty array to clear the
ramp.

*********************************************************************************************************************/

static ERR ISOLINEFX_SET_Stops(extIsoLineFX *Self, std::span<const GradientStop> &Value)
{
   if (auto error = set_colour_ramp_stops(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
StrokeColour: The colour of contour lines.

Lines are drawn in this colour unless the mode is `STROKE` and #ColourMap or #Stops is set.  The colour is straight
sRGB with components from 0 to 1, and defaults to opaque black.

-FIELD-
StrokeWidth: The width of contour lines.

The width is expressed in @VectorFilter.PrimitiveUnits and is transformed with the client, so that lines match a
stroked vector of the same width.  A percentage refers to the normalised diagonal of the filter region.  The default is
1, and 0 draws no lines.

*********************************************************************************************************************/

static ERR ISOLINEFX_SET_StrokeWidth(extIsoLineFX *Self, Unit &Value)
{
   if (auto error = filter_check_unit(Value, 0.0); error != ERR::Okay) return error;
   return update_isoline(Self, Self->StrokeWidth, Value);
}

/*********************************************************************************************************************

-FIELD-
Tolerance: The simplification tolerance of contours, in render pixels.

When #Smoothness is zero, Douglas-Peucker simplification keeps every traced vertex within this tolerance of the
polyline.  Zero removes only collinear vertices.  Positive #Smoothness uses this value as the base of its cubic fitting
error budget.  Smaller values follow the field more closely at the cost of more vertices or curves.  The default is
0.25.

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feIsoLine`, with unprefixed attributes named after the fields.  Fields at their default values are
omitted.  A colour ramp is written as a `colormap` attribute or as child `stop` elements.  Use @VectorFilter.EffectXML
to include the `in` reference.

-END-

*********************************************************************************************************************/

static ERR ISOLINEFX_SET_Tolerance(extIsoLineFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Value < 0) return ERR::OutOfRange;
   return update_isoline(Self, Self->Tolerance, Value);
}

//********************************************************************************************************************

ERR isoline_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &effect = (const extIsoLineFX &)Base;
   static constexpr CSTRING modes[] = { "stroke", "fill", "both" };
   static constexpr CSTRING caps[] = { "", "butt", "square", "round" };
   static constexpr CSTRING joins[] = { "miter", "miter-smart", "round", "bevel", "miter-round" };
   auto same_unit = [](const Unit &Value, double Default) {
      return (Value.Value IS Default) and (not Value.scaled());
   };

   Element.Name = "xvg:feIsoLine";
   if (not effect.Levels.empty()) Element.list("levels", std::span<const double>(effect.Levels));
   if (effect.Count != 5) Element.attribute("count", effect.Count);
   if (effect.LevelMin != 0.0) Element.attribute("levelMin", effect.LevelMin);
   if (effect.LevelMax != 1.0) Element.attribute("levelMax", effect.LevelMax);
   if (effect.Mode != ILM::STROKE) Element.attribute("mode", modes[int(effect.Mode)]);
   if (not same_unit(effect.StrokeWidth, 1.0)) write_filter_xml_unit(Element, "strokeWidth", effect.StrokeWidth);
   if (not same_colour(effect.StrokeColour, FRGB { 0, 0, 0, 1 })) {
      write_filter_xml_colour(Element, "strokeColor", effect.StrokeColour);
   }
   if (not same_colour(effect.FillColour, FRGB { 0, 0, 0, 0 })) {
      write_filter_xml_colour(Element, "fillColor", effect.FillColour);
   }
   if (not same_colour(effect.BackgroundColour, FRGB { 0, 0, 0, 0 })) {
      write_filter_xml_colour(Element, "backgroundColor", effect.BackgroundColour);
   }
   if (not effect.DashArray.empty()) Element.list("dashArray", std::span<const double>(effect.DashArray));
   if (not same_unit(effect.DashOffset, 0.0)) write_filter_xml_unit(Element, "dashOffset", effect.DashOffset);
   if (effect.LineCap != VLC::ROUND) Element.attribute("lineCap", caps[int(effect.LineCap)]);
   if (effect.LineJoin != VLJ::ROUND) Element.attribute("lineJoin", joins[int(effect.LineJoin)]);
   if (effect.MiterLimit != 4.0) Element.attribute("miterLimit", effect.MiterLimit);
   if (effect.Tolerance != 0.25) Element.attribute("tolerance", effect.Tolerance);
   if (effect.Smoothness != 0.0) Element.attribute("smoothness", effect.Smoothness);
   write_filter_xml_channel(Element, "channel", effect.Channel, MCH::LUMINANCE);
   return colour_ramp_xml(effect, Element);
}

//********************************************************************************************************************

#include "filter_isoline_def.c"

static const FieldArray clIsoLineFXFields[] = {
   { "ColourMap",        FDF_CPPSTRING|FDF_RW, nullptr, ISOLINEFX_SET_ColourMap },
   { "Stops",            FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, ISOLINEFX_SET_Stops, "GradientStop" },
   { "StrokeWidth",      FDF_UNIT|FDF_RW, nullptr, ISOLINEFX_SET_StrokeWidth },
   { "DashOffset",       FDF_UNIT|FDF_RW, nullptr, ISOLINEFX_SET_DashOffset },
   { "LevelMin",         FDF_DOUBLE|FDF_RW, nullptr, ISOLINEFX_SET_Finite<&extIsoLineFX::LevelMin> },
   { "LevelMax",         FDF_DOUBLE|FDF_RW, nullptr, ISOLINEFX_SET_Finite<&extIsoLineFX::LevelMax> },
   { "MiterLimit",       FDF_DOUBLE|FDF_RW, nullptr, ISOLINEFX_SET_MiterLimit },
   { "Tolerance",        FDF_DOUBLE|FDF_RW, nullptr, ISOLINEFX_SET_Tolerance },
   { "Smoothness",       FDF_DOUBLE|FDF_RW, nullptr, ISOLINEFX_SET_Smoothness },
   { "StrokeColour",     FDF_STRUCT|FDF_RW, nullptr, ISOLINEFX_SET_Colour<&extIsoLineFX::StrokeColour>, "FRGB" },
   { "FillColour",       FDF_STRUCT|FDF_RW, nullptr, ISOLINEFX_SET_Colour<&extIsoLineFX::FillColour>, "FRGB" },
   { "BackgroundColour", FDF_STRUCT|FDF_RW, nullptr, ISOLINEFX_SET_Colour<&extIsoLineFX::BackgroundColour>, "FRGB" },
   { "Count",            FDF_INT|FDF_RW, nullptr, ISOLINEFX_SET_Count },
   { "Mode",             FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, ISOLINEFX_SET_Mode, &clIsoLineFXILM },
   { "Channel",          FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, ISOLINEFX_SET_Channel, &clIsoLineFXMCH },
   { "LineCap",          FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, ISOLINEFX_SET_LineCap, &clIsoLineFXVLC },
   { "LineJoin",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, ISOLINEFX_SET_LineJoin, &clIsoLineFXVLJ },
   // Virtual fields
   { "Levels",    FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, ISOLINEFX_GET_Levels, ISOLINEFX_SET_Levels },
   { "DashArray", FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, ISOLINEFX_GET_DashArray, ISOLINEFX_SET_DashArray },
   { "XMLDef",    FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_isolinefx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::ISOLINEFX),
      fl::Name("IsoLineFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clIsoLineFXActions),
      fl::Fields(clIsoLineFXFields),
      fl::Size(sizeof(extIsoLineFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_isolinefx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) { return ((const extIsoLineFX *)Step.Effect)->sampling(); },
      .Primary = filter_input_kind::SCALAR_MAP,
      .Format = filter_surface_format::RGBA8,
      .LocalCoordinates = true
   };
}
