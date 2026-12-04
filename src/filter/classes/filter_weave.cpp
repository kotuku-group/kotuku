/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

-CLASS-
WeaveFX: Generates procedural woven cloth from interlacing warp and weft yarns.

WeaveFX is a source effect that takes no primary input.  It models cloth as vertical warp yarns, spaced by
#WarpSpacing, interlaced with horizontal weft yarns, spaced by #WeftSpacing.  #Pattern selects which yarn lies on
top at each crossing: `PLAIN` tabby, `TWILL`, `HERRINGBONE`, `SATIN`, `BASKET`, or a `CUSTOM` lift matrix given by
#Draft.  #FloatOver, #FloatUnder, #TwillStep and #ChevronWidth tune the selected pattern, and their default of 0
selects an idiomatic weave for each pattern.  Every sample is evaluated from its position alone, so clipped, partial
and full redraws produce identical values.

Lengths are in primitive units.  Percentages in #WarpSpacing and #OriginX refer to the width of the filter region,
percentages in #WeftSpacing and #OriginY refer to its height, and percentages in #WarpWidth and #WeftWidth refer to
the resolved spacing of their yarns.  Percentages in #WobbleScale refer to the normalised diagonal of the filter
region (`sqrt((width^2 + height^2) / 2)`).  #Angle rotates the cloth about its origin.

#Content selects the generated field:

<list type="bullet">
<li>`COLOUR`: Shaded cloth drawn in #WarpColour and #WeftColour, or textured by #WarpMap and #WeftMap, over
#GapColour in the open pores.  #Shading darkens yarn edges, crossings and ply grooves, and #HueJitter,
#ChromaJitter and #LightJitter vary the colour of each yarn in OKLCH.</li>
<li>`HEIGHT`: A relief field that rises from #GapHeight in the pores to #PeakHeight on the yarn crests, shaped
across each yarn by #Profile and undulating over and under the crossings by #Crimp.</li>
<li>`MASK`: Yarn coverage in [0, 1].</li>
<li>`ID`: A seeded hash in (0, 1) for each yarn, and 0 in the pores, which can drive @GradientMapFX to colour
individual threads.</li>
<li>`DIRECTION`: The unit tangent of the top yarn, as a `VECTOR_F32` surface that can steer @FlowFX fibres.  This
requires `OutputMode = VECTOR`, and is `(0, 0)` in the pores.</li>
</list>

#Twist, #TwistPlies and #TwistDepth cut helical ply grooves along each yarn, and #FibreDepth and #FibreScale add fine
spun striations.  #Slub thickens and thins each yarn irregularly along its length, and #Wobble lets the yarn centres
wander for a hand-woven look.  Ply grooves, fibres, #Crimp and #Profile shape the relief and the shading, so in `COLOUR`
content they have no effect when #Shading is 0.  When yarns shrink below the pixel scale, the cloth fades smoothly to
its area-weighted mean colour or height instead of producing moiré patterns.

In `IMAGE` #OutputMode, `HEIGHT`, `MASK` and `ID` content are clamped to [0, 1] and drawn in opaque greyscale, or
through #ColourMap or #Stops.  Set #OutputMode to `HEIGHT` for an unclamped floating-point surface that feeds
@LightingFX without 8-bit terracing.  `COLOUR` content cannot be combined with a numeric #OutputMode.

#PeriodX and #PeriodY repeat the cloth, including all seeded variation, after a whole number of yarns, so that a
single period can be repeated seamlessly by @TileFX.

For fuzzy wool, flannel or brushed cotton, render a second WeaveFX with the same pattern settings in `DIRECTION`
content and bind it as the @FlowFX.FieldFilter of a @FlowFX in `INPUT_VECTOR` #FlowFX.FieldMode.  Short, fine
strands then grow along each yarn, turn where the top yarn changes from warp to weft, and stop in the open pores.
Draw the strands in `COLOUR` content as a translucent layer over the cloth, or light the @FlowFX height with
@LightingFX using the `COLOUR` weave as the albedo for a densely brushed nap.

#WarpWidth, #WeftWidth, #Crimp, #TwistDepth, #FibreDepth, #Slub, #Wobble, #PeakHeight, #GapHeight and #Shading can
also vary across the area through parameter maps configured with @FilterEffect.SetKey(), for example
`fx.acSetKey('WarpWidth', 'wear 0% 80%')` to wear the warp threads away.  Each map is sampled at the output pixel.

In SVG, the effect is declared with the `xvg:feWeave` element and its parameter maps with `xvg:param` children.  See
#XMLDef and the @SVG class for the attributes.

-END-

TODO:
* Built-in yarn colour striping (`WarpAltColour` / `WeftAltColour` / `StripePattern`): Direct zero-graph gingham,
  houndstooth, and simple tartan checks without constructing upstream stripe images.
* `GapMap` named input: Optional textured backing beneath open pores (e.g. lace over velvet or printed lining).

*********************************************************************************************************************/

#include "weave_pattern.h"
#include "../filter_colour_ramp.h"
#include <optional>

//********************************************************************************************************************
// Every map is sampled at the un-wobbled output pixel, so none of them extends the region read from its producer.

enum weave_param : uint16_t {
   WEAVE_PARAM_WARP_WIDTH, WEAVE_PARAM_WEFT_WIDTH, WEAVE_PARAM_CRIMP, WEAVE_PARAM_TWIST_DEPTH,
   WEAVE_PARAM_FIBRE_DEPTH, WEAVE_PARAM_SLUB, WEAVE_PARAM_WOBBLE, WEAVE_PARAM_PEAK_HEIGHT, WEAVE_PARAM_GAP_HEIGHT,
   WEAVE_PARAM_SHADING
};

static constexpr double WEAVE_UNBOUNDED = std::numeric_limits<double>::infinity();

static constexpr FRGB WEAVE_WARP_COLOUR = { 217.0f / 255.0f, 206.0f / 255.0f, 184.0f / 255.0f, 1.0f };
static constexpr FRGB WEAVE_WEFT_COLOUR = { 194.0f / 255.0f, 180.0f / 255.0f, 154.0f / 255.0f, 1.0f };
static constexpr FRGB WEAVE_GAP_COLOUR = { 0.0f, 0.0f, 0.0f, 0.0f };

static constexpr std::array glWeaveParams {
   filter_param_desc { "WarpWidth", "warpWidth", WEAVE_PARAM_WARP_WIDTH,
      filter_param_kind::UNIT, filter_param_cadence::PIXEL, 0.0, WEAVE_UNBOUNDED },
   filter_param_desc { "WeftWidth", "weftWidth", WEAVE_PARAM_WEFT_WIDTH,
      filter_param_kind::UNIT, filter_param_cadence::PIXEL, 0.0, WEAVE_UNBOUNDED },
   filter_param_desc { "Crimp", "crimp", WEAVE_PARAM_CRIMP,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "TwistDepth", "twistDepth", WEAVE_PARAM_TWIST_DEPTH,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "FibreDepth", "fibreDepth", WEAVE_PARAM_FIBRE_DEPTH,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 },
   filter_param_desc { "Slub", "slub", WEAVE_PARAM_SLUB,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 0.75 },
   filter_param_desc { "Wobble", "wobble", WEAVE_PARAM_WOBBLE,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 0.5 },
   filter_param_desc { "PeakHeight", "peakHeight", WEAVE_PARAM_PEAK_HEIGHT,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, WEAVE_UNBOUNDED },
   filter_param_desc { "GapHeight", "gapHeight", WEAVE_PARAM_GAP_HEIGHT,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, -WEAVE_UNBOUNDED, WEAVE_UNBOUNDED },
   filter_param_desc { "Shading", "shading", WEAVE_PARAM_SHADING,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 1.0 }
};

//********************************************************************************************************************

class extWeaveFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::WEAVEFX;
   static constexpr CSTRING CLASS_NAME = "WeaveFX";
   using create = kt::Create<extWeaveFX>;

   // Exported fields are declared first, in the order of the field table, so that their concrete offsets match it.
   // Eight-byte aligned fields precede four-byte aligned fields to avoid padding between them.
   std::string ColourMap;
   std::string Draft;
   kt::vector<GradientStop> Stops;
   int64_t Seed = 0;
   Unit WarpSpacing = Unit(0.04, FD_SCALED);
   Unit WeftSpacing = Unit(0.04, FD_SCALED);
   Unit WarpWidth = Unit(0.8, FD_SCALED);
   Unit WeftWidth = Unit(0.8, FD_SCALED);
   Unit OriginX = Unit(0.0, FD_SCALED);
   Unit OriginY = Unit(0.0, FD_SCALED);
   Unit WobbleScale = Unit(0.25, FD_SCALED);
   double Angle = 0.0;
   double Crimp = 0.5;
   double PeakHeight = 1.0;
   double GapHeight = 0.0;
   double HeightJitter = 0.0;
   double Shading = 0.35;
   double HueJitter = 0.0;
   double ChromaJitter = 0.0;
   double LightJitter = 0.0;
   double Twist = 0.0;
   double TwistDepth = 0.25;
   double FibreDepth = 0.0;
   double FibreScale = 6.0;
   double Slub = 0.0;
   double Wobble = 0.0;
   FRGB WarpColour = WEAVE_WARP_COLOUR;
   FRGB WeftColour = WEAVE_WEFT_COLOUR;
   FRGB GapColour = WEAVE_GAP_COLOUR;
   WVP Pattern = WVP::PLAIN;
   FLP Profile = FLP::CYLINDER;
   WVK Content = WVK::COLOUR;
   FOM OutputMode = FOM::IMAGE;
   LFM FillMode = LFM::CONTINUOUS;
   VSM ResampleMethod = VSM::BILINEAR;
   int FloatOver = 0;
   int FloatUnder = 0;
   int TwillStep = 0;
   int ChevronWidth = 4;
   int TwistPlies = 2;
   int PeriodX = 0;
   int PeriodY = 0;

   std::array<filter_named_input, 2> MapInputs = {{
      { "WarpMap", { .ContributesRegion = false, .Optional = true, .ValidateProducerFormat = true,
         .WholeProducer = true } },
      { "WeftMap", { .ContributesRegion = false, .Optional = true, .ValidateProducerFormat = true,
         .WholeProducer = true } }
   }};

   static bool slot_active(const extFilterEffect *Effect, size_t Slot) {
      return ((const extWeaveFX *)Effect)->Content IS WVK::COLOUR;
   }

   filter_effect_extension Extension = {
      std::span(MapInputs), filter_surface_format::RGBA8, slot_active, glWeaveParams
   };

   weave_draft LiftDraft;
   std::unique_ptr<GradientColours> Colours;
   objBitmap *Bitmap = nullptr;
   bool Dirty = true;
   agg::trans_affine CacheTransform;
   TClipRectangle<double> CacheRegion = {};
   TClipRectangle<double> CacheDomain = {};
   TClipRectangle<int> CacheClip = {};
   VCS CacheColourSpace = VCS::INHERIT;

   extWeaveFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::NONE;
      FilterExtension = &Extension;
   }

   ~extWeaveFX() {
      if (Bitmap) FreeResource(Bitmap);
   }
};

//********************************************************************************************************************

static void update_weave_format(extWeaveFX *Self)
{
   if ((Self->Content IS WVK::DIRECTION) or (Self->OutputMode IS FOM::VECTOR)) {
      Self->Extension.Format = filter_surface_format::VECTOR_F32;
   }
   else Self->Extension.Format = (Self->OutputMode IS FOM::HEIGHT) ?
      filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8;
}

//********************************************************************************************************************
// Writes the numeric result or the straight-alpha sRGB result from working-space premultiplied colour.

struct weave_writer {
   objBitmap *Bitmap;
   float *Data;
   std::ptrdiff_t RowFloats;
   bool LinearRGB;
   uint8_t R = 0, G = 0, B = 0, A = 0;

   weave_writer(objBitmap *Target, float *Floats, const filter_surface_view &Layout, bool Linear) :
      Bitmap(Target), Data(Floats), RowFloats(Layout.Stride / std::ptrdiff_t(sizeof(float))), LinearRGB(Linear) {
      if (Bitmap) {
         const auto &fmt = *Bitmap->ColourFormat;
         R = fmt.RedPos >> 3;
         G = fmt.GreenPos >> 3;
         B = fmt.BluePos >> 3;
         A = fmt.AlphaPos >> 3;
      }
   }

   uint8_t *pixel(int X, int Y) const {
      return Bitmap->Data + std::ptrdiff_t(Y) * Bitmap->LineWidth + std::ptrdiff_t(X) * 4;
   }

   static uint8_t byte(double Value) {
      return uint8_t(std::lround(std::clamp(Value, 0.0, 1.0) * 255.0));
   }

   void scalar(int X, int Y, double Value, const GradientColours *Colours) const {
      if (Data) {
         Data[std::ptrdiff_t(Y) * RowFloats + X] = float(Value);
         return;
      }

      auto out = pixel(X, Y);
      if (Colours) write_colour_ramp_pixel(*Colours, Value, out, R, G, B, A);
      else {
         const auto grey = byte(LinearRGB ? filter_oklch::linear_to_srgb(Value) : Value);
         out[R] = out[G] = out[B] = grey;
         out[A] = 255;
      }
   }

   void vector(int X, int Y, const flow_vec2 &Value) const {
      auto out = Data + std::ptrdiff_t(Y) * RowFloats + std::ptrdiff_t(X) * 2;
      out[0] = float(Value.X);
      out[1] = float(Value.Y);
   }

   void colour(int X, int Y, const weave_rgba &Value) const {
      auto out = pixel(X, Y);
      out[A] = byte(Value.A);
      if (not out[A]) {
         out[R] = out[G] = out[B] = 0;
         return;
      }

      auto encode = [&](double Component) {
         const double straight = Component / Value.A;
         return byte(LinearRGB ? filter_oklch::linear_to_srgb(straight) : straight);
      };
      out[R] = encode(Value.R);
      out[G] = encode(Value.G);
      out[B] = encode(Value.B);
   }
};

//********************************************************************************************************************
// Samples the whole producer in pattern space or in the current yarn's local coordinates.

struct weave_map_source {
   filter_rgba_sampler Sampler = {};
   agg::trans_affine ToScene;
   std::optional<filter_tap_resolver> Resolver;
   int OriginX = 0, OriginY = 0;
   uint8_t R = 0, G = 0, B = 0, A = 0;
   bool Bound = false, HasPixels = false, Local = false, Nearest = false;

   weave_rgba sample(const weave_yarn &Yarn, const flow_vec2 &Position) const {
      if (not HasPixels) return {};
      double x = Local ? Yarn.U : Position.X;
      double y = Local ? Yarn.V : Position.Y;
      ToScene.transform(&x, &y);
      x = (x - 0.5) - OriginX;
      y = (y - 0.5) - OriginY;

      uint8_t rgba[4];
      if (Resolver) Sampler.sample(rgba, x, y, *Resolver, Nearest, A);
      else {
         const auto edge = Local ? FEM::CLAMP : FEM::TRANSPARENT;
         if (Nearest) Sampler.sample<filter_interpolation::NEAREST>(rgba, x, y, edge, A);
         else Sampler.sample<filter_interpolation::BILINEAR>(rgba, x, y, edge, A);
      }
      constexpr double inv = 1.0 / 255.0;
      return { rgba[R] * inv, rgba[G] * inv, rgba[B] * inv, rgba[A] * inv };
   }
};

static ERR prepare_weave_map(extWeaveFX *Self, const filter_named_input &Slot, const agg::trans_affine &PrintToScene,
   weave_map_source &Source)
{
   if (not Slot.Reference) return ERR::Okay;
   Source.Bound = true;
   Source.Local = Self->FillMode IS LFM::LOCAL;
   Source.Nearest = Self->ResampleMethod IS VSM::NEIGHBOUR;

   filter_surface_view raw, view;
   if (auto error = get_named_filter_bitmap(Self, Slot.Name, raw); error != ERR::Okay) return error;
   if ((not raw.Bitmap) or (raw.Bitmap->BytesPerPixel != 4)) return ERR::InvalidState;
   if (auto error = working_input(Self, raw, CS::SRGB, filter_alpha::STRAIGHT, view); error != ERR::Okay) return error;
   auto valid = view.Valid;
   valid.shrinking(raw.Valid);
   if (not valid.valid()) return ERR::Okay;

   if (Source.Local) {
      const auto input = planned_named_input(Self, Slot.Name);
      if ((not input) or (not input->Producer)) return ERR::InvalidState;
      const auto &bounds = input->Producer->Subregion;
      if (not bounds.valid()) return ERR::Okay;

      const auto &render = *Self->Filter->Render;
      Source.ToScene.scale(bounds.width(), bounds.height());
      Source.ToScene.translate(bounds.left, bounds.top);
      Source.ToScene *= render.ToScene;
      if (filter_resolves_taps(render.ToScene, FEM::CLAMP)) {
         Source.Resolver.emplace(filter_region_resolver(render.Transform, bounds,
            render.VectorClip.left - view.OriginX, render.VectorClip.top - view.OriginY, FEM::CLAMP));
      }
      else valid = filter_producer_region(render.Transform, bounds, valid);
   }
   else Source.ToScene = PrintToScene;

   if (not finite_transform(Source.ToScene)) return ERR::InvalidValue;
   if (not valid.valid()) return ERR::Okay;

   Source.OriginX = view.OriginX;
   Source.OriginY = view.OriginY;
   const auto fmt = view.Bitmap->ColourFormat;
   Source.R = fmt->RedPos >> 3;
   Source.G = fmt->GreenPos >> 3;
   Source.B = fmt->BluePos >> 3;
   Source.A = fmt->AlphaPos >> 3;
   Source.Sampler = { view.Data, view.Stride, valid.left, valid.top, valid.right, valid.bottom };
   Source.HasPixels = true;
   return ERR::Okay;
}

//********************************************************************************************************************
// Filters scalar or premultiplied colour samples. Each family fades to its mean independently so that a strongly
// anisotropic transform can preserve the resolved yarns while averaging the sub-pixel ones.

struct weave_raster {
   const weave_pattern &Pattern;
   const weave_geometry &Geometry;
   weave_yarn_detail Warp, Weft;
   const std::optional<weave_wobble> &Wobble;
   const agg::trans_affine &ToPattern;
   weave_minification Minification;
   double WobbleAmount = 0.0;

   flow_vec2 displace(const flow_vec2 &Point) const {
      return Wobble ? Wobble->displace(Point.X, Point.Y, WobbleAmount) : Point;
   }

   weave_sample sample(const flow_vec2 &Point, double FootprintScale = 1.0) const {
      return sample_weave(Pattern, Geometry, Point.X, Point.Y, Warp, Weft, FootprintScale);
   }

   template<class Evaluate>
   auto filtered(const flow_vec2 &Point, Evaluate Eval) const {
      const auto position = displace(Point);
      const auto &mini = Minification;
      const double min_blend = std::min(mini.WarpBlend, mini.WeftBlend);
      const double max_blend = std::max(mini.WarpBlend, mini.WeftBlend);
      if (max_blend <= 0.0) return Eval(sample(position), position);

      auto mean = [&](weave_sample Sample) {
         Sample.WarpOnTop = false;
         const auto weft_over = Eval(Sample, position);
         Sample.WarpOnTop = true;
         return weave_lerp(weft_over, Eval(Sample, position), mini.WarpOver);
      };
      if (min_blend >= 1.0) return mean({ mini.Warp, mini.Weft, false });

      const auto centre = sample(position);
      auto outside = centre;
      if (mini.WarpBlend >= mini.WeftBlend) {
         outside.Warp = mini.Warp;
         outside.Weft.Height = centre.Weft.CrossHeight * mini.WeftLift;
      }
      else {
         outside.Weft = mini.Weft;
         outside.Warp.Height = centre.Warp.CrossHeight * mini.WarpLift;
      }
      const auto far = (min_blend IS max_blend) ? mean({ mini.Warp, mini.Weft, false }) :
         weave_lerp(mean(outside), mean({ mini.Warp, mini.Weft, false }), min_blend / max_blend);
      if (max_blend >= 1.0) return far;

      // Rotated 2x2 sample grid offsets in scene pixels, transformed as vectors.
      constexpr flow_vec2 taps[] = {
         { -0.375, -0.125 }, { 0.125, -0.375 }, { -0.125, 0.375 }, { 0.375, 0.125 }
      };
      auto grid = [&] {
         auto eval_tap = [&](const flow_vec2 &Tap) {
            const auto point = displace({
               Point.X + Tap.X * ToPattern.sx + Tap.Y * ToPattern.shx,
               Point.Y + Tap.X * ToPattern.shy + Tap.Y * ToPattern.sy
            });
            return Eval(sample(point, 0.5), point);
         };
         return weave_lerp(weave_lerp(eval_tap(taps[0]), eval_tap(taps[1]), 0.5),
            weave_lerp(eval_tap(taps[2]), eval_tap(taps[3]), 0.5), 0.5);
      };
      const auto fine = (mini.SubsampleBlend >= 1.0) ? grid() :
         weave_lerp(Eval(centre, position), grid(), mini.SubsampleBlend);
      return weave_lerp(fine, far, max_blend);
   }
};

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.

Draw fails with `ERR::InvalidValue` if #Content and #OutputMode disagree, if a `SATIN` or `CUSTOM` #Pattern cannot be
woven from its settings, or if #PeriodX and #PeriodY are not whole multiples of the pattern repeat or are combined with
a rotation.  It fails with `ERR::OutOfRange` if the drawn area lies too many yarns from the origin to be evaluated
precisely, or if a numeric height cannot be stored as a 32-bit float.
-END-
*********************************************************************************************************************/

static ERR WEAVEFX_Draw(extWeaveFX *Self, struct acDraw *Args)
{
   kt::Log log(__FUNCTION__);

   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;

   const WVK content = Self->Content;
   const bool colour = content IS WVK::COLOUR;
   const bool relief = content IS WVK::HEIGHT;
   const bool direction = content IS WVK::DIRECTION;
   const bool numeric = Self->OutputMode != FOM::IMAGE;
   if ((colour and numeric) or (direction != (Self->OutputMode IS FOM::VECTOR))) {
      return log.warning(ERR::InvalidValue);
   }

   weave_pattern pattern;
   if (auto error = resolve_weave_pattern(Self->Pattern, Self->FloatOver, Self->FloatUnder, Self->TwillStep,
       Self->ChevronWidth, pattern, &Self->LiftDraft); error != ERR::Okay) return log.warning(error);
   if (not valid_weave_period(pattern, Self->PeriodX, Self->PeriodY, Self->Angle)) {
      return log.warning(ERR::InvalidValue);
   }

   // A parameter map can vary each value anywhere between the constant and its mapped range.

   const bool param_mapped = has_param_maps(Self);
   auto bounds = [&](weave_param ID, double Constant) -> std::pair<double, double> {
      double min, max;
      param_range_bounds(Self, ID, Constant, min, max);
      return { min, max };
   };

   if (relief) {
      const auto [gap_min, gap_max] = bounds(WEAVE_PARAM_GAP_HEIGHT, Self->GapHeight);
      const double peak = (bounds(WEAVE_PARAM_PEAK_HEIGHT, Self->PeakHeight).second * (1.0 + Self->HeightJitter)) *
         (1.0 + 0.25 * bounds(WEAVE_PARAM_SLUB, Self->Slub).second);
      const double gap = std::max(std::abs(gap_min), std::abs(gap_max));
      if ((not std::isfinite(peak)) or (numeric and ((peak > std::numeric_limits<float>::max()) or
          (gap > std::numeric_limits<float>::max())))) return log.warning(ERR::OutOfRange);
   }

   filter_surface_view layout;
   float *floats = nullptr;
   if (numeric) {
      if (auto error = get_numeric_target(Self, layout, floats); error != ERR::Okay) return error;
   }
   else if ((not Self->Target) or (Self->Target->BytesPerPixel != 4)) return ERR::InvalidState;

   const auto &render = *Self->Filter->Render;
   const auto clip = render.VectorClip;
   const int width = clip.width(), height = clip.height();
   if ((width <= 0) or (height <= 0)) return ERR::Okay;

   // Express the primitive subregion and effect domain in primitiveUnits.

   double unit_x = 0.0, unit_y = 0.0, unit_width = 1.0, unit_height = 1.0;
   if (render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) {
      const auto &bounds = render.ClientBounds;
      unit_x = bounds.left;
      unit_y = bounds.top;
      unit_width = bounds.width();
      unit_height = bounds.height();
      if ((unit_width <= 0.0) or (unit_height <= 0.0)) return ERR::Okay;
   }

   auto to_primitive = [&](const TClipRectangle<double> &Area) -> TClipRectangle<double> {
      return { (Area.left - unit_x) / unit_width, (Area.top - unit_y) / unit_height,
         (Area.right - unit_x) / unit_width, (Area.bottom - unit_y) / unit_height };
   };
   const auto region = to_primitive(step->Subregion);
   const auto domain = to_primitive(render.FilterRegion);
   if ((not finite_region(region)) or (not finite_region(domain))) return log.warning(ERR::InvalidValue);

   auto resolve = [](const Unit &Length, double Reference) {
      return Length.scaled() ? Length.Value * Reference : Length.Value;
   };
   const double warp_spacing = resolve(Self->WarpSpacing, domain.width());
   const double weft_spacing = resolve(Self->WeftSpacing, domain.height());
   if ((not std::isfinite(warp_spacing)) or (not std::isfinite(weft_spacing)) or
       (warp_spacing <= 0.0) or (weft_spacing <= 0.0)) return log.warning(ERR::InvalidValue);

   // Sample at scene pixel centres so shifting the clip origin cannot change the pattern's rounding.

   const double angle = std::fmod(Self->Angle, 360.0);
   const double radians = angle * agg::pi / 180.0;
   agg::trans_affine primitive_to_scene;
   primitive_to_scene.scale(unit_width, unit_height);
   primitive_to_scene.translate(unit_x, unit_y);
   primitive_to_scene *= render.ToScene;

   agg::trans_affine to_pattern;
   if (angle != 0.0) to_pattern.rotate(radians);
   to_pattern.translate(domain.left + resolve(Self->OriginX, domain.width()),
      domain.top + resolve(Self->OriginY, domain.height()));
   to_pattern *= primitive_to_scene;
   if (not invert_filter_transform(to_pattern)) return log.warning(ERR::InvalidValue);

   to_pattern.scale(1.0 / warp_spacing, 1.0 / weft_spacing);
   TClipRectangle<double> samples = { double(clip.left), double(clip.top), double(clip.right), double(clip.bottom) };
   if (not transform_filter_region(samples, to_pattern)) return log.warning(ERR::InvalidValue);
   constexpr double limit = WEAVE_LATTICE_LIMIT - 1.0; // Includes room for wobble beyond a subsample.
   if ((samples.left <= -limit) or (samples.right >= limit) or (samples.top <= -limit) or (samples.bottom >= limit)) {
      return log.warning(ERR::OutOfRange);
   }

   const uint64_t seed = uint64_t(Self->Seed);
   const bool use_relief = relief or (colour and (bounds(WEAVE_PARAM_SHADING, Self->Shading).second > 0.0));
   auto width_ratio = [](const Unit &Width, double Spacing) {
      return std::min(1.0, Width.scaled() ? Width.Value : Width.Value / Spacing);
   };
   const weave_geometry geometry {
      .WarpWidth = width_ratio(Self->WarpWidth, warp_spacing),
      .WeftWidth = width_ratio(Self->WeftWidth, weft_spacing),
      .PixelX = std::hypot(to_pattern.sx, to_pattern.shx),
      .PixelY = std::hypot(to_pattern.shy, to_pattern.sy),
      .Profile = use_relief ? Self->Profile : FLP::FLAT,
      .Crimp = use_relief ? Self->Crimp : 0.0,
      .PeriodX = Self->PeriodX,
      .PeriodY = Self->PeriodY,
      .Seed = seed,
      .Slub = Self->Slub,
      .TwistDepth = use_relief ? Self->TwistDepth : 0.0,
      .FibreDepth = use_relief ? Self->FibreDepth : 0.0,
      .FibreScale = Self->FibreScale,
      .TwistPlies = Self->TwistPlies
   };

   const bool mapped = colour and (Self->MapInputs[0].Reference or Self->MapInputs[1].Reference);
   weave_map_source warp_map, weft_map;
   if (mapped) {
      agg::trans_affine print_to_scene;
      print_to_scene.scale(warp_spacing, weft_spacing);
      print_to_scene.translate(domain.left, domain.top);
      print_to_scene *= primitive_to_scene;
      if (auto error = prepare_weave_map(Self, Self->MapInputs[0], print_to_scene, warp_map); error != ERR::Okay) {
         return error;
      }
      if (auto error = prepare_weave_map(Self, Self->MapInputs[1], print_to_scene, weft_map); error != ERR::Okay) {
         return error;
      }
   }

   const auto colour_space = effect_colour_space(Self);
   const bool linear_rgb = colour_space IS VCS::LINEAR_RGB;
   const bool use_cache = (not numeric) and (not mapped) and (not param_mapped) and
      (render.BitmapBytes <= MAX_RETAINED_FILTER_BYTES);
   if (param_mapped) Self->Dirty = true; // A producer can change without notifying this effect.
   objBitmap *dest_bitmap = Self->Target;
   auto copy_cached = [&]() {
      return gfx::CopyArea(Self->Bitmap, Self->Target, BAF::NIL, 0, 0, width, height, 0, 0);
   };

   if (use_cache) {
      if (not Self->Bitmap) {
         Self->Dirty = true;
         Self->Bitmap = objBitmap::create::local(fl::Name("weave_bmp"), fl::Width(width), fl::Height(height),
            fl::BitsPerPixel(32), fl::Flags(BMF::ALPHA_CHANNEL), fl::BlendMode(BLM::NONE), fl::ColourSpace(CS::SRGB));
         if (not Self->Bitmap) return ERR::CreateObject;
      }
      else if ((Self->Bitmap->Width != width) or (Self->Bitmap->Height != height)) {
         Self->Dirty = true;
         if (auto error = Self->Bitmap->resize(width, height); error != ERR::Okay) return error;
      }

      if ((not Self->CacheTransform.is_equal(to_pattern, 0.0)) or (Self->CacheColourSpace != colour_space) or
          (Self->CacheClip.as_array() != clip.as_array()) or (Self->CacheRegion.as_array() != region.as_array()) or
          (Self->CacheDomain.as_array() != domain.as_array())) Self->Dirty = true;

      if (not Self->Dirty) return copy_cached();
      dest_bitmap = Self->Bitmap;
   }

   const weave_writer writer(dest_bitmap, floats, layout, linear_rgb);
   const weave_base_colour warp(Self->WarpColour), weft(Self->WeftColour);
   auto gap = weave_base_colour(Self->GapColour).working(linear_rgb);
   gap.R *= gap.A;
   gap.G *= gap.A;
   gap.B *= gap.A;
   const weave_colour_params colour_params {
      Self->Shading, Self->HueJitter, Self->ChromaJitter, Self->LightJitter, seed, linear_rgb
   };
   const double height_jitter = Self->HeightJitter;
   const auto colours = Self->Colours.get();
   const double sin_angle = std::sin(radians), cos_angle = std::cos(radians);

   // Yarn detail is prepared for the largest mapped amount, so that a map can enable a feature that the constant
   // field leaves off.

   weave_geometry detail = geometry;
   if (use_relief) {
      detail.TwistDepth = bounds(WEAVE_PARAM_TWIST_DEPTH, Self->TwistDepth).second;
      detail.FibreDepth = bounds(WEAVE_PARAM_FIBRE_DEPTH, Self->FibreDepth).second;
   }
   detail.Slub = bounds(WEAVE_PARAM_SLUB, Self->Slub).second;
   const double twist = ((detail.TwistDepth > 0.0) or (detail.FibreDepth > 0.0)) ? Self->Twist : 0.0;

   std::optional<weave_wobble> wobble;
   if (bounds(WEAVE_PARAM_WOBBLE, Self->Wobble).second > 0.0) {
      const double diagonal = std::hypot(domain.width() * INV_SQRT2, domain.height() * INV_SQRT2);
      const double scale = resolve(Self->WobbleScale, diagonal);
      if ((not std::isfinite(scale)) or (scale <= 0.0)) return log.warning(ERR::OutOfRange);
      wobble.emplace(Self->Wobble, warp_spacing / scale, weft_spacing / scale, Self->PeriodX, Self->PeriodY, seed);
   }

   const double warp_over = weave_minification::minified(geometry) ? pattern.warp_over_fraction() : 0.0;
   const weave_raster raster { pattern, geometry,
      weave_detail(detail, twist, weft_spacing / warp_spacing, Self->PeriodY),
      weave_detail(detail, twist, warp_spacing / weft_spacing, Self->PeriodX),
      wobble, to_pattern, weave_minification(warp_over, geometry), Self->Wobble };

   std::array<filter_param_sampler, glWeaveParams.size()> maps;
   if (param_mapped) {
      // Width maps resolve percentages against their pitch, matching the constant fields.
      auto length = [](const Unit &Width, double Spacing) {
         return Width.scaled() ? Width.Value * Spacing : Width.Value;
      };
      const std::array<double, glWeaveParams.size()> constants {
         length(Self->WarpWidth, warp_spacing), length(Self->WeftWidth, weft_spacing), Self->Crimp,
         Self->TwistDepth, Self->FibreDepth, Self->Slub, Self->Wobble, Self->PeakHeight, Self->GapHeight,
         Self->Shading
      };
      for (const auto &param : glWeaveParams) {
         const double reference = (param.ParamID IS WEAVE_PARAM_WARP_WIDTH) ? warp_spacing :
            (param.ParamID IS WEAVE_PARAM_WEFT_WIDTH) ? weft_spacing : 1.0;
         if (auto error = prepare_param_sampler(Self, param.ParamID, constants[param.ParamID], maps[param.ParamID],
             reference); error != ERR::Okay) return log.warning(error);
      }
   }

   auto colour_sampler = [&](const weave_colour_params &Params) {
      return [&, Params](const weave_sample &Sample, const flow_vec2 &Position) {
         if (not mapped) return weave_colour(Sample, warp, weft, gap, Params);
         return weave_colour(Sample, gap, [&](const weave_yarn &Yarn, bool IsWarp) {
            if (Yarn.Coverage <= 0.0) return weave_rgba{};
            const auto &map = IsWarp ? warp_map : weft_map;
            if (not map.Bound) return weave_yarn_colour(Yarn, IsWarp ? warp : weft, Params, IsWarp);
            const auto pixel = map.sample(Yarn, Position);
            if (pixel.A <= 0.0) return weave_rgba{};
            const weave_base_colour base(pixel, Params.varied() and (not Yarn.Averaged));
            return weave_yarn_colour(Yarn, base, Params, IsWarp);
         });
      };
   };
   auto scalar_sampler = [&](double Peak, double Gap) {
      return [&, Peak, Gap](const weave_sample &Sample, const flow_vec2 &) {
         return relief ? weave_height(Sample, Peak, Gap, height_jitter, seed) : weave_mask(Sample);
      };
   };

   const bool fixed_mean = (not mapped) and (not param_mapped) and
      (raster.Minification.WarpBlend >= 1.0) and (raster.Minification.WeftBlend >= 1.0);
   const auto mean_colour = (fixed_mean and colour) ?
      raster.filtered({ 0.0, 0.0 }, colour_sampler(colour_params)) : weave_rgba{};
   const double mean_scalar = (fixed_mean and (relief or (content IS WVK::MASK))) ?
      raster.filtered({ 0.0, 0.0 }, scalar_sampler(Self->PeakHeight, Self->GapHeight)) : 0.0;

   auto write_pixel = [&](int X, int Y, const flow_vec2 &Point, const weave_raster &Raster,
      const weave_colour_params &ColourParams, double Peak, double Gap) {
      switch (content) {
         case WVK::COLOUR:
            writer.colour(X, Y, fixed_mean ? mean_colour : Raster.filtered(Point, colour_sampler(ColourParams)));
            break;
         case WVK::HEIGHT:
         case WVK::MASK:
            writer.scalar(X, Y, fixed_mean ? mean_scalar : Raster.filtered(Point, scalar_sampler(Peak, Gap)),
               colours);
            break;
         case WVK::ID:
            writer.scalar(X, Y, weave_id(Raster.sample(Raster.displace(Point)), seed), colours);
            break;
         case WVK::DIRECTION:
            writer.vector(X, Y, weave_direction(Raster.sample(Raster.displace(Point)), cos_angle, sin_angle));
            break;
      }
   };

   // Mapped values replace the constant fields for each output pixel.  Relief settings stay disabled when the
   // content does not use them.

   auto write_mapped_pixel = [&](int X, int Y, const flow_vec2 &Point) {
      const int sx = clip.left + X, sy = clip.top + Y;
      auto value = [&](weave_param ID) { return maps[ID].sample_pixel(sx, sy); };
      weave_geometry local = geometry;
      local.WarpWidth = std::clamp(value(WEAVE_PARAM_WARP_WIDTH) / warp_spacing, 0.0, 1.0);
      local.WeftWidth = std::clamp(value(WEAVE_PARAM_WEFT_WIDTH) / weft_spacing, 0.0, 1.0);
      local.Slub = value(WEAVE_PARAM_SLUB);
      if (use_relief) {
         local.Crimp = value(WEAVE_PARAM_CRIMP);
         local.TwistDepth = value(WEAVE_PARAM_TWIST_DEPTH);
         local.FibreDepth = value(WEAVE_PARAM_FIBRE_DEPTH);
      }
      const weave_raster mapped_raster { pattern, local, raster.Warp, raster.Weft, wobble, to_pattern,
         weave_minification(warp_over, local), value(WEAVE_PARAM_WOBBLE) };
      auto params = colour_params;
      params.Shading = value(WEAVE_PARAM_SHADING);
      write_pixel(X, Y, Point, mapped_raster, params, value(WEAVE_PARAM_PEAK_HEIGHT),
         value(WEAVE_PARAM_GAP_HEIGHT));
   };

   auto draw_rows = [&](int Start, int End) {
      for (int y = Start; y < End; y++) {
         for (int x = 0; x < width; x++) {
            flow_vec2 point;
            map_filter_pixel_centre(to_pattern, clip.left + x, clip.top + y, point.X, point.Y);
            if (param_mapped) write_mapped_pixel(x, y, point);
            else write_pixel(x, y, point, raster, colour_params, Self->PeakHeight, Self->GapHeight);
         }
      }
   };

   const int thread_count = std::clamp(int(std::thread::hardware_concurrency()), 1, std::max(1, height / 4));
   if (thread_count IS 1) draw_rows(0, height);
   else {
      BS::thread_pool pool(thread_count);
      for (int i = 0; i < thread_count; i++) {
         pool.detach_task([&, start = int(int64_t(height) * i / thread_count),
            end = int(int64_t(height) * (i + 1) / thread_count)]() {
            draw_rows(start, end);
         });
      }
      pool.wait();
   }

   if (not use_cache) return ERR::Okay;

   Self->CacheTransform = to_pattern;
   Self->CacheRegion = region;
   Self->CacheDomain = domain;
   Self->CacheClip = clip;
   Self->CacheColourSpace = colour_space;
   Self->Dirty = false;
   return copy_cached();
}

//********************************************************************************************************************
// Field updates invalidate the cached image and notify the scene only when the value changes.

static void weave_modified(extWeaveFX *Self)
{
   Self->Dirty = true;
   effect_modified(Self);
}

template <class T> static ERR update_weave(extWeaveFX *Self, T &Field, T Value)
{
   if (Field != Value) {
      Field = Value;
      weave_modified(Self);
   }
   return ERR::Okay;
}

template <class T> static ERR update_weave_range(extWeaveFX *Self, T &Field, T Value, T Min, T Max)
{
   if constexpr (std::is_floating_point_v<T>) {
      if (not std::isfinite(Value)) return ERR::InvalidValue;
   }
   if ((Value < Min) or (Value > Max)) return ERR::OutOfRange;
   return update_weave(Self, Field, Value);
}

static ERR update_weave_unit(extWeaveFX *Self, Unit &Field, const Unit &Value, double Minimum)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Value.Value < Minimum) return ERR::OutOfRange;
   if ((Field.Value != Value.Value) or (Field.scaled() != Value.scaled())) {
      Field = Unit(Value.Value, Value.scaled() ? FD_SCALED : 0);
      weave_modified(Self);
   }
   return ERR::Okay;
}

static ERR update_weave_colour(extWeaveFX *Self, FRGB &Field, const FRGB *Value)
{
   FRGB colour = { Field.Red, Field.Green, Field.Blue, 0.0f };
   if (Value) {
      if ((not std::isfinite(Value->Red)) or (not std::isfinite(Value->Green)) or
          (not std::isfinite(Value->Blue)) or (not std::isfinite(Value->Alpha))) return ERR::InvalidValue;
      colour = {
         std::clamp(Value->Red, 0.0f, 1.0f), std::clamp(Value->Green, 0.0f, 1.0f),
         std::clamp(Value->Blue, 0.0f, 1.0f), std::clamp(Value->Alpha, 0.0f, 1.0f)
      };
   }

   if (not same_colour(Field, colour)) {
      Field = colour;
      weave_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Angle: Rotates the cloth clockwise about its origin, in degrees.

The value must be finite and defaults to 0, which runs the warp vertically.  A periodic weave (#PeriodX or #PeriodY
set) cannot be rotated, except by whole turns.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_Angle(extWeaveFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_weave(Self, Self->Angle, Value);
}

/*********************************************************************************************************************

-FIELD-
ChevronWidth: Warp columns in each half of a `HERRINGBONE` chevron.

The twill reverses direction every ChevronWidth warp yarns.  Accepts 2 to 64, and defaults to 4.  Other patterns ignore
this value.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_ChevronWidth(extWeaveFX *Self, int Value)
{
   return update_weave_range(Self, Self->ChevronWidth, Value, 2, 64);
}

/*********************************************************************************************************************

-FIELD-
ChromaJitter: Maximum OKLCH chroma variation for each yarn.

Each yarn shifts its colour's chroma by a seeded amount of up to this value, clipped to the sRGB gamut.  Accepts 0 to
0.4, and defaults to 0.  Applies to `COLOUR` content.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_ChromaJitter(extWeaveFX *Self, double Value)
{
   return update_weave_range(Self, Self->ChromaJitter, Value, 0.0, 0.4);
}

/*********************************************************************************************************************

-FIELD-
ColourMap: Colours scalar `IMAGE` output through a pre-defined colour ramp.

Applies when #Content is `HEIGHT`, `MASK` or `ID` and #OutputMode is `IMAGE`.  The clamped value selects a colour from
the named colourmap, from 0 to 1.  The following colourmaps from the matplotlib and seaborn projects are supported:
`cmap:crest`, `cmap:flare`, `cmap:icefire`, `cmap:inferno`, `cmap:magma`, `cmap:mako`, `cmap:plasma`,
`cmap:rocket`, `cmap:viridis`.

Setting a colourmap replaces custom #Stops.  Set an empty string to restore greyscale output.  Unknown names fail with
`ERR::NotFound`.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_ColourMap(extWeaveFX *Self, const std::string_view &Value)
{
   if (auto error = set_colour_ramp_map(*Self, Value); error != ERR::Okay) return error;
   weave_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Content: Selects the generated fabric field.
Lookup: WVK

`COLOUR` (the default) renders shaded cloth.  `HEIGHT` renders the yarn relief, `MASK` the yarn coverage in [0, 1],
and `ID` a seeded value in (0, 1) for each yarn, with 0 in the pores.  `DIRECTION` renders the unit tangent of the
top yarn and requires #OutputMode to be `VECTOR`.  It can steer a @FlowFX in `INPUT_VECTOR` mode to grow fibres along
the threads.

`COLOUR` content requires `OutputMode = IMAGE`.  `HEIGHT`, `MASK` and `ID` content accept `IMAGE` and `HEIGHT`
output.  A mismatch is reported when the effect is drawn.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_Content(extWeaveFX *Self, WVK Value)
{
   if ((Value < WVK::COLOUR) or (Value > WVK::DIRECTION)) return ERR::OutOfRange;
   if (Self->Content != Value) {
      Self->Content = Value;
      update_weave_format(Self);
      if (Self->Filter) Self->Filter->GraphRevision++;
      weave_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Crimp: Depth of the over-and-under undulation of each yarn.

A yarn rises where it crosses over another and dips where it passes under, with a smooth transition between.  0
gives coplanar yarns and 1 the full undulation.  Accepts 0 to 1, and defaults to 0.5.  This control accepts a
parameter map.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_Crimp(extWeaveFX *Self, double Value)
{
   return update_weave_range(Self, Self->Crimp, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Draft: Binary lift matrix for the `CUSTOM` pattern.

Rows of `0` and `1` characters, from top to bottom and separated by `/` or white space.  A `1` places the warp over
the weft at that crossing and a `0` places the weft on top.  Every row must have the same length, and the matrix can
be from 1x1 up to 64x64.  For example, `1100/0110/0011/1001` is a 2/2 twill.  Invalid text fails with
`ERR::InvalidValue`.  The draft repeats across the cloth, and its dimensions set the pattern repeat.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_Draft(extWeaveFX *Self, const std::string_view &Value)
{
   if (Self->Draft IS Value) return ERR::Okay;
   weave_draft draft;
   if (not Value.empty()) {
      if (auto error = parse_weave_draft(Value, draft); error != ERR::Okay) return error;
   }
   Self->Draft = Value;
   Self->LiftDraft = draft;
   weave_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FibreDepth: Depth of fine spun striations along each yarn.

Accepts 0 to 1, and defaults to 0.  #FibreScale sets the number of striations across a yarn, and #Twist turns them
around it.  This control accepts a parameter map.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_FibreDepth(extWeaveFX *Self, double Value)
{
   return update_weave_range(Self, Self->FibreDepth, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
FibreScale: Number of fibre striations across the width of a yarn.

Accepts values greater than 0 up to 64, and defaults to 6.  Has no effect unless #FibreDepth is greater than 0.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_FibreScale(extWeaveFX *Self, double Value)
{
   if (Value IS 0.0) return ERR::OutOfRange;
   return update_weave_range(Self, Self->FibreScale, Value, 0.0, 64.0);
}

/*********************************************************************************************************************

-FIELD-
FillMode: Selects how #WarpMap and #WeftMap are mapped onto the yarns.
Lookup: LFM

`CONTINUOUS`, the default, samples the texture in the cloth's own unrotated coordinates, measured from the top-left
corner of the filter region, so the texture turns with #Angle.  A stripe image therefore dyes the yarns that run along
its stripes, which suits tartan and gingham.  `LOCAL` stretches the producer's subregion along each yarn in its own
`(u, v)` coordinates.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_FillMode(extWeaveFX *Self, LFM Value)
{
   if ((Value != LFM::CONTINUOUS) and (Value != LFM::LOCAL)) return ERR::OutOfRange;
   return update_weave(Self, Self->FillMode, Value);
}

/*********************************************************************************************************************

-FIELD-
FloatOver: Number of crossings for which a warp yarn stays on top.

For `TWILL` and `HERRINGBONE`, the consecutive warp-over crossings (default 2).  For `SATIN`, the length of a float,
which is one less than the harness count (default 4 for a 5-harness satin), and at least 3.  For `BASKET`, the size of
each warp group (default 2).  Accepts 0 to 32, where 0 selects the pattern default.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_FloatOver(extWeaveFX *Self, int Value)
{
   return update_weave_range(Self, Self->FloatOver, Value, 0, 32);
}

/*********************************************************************************************************************

-FIELD-
FloatUnder: Number of crossings for which a warp yarn stays underneath.

For `TWILL` and `HERRINGBONE`, the consecutive warp-under crossings (default 2).  For `BASKET`, the size of each weft
group (default 2).  Accepts 0 to 32, where 0 selects the pattern default.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_FloatUnder(extWeaveFX *Self, int Value)
{
   return update_weave_range(Self, Self->FloatUnder, Value, 0, 32);
}

/*********************************************************************************************************************

-FIELD-
GapColour: Colour of the open pores between yarns.

Stored in straight sRGB RGBA format with components clamped to [0, 1].  Defaults to transparent, so the cloth can be
composited over a backing.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_GapColour(extWeaveFX *Self, FRGB *Value)
{
   return update_weave_colour(Self, Self->GapColour, Value);
}

/*********************************************************************************************************************

-FIELD-
GapHeight: Surface height in the open pores between yarns.

Used by `HEIGHT` content.  The value must be finite and defaults to 0.  This control accepts a parameter map.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_GapHeight(extWeaveFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_weave(Self, Self->GapHeight, Value);
}

/*********************************************************************************************************************

-FIELD-
HeightJitter: Maximum relative height variation for each yarn.

Each yarn's crest height is scaled by a seeded factor between `1 - HeightJitter` and `1 + HeightJitter`.  Accepts 0 to
1, and defaults to 0.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_HeightJitter(extWeaveFX *Self, double Value)
{
   return update_weave_range(Self, Self->HeightJitter, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
HueJitter: Maximum OKLCH hue variation for each yarn, in degrees.

Accepts 0 to 180, and defaults to 0.  Applies to `COLOUR` content.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_HueJitter(extWeaveFX *Self, double Value)
{
   return update_weave_range(Self, Self->HueJitter, Value, 0.0, 180.0);
}

/*********************************************************************************************************************

-FIELD-
LightJitter: Maximum OKLCH lightness variation for each yarn.

Accepts 0 to 1, and defaults to 0.  Applies to `COLOUR` content.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_LightJitter(extWeaveFX *Self, double Value)
{
   return update_weave_range(Self, Self->LightJitter, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
OriginX: Horizontal origin of the cloth.

Measured from the left edge of the filter region.  Percentages refer to the width of the filter region.  Defaults to
0.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_OriginX(extWeaveFX *Self, Unit &Value)
{
   return update_weave_unit(Self, Self->OriginX, Value, -std::numeric_limits<double>::infinity());
}

/*********************************************************************************************************************

-FIELD-
OriginY: Vertical origin of the cloth.

Measured from the top edge of the filter region.  Percentages refer to the height of the filter region.  Defaults to
0.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_OriginY(extWeaveFX *Self, Unit &Value)
{
   return update_weave_unit(Self, Self->OriginY, Value, -std::numeric_limits<double>::infinity());
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects an image or a floating-point result.
Lookup: FOM

`IMAGE`, the default, writes RGBA8 pixels.  `HEIGHT` writes an unclamped floating-point scalar surface for `HEIGHT`,
`MASK` or `ID` content, and `VECTOR` writes the floating-point tangents of `DIRECTION` content.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_OutputMode(extWeaveFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::HEIGHT) and (Value != FOM::VECTOR)) return ERR::OutOfRange;
   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      update_weave_format(Self);
      if (Self->Filter) Self->Filter->GraphRevision++;
      weave_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Pattern: Selects the interlacing pattern.
Lookup: WVP

`PLAIN` (the default) is a 1/1 tabby.  `TWILL` steps a run of #FloatOver warp-over crossings and #FloatUnder
warp-under crossings by #TwillStep on each weft, for denim and gabardine.  `HERRINGBONE` reverses the twill every
#ChevronWidth warp yarns.  `SATIN` ties each warp down once per repeat to leave long smooth floats, with #TwillStep as
the move number.  `BASKET` interlaces groups of parallel yarns.  `CUSTOM` repeats the lift matrix given by #Draft.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_Pattern(extWeaveFX *Self, WVP Value)
{
   if ((Value < WVP::PLAIN) or (Value > WVP::CUSTOM)) return ERR::OutOfRange;
   return update_weave(Self, Self->Pattern, Value);
}

/*********************************************************************************************************************

-FIELD-
PeakHeight: Crest height of the yarns.

Used by `HEIGHT` content.  The value must be finite and at least 0, and defaults to 1.  This control accepts a parameter
map.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_PeakHeight(extWeaveFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Value < 0.0) return ERR::OutOfRange;
   return update_weave(Self, Self->PeakHeight, Value);
}

/*********************************************************************************************************************

-FIELD-
PeriodX: Horizontal repeat period, in warp yarns.

The cloth, including all seeded variation, repeats after this many warp yarns.  It must be a whole multiple of the
pattern's horizontal repeat, and the cloth cannot be rotated.  Accepts 0 to 1048576, where 0 disables the
horizontal repeat.  For a seamless tile, set the tile width to `PeriodX * WarpSpacing` with #OriginX at 0.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_PeriodX(extWeaveFX *Self, int Value)
{
   return update_weave_range(Self, Self->PeriodX, Value, 0, WEAVE_MAX_PERIOD);
}

/*********************************************************************************************************************

-FIELD-
PeriodY: Vertical repeat period, in weft yarns.

The cloth, including all seeded variation, repeats after this many weft yarns.  It must be a whole multiple of the
pattern's vertical repeat, and the cloth cannot be rotated.  Accepts 0 to 1048576, where 0 disables the vertical
repeat.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_PeriodY(extWeaveFX *Self, int Value)
{
   return update_weave_range(Self, Self->PeriodY, Value, 0, WEAVE_MAX_PERIOD);
}

/*********************************************************************************************************************

-FIELD-
Profile: Cross-section shape of each yarn.
Lookup: FLP

`CYLINDER` (the default) gives round yarns.  `PARABOLA`, `COSINE` and `LINEAR` give progressively softer or more
pointed crests, and `FLAT` gives flat tape-like yarns.  Shapes the relief of `HEIGHT` content and the shading of
`COLOUR` content.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_Profile(extWeaveFX *Self, FLP Value)
{
   if ((Value < FLP::CYLINDER) or (Value > FLP::FLAT)) return ERR::OutOfRange;
   return update_weave(Self, Self->Profile, Value);
}

/*********************************************************************************************************************

-FIELD-
ResampleMethod: Selects the interpolation used to sample #WarpMap and #WeftMap.
Lookup: VSM

Accepts `AUTO`, `NEIGHBOUR` and `BILINEAR` (the default).  `AUTO` selects bilinear interpolation.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_ResampleMethod(extWeaveFX *Self, VSM Value)
{
   if ((Value != VSM::AUTO) and (Value != VSM::NEIGHBOUR) and (Value != VSM::BILINEAR)) {
      return ERR::OutOfRange;
   }
   return update_weave(Self, Self->ResampleMethod, Value);
}

/*********************************************************************************************************************

-FIELD-
Seed: Seeds every random variation.

Seeds the colour and height jitter, slubs, wobble, fibres and `ID` values.  Identical settings and seeds produce
identical cloth.  Defaults to 0.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_Seed(extWeaveFX *Self, int64_t Value)
{
   return update_weave(Self, Self->Seed, Value);
}

/*********************************************************************************************************************

-FIELD-
Shading: Strength of the built-in shading in `COLOUR` content.

Darkens yarn edges, the dips under crossings and ply grooves to give the cloth depth.  Set 0 for flat albedo
colours, for example as the albedo of a @LightingFX lit by `HEIGHT` content.  Accepts 0 to 1, and defaults to 0.35.
This control accepts a parameter map.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_Shading(extWeaveFX *Self, double Value)
{
   return update_weave_range(Self, Self->Shading, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Slub: Irregular thickening and thinning along each yarn.

Simulates the slubs of linen, raw silk and burlap.  Accepts 0 to 0.75, and defaults to 0.  This control accepts a
parameter map.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_Slub(extWeaveFX *Self, double Value)
{
   return update_weave_range(Self, Self->Slub, Value, 0.0, 0.75);
}

/*********************************************************************************************************************

-FIELD-
Stops: Draws scalar `IMAGE` output through a custom colour ramp.

Applies when #Content is `HEIGHT`, `MASK` or `ID` and #OutputMode is `IMAGE`.  At least two stops are required, or
the setter fails with `ERR::InvalidValue`.  Setting stops replaces any named #ColourMap; set an empty array to clear
the ramp.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_Stops(extWeaveFX *Self, std::span<const GradientStop> &Value)
{
   if (auto error = set_colour_ramp_stops(*Self, Value); error != ERR::Okay) return error;
   weave_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
TwillStep: Diagonal step of a twill, or the move number of a satin.

For `TWILL` and `HERRINGBONE`, the number of warps that the pattern shifts on each weft.  Positive values give a Z
(right-hand) twill and negative values an S (left-hand) twill, and the default is 1.  For `SATIN`, the move number,
which must be coprime with the harness count and lie between 2 and the harness count less 2, in either direction.  The
default picks the smallest valid move, and a 4-harness satin uses a fixed broken repeat instead.  Accepts -31 to 31,
where 0 selects the pattern default.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_TwillStep(extWeaveFX *Self, int Value)
{
   return update_weave_range(Self, Self->TwillStep, Value, -31, 31);
}

/*********************************************************************************************************************

-FIELD-
Twist: Helical ply turns for each yarn spacing along a yarn.

Positive values give a Z twist and negative values an S twist.  Accepts -16 to 16, and defaults to 0.  The twist is
visible through the ply grooves set by #TwistDepth and the fibres set by #FibreDepth.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_Twist(extWeaveFX *Self, double Value)
{
   return update_weave_range(Self, Self->Twist, Value, -16.0, 16.0);
}

/*********************************************************************************************************************

-FIELD-
TwistDepth: Depth of the ply grooves of twisted yarns.

Relative to the height of a yarn.  Accepts 0 to 1, and defaults to 0.25.  Has no effect unless #Twist is non-zero.
This control accepts a parameter map.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_TwistDepth(extWeaveFX *Self, double Value)
{
   return update_weave_range(Self, Self->TwistDepth, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
TwistPlies: Number of plies twisted into each yarn.

Accepts 1 to 6, and defaults to 2.  Has no effect unless #Twist is non-zero.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_TwistPlies(extWeaveFX *Self, int Value)
{
   return update_weave_range(Self, Self->TwistPlies, Value, 1, 6);
}

/*********************************************************************************************************************

-FIELD-
WarpColour: The base colour of warp yarns when #WarpMap is not bound.

Stored in straight sRGB RGBA format with components clamped to [0, 1].  Defaults to `#d9ceb8` (opaque), the colour of
unbleached linen.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_WarpColour(extWeaveFX *Self, FRGB *Value)
{
   return update_weave_colour(Self, Self->WarpColour, Value);
}

/*********************************************************************************************************************

-FIELD-
WarpMap: Optional upstream effect supplying a colour texture for warp yarns.

Bind an earlier image-producing effect in the same filter to colour the warp yarns in `COLOUR` content, in place of
#WarpColour.  #FillMode selects how the texture is mapped and #ResampleMethod how it is sampled.  Transparent texels
leave that part of the yarn out.  The binding is ignored for other content.

*********************************************************************************************************************/

static ERR WEAVEFX_GET_WarpMap(extWeaveFX *Self, objFilterEffect **Value)
{
   *Value = Self->MapInputs[0].Reference;
   return ERR::Okay;
}

static ERR WEAVEFX_SET_WarpMap(extWeaveFX *Self, objFilterEffect *Value)
{
   if (auto error = set_named_filter_input(Self, Self->MapInputs[0].Name, Value ? VSF::REFERENCE : VSF::NONE, Value);
       error != ERR::Okay) return error;
   Self->Dirty = true;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
WarpSpacing: Distance between neighbouring warp yarns.

Percentages refer to the width of the filter region.  The value must be finite and greater than 0, and defaults to
`4%`.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_WarpSpacing(extWeaveFX *Self, Unit &Value)
{
   if (Value.Value IS 0.0) return ERR::OutOfRange;
   return update_weave_unit(Self, Self->WarpSpacing, Value, 0.0);
}

/*********************************************************************************************************************

-FIELD-
WarpWidth: Diameter of the warp yarns.

Percentages refer to the resolved #WarpSpacing.  Widths beyond the spacing are clamped to it, and 0 omits the warp
yarns.  The value must be finite and at least 0, and defaults to `80%`.  This control accepts a parameter map, which
can wear the cloth away or tear holes in it.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_WarpWidth(extWeaveFX *Self, Unit &Value)
{
   return update_weave_unit(Self, Self->WarpWidth, Value, 0.0);
}

/*********************************************************************************************************************

-FIELD-
WeftColour: The base colour of weft yarns when #WeftMap is not bound.

Stored in straight sRGB RGBA format with components clamped to [0, 1].  Defaults to `#c2b49a` (opaque).

*********************************************************************************************************************/

static ERR WEAVEFX_SET_WeftColour(extWeaveFX *Self, FRGB *Value)
{
   return update_weave_colour(Self, Self->WeftColour, Value);
}

/*********************************************************************************************************************

-FIELD-
WeftMap: Optional upstream effect supplying a colour texture for weft yarns.

Bind an earlier image-producing effect in the same filter to colour the weft yarns in `COLOUR` content, in place of
#WeftColour.  #FillMode selects how the texture is mapped and #ResampleMethod how it is sampled.  Transparent texels
leave that part of the yarn out.  The binding is ignored for other content.

*********************************************************************************************************************/

static ERR WEAVEFX_GET_WeftMap(extWeaveFX *Self, objFilterEffect **Value)
{
   *Value = Self->MapInputs[1].Reference;
   return ERR::Okay;
}

static ERR WEAVEFX_SET_WeftMap(extWeaveFX *Self, objFilterEffect *Value)
{
   if (auto error = set_named_filter_input(Self, Self->MapInputs[1].Name, Value ? VSF::REFERENCE : VSF::NONE, Value);
       error != ERR::Okay) return error;
   Self->Dirty = true;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
WeftSpacing: Distance between neighbouring weft yarns.

Percentages refer to the height of the filter region.  The value must be finite and greater than 0, and defaults to
`4%`.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_WeftSpacing(extWeaveFX *Self, Unit &Value)
{
   if (Value.Value IS 0.0) return ERR::OutOfRange;
   return update_weave_unit(Self, Self->WeftSpacing, Value, 0.0);
}

/*********************************************************************************************************************

-FIELD-
WeftWidth: Diameter of the weft yarns.

Percentages refer to the resolved #WeftSpacing.  Widths beyond the spacing are clamped to it, and 0 omits the weft
yarns.  The value must be finite and at least 0, and defaults to `80%`.  This control accepts a parameter map.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_WeftWidth(extWeaveFX *Self, Unit &Value)
{
   return update_weave_unit(Self, Self->WeftWidth, Value, 0.0);
}

/*********************************************************************************************************************

-FIELD-
Wobble: Lateral wander of the yarn centres, as a fraction of the yarn spacing.

Bends the yarns smoothly for the irregularity of hand-woven cloth.  #WobbleScale sets the wavelength of the wander.
Accepts 0 to 0.5, and defaults to 0.  This control accepts a parameter map.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_Wobble(extWeaveFX *Self, double Value)
{
   return update_weave_range(Self, Self->Wobble, Value, 0.0, 0.5);
}

/*********************************************************************************************************************

-FIELD-
WobbleScale: Wavelength of the #Wobble wander.

Percentages refer to the normalised diagonal of the filter region.  The value must be finite and greater than 0, and
defaults to `25%`.

*********************************************************************************************************************/

static ERR WEAVEFX_SET_WobbleScale(extWeaveFX *Self, Unit &Value)
{
   if (Value.Value IS 0.0) return ERR::OutOfRange;
   return update_weave_unit(Self, Self->WobbleScale, Value, 0.0);
}

//********************************************************************************************************************

#include "filter_weave_def.c"

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feWeave`, with lower camel-case attributes named after the fields, `warpMap` and `weftMap`
references to earlier results, an `xvg:param` child for each parameter map, and a `colormap` attribute or `stop`
children for the colour ramp.  Fields at their default values are omitted.
-END-

*********************************************************************************************************************/

ERR weave_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extWeaveFX &)Base;
   auto unit = [&](std::string_view Name, const Unit &Value, double Default) {
      if ((Value.Value != Default) or (not Value.scaled())) write_filter_xml_unit(Element, Name, Value);
   };

   auto number = [&](std::string_view Name, auto Value, auto Default) {
      if (Value != Default) Element.attribute(Name, Value);
   };

   auto colour = [&](std::string_view Name, const FRGB &Value, const FRGB &Default) {
      if (not same_colour(Value, Default)) write_filter_xml_colour(Element, Name, Value);
   };

   auto choice = [&](std::string_view Name, auto Value, auto Default, const FieldDef *Choices) {
      if (Value IS Default) return;
      for (auto option = Choices; option->Name; option++) {
         if (option->Value != int(Value)) continue;
         std::string text(option->Name);
         text.front() = char(std::tolower(uint8_t(text.front())));
         Element.attribute(Name, text);
         return;
      }
      Element.Valid = false;
   };

   Element.Name = "xvg:feWeave";

   choice("pattern", Effect.Pattern, WVP::PLAIN, clWeaveFXWVP);
   choice("content", Effect.Content, WVK::COLOUR, clWeaveFXWVK);
   choice("xvg:outputMode", Effect.OutputMode, FOM::IMAGE, clWeaveFXFOM);
   choice("profile", Effect.Profile, FLP::CYLINDER, clWeaveFXFLP);
   if (not Effect.Draft.empty()) Element.attribute("draft", Effect.Draft);
   number("floatOver", Effect.FloatOver, 0);
   number("floatUnder", Effect.FloatUnder, 0);
   number("twillStep", Effect.TwillStep, 0);
   number("chevronWidth", Effect.ChevronWidth, 4);

   unit("warpSpacing", Effect.WarpSpacing, 0.04);
   unit("weftSpacing", Effect.WeftSpacing, 0.04);
   unit("warpWidth", Effect.WarpWidth, 0.8);
   unit("weftWidth", Effect.WeftWidth, 0.8);
   unit("originX", Effect.OriginX, 0.0);
   unit("originY", Effect.OriginY, 0.0);
   number("angle", Effect.Angle, 0.0);
   number("periodX", Effect.PeriodX, 0);
   number("periodY", Effect.PeriodY, 0);

   number("crimp", Effect.Crimp, 0.5);
   number("twist", Effect.Twist, 0.0);
   number("twistPlies", Effect.TwistPlies, 2);
   number("twistDepth", Effect.TwistDepth, 0.25);
   number("fibreDepth", Effect.FibreDepth, 0.0);
   number("fibreScale", Effect.FibreScale, 6.0);
   number("slub", Effect.Slub, 0.0);
   number("wobble", Effect.Wobble, 0.0);
   unit("wobbleScale", Effect.WobbleScale, 0.25);
   number("peakHeight", Effect.PeakHeight, 1.0);
   number("gapHeight", Effect.GapHeight, 0.0);
   number("heightJitter", Effect.HeightJitter, 0.0);

   colour("warpColour", Effect.WarpColour, WEAVE_WARP_COLOUR);
   colour("weftColour", Effect.WeftColour, WEAVE_WEFT_COLOUR);
   colour("gapColour", Effect.GapColour, WEAVE_GAP_COLOUR);
   choice("fillMode", Effect.FillMode, LFM::CONTINUOUS, clWeaveFXLFM);
   choice("resampleMethod", Effect.ResampleMethod, VSM::BILINEAR, clWeaveFXVSM);
   number("shading", Effect.Shading, 0.35);
   if (Effect.Seed != 0) Element.attribute("seed", Effect.Seed);
   number("hueJitter", Effect.HueJitter, 0.0);
   number("chromaJitter", Effect.ChromaJitter, 0.0);
   number("lightJitter", Effect.LightJitter, 0.0);

   return colour_ramp_xml(Effect, Element);
}

static const FieldArray clWeaveFXFields[] = {
   { "ColourMap",       FDF_CPPSTRING|FDF_RW, nullptr, WEAVEFX_SET_ColourMap },
   { "Draft",           FDF_CPPSTRING|FDF_RW, nullptr, WEAVEFX_SET_Draft },
   { "Stops",           FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, WEAVEFX_SET_Stops, "GradientStop" },
   { "Seed",            FDF_INT64|FDF_RW, nullptr, WEAVEFX_SET_Seed },
   { "WarpSpacing",     FDF_UNIT|FDF_RW, nullptr, WEAVEFX_SET_WarpSpacing },
   { "WeftSpacing",     FDF_UNIT|FDF_RW, nullptr, WEAVEFX_SET_WeftSpacing },
   { "WarpWidth",       FDF_UNIT|FDF_RW, nullptr, WEAVEFX_SET_WarpWidth },
   { "WeftWidth",       FDF_UNIT|FDF_RW, nullptr, WEAVEFX_SET_WeftWidth },
   { "OriginX",         FDF_UNIT|FDF_RW, nullptr, WEAVEFX_SET_OriginX },
   { "OriginY",         FDF_UNIT|FDF_RW, nullptr, WEAVEFX_SET_OriginY },
   { "WobbleScale",     FDF_UNIT|FDF_RW, nullptr, WEAVEFX_SET_WobbleScale },
   { "Angle",           FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_Angle },
   { "Crimp",           FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_Crimp },
   { "PeakHeight",      FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_PeakHeight },
   { "GapHeight",       FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_GapHeight },
   { "HeightJitter",    FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_HeightJitter },
   { "Shading",         FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_Shading },
   { "HueJitter",       FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_HueJitter },
   { "ChromaJitter",    FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_ChromaJitter },
   { "LightJitter",     FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_LightJitter },
   { "Twist",           FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_Twist },
   { "TwistDepth",      FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_TwistDepth },
   { "FibreDepth",      FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_FibreDepth },
   { "FibreScale",      FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_FibreScale },
   { "Slub",            FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_Slub },
   { "Wobble",          FDF_DOUBLE|FDF_RW, nullptr, WEAVEFX_SET_Wobble },
   { "WarpColour",      FDF_STRUCT|FDF_RW, nullptr, WEAVEFX_SET_WarpColour, "FRGB" },
   { "WeftColour",      FDF_STRUCT|FDF_RW, nullptr, WEAVEFX_SET_WeftColour, "FRGB" },
   { "GapColour",       FDF_STRUCT|FDF_RW, nullptr, WEAVEFX_SET_GapColour, "FRGB" },
   { "Pattern",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, WEAVEFX_SET_Pattern, &clWeaveFXWVP },
   { "Profile",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, WEAVEFX_SET_Profile, &clWeaveFXFLP },
   { "Content",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, WEAVEFX_SET_Content, &clWeaveFXWVK },
   { "OutputMode",      FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, WEAVEFX_SET_OutputMode, &clWeaveFXFOM },
   { "FillMode",        FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, WEAVEFX_SET_FillMode, &clWeaveFXLFM },
   { "ResampleMethod",  FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, WEAVEFX_SET_ResampleMethod, &clWeaveFXVSM },
   { "FloatOver",       FDF_INT|FDF_RW, nullptr, WEAVEFX_SET_FloatOver },
   { "FloatUnder",      FDF_INT|FDF_RW, nullptr, WEAVEFX_SET_FloatUnder },
   { "TwillStep",       FDF_INT|FDF_RW, nullptr, WEAVEFX_SET_TwillStep },
   { "ChevronWidth",    FDF_INT|FDF_RW, nullptr, WEAVEFX_SET_ChevronWidth },
   { "TwistPlies",      FDF_INT|FDF_RW, nullptr, WEAVEFX_SET_TwistPlies },
   { "PeriodX",         FDF_INT|FDF_RW, nullptr, WEAVEFX_SET_PeriodX },
   { "PeriodY",         FDF_INT|FDF_RW, nullptr, WEAVEFX_SET_PeriodY },
   // Virtual fields
   { "WarpMap",       FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE,
      WEAVEFX_GET_WarpMap, WEAVEFX_SET_WarpMap, CLASSID::FILTEREFFECT },
   { "WeftMap",       FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE,
      WEAVEFX_GET_WeftMap, WEAVEFX_SET_WeftMap, CLASSID::FILTEREFFECT },
   { "XMLDef",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_weavefx(void)
{
   clWeaveFX = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::WEAVEFX),
      fl::Name("WeaveFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clWeaveFXActions),
      fl::Fields(clWeaveFXFields),
      fl::Size(sizeof(extWeaveFX)),
      fl::Path(MOD_PATH));

   return clWeaveFX ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_weavefx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::GENERATOR,
      .Format = ((const extWeaveFX *)Effect)->Extension.Format,
      .NumericClipValue = 0.0f
   };
}

#ifdef UNIT_TESTS
#include "../tests/unit_filter_weave.cpp"
#endif
