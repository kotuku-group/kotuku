/*********************************************************************************************************************

-CLASS-
HalftoneFX: Converts an image into an amplitude-modulated screen of ink dots.

HalftoneFX reproduces the tones of @FilterEffect.Input as a regular screen of dots, in the manner of a printed
halftone.  Dot centres lie on the lattice selected by #Lattice.  The lattice is #Spacing apart and rotated by #Angle
around an origin at #OriginX, #OriginY.  Each dot reads a tone from the input at its centre and is sized according to
that tone.  By default, dark areas produce large dots and light areas produce small dots.

The tone of each dot is computed as follows:

<list type="ordered">
<li>The input is sampled at the dot centre, either averaged over one lattice pitch or bilinearly interpolated, as
selected by #SampleMode.  #Channel selects the component that supplies the tone.  If #ToneMap is set, the value is
read from that producer instead.</li>
<li>The value is rescaled so that #InputMin maps to 0 and #InputMax maps to 1, then clamped to that range.</li>
<li>With the default `DARK` #Polarity, the result is inverted so that dark input gives a high tone.</li>
<li>The result is raised to the power of #Gamma and multiplied by the alpha of the sample.</li>
</list>

A dot is not drawn if its tone lies outside the range #ThresholdMin to #ThresholdMax, or if the input is fully
transparent at the sampling point.  #ToneResponse, #Modulation and #DotScale determine the dot size from the tone.  At
full tone and the default scale, adjacent circles touch and `CELL` shapes fill their lattice cells.  #Shape selects the
outline, and a non-zero #StrokeWidth draws the outline instead of filling the dot.

Dots are painted in #InkColour, or in the colour of the input sample if #ColourSource is `SAMPLE`.  #Shade and #Opacity
adjust the colour and opacity of each dot.  Overlapping dots are composited in the sequence set by #Order, and the
result is composited over #PaperColour, which fills the entire output.  The default paper is transparent, so areas
without dots remain transparent.  An unmodulated screen of `CELL` dots at a #DotScale of 1 tiles the region
completely; combined with `SAMPLE` colours, this produces a mosaic.

#Swirl twists the screen around the origin.  #DotAngle, #DotOffsetX and #DotOffsetY rotate and displace the drawn dots
without moving the points at which they are sampled.

The screen follows the client's transform.  Lengths are expressed in @VectorFilter.PrimitiveUnits, and percentages
refer to the filter region.  In bounding box units, the screen is stretched to match the client's bounding box.

Tone and colour are computed in the filter's colour space.  In a linear RGB filter, which is the SVG default, sRGB
midtones read as darker and therefore produce larger dots than in an sRGB filter.  The output is an RGBA8 image unless
#OutputMode is `HEIGHT`, in which case the effect produces the scalar coverage of the dots.

#DotScale, #DotAngle, #Modulation, #DotOffsetX, #DotOffsetY, #Shade and #Opacity accept parameter maps configured
with @FilterEffect.SetKey() or `xvg:param` child elements.  Each map is sampled once per dot, at the same point as the
tone, so its value is constant across the dot.

Drawing fails with `ERR::InvalidValue` if #InputMin equals #InputMax.  It fails with `ERR::OutOfRange` if the screen
geometry cannot be resolved, such as for a degenerate client transform or lattice coordinates beyond 2^52.  It fails
with `ERR::AllocMemory` if the drawn area contains too many dots, which can happen when #Spacing is very small
relative to the area.

SVG documents can use the effect with the `xvg:feHalftone` element.  Refer to the XVG Reference Manual for its
attributes.

-END-

Future work:

- `Inks`: up to three `{ Channel, Polarity, Colour }` records assigned by sublattice class.  The classes are square
  parity, hexagonal `(q − r) mod 3`, triangular orientation, and radial index mod 3.

- A small-cell fallback: when `Spacing` falls below about 1.5 device pixels, blend towards the cell's average colour
  so that zoomed-out screens do not alias into moiré.

- PostScript-style spot functions (Euclidean, round, elliptical) evaluated as a threshold field.  These give merging
  dots and exact 0–100% coverage, and could be a `Method` alternative to drawn shapes.

- Frequency-modulated (stochastic) screening and error diffusion: a different algorithm family that belongs in a separate class.

- Vector path generation for SVG export

*********************************************************************************************************************/

#include <atomic>
#include "halftone_screen.h"

enum : uint16_t {
   HALFTONE_PARAM_DOT_SCALE, HALFTONE_PARAM_DOT_ANGLE, HALFTONE_PARAM_MODULATION,
   HALFTONE_PARAM_OFFSET_X, HALFTONE_PARAM_OFFSET_Y, HALFTONE_PARAM_SHADE, HALFTONE_PARAM_OPACITY
};

static constexpr double HALFTONE_UNBOUNDED = std::numeric_limits<double>::infinity();
static constexpr std::array glHalftoneParams {
   filter_param_desc { "DotScale", "dotScale", HALFTONE_PARAM_DOT_SCALE,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, 9.0 },
   filter_param_desc { "DotAngle", "dotAngle", HALFTONE_PARAM_DOT_ANGLE,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, -HALFTONE_UNBOUNDED, HALFTONE_UNBOUNDED },
   filter_param_desc { "Modulation", "modulation", HALFTONE_PARAM_MODULATION,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, 1.0 },
   filter_param_desc { "DotOffsetX", "dotOffsetX", HALFTONE_PARAM_OFFSET_X,
      filter_param_kind::UNIT, filter_param_cadence::POINT, -HALFTONE_UNBOUNDED, HALFTONE_UNBOUNDED },
   filter_param_desc { "DotOffsetY", "dotOffsetY", HALFTONE_PARAM_OFFSET_Y,
      filter_param_kind::UNIT, filter_param_cadence::POINT, -HALFTONE_UNBOUNDED, HALFTONE_UNBOUNDED },
   filter_param_desc { "Shade", "shade", HALFTONE_PARAM_SHADE,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, 1.0 },
   filter_param_desc { "Opacity", "opacity", HALFTONE_PARAM_OPACITY,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, 1.0 }
};

class extHalftoneFX : public extFilterEffect {
   public:
   Unit Spacing = Unit(0.015, FD_SCALED);
   Unit OriginX = Unit(0.5, FD_SCALED);
   Unit OriginY = Unit(0.5, FD_SCALED);
   Unit StrokeWidth = Unit(0.0);
   Unit SwirlRadius = Unit(0.5, FD_SCALED);
   Unit DotOffsetX = Unit(0.0);
   Unit DotOffsetY = Unit(0.0);
   double Angle = 0.0;
   double Swirl = 0.0;
   double DotAngle = 0.0;
   double InputMin = 0.0;
   double InputMax = 1.0;
   double Gamma = 1.0;
   double DotScale = 1.0;
   double Modulation = 1.0;
   double Opacity = 1.0;
   double Shade = 0.0;
   double ThresholdMin = 0.0;
   double ThresholdMax = 1.0;
   FRGB InkColour = { 0, 0, 0, 1 };
   FRGB PaperColour = { 0, 0, 0, 0 };
   HTL Lattice = HTL::SQUARE;
   HTD Shape = HTD::CIRCLE;
   MCH Channel = MCH::LUMINANCE;
   HTP Polarity = HTP::DARK;
   HTA SampleMode = HTA::AREA;
   HTR ToneResponse = HTR::AREA;
   HTC ColourSource = HTC::INK;
   HTO Order = HTO::LATTICE;
   FOM OutputMode = FOM::IMAGE;

   filter_named_input ToneInput { "ToneMap", { .Kind = filter_input_kind::SCALAR_MAP,
      .ContributesRegion = false, .Optional = true, .Interpolation = filter_interpolation::BILINEAR,
      .ValidateProducerFormat = true }, "toneMap" };
   filter_effect_extension Extension { .Inputs = std::span(&ToneInput, 1), .Params = glHalftoneParams };
   std::atomic_flag WarnedRadialCell = {};
   filter_sampling sampling() const;

   bool uses_primary_input() const {
      return (ToneInput.Source IS VSF::NONE) or ((OutputMode IS FOM::IMAGE) and (ColourSource IS HTC::SAMPLE));
   }

   bool has_visible_dots() const {
      return ((DotScale > 0.0) or active_filter_param(this, HALFTONE_PARAM_DOT_SCALE)) and
         ((Opacity > 0.0) or active_filter_param(this, HALFTONE_PARAM_OPACITY)) and
         ((OutputMode IS FOM::HEIGHT) or (ColourSource IS HTC::SAMPLE) or (InkColour.Alpha > 0.0));
   }

   extHalftoneFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }
};

//********************************************************************************************************************
// Geometry is anchored in scene coordinates so that changing the processing clip cannot move the screen or its taps.

struct halftone_geometry {
   agg::trans_affine ToScene, ToLattice, ToDot;
   agg::trans_affine LatticeToScreen, ScreenToLattice, ScreenToScene, SceneToScreen, OffsetToScene;
   halftone_screen::swirl Swirl;
   double Radius, Footprint, ScaleX, ScaleY;
   double ExtentX, ExtentY, AreaX, AreaY;
   double HalfStroke, LineHalfPitch, Diagonal;
   HTD Shape;

   std::pair<halftone_screen::point, double> centre(halftone_screen::point Cell, double Ring = -1.0) const {
      if (Swirl.active()) {
         LatticeToScreen.transform_2x2(&Cell.X, &Cell.Y);
         const double angle = Swirl.angle(Ring >= 0.0 ? Ring : std::hypot(Cell.X, Cell.Y));
         auto rotate = halftone_screen::rotation(angle);
         rotate.transform_2x2(&Cell.X, &Cell.Y);
         ScreenToScene.transform(&Cell.X, &Cell.Y);
         return { Cell, angle };
      }
      ToScene.transform(&Cell.X, &Cell.Y);
      return { Cell, 0.0 };
   }

   bool partitions(const extHalftoneFX &Effect) const {
      if ((Effect.Shape != HTD::CELL) or (Effect.Lattice IS HTL::RADIAL) or (Effect.DotScale != 1.0) or
          (Effect.Modulation != 0.0) or (HalfStroke != 0.0) or Swirl.active() or
          (Effect.DotOffsetX.Value != 0.0) or (Effect.DotOffsetY.Value != 0.0)) return false;
      const auto fixed = [&](uint16_t Id, double Value, double Reference = 1.0) {
         double low, high;
         param_range_bounds(&Effect, Id, Value, low, high, Reference);
         return low IS high;
      };
      const double symmetry = (Shape IS HTD::SQUARE) ? 90.0 : ((Shape IS HTD::HEXAGON) ? 60.0 : 120.0);
      return (std::fmod(Effect.DotAngle, symmetry) IS 0.0) and fixed(HALFTONE_PARAM_DOT_ANGLE, Effect.DotAngle) and
         fixed(HALFTONE_PARAM_DOT_SCALE, 1.0) and fixed(HALFTONE_PARAM_MODULATION, 0.0) and
         fixed(HALFTONE_PARAM_OFFSET_X, 0.0, Diagonal) and fixed(HALFTONE_PARAM_OFFSET_Y, 0.0, Diagonal);
   }

   ERR init(const extHalftoneFX &Effect, const filter_render_context &Render) {
      using namespace halftone_screen;

      primitive_frame frame;
      if (not frame.init(Render)) return ERR::NothingDone;
      const auto domain = frame.map(Render.FilterRegion);
      Diagonal = filter_render_context::normalised_diagonal(domain.width(), domain.height());
      const double pitch = resolve_unit(Effect.Spacing, Diagonal);
      const double origin_x = domain.left + resolve_unit(Effect.OriginX, domain.width());
      const double origin_y = domain.top + resolve_unit(Effect.OriginY, domain.height());
      if ((not std::isfinite(pitch)) or (pitch <= 0)) return ERR::OutOfRange;

      const auto primitive_to_scene = frame.transform(Render.ToScene);
      auto lattice_rotation = rotation(Effect.Angle);
      ToScene = lattice_basis(Effect.Lattice, pitch) * lattice_rotation;
      ToScene.translate(origin_x, origin_y);
      ToScene *= primitive_to_scene;
      ToLattice = ToScene;
      if (not invert_filter_transform(ToLattice)) return ERR::OutOfRange;

      if (Effect.Swirl != 0.0) {
         const double radius = resolve_unit(Effect.SwirlRadius, Diagonal) / pitch;
         if (not std::isfinite(radius)) return ERR::OutOfRange;
         Swirl = { Effect.Swirl, radius };
      }
      if (Swirl.active()) {
         LatticeToScreen = lattice_basis(Effect.Lattice, 1.0);
         ScreenToLattice = LatticeToScreen;
         ScreenToScene = agg::trans_affine_scaling(pitch) * lattice_rotation;
         ScreenToScene.translate(origin_x, origin_y);
         ScreenToScene *= primitive_to_scene;
         SceneToScreen = ScreenToScene;
         if ((not invert_filter_transform(ScreenToLattice)) or (not invert_filter_transform(SceneToScreen))) {
            return ERR::OutOfRange;
         }
      }

      OffsetToScene = primitive_to_scene;
      OffsetToScene.tx = OffsetToScene.ty = 0;
      ToDot = rotation(Effect.DotAngle) * lattice_rotation * OffsetToScene;
      if (not invert_filter_transform(ToDot)) return ERR::OutOfRange;

      Shape = (Effect.Shape IS HTD::CELL) ? cell_shape(Effect.Lattice) : Effect.Shape;
      HalfStroke = 0.5 * resolve_unit(Effect.StrokeWidth, Diagonal);
      LineHalfPitch = (Shape IS HTD::LINE) ? pitch * 0.5 : 0.0;
      Radius = nominal_radius(Effect.Lattice, Effect.Shape, pitch);
      Footprint = 1.0 / filter_render_context::uniform_scale(OffsetToScene);
      ScaleX = std::hypot(OffsetToScene.sx, OffsetToScene.shx);
      ScaleY = std::hypot(OffsetToScene.shy, OffsetToScene.sy);

      double unused, scale;
      param_range_bounds(&Effect, HALFTONE_PARAM_DOT_SCALE, Effect.DotScale, unused, scale);
      const auto [rx, ry] = extent(scale * Radius, scale * LineHalfPitch);
      auto max_offset = [&](uint16_t Param, const Unit &Offset) {
         double low, high;
         param_range_bounds(&Effect, Param, resolve_unit(Offset, Diagonal), low, high, Diagonal);
         return std::max(std::abs(low), std::abs(high));
      };
      const double offset_x = max_offset(HALFTONE_PARAM_OFFSET_X, Effect.DotOffsetX);
      const double offset_y = max_offset(HALFTONE_PARAM_OFFSET_Y, Effect.DotOffsetY);
      ExtentX = rx + std::abs(OffsetToScene.sx) * offset_x + std::abs(OffsetToScene.shx) * offset_y;
      ExtentY = ry + std::abs(OffsetToScene.shy) * offset_x + std::abs(OffsetToScene.sy) * offset_y;
      AreaX = (pitch * 0.5) * ScaleX;
      AreaY = (pitch * 0.5) * ScaleY;
      if ((not std::isfinite(ExtentX + AreaX)) or (not std::isfinite(ExtentY + AreaY)) or
          (not std::isfinite(Footprint)) or (Footprint <= 0)) return ERR::OutOfRange;
      return ERR::Okay;
   }

   std::pair<double, double> extent(double DotRadius, double HalfLength) const {
      const double outline = halftone_screen::circumradius(Shape, DotRadius, HalfLength) + HalfStroke;
      const double support = outline + 0.5 * Footprint;
      return { support * ScaleX, support * ScaleY };
   }
};

filter_sampling extHalftoneFX::sampling() const
{
   constexpr auto bounded = filter_access::BOUNDED;
   if ((not Filter) or (not Filter->Render)) return { bounded, 0, 0, false, ERR::InvalidState };
   if (not has_visible_dots()) return { bounded };

   halftone_geometry geometry;
   const auto error = geometry.init(*this, *Filter->Render);
   if (error IS ERR::NothingDone) return { bounded };
   if (error != ERR::Okay) return { bounded, 0, 0, false, error };

   const bool area = SampleMode IS HTA::AREA;
   // Include the outermost input pixel for either fractional box integration or bilinear sampling.
   const double guard = geometry.partitions(*this) ? 1.375 : 1.0;
   return { bounded, geometry.ExtentX + (area ? geometry.AreaX : 0.0) + guard,
      geometry.ExtentY + (area ? geometry.AreaY : 0.0) + guard };
}

//********************************************************************************************************************

static TClipRectangle<int> halftone_pixel_box(double X, double Y, double RX, double RY, int OriginX, int OriginY,
   const TClipRectangle<int> &Clip)
{
   return {
      int(std::clamp(std::floor(X - RX) - OriginX, double(Clip.left), double(Clip.right))),
      int(std::clamp(std::floor(Y - RY) - OriginY, double(Clip.top), double(Clip.bottom))),
      int(std::clamp(std::ceil(X + RX) - OriginX, double(Clip.left), double(Clip.right))),
      int(std::clamp(std::ceil(Y + RY) - OriginY, double(Clip.top), double(Clip.bottom)))
   };
}

//********************************************************************************************************************
// Input sampling accumulates premultiplied colour in the working space. A tap outside Valid is transparent.

struct halftone_input {
   filter_surface_view View = {};
   std::array<double, 256> LUT;
   int R, G, B, A;

   ERR init(extHalftoneFX *Self, const filter_surface_view &Source, bool Linear) {
      if (auto error = working_input(Self, Source, CS::SRGB, filter_alpha::STRAIGHT, View); error != ERR::Okay) {
         return error;
      }
      View.Valid.shrinking(Source.Valid);
      if ((not View.Bitmap) or (View.Bitmap->BytesPerPixel != 4)) return ERR::InvalidState;
      const auto &format = *View.Bitmap->ColourFormat;
      R = format.RedPos >> 3;
      G = format.GreenPos >> 3;
      B = format.BluePos >> 3;
      A = format.AlphaPos >> 3;
      for (size_t i = 0; i < LUT.size(); ++i) {
         const double value = double(i) / 255.0;
         LUT[i] = Linear ? filter_srgb_to_linear(value) : value;
      }
      return ERR::Okay;
   }

   std::array<double, 4> sample(double X, double Y, double RX, double RY) const {
      std::array<double, 4> result {};
      if (not View.Data) return result;
      const double left = X - RX, right = X + RX, top = Y - RY, bottom = Y + RY;
      const bool area = (right > left) and (bottom > top);
      const auto pixels = halftone_pixel_box(X, Y, area ? RX : 0.5, area ? RY : 0.5,
         View.OriginX, View.OriginY, View.Valid);
      auto weight = [area](double Pixel, double Centre, double Begin, double End) {
         if (area) return (std::min(End, Pixel + 1.0) - std::max(Begin, Pixel)) / (End - Begin);
         return 1.0 - std::abs(Pixel + 0.5 - Centre);
      };

      for (int y = pixels.top; y < pixels.bottom; ++y) {
         const double wy = weight(double(y) + View.OriginY, Y, top, bottom);
         const auto row = View.row(y);
         for (int x = pixels.left; x < pixels.right; ++x) {
            const auto pixel = row + std::ptrdiff_t(x) * 4;
            const double wx = weight(double(x) + View.OriginX, X, left, right);
            const double a = double(pixel[A]) * ((wx * wy) / 255.0);
            result[0] += a * LUT[pixel[R]];
            result[1] += a * LUT[pixel[G]];
            result[2] += a * LUT[pixel[B]];
            result[3] += a;
         }
      }

      if (result[3] > 0.0) {
         for (size_t c = 0; c < 3; ++c) result[c] = std::clamp(result[c] / result[3], 0.0, 1.0);
      }
      result[3] = std::clamp(result[3], 0.0, 1.0);
      return result;
   }
};

//********************************************************************************************************************

using halftone_screen::rgba;

struct halftone_paint {
   std::array<double, 3> Ink, Paper;
   double InkAlpha, PaperAlpha;
   bool Linear;

   halftone_paint(const extHalftoneFX &Effect, bool LinearRGB) : InkAlpha(Effect.InkColour.Alpha),
      PaperAlpha(Effect.PaperColour.Alpha), Linear(LinearRGB)
   {
      const auto working = [LinearRGB](double Value) { return LinearRGB ? filter_srgb_to_linear(Value) : Value; };
      Ink = { working(Effect.InkColour.Red), working(Effect.InkColour.Green), working(Effect.InkColour.Blue) };
      Paper = { working(Effect.PaperColour.Red), working(Effect.PaperColour.Green),
         working(Effect.PaperColour.Blue) };
   }

   uint8_t encode(double Value) const {
      if (Linear) Value = filter_linear_to_srgb(Value);
      return uint8_t(std::lround(std::clamp(Value, 0.0, 1.0) * 255.0));
   }

   void store(uint8_t *Pixel, const ColourFormat &Format, rgba Dot) const {
      const double background = PaperAlpha * (1.0 - Dot.Alpha);
      const double total = Dot.Alpha + background;
      const auto alpha = uint8_t(std::lround(total * 255.0));
      Pixel[Format.AlphaPos >> 3] = alpha;
      Pixel[Format.RedPos >> 3] = alpha ? encode((Dot.Red + Paper[0] * background) / total) : 0;
      Pixel[Format.GreenPos >> 3] = alpha ? encode((Dot.Green + Paper[1] * background) / total) : 0;
      Pixel[Format.BluePos >> 3] = alpha ? encode((Dot.Blue + Paper[2] * background) / total) : 0;
   }
};

//********************************************************************************************************************

static double halftone_channel(MCH Channel, const std::array<double, 4> &Sample)
{
   switch (Channel) {
      case MCH::RED: return Sample[0];
      case MCH::GREEN: return Sample[1];
      case MCH::BLUE: return Sample[2];
      case MCH::ALPHA: return Sample[3];
      default: return 0.2126 * Sample[0] + 0.7152 * Sample[1] + 0.0722 * Sample[2];
   }
}

//********************************************************************************************************************
// Tone, paint and mapped controls all read the original, swirled cell centre before displacement.

struct halftone_cells {
   const extHalftoneFX &Effect;
   const halftone_geometry &Geometry;
   const halftone_paint &Paint;
   bool Height;
   halftone_input Input, ToneImage;
   filter_map_view ToneScalar;
   std::array<filter_param_sampler, glHalftoneParams.size()> Params;

   ERR init(extHalftoneFX *Self, bool Linear) {
      filter_map_view tone;
      if (auto error = get_filter_map(Self, Self->ToneInput.Name, tone, nullptr, false);
          error != ERR::Okay) return error;
      if (tone.Source.Data) {
         if (tone.Source.Format IS filter_surface_format::RGBA8) {
            if (auto error = ToneImage.init(Self, tone.Source, Linear); error != ERR::Okay) return error;
         }
         else {
            ToneScalar = tone;
            // The point sampler propagates an invalid tap only when it carries weight.
            ToneScalar.Contract.Fallback = { INVALID_FILTER_SAMPLE, 0.0f };
            const auto &valid = tone.Source.Valid;
            TClipRectangle<int64_t> bounds = { valid.left, valid.top, valid.right, valid.bottom };
            if (const auto binding = planned_named_input(Self, Self->ToneInput.Name); binding and binding->Producer) {
               const auto &render = *Self->Filter->Render;
               ToneScalar.ProducerRegion = &binding->Producer->Subregion;
               ToneScalar.ToProducer = &render.Inverse;
               bounds = filter_producer_region(render.Transform, *ToneScalar.ProducerRegion, bounds);
            }
            ToneScalar.ParameterBounds = bounds;
         }
      }
      if (Effect.uses_primary_input()) {
         filter_surface_view raw;
         if (auto error = get_source_view(Self, raw, filter_input_role::INPUT); error != ERR::Okay) return error;
         if (auto error = Input.init(Self, raw, Linear); error != ERR::Okay) return error;
      }

      const std::array values = { Effect.DotScale, Effect.DotAngle, Effect.Modulation,
         resolve_unit(Effect.DotOffsetX, Geometry.Diagonal), resolve_unit(Effect.DotOffsetY, Geometry.Diagonal),
         Effect.Shade, Effect.Opacity };
      for (const auto &desc : glHalftoneParams) {
         const auto id = desc.ParamID;
         const double reference = (desc.Kind IS filter_param_kind::UNIT) ? Geometry.Diagonal : 1.0;
         if (auto error = prepare_param_sampler(Self, id, values[id], Params[id], reference); error != ERR::Okay) {
            return error;
         }
      }
      return ERR::Okay;
   }

   double param(uint16_t Id, double X, double Y) const { return Params[Id].sample_point(X, Y); }

   bool evaluate(halftone_screen::dot &Dot, double SwirlAngle, bool Partition = false) const {
      using namespace halftone_screen;
      const double x = Dot.X, y = Dot.Y;
      const bool area = Effect.SampleMode IS HTA::AREA;
      const auto main = Input.sample(x, y, area ? Geometry.AreaX : 0.0, area ? Geometry.AreaY : 0.0);
      double value, alpha;

      if (ToneScalar.Source.Data) {
         value = ToneScalar.sample<true>(x, y)[0];
         alpha = 1.0;
      }
      else {
         const auto sample = ToneImage.View.Data ? ToneImage.sample(x, y, 0.0, 0.0) : main;
         value = halftone_channel(Effect.Channel, sample);
         alpha = sample[3];
      }
      if ((alpha <= 0.0) or (not std::isfinite(value))) return false;

      const double t = tone(value, alpha, Effect.InputMin, Effect.InputMax, Effect.Polarity, Effect.Gamma);
      if ((t < Effect.ThresholdMin) or (t > Effect.ThresholdMax)) return false;

      const double scale = param(HALFTONE_PARAM_DOT_SCALE, x, y);
      const double modulation = param(HALFTONE_PARAM_MODULATION, x, y);
      const auto response = (Geometry.Shape IS HTD::LINE) ? HTR::RADIUS : Effect.ToneResponse;

      Dot.Radius = Geometry.Radius * size(t, response, scale, modulation);
      if ((Dot.Radius <= 0.0) or (not std::isfinite(Dot.Radius))) return false;

      const double opacity = param(HALFTONE_PARAM_OPACITY, x, y);
      if (Height) Dot.Colour.Alpha = float(opacity);
      else {
         const bool sampled = Effect.ColourSource IS HTC::SAMPLE;
         const double ink_alpha = opacity * (sampled ? main[3] : Paint.InkAlpha);
         const double shade = param(HALFTONE_PARAM_SHADE, x, y) * (1.0 - t);
         const auto component = [&](size_t Index) {
            return float(ink_alpha * std::lerp(sampled ? main[Index] : Paint.Ink[Index], Paint.Paper[Index], shade));
         };
         Dot.Colour = { component(0), component(1), component(2), float(ink_alpha) };
      }

      if (Dot.Colour.Alpha <= 0.0f) return false;
      if (Partition) return true;

      const double angle = std::fmod(param(HALFTONE_PARAM_DOT_ANGLE, x, y), 360.0) -
         std::fmod(Effect.DotAngle, 360.0);
      std::tie(Dot.Cos, Dot.Sin) = filter_direction(angle + SwirlAngle);
      Dot.HalfLength = Geometry.LineHalfPitch * scale;
      double dx = param(HALFTONE_PARAM_OFFSET_X, x, y), dy = param(HALFTONE_PARAM_OFFSET_Y, x, y);
      Geometry.OffsetToScene.transform_2x2(&dx, &dy);
      Dot.X += dx;
      Dot.Y += dy;
      return std::isfinite(Dot.X) and std::isfinite(Dot.Y);
   }
};

//********************************************************************************************************************

static TClipRectangle<double> halftone_scene_bounds(const TClipRectangle<int> &Clip, const halftone_geometry &Geometry,
   const filter_render_context &Render)
{
   return { double(Clip.left) + Render.VectorClip.left - Geometry.ExtentX,
      double(Clip.top) + Render.VectorClip.top - Geometry.ExtentY,
      double(Clip.right) + Render.VectorClip.left + Geometry.ExtentX,
      double(Clip.bottom) + Render.VectorClip.top + Geometry.ExtentY };
}

//********************************************************************************************************************
// Enumerate candidates, keeping the lattice order independent of the processing rectangle. Only the rectangular
// layouts have a second triangle and only radial screens use ring/index keys.

static ERR halftone_dots(extHalftoneFX *Self, const halftone_cells &Cells,
   const TClipRectangle<int> &Clip, std::span<halftone_screen::dot> &Dots)
{
   using namespace halftone_screen;
   const auto &geometry = Cells.Geometry;
   const auto &render = *Self->Filter->Render;
   const auto &scene = render.VectorClip;
   const auto bounds = halftone_scene_bounds(Clip, geometry, render);
   const bool radial = Self->Lattice IS HTL::RADIAL;
   const bool triangular = Self->Lattice IS HTL::TRIANGULAR;
   TClipRectangle<int64_t> grid;
   radial_domain rings;

   const auto sector = [&](int64_t Ring) { return rings.indices(Ring, geometry.Swirl.angle(double(Ring))); };
   constexpr size_t max_dots = MAX_FILTER_SURFACE_BYTES / sizeof(dot);
   size_t capacity = 0;

   if (radial) {
      const auto &inverse = geometry.Swirl.active() ? geometry.SceneToScreen : geometry.ToLattice;
      if (not rings.init(inverse, bounds, geometry.ToScene.tx, geometry.ToScene.ty)) return ERR::OutOfRange;

      for (auto ring = rings.First; ring <= rings.Last; ++ring) {
         for (const auto &[first, last] : sector(ring)) {
            if (uint64_t(last - first) > max_dots - capacity) return ERR::AllocMemory;
            capacity += size_t(last - first);
         }
      }
   }
   else {
      const bool valid = geometry.Swirl.active() ?
         swirled_lattice_bounds(geometry.SceneToScreen, geometry.ScreenToLattice, geometry.Swirl, bounds, grid) :
         lattice_bounds(geometry.ToLattice, bounds, grid);
      if (not valid) return ERR::OutOfRange;
      const size_t per_cell = triangular ? 2 : 1;
      if (uint64_t(grid.height()) > max_dots / per_cell / uint64_t(grid.width())) return ERR::AllocMemory;
      capacity = size_t(grid.width()) * size_t(grid.height()) * per_cell;
   }

   dot *records;
   if (auto error = get_filter_scratch(Self, capacity, records); error != ERR::Okay) return error;
   size_t count = 0;
   auto append = [&](point Centre, bool Flipped, double Ring = -1.0) {
      const auto [position, angle] = geometry.centre(Centre, Ring);
      const auto [x, y] = position;
      if ((not std::isfinite(x)) or (not std::isfinite(y))) return;
      if (not halftone_pixel_box(x, y, geometry.ExtentX, geometry.ExtentY, scene.left, scene.top, Clip).valid()) {
         return;
      }

      dot record { .X = x, .Y = y, .Key = count, .Flipped = Flipped };
      if (not Cells.evaluate(record, angle)) return;
      const auto [rx, ry] = geometry.extent(record.Radius, record.HalfLength);
      record.Pixels = halftone_pixel_box(record.X, record.Y, rx, ry, scene.left, scene.top, Clip);
      if (not record.Pixels.valid()) return;
      records[count++] = record;
   };

   if (radial) {
      for (auto ring = rings.First; ring <= rings.Last; ++ring) {
         for (const auto &[first, last] : sector(ring)) {
            for (auto index = first; index < last; ++index) append(radial_centre(ring, index), false, double(ring));
         }
      }
   }
   else {
      for (auto row = grid.top; row < grid.bottom; ++row) {
         for (auto col = grid.left; col < grid.right; ++col) {
            append(cell_centre({ col, row }), false);
            if (triangular) append(cell_centre({ col, row, true }), Self->Shape IS HTD::CELL);
         }
      }
   }

   if (Self->Order != HTO::LATTICE) {
      std::sort(records, records + count, [order = Self->Order](const dot &A, const dot &B) {
         return draws_before(A, B, order);
      });
   }
   Dots = { records, count };
   return ERR::Okay;
}

//********************************************************************************************************************
// The target publishes straight sRGB for IMAGE and scalar coverage for HEIGHT. Intermediate colours are
// premultiplied in the selected working space.

struct halftone_target {
   objBitmap *Bitmap;
   float *Height;
   std::ptrdiff_t Stride;
   const halftone_paint &Paint;

   void store(int X, int Y, rgba Colour) const {
      if (Height) {
         auto row = (float *)((uint8_t *)Height + std::ptrdiff_t(Y) * Stride);
         row[X] = Colour.Alpha;
      }
      else {
         auto pixel = Bitmap->Data + std::ptrdiff_t(Y) * Bitmap->LineWidth + std::ptrdiff_t(X) * 4;
         Paint.store(pixel, *Bitmap->ColourFormat, Colour);
      }
   }
};

//********************************************************************************************************************

static ERR halftone_partition(extHalftoneFX *Self, const halftone_cells &Cells, const halftone_target &Target,
   const TClipRectangle<int> &Clip)
{
   using namespace halftone_screen;
   const auto &geometry = Cells.Geometry;
   const auto &render = *Self->Filter->Render;
   TClipRectangle<int64_t> grid;
   if (not lattice_bounds(geometry.ToLattice, halftone_scene_bounds(Clip, geometry, render), grid)) {
      return ERR::OutOfRange;
   }

   const size_t per_cell = (Self->Lattice IS HTL::TRIANGULAR) ? 2 : 1;
   constexpr size_t max_cells = MAX_FILTER_SURFACE_BYTES / sizeof(rgba);
   if (uint64_t(grid.height()) > max_cells / per_cell / uint64_t(grid.width())) return ERR::AllocMemory;
   const size_t stride = size_t(grid.width()) * per_cell;
   rgba *colours;
   if (auto error = get_filter_scratch(Self, size_t(grid.height()) * stride, colours); error != ERR::Okay) return error;
   const auto index = [&](cell Cell) {
      return size_t(Cell.Row - grid.top) * stride + size_t(Cell.Column - grid.left) * per_cell + size_t(Cell.Second);
   };

   // Evaluate each cell once. An omitted cell contributes transparent ink to its share of the pixel.
   for (auto row = grid.top; row < grid.bottom; ++row) {
      for (auto col = grid.left; col < grid.right; ++col) {
         for (size_t i = 0; i < per_cell; ++i) {
            const cell cell_id = { col, row, bool(i) };
            auto [x, y] = cell_centre(cell_id);
            geometry.ToScene.transform(&x, &y);
            dot record { .X = x, .Y = y };
            const bool drawn = Cells.evaluate(record, 0.0, true);
            colours[index(cell_id)] = drawn ? record.Colour : rgba{};
         }
      }
   }

   const auto lattice = Self->Lattice;
   filter_rows(Clip.width(), Clip.top, Clip.bottom, [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         for (int x = Clip.left; x < Clip.right; ++x) {
            // Four equally spaced taps per axis. Cell weights sum to one at shared edges and corners.
            rgba sum;
            for (int sy = 0; sy < 4; ++sy) {
               for (int sx = 0; sx < 4; ++sx) {
                  double px = double(x) + render.VectorClip.left + (double(sx) + 0.5) / 4.0;
                  double py = double(y) + render.VectorClip.top + (double(sy) + 0.5) / 4.0;
                  geometry.ToLattice.transform(&px, &py);
                  const auto cell_id = containing_cell(lattice, px, py);
                  if (not grid.hit_test(cell_id.Column, cell_id.Row)) continue;
                  const auto &colour = colours[index(cell_id)];
                  sum.Red += colour.Red;
                  sum.Green += colour.Green;
                  sum.Blue += colour.Blue;
                  sum.Alpha += colour.Alpha;
               }
            }
            Target.store(x, y, { sum.Red / 16.0f, sum.Green / 16.0f, sum.Blue / 16.0f, sum.Alpha / 16.0f });
         }
      }
   }, PROCEDURAL_PIXEL_COST);
   return ERR::Okay;
}

//********************************************************************************************************************
// Rasterise ordered dots into bands of premultiplied colour. Workers reuse bounded scratch storage and own disjoint
// rows. The paper is applied once after the band has been composited.

static ERR halftone_rasterise(extHalftoneFX *Self, const halftone_geometry &Geometry, const halftone_target &Target,
   const TClipRectangle<int> &Clip, std::span<const halftone_screen::dot> Dots)
{
   const int width = Clip.width(), height = Clip.height();
   if (Dots.empty()) {
      filter_rows(width, Clip.top, Clip.bottom, [&](int Start, int End) {
         for (int y = Start; y < End; ++y) {
            for (int x = Clip.left; x < Clip.right; ++x) Target.store(x, y, {});
         }
      });
      return ERR::Okay;
   }

   const auto &scene = Self->Filter->Render->VectorClip;
   const int workers = filter_row_workers(width, height, PROCEDURAL_PIXEL_COST);
   const int band_rows = std::min(32, (height - 1) / workers + 1);
   const size_t band_size = size_t(width) * band_rows;
   rgba *scratch;
   if (auto error = get_filter_scratch(Self, band_size * workers, scratch); error != ERR::Okay) return error;

   auto process = [&](int First, int Last) {
      for (int worker = First; worker < Last; ++worker) {
         auto buffer = scratch + size_t(worker) * band_size;
         const int start = Clip.top + int(int64_t(height) * worker / workers);
         const int end = Clip.top + int(int64_t(height) * (worker + 1) / workers);
         for (int top = start; top < end;) {
            const int bottom = top + std::min(band_rows, end - top);
            std::fill_n(buffer, size_t(width) * (bottom - top), rgba{});
            for (const auto &dot : Dots) {
               for (int y = std::max(top, dot.Pixels.top); y < std::min(bottom, dot.Pixels.bottom); ++y) {
                  auto row = buffer + size_t(y - top) * width;
                  const double dy = filter_pixel_centre(y) + scene.top - dot.Y;
                  for (int x = dot.Pixels.left; x < dot.Pixels.right; ++x) {
                     double u = filter_pixel_centre(x) + scene.left - dot.X, v = dy;
                     Geometry.ToDot.transform_2x2(&u, &v);
                     if ((dot.Cos != 1.0) or (dot.Sin != 0.0)) {
                        const double rotated_x = u * dot.Cos + v * dot.Sin;
                        v = v * dot.Cos - u * dot.Sin;
                        u = rotated_x;
                     }

                     const double coverage = halftone_screen::coverage(Geometry.Shape, u, dot.Flipped ? -v : v,
                        dot.Radius, Geometry.Footprint, Geometry.HalfStroke, dot.HalfLength);
                     const double a = coverage * dot.Colour.Alpha;
                     const double inverse = 1.0 - a;

                     auto &pixel = row[x - Clip.left];
                     pixel = {
                        float(coverage * dot.Colour.Red + pixel.Red * inverse),
                        float(coverage * dot.Colour.Green + pixel.Green * inverse),
                        float(coverage * dot.Colour.Blue + pixel.Blue * inverse),
                        float(a + pixel.Alpha * inverse)
                     };
                  }
               }
            }

            for (int y = top; y < bottom; ++y) {
               const auto row = buffer + size_t(y - top) * width;
               for (int x = Clip.left; x < Clip.right; ++x) Target.store(x, y, row[x - Clip.left]);
            }

            top = bottom;
         }
      }
   };

   if (workers IS 1) process(0, 1);
   else {
      BS::thread_pool pool(workers);
      pool.detach_blocks(0, workers, process);
      pool.wait();
   }

   return ERR::Okay;
}

//********************************************************************************************************************

static ERR HALFTONEFX_Draw(extHalftoneFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   if (Self->InputMin IS Self->InputMax) return ERR::InvalidValue;
   const auto &render = *Self->Filter->Render;
   const auto clip = filter_producer_region(render.Transform, step->Subregion, render.scratch_clip());
   if (not clip.valid()) return ERR::Okay;

   const bool height = step->Format IS filter_surface_format::SCALAR_F32;
   const bool linear = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   const halftone_paint paint(*Self, linear);
   halftone_target target { Self->Target, nullptr, 0, paint };
   if (height) {
      filter_surface_view layout;
      if (auto error = get_numeric_target(Self, layout, target.Height); error != ERR::Okay) return error;
      target.Stride = layout.Stride;
   }
   else if ((not target.Bitmap) or (target.Bitmap->BytesPerPixel != 4)) return ERR::InvalidState;

   halftone_geometry geometry;
   std::span<halftone_screen::dot> dots;
   if (Self->has_visible_dots()) {
      if (auto error = geometry.init(*Self, render); error != ERR::Okay) {
         return (error IS ERR::NothingDone) ? ERR::Okay : error;
      }
      if ((Self->Lattice IS HTL::RADIAL) and (Self->Shape IS HTD::CELL) and
          (not Self->WarnedRadialCell.test_and_set(std::memory_order_relaxed))) {
         kt::Log("HalftoneFX").warning("CELL uses circles on a radial lattice.");
      }
      halftone_cells cells { *Self, geometry, paint, height };
      if (auto error = cells.init(Self, linear); error != ERR::Okay) return error;
      if (geometry.partitions(*Self)) return halftone_partition(Self, cells, target, clip);
      if (auto error = halftone_dots(Self, cells, clip, dots); error != ERR::Okay) return error;
   }

   return halftone_rasterise(Self, geometry, target, clip, dots);
}

/*********************************************************************************************************************

-FIELD-
Angle: Clockwise rotation of the lattice in degrees.

The lattice and its dots are rotated around the origin at #OriginX, #OriginY.  Rotation is clockwise in the client's
coordinate system, with Y increasing downwards.  The default is 0.  Non-finite values are rejected with
`ERR::InvalidValue`.

-FIELD-
Channel: Selects the input component that supplies the tone.
Lookup: MCH

The default is `LUMINANCE`.  Components are read in the filter's colour space.  The channel also applies to an RGBA8
#ToneMap, but not to a floating-point one.

-FIELD-
ColourSource: Selects the source of the dot colours.
Lookup: HTC

-FIELD-
DotAngle: Clockwise rotation of each dot in degrees, in addition to the lattice rotation.

The dot is rotated around its own centre, after the lattice #Angle and any #Swirl.  The rotation has no effect on
circles.  The default is 0.  Non-finite values are rejected with `ERR::InvalidValue`.  This field accepts per-dot
parameter maps with endpoints in degrees.

-FIELD-
DotOffsetX: Displaces each drawn dot along the X axis of the primitive coordinate system.

The offset moves where the dot is drawn, but not the point at which its tone and colour are sampled.  It is not rotated
by #Angle.  The offset is expressed in @VectorFilter.PrimitiveUnits, and a percentage refers to the normalised
diagonal of the filter region.  The default is 0.  Non-finite values are rejected with `ERR::InvalidValue`.  This
field accepts per-dot parameter maps, and each map endpoint uses the same unit rules as the field.

-FIELD-
DotOffsetY: Displaces each drawn dot along the Y axis of the primitive coordinate system.

The offset moves where the dot is drawn, but not the point at which its tone and colour are sampled.  It is not rotated
by #Angle.  The offset is expressed in @VectorFilter.PrimitiveUnits, and a percentage refers to the normalised
diagonal of the filter region.  The default is 0.  Non-finite values are rejected with `ERR::InvalidValue`.  This
field accepts per-dot parameter maps, and each map endpoint uses the same unit rules as the field.

-FIELD-
DotScale: Multiplies the size of every dot.
Range: [0,9]

At the default of 1, dots at full tone have their nominal size, at which adjacent circles touch and `CELL` shapes fill
their cells.  Values above 1 enlarge the dots so that they overlap, and 0 draws no dots.  For `LINE` dots, the scale
applies to both the length and the thickness.  The value must lie between 0 and 9, otherwise `ERR::OutOfRange` is
returned, and non-finite values are rejected with `ERR::InvalidValue`.  This field accepts per-dot parameter maps.

-FIELD-
Gamma: Exponent applied to the tone after polarity.
Range: (0,)

The tone, which ranges from 0 to 1, is raised to the power of Gamma before it is used to size the dot.  Values above 1
reduce mid-tone dots and values below 1 enlarge them, while tones of 0 and 1 are unchanged.  The default of 1 leaves
the tone unchanged.  Non-finite values are rejected with `ERR::InvalidValue`, and values of zero or less with
`ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR HALFTONEFX_SET_Gamma(extHalftoneFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Value <= 0.0) return ERR::OutOfRange;
   return update_effect(Self, Self->Gamma, Value);
}

static ERR HALFTONEFX_SET_ColourSource(extHalftoneFX *Self, HTC Value)
{
   if ((Value != HTC::INK) and (Value != HTC::SAMPLE)) return ERR::OutOfRange;
   if (Self->ColourSource != Value) {
      const bool used_primary = Self->uses_primary_input();
      Self->ColourSource = Value;
      if ((used_primary != Self->uses_primary_input()) and Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
InkColour: The colour of the dots.

The colour is expressed as straight (non-premultiplied) sRGB with components from 0 to 1, and is converted to the
filter's colour space when drawn.  The default is opaque black.  The ink is ignored if #ColourSource is `SAMPLE` or
#OutputMode is `HEIGHT`.  An ink with zero alpha draws no dots.

Components outside the range 0 to 1 are clamped, and non-finite components are rejected with `ERR::InvalidValue`.
Setting the field to `NULL` selects transparent black.

-FIELD-
InputMax: The input value that maps to the top of the tone range.

Input values are rescaled so that #InputMin maps to 0 and InputMax maps to 1, and values outside that range are
clamped.  Narrowing the range increases contrast.  If InputMax is less than #InputMin, the input is inverted.  The
default is 1.  Non-finite values are rejected with `ERR::InvalidValue`, and drawing fails with `ERR::InvalidValue` if
the two values are equal.

-FIELD-
InputMin: The input value that maps to the bottom of the tone range.

Input values are rescaled so that InputMin maps to 0 and #InputMax maps to 1, and values outside that range are
clamped.  The rescaling is applied before #Polarity.  The default is 0.  Non-finite values are rejected with
`ERR::InvalidValue`, and drawing fails with `ERR::InvalidValue` if the two values are equal.

-FIELD-
Lattice: Selects the arrangement of dot centres.
Lookup: HTL

The default is `SQUARE`.  #Spacing sets the distance between adjacent dot centres in every arrangement.

-FIELD-
Modulation: Controls how strongly the tone affects the dot size.
Range: [0,1]

At the default of 1, dot size follows the tone fully.  At 0, every drawn dot has the same size, set by #DotScale, and
the tone only decides whether a dot is drawn through #ThresholdMin and #ThresholdMax.  Values in between interpolate
the size factor linearly.  The value must lie between 0 and 1, otherwise `ERR::OutOfRange` is returned, and non-finite
values are rejected with `ERR::InvalidValue`.  This field accepts per-dot parameter maps.

-FIELD-
Opacity: Multiplies the opacity of each dot.
Range: [0,1]

The value is applied to the alpha of the ink, or of the sampled colour if #ColourSource is `SAMPLE`.  In `HEIGHT`
output it scales the coverage that is written.  The default is 1, and 0 draws no dots.  The value must lie between 0
and 1, otherwise `ERR::OutOfRange` is returned, and non-finite values are rejected with `ERR::InvalidValue`.  This
field accepts per-dot parameter maps.

-FIELD-
Order: Selects the compositing order of overlapping dots.
Lookup: HTO

The order only affects dots that overlap, typically when #DotScale is above 1 or the dots are offset or stroked.
Dots of equal size are drawn in lattice order.

-FIELD-
OriginX: Horizontal position of the lattice origin.

The origin is the centre of rotation for #Angle and #Swirl, and the centre of the rings of a `RADIAL` lattice.  A dot
centre always lies on the origin.  The value is an offset from the left edge of the filter region, expressed in
@VectorFilter.PrimitiveUnits, and a percentage refers to the width of the filter region.  The default is `50%`.
Non-finite values are rejected with `ERR::InvalidValue`.

-FIELD-
OriginY: Vertical position of the lattice origin.

The origin is the centre of rotation for #Angle and #Swirl, and the centre of the rings of a `RADIAL` lattice.  A dot
centre always lies on the origin.  The value is an offset from the top edge of the filter region, expressed in
@VectorFilter.PrimitiveUnits, and a percentage refers to the height of the filter region.  The default is `50%`.
Non-finite values are rejected with `ERR::InvalidValue`.

-FIELD-
OutputMode: Selects an image or scalar coverage output.
Lookup: FOM

The default is `IMAGE`, which produces an RGBA8 image of the dots and paper.  `HEIGHT` produces a single-component
floating-point surface containing the coverage of the dots multiplied by #Opacity, suitable as a height map or
parameter map for later effects.  In `HEIGHT` mode #InkColour, #PaperColour, #ColourSource and #Shade are ignored.
Other modes are rejected with `ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR HALFTONEFX_SET_OutputMode(extHalftoneFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::HEIGHT)) return ERR::OutOfRange;
   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      Self->Extension.Format = (Value IS FOM::HEIGHT) ?
         filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8;
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
PaperColour: The background colour beneath the dots.

The paper fills the entire output of the effect, and the dots are composited over it.  The colour is expressed as
straight (non-premultiplied) sRGB with components from 0 to 1.  The default is transparent, so only the dots are
visible.  The paper is ignored if #OutputMode is `HEIGHT`.  #Shade mixes the dot colour towards the paper colour.

Components outside the range 0 to 1 are clamped, and non-finite components are rejected with `ERR::InvalidValue`.
Setting the field to `NULL` selects transparent black.

-FIELD-
Polarity: Selects whether dark or light input produces larger dots.
Lookup: HTP

-FIELD-
SampleMode: Selects how the input is sampled for each dot.
Lookup: HTA

The default is `AREA`.  Sample mode applies to the tone and to `SAMPLE` colours read from the input, but not to a
#ToneMap.

-FIELD-
Shade: Mixes the colour of lighter-toned dots towards the paper colour.
Range: [0,1]

Each dot's colour is interpolated towards #PaperColour by Shade multiplied by one minus the tone.  Dots at full tone
keep their colour, while low-tone dots take on more of the paper colour, which softens highlights.  Only the colour is
mixed; the dot's alpha is unchanged.  The default of 0 disables shading.  The value must lie between 0 and 1, otherwise
`ERR::OutOfRange` is returned, and non-finite values are rejected with `ERR::InvalidValue`.  This field accepts
per-dot parameter maps.

-FIELD-
Shape: Selects the outline of each dot.
Lookup: HTD

The default is `CIRCLE`.  Shapes are rotated with the lattice by #Angle and #Swirl, and individually by #DotAngle.

-FIELD-
Spacing: The distance between adjacent dot centres.
Range: (0,)

Spacing sets the lattice pitch, which controls the coarseness of the screen.  The value is expressed in
@VectorFilter.PrimitiveUnits, and a percentage refers to the normalised diagonal of the filter region.  The default is
`1.5%`.  Values of zero or less are rejected with `ERR::OutOfRange` and non-finite values with `ERR::InvalidValue`.
Very small spacings over a large area can cause drawing to fail with `ERR::AllocMemory`.

-FIELD-
StrokeWidth: Draws the outline of each dot at this width instead of filling it.
Range: [0,)

The default of 0 fills the dots.  A positive width draws a stroke centred on the edge of each dot, so the stroke
extends half its width either side of the edge.  The width is expressed in @VectorFilter.PrimitiveUnits, and a
percentage refers to the normalised diagonal of the filter region.  Negative values are rejected with
`ERR::OutOfRange` and non-finite values with `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR HALFTONEFX_SET_StrokeWidth(extHalftoneFX *Self, Unit &Value)
{
   if (auto error = filter_check_unit(Value, 0.0); error != ERR::Okay) return error;
   return update_effect(Self, Self->StrokeWidth, Value);
}

/*********************************************************************************************************************

-FIELD-
Swirl: Twists the screen around the origin by this number of clockwise turns.

The rotation is greatest at the origin and decreases linearly with distance, reaching zero at #SwirlRadius.  Each dot
centre is rotated around the origin by the amount at its distance, and the dot shape is rotated with it.  Tones are
sampled at the rotated positions.  Negative values twist anticlockwise.  A whole number of turns leaves the centre of
the screen in place, but still twists the area between the origin and #SwirlRadius.  The default of 0 disables the
swirl.  Non-finite values are rejected with `ERR::InvalidValue`.

-FIELD-
SwirlRadius: The distance from the origin at which the swirl falls to zero.
Range: [0,)

The twist applied by #Swirl decreases linearly from the origin and stops at this radius, beyond which the screen is
not affected.  The radius is expressed in @VectorFilter.PrimitiveUnits, and a percentage refers to the normalised
diagonal of the filter region.  The default is `50%`.  A radius of 0 disables the swirl.  Negative values are rejected
with `ERR::OutOfRange` and non-finite values with `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR HALFTONEFX_SET_SwirlRadius(extHalftoneFX *Self, Unit &Value)
{
   if (auto error = filter_check_unit(Value, 0.0); error != ERR::Okay) return error;
   return update_effect(Self, Self->SwirlRadius, Value);
}

/*********************************************************************************************************************

-FIELD-
ThresholdMin: The lowest tone that produces a dot.
Range: [0,1]

Dots whose tone is below this value are not drawn.  Together with #ThresholdMax, this limits the screen to a band of
tones; for example, a ThresholdMin of 0.1 removes the smallest dots from highlights.  The tone is compared after
#Polarity, #Gamma and alpha are applied.  The value must lie between 0 and 1, otherwise `ERR::OutOfRange` is returned.
A value greater than #ThresholdMax is rejected with `ERR::InvalidValue`.  The default is 0.

*********************************************************************************************************************/

static ERR HALFTONEFX_SET_ThresholdMin(extHalftoneFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0, 1); error != ERR::Okay) return error;
   if (Value > Self->ThresholdMax) return ERR::InvalidValue;
   return update_effect(Self, Self->ThresholdMin, Value);
}

/*********************************************************************************************************************

-FIELD-
ThresholdMax: The highest tone that produces a dot.
Range: [0,1]

Dots whose tone is above this value are not drawn.  The tone is compared after #Polarity, #Gamma and alpha are
applied.  The value must lie between 0 and 1, otherwise `ERR::OutOfRange` is returned.  A value less than
#ThresholdMin is rejected with `ERR::InvalidValue`.  The default is 1.

*********************************************************************************************************************/

static ERR HALFTONEFX_SET_ThresholdMax(extHalftoneFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0, 1); error != ERR::Okay) return error;
   if (Value < Self->ThresholdMin) return ERR::InvalidValue;
   return update_effect(Self, Self->ThresholdMax, Value);
}

/*********************************************************************************************************************

-FIELD-
ToneMap: Optional earlier filter result that supplies the tone in place of the input.

When set, the tone of each dot is read from this effect's result instead of @FilterEffect.Input.  The input is still
used for dot colours if #ColourSource is `SAMPLE`.  The map is bilinearly sampled at the dot centre; #SampleMode does
not apply to it.  The tone map does not contribute to the default primitive subregion.

The producer can output a single-component floating-point surface or an RGBA8 image.  A floating-point value is used
directly as the tone input before #InputMin and #InputMax are applied, and is treated as fully opaque.  Non-finite
values produce no dot.  For an RGBA8 image, #Channel selects the component and the alpha of the image multiplies the
tone, as it does for the input.  Set the field to `NULL` to read the tone from the input again.

*********************************************************************************************************************/

static ERR HALFTONEFX_GET_ToneMap(extHalftoneFX *Self, objFilterEffect **Value)
{
   *Value = Self->ToneInput.Reference;
   return ERR::Okay;
}

static ERR HALFTONEFX_SET_ToneMap(extHalftoneFX *Self, objFilterEffect *Value)
{
   return set_named_filter_input(Self, Self->ToneInput.Name, Value ? VSF::REFERENCE : VSF::NONE, Value);
}

/*********************************************************************************************************************

-FIELD-
ToneResponse: Selects whether the tone sets the area or the radius of each dot.
Lookup: HTR

The default is `AREA`.  `LINE` dots always use `RADIUS`, so that line thickness is proportional to the tone.

-FIELD-
XMLDef: Describes the halftone primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feHalftone`. It includes non-default controls, the optional `toneMap` reference and an
`xvg:param` child for each parameter map. Use @VectorFilter.EffectXML to export the complete filter graph,
including the primary input and the referenced producers.
-END-

*********************************************************************************************************************/

ERR halftone_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &effect = (const extHalftoneFX &)Base;
   Element.Name = "xvg:feHalftone";

   auto number = [&](std::string_view Name, double Value, double Default) {
      if (Value != Default) Element.attribute(Name, Value);
   };

   auto same_unit = [](const Unit &Value, double Default, bool Scaled) {
      return (Value.Value IS Default) and (Value.scaled() IS Scaled);
   };

   constexpr std::string_view lattices[] = { "square", "hexagonal", "triangular", "radial" };

   if (effect.Lattice != HTL::SQUARE) Element.attribute("lattice", lattices[int(effect.Lattice)]);

   if (not same_unit(effect.Spacing, 0.015, true)) write_filter_xml_unit(Element, "spacing", effect.Spacing);

   if (not same_unit(effect.OriginX, 0.5, true) or not same_unit(effect.OriginY, 0.5, true)) {
      Element.attribute("origin", format_filter_xml_units(Element, effect.OriginX, effect.OriginY));
   }

   number("angle", effect.Angle, 0.0);
   number("swirl", effect.Swirl, 0.0);

   if (not same_unit(effect.SwirlRadius, 0.5, true)) {
      write_filter_xml_unit(Element, "swirlRadius", effect.SwirlRadius);
   }

   write_filter_xml_channel(Element, "channel", effect.Channel, MCH::LUMINANCE);

   if (effect.Polarity IS HTP::LIGHT) Element.attribute("polarity", "light");

   number("inputMin", effect.InputMin, 0.0);
   number("inputMax", effect.InputMax, 1.0);
   number("gamma", effect.Gamma, 1.0);

   if ((effect.ThresholdMin != 0.0) or (effect.ThresholdMax != 1.0)) {
      Element.attribute("threshold", Element.number(effect.ThresholdMin) + ' ' + Element.number(effect.ThresholdMax));
   }

   if (effect.SampleMode IS HTA::POINT) Element.attribute("sampleMode", "point");

   constexpr std::string_view shapes[] = { "circle", "square", "diamond", "triangle", "hexagon", "hexagram",
      "line", "cell" };

   if (effect.Shape != HTD::CIRCLE) Element.attribute("shape", shapes[int(effect.Shape)]);

   number("dotScale", effect.DotScale, 1.0);
   number("dotAngle", effect.DotAngle, 0.0);
   number("modulation", effect.Modulation, 1.0);

   if (effect.ToneResponse IS HTR::RADIUS) Element.attribute("toneResponse", "radius");

   if (not same_unit(effect.StrokeWidth, 0.0, false)) {
      write_filter_xml_unit(Element, "strokeWidth", effect.StrokeWidth);
   }

   if (not same_unit(effect.DotOffsetX, 0.0, false) or not same_unit(effect.DotOffsetY, 0.0, false)) {
      Element.attribute("dotOffset", format_filter_xml_units(Element, effect.DotOffsetX, effect.DotOffsetY));
   }

   if (not same_colour(effect.InkColour, FRGB { 0, 0, 0, 1 })) {
      write_filter_xml_colour(Element, "inkColor", effect.InkColour);
   }

   if (not same_colour(effect.PaperColour, FRGB { 0, 0, 0, 0 })) {
      write_filter_xml_colour(Element, "paperColor", effect.PaperColour);
   }

   if (effect.ColourSource IS HTC::SAMPLE) Element.attribute("colorSource", "sample");

   number("shade", effect.Shade, 0.0);
   number("opacity", effect.Opacity, 1.0);

   constexpr std::string_view orders[] = { "lattice", "largestFirst", "smallestFirst" };
   if (effect.Order != HTO::LATTICE) Element.attribute("order", orders[int(effect.Order)]);
   if (effect.OutputMode IS FOM::HEIGHT) Element.attribute("xvg:outputMode", "height");
   return ERR::Okay;
}

template<auto Field> static ERR HALFTONEFX_SET_Colour(extHalftoneFX *Self, FRGB *Value)
{
   FRGB colour = { 0, 0, 0, 0 };
   if (Value) {
      if (auto error = filter_clamp_colour(*Value, colour); error != ERR::Okay) return error;
   }
   return update_effect(Self, Self->*Field, colour);
}

template<auto Field> static ERR HALFTONEFX_SET_Finite(extHalftoneFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_effect(Self, Self->*Field, Value);
}

template<auto Field, int Max> static ERR HALFTONEFX_SET_Range(extHalftoneFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0, Max); error != ERR::Okay) return error;
   return update_effect(Self, Self->*Field, Value);
}

template<auto Field, auto Last> static ERR HALFTONEFX_SET_Enum(extHalftoneFX *Self, decltype(Last) Value)
{
   if ((int(Value) < 0) or (Value > Last)) return ERR::OutOfRange;
   return update_effect(Self, Self->*Field, Value);
}

template<auto Field, bool Positive = false> static ERR HALFTONEFX_SET_Unit(extHalftoneFX *Self, Unit &Value)
{
   const double min = Positive ? 0.0 : -std::numeric_limits<double>::infinity();
   if (auto error = filter_check_unit(Value, min, Positive); error != ERR::Okay) return error;
   return update_effect(Self, Self->*Field, Value);
}

//********************************************************************************************************************

#include "filter_halftone_def.c"

static const FieldArray clHalftoneFXFields[] = {
   { "Spacing",      FDF_UNIT|FDF_RW, nullptr, HALFTONEFX_SET_Unit<&extHalftoneFX::Spacing, true> },
   { "OriginX",      FDF_UNIT|FDF_RW, nullptr, HALFTONEFX_SET_Unit<&extHalftoneFX::OriginX> },
   { "OriginY",      FDF_UNIT|FDF_RW, nullptr, HALFTONEFX_SET_Unit<&extHalftoneFX::OriginY> },
   { "StrokeWidth",  FDF_UNIT|FDF_RW, nullptr, HALFTONEFX_SET_StrokeWidth },
   { "SwirlRadius",  FDF_UNIT|FDF_RW, nullptr, HALFTONEFX_SET_SwirlRadius },
   { "DotOffsetX",   FDF_UNIT|FDF_RW, nullptr, HALFTONEFX_SET_Unit<&extHalftoneFX::DotOffsetX> },
   { "DotOffsetY",   FDF_UNIT|FDF_RW, nullptr, HALFTONEFX_SET_Unit<&extHalftoneFX::DotOffsetY> },
   { "Angle",        FDF_DOUBLE|FDF_RW, nullptr, HALFTONEFX_SET_Finite<&extHalftoneFX::Angle> },
   { "Swirl",        FDF_DOUBLE|FDF_RW, nullptr, HALFTONEFX_SET_Finite<&extHalftoneFX::Swirl> },
   { "DotAngle",     FDF_DOUBLE|FDF_RW, nullptr, HALFTONEFX_SET_Finite<&extHalftoneFX::DotAngle> },
   { "InputMin",     FDF_DOUBLE|FDF_RW, nullptr, HALFTONEFX_SET_Finite<&extHalftoneFX::InputMin> },
   { "InputMax",     FDF_DOUBLE|FDF_RW, nullptr, HALFTONEFX_SET_Finite<&extHalftoneFX::InputMax> },
   { "Gamma",        FDF_DOUBLE|FDF_RW, nullptr, HALFTONEFX_SET_Gamma },
   { "DotScale",     FDF_DOUBLE|FDF_RW, nullptr, HALFTONEFX_SET_Range<&extHalftoneFX::DotScale, 9> },
   { "Modulation",   FDF_DOUBLE|FDF_RW, nullptr, HALFTONEFX_SET_Range<&extHalftoneFX::Modulation, 1> },
   { "Opacity",      FDF_DOUBLE|FDF_RW, nullptr, HALFTONEFX_SET_Range<&extHalftoneFX::Opacity, 1> },
   { "Shade",        FDF_DOUBLE|FDF_RW, nullptr, HALFTONEFX_SET_Range<&extHalftoneFX::Shade, 1> },
   { "ThresholdMin", FDF_DOUBLE|FDF_RW, nullptr, HALFTONEFX_SET_ThresholdMin },
   { "ThresholdMax", FDF_DOUBLE|FDF_RW, nullptr, HALFTONEFX_SET_ThresholdMax },
   { "InkColour",    FDF_STRUCT|FDF_RW, nullptr, HALFTONEFX_SET_Colour<&extHalftoneFX::InkColour>, "FRGB" },
   { "PaperColour",  FDF_STRUCT|FDF_RW, nullptr, HALFTONEFX_SET_Colour<&extHalftoneFX::PaperColour>, "FRGB" },
   { "Lattice",      FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, HALFTONEFX_SET_Enum<&extHalftoneFX::Lattice, HTL::RADIAL>, &clHalftoneFXHTL },
   { "Shape",        FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, HALFTONEFX_SET_Enum<&extHalftoneFX::Shape, HTD::CELL>, &clHalftoneFXHTD },
   { "Channel",      FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, HALFTONEFX_SET_Enum<&extHalftoneFX::Channel, MCH::LUMINANCE>, &clHalftoneFXMCH },
   { "Polarity",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, HALFTONEFX_SET_Enum<&extHalftoneFX::Polarity, HTP::LIGHT>, &clHalftoneFXHTP },
   { "SampleMode",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, HALFTONEFX_SET_Enum<&extHalftoneFX::SampleMode, HTA::POINT>, &clHalftoneFXHTA },
   { "ToneResponse", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, HALFTONEFX_SET_Enum<&extHalftoneFX::ToneResponse, HTR::RADIUS>, &clHalftoneFXHTR },
   { "ColourSource", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, HALFTONEFX_SET_ColourSource, &clHalftoneFXHTC },
   { "Order",        FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, HALFTONEFX_SET_Enum<&extHalftoneFX::Order, HTO::SMALLEST_FIRST>, &clHalftoneFXHTO },
   { "OutputMode",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, HALFTONEFX_SET_OutputMode, &clHalftoneFXFOM },
   { "ToneMap",      FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, HALFTONEFX_GET_ToneMap, HALFTONEFX_SET_ToneMap, CLASSID::FILTEREFFECT },
   { "XMLDef",       FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_halftonefx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::HALFTONEFX),
      fl::Name("HalftoneFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clHalftoneFXActions),
      fl::Fields(clHalftoneFXFields),
      fl::Size(sizeof(extHalftoneFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

filter_operation describe_halftonefx(const extFilterEffect *Effect)
{
   const auto &halftone = *(const extHalftoneFX *)Effect;
   const bool uses_primary = halftone.uses_primary_input();
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) { return ((const extHalftoneFX *)Step.Effect)->sampling(); },
      .Primary = uses_primary ? filter_input_kind::IMAGE : filter_input_kind::ANY,
      .Format = halftone.Extension.Format,
      .PrimaryOptional = not uses_primary,
      .NumericClipValue = 0.0f,
      .PointReachIncludesSampling = true
   };
}
