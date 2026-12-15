/*********************************************************************************************************************

-CLASS-
PercentileFX: Selects the minimum, median or another percentile from a neighbourhood or the whole image.

By default PercentileFX replaces each pixel of @FilterEffect.Input with a ranked value from its neighbourhood.  A
#Percentile of 0 selects the minimum, 50 the median and 100 the maximum.  The neighbourhood is defined by #RadiusX,
#RadiusY and #KernelShape, and defaults to the 3 × 3 block of device pixels around each pixel.

Set #Scope to `IMAGE` to rank the entire input once.  A constant percentile produces one value across the output.
A mapped percentile selects a different rank at each pixel from the same distribution.  For automatic levels in
sRGB, extract the third HSY channel with @ChannelFX and feed low and high scalar percentiles into @GradeFX.BlackPoint
and @GradeFX.WhitePoint.  The default luminance channel of a colour map uses linear light and would give different
bounds from encoded HSY luma.

Typical uses include:

<list type="bullet">
<li>Removing isolated specks and impulse noise with a median, while keeping step edges sharp where a blur would soften
them.</li>
<li>Flattening fine texture into a painterly finish.</li>
<li>Eroding (low percentiles) or dilating (high percentiles) shapes without the false colours that per-component
morphology can introduce at colour boundaries.</li>
<li>Smoothing a floating-point height field, such as the output of an effect with an `OutputMode` of `HEIGHT`, before
it is shaded by @LightingFX.</li>
</list>

The output has the same format as the input.  Colour images are ordered according to #RankMode.  The default of
`LUMINANCE` selects a whole neighbouring pixel, so colours are never mixed and no new colours are introduced.
`COMPONENTS` ranks each channel independently, which matches @MorphologyFX at percentiles of 0 and 100.  #AlphaMode
decides whether the output keeps the alpha of the centre pixel or writes ranked or opaque alpha.

Floating-point scalar inputs are ranked at full precision.  Non-finite samples are excluded from the ranking, and a
pixel whose neighbourhood holds no valid samples is invalid in the output.  Floating-point vector inputs are not
supported.

Samples beyond the input's region are addressed by #EdgeMode.  The neighbourhood stays aligned to the device pixel
grid when the client is rotated or skewed, and samples beyond a rotated input's boundary are addressed by #EdgeMode
against that boundary.

#Percentile, #RadiusX and #RadiusY accept parameter maps through @FilterEffect.SetKey() or `xvg:param` children.
A mapped percentile can vary from erosion through the median to dilation in one pass.  Mapped radii are rounded to
whole device pixels before selecting the neighbourhood.  Variable radii use direct selection with the same work
limit across all ranked channels.

Local ranking by luminance, alpha or scalar value uses direct selection for small or variable neighbourhoods (up to
256 Mi samples) and an exact sliding order-statistic tree for larger fixed neighbourhoods (up to 1 Gi tap reads).
`COMPONENTS` with a rectangular kernel uses column histograms when scratch storage is available.  For other shapes or
when that storage is unavailable, the sliding histogram cost grows with the vertical radius and fails with
`ERR::OutOfRange` above 1 Gi tap reads across all ranked channels.

SVG documents can use the effect with the `xvg:fePercentile` element.  Refer to the XVG Reference Manual for its
attributes.

-END-

Future work

- Optional weighted or circular-antialiased rank kernels (fractional radii) if smooth radius animation without
  integer stepping is needed.

*********************************************************************************************************************/

#include <bit>
#include <optional>
#include "percentile_rank.h"

static constexpr size_t PERCENTILE_MAX_WORK = 256u * 1024u * 1024u;
static constexpr size_t PERCENTILE_MAX_SLIDING_WORK = 1024u * 1024u * 1024u;

enum percentile_param : uint16_t { PERCENTILE_PARAM_PERCENTILE, PERCENTILE_PARAM_RADIUS_X, PERCENTILE_PARAM_RADIUS_Y };
static constexpr std::array glPercentileParams {
   filter_param_desc { "Percentile", "percentile", PERCENTILE_PARAM_PERCENTILE,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, 100.0, FEM::CLAMP },
   filter_param_desc { "RadiusX", "radiusX", PERCENTILE_PARAM_RADIUS_X,
      filter_param_kind::UNIT, filter_param_cadence::PIXEL, 0.0, std::numeric_limits<double>::infinity(), FEM::CLAMP },
   filter_param_desc { "RadiusY", "radiusY", PERCENTILE_PARAM_RADIUS_Y,
      filter_param_kind::UNIT, filter_param_cadence::PIXEL, 0.0, std::numeric_limits<double>::infinity(), FEM::CLAMP }
};

class extPercentileFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::PERCENTILEFX;
   static constexpr CSTRING CLASS_NAME = "PercentileFX";
   using create = kt::Create<extPercentileFX>;

   // Exported fields follow the field table, with eight-byte fields before four-byte fields.
   Unit RadiusX;
   Unit RadiusY;
   double Percentile = 50.0;
   MKS KernelShape = MKS::RECTANGLE;
   PRM RankMode = PRM::LUMINANCE;
   PAM AlphaMode = PAM::PRESERVE;
   FEM EdgeMode = FEM::CLAMP;
   PRS Scope = PRS::NEIGHBOURHOOD;

   filter_effect_extension Extension = {
      .Params = glPercentileParams,
      .ParamActive = [](const extFilterEffect *Effect, uint16_t ParamID) {
         return (ParamID IS PERCENTILE_PARAM_PERCENTILE) or
            (((const extPercentileFX *)Effect)->Scope IS PRS::NEIGHBOURHOOD);
      }
   };

   extPercentileFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::PREVIOUS;
      FilterExtension = &Extension;
   }

   filter_sampling sampling() const;
};

//********************************************************************************************************************
// Percentages use the untransformed filter region.  An undefined radius skips all scaling and uses one device pixel.

struct percentile_radius {
   double Constant, Reference, UnitScale;
   int Maximum;
};

static int round_percentile_radius(double Radius)
{
   return int(std::floor(Radius + 0.5));
}

static ERR resolve_percentile_radii(const extPercentileFX &Effect, const filter_render_context &Render,
   percentile_radius &X, percentile_radius &Y)
{
   double unit_x = 1.0, unit_y = 1.0;
   if (Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) {
      unit_x = Render.ClientBounds.width();
      unit_y = Render.ClientBounds.height();
      if ((unit_x <= 0) or (unit_y <= 0)) return ERR::NothingDone;
      if (Render.AspectRatio IS VFA::NONE) {
         unit_x = unit_y = filter_render_context::normalised_diagonal(unit_x, unit_y);
      }
   }

   const auto [scale_x, scale_y] = Render.axis_scales();
   auto resolve = [&](percentile_param ID, const Unit &Radius, double Reference, double Units, double DeviceScale,
      percentile_radius &Result) {
      const double constant = Radius.defined() ?
         (Radius.Value * (Radius.scaled() ? Reference : Units)) * DeviceScale : 1.0;
      Reference *= DeviceScale;
      const double scale = Units * DeviceScale;
      double max = constant;
      if (const auto map = active_filter_param(&Effect, ID)) {
         for (const auto &bound : { map->Min, map->Max }) {
            const double value = bound.Value * (bound.scaled() ? Reference : scale);
            if (not std::isfinite(value)) return ERR::OutOfRange;
            max = std::max(max, value);
         }
      }
      if ((not std::isfinite(max)) or (max < 0.0) or (max >= percentile_rank::MAX_RADIUS + 0.5)) {
         return ERR::OutOfRange;
      }

      Result = { constant, Reference, scale, round_percentile_radius(max) };
      return ERR::Okay;
   };
   if (auto error = resolve(PERCENTILE_PARAM_RADIUS_X, Effect.RadiusX, Render.FilterRegion.width(),
       unit_x, scale_x, X); error != ERR::Okay) return error;
   return resolve(PERCENTILE_PARAM_RADIUS_Y, Effect.RadiusY, Render.FilterRegion.height(), unit_y, scale_y, Y);
}

static percentile_rank::footprint percentile_footprint(MKS Shape, int RX, int RY)
{
   switch (Shape) {
      case MKS::ELLIPSE: return percentile_rank::footprint::ellipse(RX, RY);
      case MKS::CROSS: return percentile_rank::footprint::cross(RX, RY);
      default: return percentile_rank::footprint::rectangle(RX, RY);
   }
}

//********************************************************************************************************************
// Wrapping requires the far edge of the producer, even when the primitive only reads its centre taps.

filter_sampling extPercentileFX::sampling() const
{
   if (Scope IS PRS::IMAGE) {
      return { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED, filter_sampling::UNBOUNDED, true };
   }

   constexpr double invalid = std::numeric_limits<double>::quiet_NaN();
   if ((not Filter) or (not Filter->Render)) {
      return { filter_access::BOUNDED, invalid, invalid, false, ERR::InvalidState };
   }

   percentile_radius rx, ry;
   if (auto error = resolve_percentile_radii(*this, *Filter->Render, rx, ry); error != ERR::Okay) {
      if (error IS ERR::NothingDone) return {};
      return { filter_access::BOUNDED, invalid, invalid, false, error };
   }

   if ((EdgeMode IS FEM::REPEAT) or (EdgeMode IS FEM::MIRROR)) {
      return { filter_access::FULL_INPUT, filter_sampling::UNBOUNDED, filter_sampling::UNBOUNDED, true };
   }
   if ((rx.Maximum IS 0) and (ry.Maximum IS 0)) return {};

   return { filter_access::BOUNDED, double(rx.Maximum) + 1.0, double(ry.Maximum) + 1.0 };
}

//********************************************************************************************************************
// Address taps against the producer's domain, including the centre tap used for preserved alpha.

struct percentile_source {
   filter_surface_view View;
   TClipRectangle<int> Region;
   FEM Edge;
   std::optional<filter_tap_resolver> Resolver;

   std::pair<int, int> address(int X, int Y) const {
      if (Resolver) {
         int64_t x = X, y = Y;
         if (Resolver->resolve(x, y, Region.left, Region.top, Region.right, Region.bottom) and
             Region.hit_test(x, y)) return { int(x), int(y) };
         return { -1, -1 };
      }
      return { filter_edge_index(X, Region.left, Region.right, Edge),
         filter_edge_index(Y, Region.top, Region.bottom, Edge) };
   }

   const uint8_t *pixel(int X, int Y) const {
      const auto [x, y] = address(X, Y);
      if ((x < 0) or (y < 0)) return nullptr;
      return View.row(y) + std::ptrdiff_t(x) * 4;
   }

   bool covers(const TClipRectangle<int> &Output) const {
      return (not Resolver) and Region.hit_test(Output.left, Output.top) and
         Region.hit_test(Output.right - 1, Output.bottom - 1);
   }
};

struct percentile_control {
   filter_param_sampler Sampler, RadiusX, RadiusY;
   int OriginX, OriginY;
   MKS Shape;
   bool VariableFootprint = false;

   double sample(int X, int Y) const {
      return Sampler.sample_pixel(int64_t(OriginX) + X, int64_t(OriginY) + Y);
   }

   std::pair<int, int> radii(int X, int Y) const {
      const auto sx = int64_t(OriginX) + X, sy = int64_t(OriginY) + Y;
      return { round_percentile_radius(RadiusX.sample_pixel(sx, sy)),
         round_percentile_radius(RadiusY.sample_pixel(sx, sy)) };
   }
};

//********************************************************************************************************************
// Each worker writes a separate band and owns its selection buffer or column histograms.

static int percentile_workers(const TClipRectangle<int> &Output)
{
   return filter_row_workers(Output.width(), Output.height());
}

static size_t percentile_sliding_row_reads(const TClipRectangle<int> &Output, const percentile_rank::footprint &Kernel)
{
   return Kernel.samples() + size_t(Output.width() - 1) * 2 * (2 * Kernel.radius_y() + 1);
}

static bool use_sliding_percentile(const TClipRectangle<int> &Output, const percentile_rank::footprint &Kernel,
   const percentile_control &Control)
{
   constexpr size_t SMALL_KERNEL = 25;
   constexpr size_t SLIDING_UPDATE_WEIGHT = 8;
   if (Control.VariableFootprint or (Kernel.samples() <= SMALL_KERNEL)) return false;
   const size_t direct_row_reads = size_t(Output.width()) * Kernel.samples();
   const size_t sliding_row_reads = percentile_sliding_row_reads(Output, Kernel);
   if (sliding_row_reads >= direct_row_reads) return false;
   const bool sliding_faster = sliding_row_reads <= direct_row_reads / SLIDING_UPDATE_WEIGHT;
   const bool direct_over_budget = size_t(Output.height()) > PERCENTILE_MAX_WORK / direct_row_reads;
   return sliding_faster or direct_over_budget;
}

template <bool HasValue>
static ERR allocate_percentile_tree_scratch(extPercentileFX *Self, size_t Samples, int Workers,
   uint64_t *&Scratch, size_t &WordsPerWorker, int &TreeWorkers)
{
   WordsPerWorker = percentile_rank::order_tree<HasValue>::scratch_words(Samples);
   const size_t bytes_per_worker = WordsPerWorker * sizeof(uint64_t);
   const size_t available = (Self->Filter->Render->LiveBytes < MAX_FILTER_SURFACE_BYTES)
      ? (MAX_FILTER_SURFACE_BYTES - Self->Filter->Render->LiveBytes) : 0;
   TreeWorkers = int(std::min(size_t(Workers), available / bytes_per_worker));
   if (not TreeWorkers) return ERR::AllocMemory;
   for (; TreeWorkers; TreeWorkers /= 2) {
      const auto error = get_filter_scratch(Self, WordsPerWorker * TreeWorkers, Scratch);
      if (error IS ERR::Okay) return ERR::Okay;
      if (error != ERR::AllocMemory) return error;
   }
   return ERR::AllocMemory;
}

//********************************************************************************************************************

template <class Draw>
static void draw_percentile_bands(const TClipRectangle<int> &Output, int Workers, Draw DrawBand)
{
   if (Workers IS 1) DrawBand(percentile_rank::area { Output.left, Output.top, Output.width(), Output.height() }, 0);
   else {
      BS::thread_pool pool(Workers);
      for (int i=0; i < Workers; ++i) {
         const int start = Output.top + int(int64_t(Output.height()) * i / Workers);
         const int end = Output.top + int(int64_t(Output.height()) * (i + 1) / Workers);
         pool.detach_task([&, i, band = percentile_rank::area { Output.left, start, Output.width(), end - start }]() {
            DrawBand(band, i);
         });
      }
      pool.wait();
   }
}

//********************************************************************************************************************

template <class Sample, class Draw>
static ERR draw_percentile_selection(extPercentileFX *Self, const TClipRectangle<int> &Output,
   const percentile_rank::footprint &Kernel, int Workers, const percentile_control &Control, Draw DrawPixel)
{
   constexpr size_t SMALL_KERNEL = 9;
   const auto samples = Kernel.samples();
   Sample *scratch = nullptr;
   if (samples > SMALL_KERNEL) {
      if (auto error = get_filter_scratch(Self, samples * Workers, scratch); error != ERR::Okay) return error;
   }

   draw_percentile_bands(Output, Workers, [&](const percentile_rank::area &Band, int Worker) {
      std::array<Sample, SMALL_KERNEL> small;
      std::span<Sample> buffer(scratch ? scratch + samples * Worker : small.data(), samples);
      auto local = Kernel;
      std::pair<int, int> previous { -1, -1 };
      for (int y=Band.Top; y < Band.Top + Band.Height; ++y) {
         for (int x=Band.Left; x < Band.Left + Band.Width; ++x) {
            if (Control.VariableFootprint) {
               const auto radii = Control.radii(x, y);
               if (radii != previous) {
                  local = percentile_footprint(Control.Shape, radii.first, radii.second);
                  previous = radii;
               }
            }
            DrawPixel(x, y, local, buffer);
         }
      }
   });
   return ERR::Okay;
}

//********************************************************************************************************************
// A scalar centre tap is copied at zero radius, with the same canonical zero and invalid values as rank selection.

static ERR draw_percentile_scalar(extPercentileFX *Self, const percentile_source &Source,
   const TClipRectangle<int> &Output, const percentile_rank::footprint &Kernel, int Workers,
   const filter_surface_view &Target, float *Dest, const percentile_control &Control)
{
   const auto write = [&](int X, int Y, float Value) {
      Dest[std::ptrdiff_t(Y) * (Target.Stride / int(sizeof(float))) + X] = Value;
   };

   const auto read = [&](int X, int Y) -> float {
      const auto [x, y] = Source.address(X, Y);
      return ((x < 0) or (y < 0)) ? 0.0f : ((const float *)Source.View.row(y))[x];
   };

   if (Kernel.samples() IS 1) {
      const bool covered = Source.covers(Output);
      draw_percentile_bands(Output, Workers, [&](const percentile_rank::area &Band, int) {
         for (int y=Band.Top; y < Band.Top + Band.Height; ++y) {
            const auto row = covered ? (const float *)Source.View.row(y) : nullptr;
            for (int x=Band.Left; x < Band.Left + Band.Width; ++x) {
               const float value = row ? row[x] : read(x, y);
               write(x, y, std::isfinite(value) ? value + 0.0f : INVALID_FILTER_SAMPLE);
            }
         }
      });
      return ERR::Okay;
   }

   if (use_sliding_percentile(Output, Kernel, Control)) {
      uint64_t *scratch = nullptr;
      size_t words_per_worker = 0;
      int tree_workers = Workers;
      if (auto error = allocate_percentile_tree_scratch<false>(Self, Kernel.samples(), Workers, scratch,
          words_per_worker, tree_workers); error != ERR::Okay) return error;

      draw_percentile_bands(Output, tree_workers, [&](const percentile_rank::area &Band, int Worker) {
         percentile_rank::huang_scalar(Band, Kernel, { scratch + words_per_worker * Worker, words_per_worker }, read,
            [&](int X, int Y) { return Control.sample(X, Y); }, write);
      });
      return ERR::Okay;
   }

   return draw_percentile_selection<float>(Self, Output, Kernel, Workers, Control,
      [&](int X, int Y, const auto &Local, std::span<float> Buffer) {
         write(X, Y, percentile_rank::select_scalar(Local, X, Y, Control.sample(X, Y), Buffer, read));
      });
}

//********************************************************************************************************************
// Channel offsets describe byte order in the source and target independently.  The selection kernels keep all four
// source bytes together in whole-pixel modes, so the selected RGB can be copied without conversion.

using percentile_channels = std::array<int, 4>;

static percentile_channels percentile_channel_offsets(const ColourFormat &Format)
{
   return { Format.RedPos >> 3, Format.GreenPos >> 3, Format.BluePos >> 3, Format.AlphaPos >> 3 };
}

struct percentile_colour_target {
   objBitmap &Bitmap;
   percentile_channels Channels;

   uint8_t *pixel(int X, int Y) const {
      return Bitmap.Data + std::ptrdiff_t(Y) * Bitmap.LineWidth + std::ptrdiff_t(X) * 4;
   }

   void write(uint8_t *Dest, const uint8_t *Source, const percentile_channels &Input, uint8_t Alpha) const {
      if (Alpha) {
         for (int c=0; c < 3; ++c) Dest[Channels[c]] = Source[Input[c]];
         Dest[Channels[3]] = Alpha;
      }
      else std::memset(Dest, 0, 4);
   }
};

static void copy_percentile_colour(const percentile_source &Source, const TClipRectangle<int> &Output,
   const percentile_channels &Input, const percentile_colour_target &Target, int Workers, bool Opaque)
{
   const bool copy_rows = Source.covers(Output) and std::equal(Input.begin(), Input.end(), Target.Channels.begin());
   draw_percentile_bands(Output, Workers, [&](const percentile_rank::area &Band, int) {
      for (int y=Band.Top; y < Band.Top + Band.Height; ++y) {
         if (copy_rows) {
            auto row = Target.pixel(Band.Left, y);
            std::memcpy(row, Source.View.row(y) + std::ptrdiff_t(Band.Left) * 4, size_t(Band.Width) * 4);
            for (int x=0; x < Band.Width; ++x, row += 4) {
               if (Opaque) row[Input[3]] = 255;
               else if (not row[Input[3]]) std::memset(row, 0, 4);
            }
         }
         else {
            for (int x=Band.Left; x < Band.Left + Band.Width; ++x) {
               const auto pixel = Source.pixel(x, y);
               constexpr uint8_t black[4] {};
               const auto source = pixel ? pixel : black;
               Target.write(Target.pixel(x, y), source, Input, Opaque ? 255 : source[Input[3]]);
            }
         }
      }
   });
}

//********************************************************************************************************************
// Rank one channel at a time so each worker can reuse its column histograms.  For small kernels on short draws,
// direct selection saves the histogram setup.  Huang also handles rectangular kernels when scratch is exhausted.

static ERR draw_percentile_components(extPercentileFX *Self, const percentile_source &Source,
   const TClipRectangle<int> &Output, const percentile_rank::footprint &Kernel, int Workers,
   const percentile_channels &Input, const percentile_colour_target &Target, const percentile_control &Control)
{
   constexpr size_t SMALL_KERNEL = 25;
   const bool direct = (Kernel.samples() <= SMALL_KERNEL) and (size_t(Output.width()) * Output.height() <= 1024);
   const int rx = Kernel.span(0), ry = Kernel.radius_y();
   const size_t columns = percentile_rank::rectangle_columns(Output.width(), rx);
   const bool ranked_alpha = Self->AlphaMode IS PAM::RANKED;
   const int channels = ranked_alpha ? 4 : 3;
   if (Control.VariableFootprint) {
      return draw_percentile_selection<uint8_t>(Self, Output, Kernel, Workers, Control,
         [&](int X, int Y, const auto &Local, std::span<uint8_t> Buffer) {
            auto out = Target.pixel(X, Y);
            for (int c = 0; c < channels; ++c) {
               auto read = [&](int SX, int SY) {
                  const auto pixel = Source.pixel(SX, SY);
                  return pixel ? pixel[Input[c]] : uint8_t(0);
               };
               out[Target.Channels[c]] = percentile_rank::select_byte(Local, X, Y, Control.sample(X, Y), Buffer, read);
            }
            auto &alpha = out[Target.Channels[3]];
            if (Self->AlphaMode IS PAM::OPAQUE) alpha = 255;
            else if (not ranked_alpha) {
               const auto pixel = Source.pixel(X, Y);
               alpha = pixel ? pixel[Input[3]] : 0;
            }
            if (not alpha) std::memset(out, 0, 4);
         });
   }
   percentile_rank::histogram *scratch = nullptr;
   int histogram_workers = Workers;

   if ((not direct) and (Self->KernelShape IS MKS::RECTANGLE)) {
      const size_t available = MAX_FILTER_SURFACE_BYTES - Self->Filter->Render->LiveBytes;
      histogram_workers = int(std::min(size_t(Workers), available / (columns * sizeof(*scratch))));
      for (; histogram_workers; histogram_workers /= 2) {
         const auto error = get_filter_scratch(Self, columns * histogram_workers, scratch);
         if (error IS ERR::Okay) break;
         if (error != ERR::AllocMemory) return error;
      }
   }

   if ((not direct) and (not scratch)) {
      // Each row gathers a full kernel, then reads two taps per kernel row for each horizontal move.
      const size_t row_reads = percentile_sliding_row_reads(Output, Kernel);
      if (size_t(Output.height()) > PERCENTILE_MAX_SLIDING_WORK / (row_reads * channels)) {
         kt::Log("PercentileFX").warning("The component histogram exceeds the work budget.");
         return ERR::OutOfRange;
      }
   }

   const auto fixed_rank = percentile_rank_index(Control.Sampler.Constant, Kernel.samples());
   const auto rank_at = [&](int X, int Y) {
      return Control.Sampler.Bound ? percentile_rank_index(Control.sample(X, Y), Kernel.samples()) : fixed_rank;
   };

   const int workers = scratch ? histogram_workers : Workers;
   draw_percentile_bands(Output, workers, [&](const percentile_rank::area &Band, int Worker) {
      for (int channel=0; channel < channels; ++channel) {
         const auto read = [&](int X, int Y) -> uint8_t {
            const auto pixel = Source.pixel(X, Y);
            return pixel ? pixel[Input[channel]] : 0;
         };
         const auto write = [&](int X, int Y, uint8_t Byte) { Target.pixel(X, Y)[Target.Channels[channel]] = Byte; };

         if (direct) {
            std::array<uint8_t, SMALL_KERNEL> buffer;
            for (int y=Band.Top; y < Band.Top + Band.Height; ++y) {
               for (int x=Band.Left; x < Band.Left + Band.Width; ++x) {
                  write(x, y, percentile_rank::select_byte(Kernel, x, y, Control.sample(x, y), buffer, read));
               }
            }
         }
         else if (scratch) {
            percentile_rank::perreault(Band, rx, ry, { scratch + columns * Worker, columns }, read, rank_at, write);
         }
         else percentile_rank::huang(Band, Kernel, read, rank_at, write);
      }

      for (int y=Band.Top; y < Band.Top + Band.Height; ++y) {
         for (int x=Band.Left; x < Band.Left + Band.Width; ++x) {
            auto pixel = Target.pixel(x, y);
            auto &alpha = pixel[Target.Channels[3]];
            if (Self->AlphaMode IS PAM::OPAQUE) alpha = 255;
            else if (not ranked_alpha) {
               const auto centre = Source.pixel(x, y);
               alpha = centre ? centre[Input[3]] : 0;
            }
            if (not alpha) std::memset(pixel, 0, 4);
         }
      }
   });
   return ERR::Okay;
}

//********************************************************************************************************************
// Luminance keys are shared across bands.  Linear Rec. 709 luminance is weighted by coverage so a transparent pixel
// ranks as zero, while the selected pixel's straight RGB is kept for the write.

static float percentile_luminance(const uint8_t *Pixel, const percentile_channels &Input)
{
   static const auto linear = []() {
      std::array<double, 256> values;
      for (size_t i=0; i < values.size(); ++i) values[i] = filter_srgb_to_linear(double(i) / 255.0);
      return values;
   }();

   const double light = 0.2126 * linear[Pixel[Input[0]]] +
      0.7152 * linear[Pixel[Input[1]]] + 0.0722 * linear[Pixel[Input[2]]];
   return float(light * (Pixel[Input[3]] / 255.0));
}

static ERR prepare_percentile_luminance(extPercentileFX *Self, const percentile_source &Source,
   const percentile_channels &Input, float *&Luminance)
{
   const auto &region = Source.Region;
   if (not region.valid()) return ERR::Okay;

   const int width = region.width();
   if (auto error = get_filter_scratch(Self, size_t(width) * region.height(), Luminance); error != ERR::Okay) {
      return error;
   }

   for (int y=region.top; y < region.bottom; ++y) {
      auto pixel = Source.View.row(y) + std::ptrdiff_t(region.left) * 4;
      auto keys = Luminance + size_t(y - region.top) * width;
      for (int x=0; x < width; ++x, pixel += 4) {
         keys[x] = percentile_luminance(pixel, Input);
      }
   }
   return ERR::Okay;
}

//********************************************************************************************************************

template <class Key, class Read>
static ERR draw_percentile_pixels(extPercentileFX *Self, const percentile_source &Source,
   const TClipRectangle<int> &Output, const percentile_rank::footprint &Kernel, int Workers,
   const percentile_channels &Input, const percentile_colour_target &Target, const percentile_control &Control,
   Read ReadSample)
{
   const bool preserve = Self->AlphaMode IS PAM::PRESERVE;
   return draw_percentile_selection<percentile_rank::pixel_sample<Key>>(Self, Output, Kernel, Workers, Control,
      [&](int X, int Y, const auto &Local, std::span<percentile_rank::pixel_sample<Key>> Buffer) {
         const auto packed = percentile_rank::select_pixel(Local, X, Y, Control.sample(X, Y), Buffer, ReadSample);
         const auto pixel = std::bit_cast<std::array<uint8_t, 4>>(packed);
         uint8_t alpha = pixel[Input[3]];
         if (Self->AlphaMode IS PAM::OPAQUE) alpha = 255;
         else if (preserve) {
            const auto centre = Source.pixel(X, Y);
            alpha = centre ? centre[Input[3]] : 0;
         }
         Target.write(Target.pixel(X, Y), pixel.data(), Input, alpha);
      });
}

template <class Read>
static ERR draw_percentile_pixels_sliding(extPercentileFX *Self, const percentile_source &Source,
   const TClipRectangle<int> &Output, const percentile_rank::footprint &Kernel, int Workers,
   const percentile_channels &Input, const percentile_colour_target &Target, const percentile_control &Control,
   PAM AlphaMode, Read ReadSample)
{
   uint64_t *scratch = nullptr;
   size_t words_per_worker = 0;
   int tree_workers = Workers;
   if (auto error = allocate_percentile_tree_scratch<true>(Self, Kernel.samples(), Workers, scratch,
       words_per_worker, tree_workers); error != ERR::Okay) return error;

   const bool preserve = AlphaMode IS PAM::PRESERVE;
   const auto fixed_rank = percentile_rank_index(Control.Sampler.Constant, Kernel.samples());
   const auto rank_at = [&](int X, int Y) {
      return Control.Sampler.Bound ? percentile_rank_index(Control.sample(X, Y), Kernel.samples()) : fixed_rank;
   };
   const auto write = [&](int X, int Y, uint32_t Packed) {
      const auto pixel = std::bit_cast<std::array<uint8_t, 4>>(Packed);
      uint8_t alpha = pixel[Input[3]];
      if (AlphaMode IS PAM::OPAQUE) alpha = 255;
      else if (preserve) {
         const auto centre = Source.pixel(X, Y);
         alpha = centre ? centre[Input[3]] : 0;
      }
      Target.write(Target.pixel(X, Y), pixel.data(), Input, alpha);
   };

   draw_percentile_bands(Output, tree_workers, [&](const percentile_rank::area &Band, int Worker) {
      percentile_rank::huang_pixels(Band, Kernel, { scratch + words_per_worker * Worker, words_per_worker },
         ReadSample, rank_at, write);
   });
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR draw_percentile_colour(extPercentileFX *Self, const percentile_source &Source,
   const TClipRectangle<int> &Output, const percentile_rank::footprint &Kernel, int Workers,
   const percentile_control &Control)
{
   const auto input = percentile_channel_offsets(*Source.View.Bitmap->ColourFormat);
   const percentile_colour_target target { *Self->Target, percentile_channel_offsets(*Self->Target->ColourFormat) };

   if (Kernel.samples() IS 1) {
      copy_percentile_colour(Source, Output, input, target, Workers, Self->AlphaMode IS PAM::OPAQUE);
      return ERR::Okay;
   }
   if (Self->RankMode IS PRM::COMPONENTS) {
      return draw_percentile_components(Self, Source, Output, Kernel, Workers, input, target, Control);
   }

   const bool sliding = use_sliding_percentile(Output, Kernel, Control);

   if (Self->RankMode IS PRM::ALPHA) {
      if (sliding) {
         const auto read = [&](int X, int Y) {
            const auto pixel = Source.pixel(X, Y);
            uint32_t packed = 0;
            if (pixel) std::memcpy(&packed, pixel, 4);
            return std::pair { pixel ? uint32_t(pixel[input[3]]) : 0u, packed };
         };
         return draw_percentile_pixels_sliding(Self, Source, Output, Kernel, Workers, input, target, Control,
            Self->AlphaMode, read);
      }
      const auto read = [&](int X, int Y) {
         const auto pixel = Source.pixel(X, Y);
         uint32_t packed = 0;
         if (pixel) std::memcpy(&packed, pixel, 4);
         return std::pair { pixel ? pixel[input[3]] : uint8_t(0), packed };
      };
      return draw_percentile_pixels<uint8_t>(Self, Source, Output, Kernel, Workers, input, target, Control, read);
   }

   float *luminance = nullptr;
   if (auto error = prepare_percentile_luminance(Self, Source, input, luminance); error != ERR::Okay) return error;

   if (sliding) {
      const auto read = [&](int X, int Y) {
         const auto [x, y] = Source.address(X, Y);
         if ((x < 0) or (y < 0)) return std::pair { percentile_rank::float_to_ordered_key(0.0f), uint32_t(0) };
         uint32_t packed;
         std::memcpy(&packed, Source.View.row(y) + std::ptrdiff_t(x) * 4, 4);
         const auto &region = Source.Region;
         const float key = luminance[size_t(y - region.top) * region.width() + x - region.left];
         return std::pair { percentile_rank::float_to_ordered_key(key), packed };
      };
      return draw_percentile_pixels_sliding(Self, Source, Output, Kernel, Workers, input, target, Control,
         Self->AlphaMode, read);
   }

   const auto read = [&](int X, int Y) {
      const auto [x, y] = Source.address(X, Y);
      if ((x < 0) or (y < 0)) return std::pair { 0.0f, uint32_t(0) };
      uint32_t packed;
      std::memcpy(&packed, Source.View.row(y) + std::ptrdiff_t(x) * 4, 4);
      const auto &region = Source.Region;
      return std::pair { luminance[size_t(y - region.top) * region.width() + x - region.left], packed };
   };
   return draw_percentile_pixels<float>(Self, Source, Output, Kernel, Workers, input, target, Control, read);
}

//********************************************************************************************************************
// Visit the producer once per pass, without extending edges.  Only the final tie scan can stop early.

template<class Visit>
static void visit_percentile_samples(const percentile_source &Source, int Top, int Bottom, Visit Sample)
{
   for (int y=Top; y < Bottom; ++y) {
      auto pixel = Source.View.row(y) + std::ptrdiff_t(Source.Region.left) * 4;
      for (int x=Source.Region.left; x < Source.Region.right; ++x, pixel += 4) {
         if (Source.Resolver and (not Source.Resolver->inside(x, y))) continue;
         if (not Sample(pixel)) return;
      }
   }
}

template<class Histogram, class Add>
static void reduce_percentile(const percentile_source &Source, Histogram &Result, Add Accumulate)
{
   const auto &region = Source.Region;
   std::mutex mutex;
   filter_rows(region.width(), region.top, region.bottom, [&](int Top, int Bottom) {
      Histogram local {};
      visit_percentile_samples(Source, Top, Bottom, [&](const uint8_t *Pixel) {
         Accumulate(local, Pixel);
         return true;
      });
      std::lock_guard lock(mutex);
      Result.merge(local);
   });
}

template<class Write>
static void broadcast_percentile(const TClipRectangle<int> &Output, Write WritePixel)
{
   filter_rows(Output.width(), Output.top, Output.bottom, [&](int Top, int Bottom) {
      for (int y=Top; y < Bottom; ++y) {
         for (int x=Output.left; x < Output.right; ++x) WritePixel(x, y);
      }
   });
}

//********************************************************************************************************************
// Only a mapped percentile needs the full sorted sequence.  Gather in row order to make equal keys deterministic.

template<class Sample, class Read, class Less>
static ERR sort_percentile_samples(extPercentileFX *Self, const percentile_source &Source,
   std::span<Sample> &Sorted, Read ReadSample, Less Compare)
{
   const auto &region = Source.Region;
   Sample *data = nullptr;
   const size_t capacity = size_t(region.width()) * region.height();
   if (auto error = get_filter_scratch(Self, capacity, data); error != ERR::Okay) return error;
   size_t count = 0;
   visit_percentile_samples(Source, region.top, region.bottom, [&](const uint8_t *Pixel) {
      if (ReadSample(Pixel, count, data[count])) ++count;
      return true;
   });
   Sorted = { data, count };
   std::sort(Sorted.begin(), Sorted.end(), Compare);
   return ERR::Okay;
}

static ERR draw_percentile_global_scalar(extPercentileFX *Self, const percentile_source &Source,
   const TClipRectangle<int> &Output, const filter_surface_view &Target, float *Dest, const percentile_control &Control)
{
   std::span<float> sorted;
   float value = INVALID_FILTER_SAMPLE;
   if (Control.Sampler.Bound) {
      const auto read = [](const uint8_t *Pixel, size_t, float &Sample) {
         Sample = *(const float *)Pixel + 0.0f;
         return std::isfinite(Sample);
      };
      if (auto error = sort_percentile_samples(Self, Source, sorted, read, std::less<> {}); error != ERR::Okay) {
         return error;
      }
   }
   else {
      size_t offset;
      value = percentile_rank::select_global_scalar(Control.Sampler.Constant, [&](auto &Bins, auto Add) {
         reduce_percentile(Source, Bins, [&](auto &Local, const uint8_t *Pixel) { Add(Local, *(const float *)Pixel); });
      }, offset);
   }

   broadcast_percentile(Output, [&](int X, int Y) {
      Dest[std::ptrdiff_t(Y) * (Target.Stride / int(sizeof(float))) + X] = sorted.empty() ? value :
         sorted[percentile_rank_index(Control.sample(X, Y), sorted.size())];
   });
   return ERR::Okay;
}

//********************************************************************************************************************

struct percentile_components {
   std::array<percentile_rank::global_histogram, 4> Channels;

   void merge(const percentile_components &Other) {
      for (int c=0; c < 4; ++c) Channels[c].merge(Other.Channels[c]);
   }
};

static ERR draw_percentile_global_colour(extPercentileFX *Self, const percentile_source &Source,
   const TClipRectangle<int> &Output, const percentile_control &Control)
{
   using pixel_bytes = std::array<uint8_t, 4>;
   using sample = percentile_rank::pixel_sample<float>;
   const auto input = percentile_channel_offsets(*Source.View.Bitmap->ColourFormat);
   const percentile_colour_target target { *Self->Target, percentile_channel_offsets(*Self->Target->ColourFormat) };
   const auto &region = Source.Region;
   const auto percentile = Control.Sampler.Constant;
   const bool alpha_rank = Self->RankMode IS PRM::ALPHA;
   const auto key = [&](const uint8_t *Pixel) {
      return alpha_rank ? float(Pixel[input[3]]) : percentile_luminance(Pixel, input);
   };
   const auto write = [&](int X, int Y, const pixel_bytes &Pixel) {
      uint8_t alpha = Pixel[input[3]];
      if (Self->AlphaMode IS PAM::OPAQUE) alpha = 255;
      else if (Self->AlphaMode IS PAM::PRESERVE) {
         const bool inside = region.hit_test(X, Y) and (not Source.Resolver or Source.Resolver->inside(X, Y));
         alpha = inside ? Source.View.row(Y)[X * 4 + input[3]] : 0;
      }
      target.write(target.pixel(X, Y), Pixel.data(), input, alpha);
   };

   pixel_bytes selected {};
   if (Self->RankMode IS PRM::COMPONENTS) {
      const int channels = (Self->AlphaMode IS PAM::RANKED) ? 4 : 3;
      percentile_components bins;
      reduce_percentile(Source, bins, [&](auto &Local, const uint8_t *Pixel) {
         if (Pixel[input[3]]) {
            for (int c=0; c < channels; ++c) Local.Channels[c].add(Pixel[input[c]]);
         }
      });
      const size_t count = bins.Channels[0].total();
      if (not count) return ERR::Okay;
      const auto select = [&](double Percentile) {
         const auto rank = percentile_rank_index(Percentile, count);
         pixel_bytes pixel {};
         for (int c=0; c < channels; ++c) pixel[input[c]] = bins.Channels[c].select(rank);
         return pixel;
      };
      if (Control.Sampler.Bound) {
         broadcast_percentile(Output, [&](int X, int Y) { write(X, Y, select(Control.sample(X, Y))); });
         return ERR::Okay;
      }
      selected = select(percentile);
   }
   else if (Control.Sampler.Bound) {
      std::span<sample> sorted;
      const auto read = [&](const uint8_t *Pixel, size_t Index, sample &Sample) {
         if ((not alpha_rank) and (not Pixel[input[3]])) return false;
         Sample = { key(Pixel), uint32_t(Index), 0 };
         std::memcpy(&Sample.Pixel, Pixel, 4);
         return true;
      };
      const auto less = [](const sample &A, const sample &B) {
         return (A.Key IS B.Key) ? A.Index < B.Index : A.Key < B.Key;
      };
      if (auto error = sort_percentile_samples(Self, Source, sorted, read, less); error != ERR::Okay) return error;
      if (sorted.empty()) return ERR::Okay;
      broadcast_percentile(Output, [&](int X, int Y) {
         const auto rank = percentile_rank_index(Control.sample(X, Y), sorted.size());
         write(X, Y, std::bit_cast<pixel_bytes>(sorted[rank].Pixel));
      });
      return ERR::Okay;
   }
   else {
      size_t offset;
      float threshold;
      if (alpha_rank) {
         percentile_rank::global_histogram bins;
         reduce_percentile(Source, bins, [&](auto &Local, const uint8_t *Pixel) { Local.add(Pixel[input[3]]); });
         if (not bins.total()) return ERR::Okay;
         threshold = bins.select(percentile_rank_index(percentile, bins.total()), &offset);
      }
      else {
         threshold = percentile_rank::select_global_scalar(percentile, [&](auto &Bins, auto Add) {
            reduce_percentile(Source, Bins, [&](auto &Local, const uint8_t *Pixel) {
               if (Pixel[input[3]]) Add(Local, key(Pixel));
            });
         }, offset);
         if (not std::isfinite(threshold)) return ERR::Okay;
      }

      visit_percentile_samples(Source, region.top, region.bottom, [&](const uint8_t *Pixel) {
         if ((not alpha_rank) and (not Pixel[input[3]])) return true;
         if (key(Pixel) != threshold) return true;
         if (offset) {
            --offset;
            return true;
         }
         std::memcpy(selected.data(), Pixel, 4);
         return false;
      });
   }

   broadcast_percentile(Output, [&](int X, int Y) { write(X, Y, selected); });
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Draw: Render the selected percentile of the input to the effect's result.

-END-
*********************************************************************************************************************/

static ERR PERCENTILEFX_Draw(extPercentileFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;

   filter_surface_view raw;
   if (auto error = get_source_view(Self, raw, filter_input_role::INPUT); error != ERR::Okay) return error;
   if (not active_filter_step(Self)) return ERR::InvalidState;
   if (raw.Format IS filter_surface_format::VECTOR_F32) return ERR::NoSupport;

   const bool scalar = raw.Format IS filter_surface_format::SCALAR_F32;
   filter_surface_view target;
   float *dest = nullptr;
   TClipRectangle<int> clip;
   if (scalar) {
      if (auto error = get_numeric_target(Self, target, dest); error != ERR::Okay) return error;
      clip = target.Valid;
   }
   else {
      const auto bitmap = Self->Target;
      if ((not bitmap) or (bitmap->BytesPerPixel != 4)) return ERR::InvalidState;
      clip = { bitmap->Clip.Left, bitmap->Clip.Top, bitmap->Clip.Right, bitmap->Clip.Bottom };
   }

   const auto output = filter_producer_region(render.Transform, step->Subregion, clip);
   if (not output.valid()) return ERR::Okay;

   percentile_control control { {}, {}, {}, render.VectorClip.left, render.VectorClip.top, Self->KernelShape };
   if (auto error = prepare_param_sampler(Self, PERCENTILE_PARAM_PERCENTILE, Self->Percentile, control.Sampler);
       error != ERR::Okay) return error;

   auto source = raw;
   if (not scalar) {
      if (auto error = working_input(Self, raw, CS::SRGB, filter_alpha::STRAIGHT, source); error != ERR::Okay) {
         return error;
      }
      if (not source.Bitmap) return ERR::InvalidState;
   }

   if (not active_filter_step(Self)) return ERR::InvalidState;

   const auto producer = step->Inputs.front().Producer;
   const auto region = filter_input_region(Self, source, producer, FEM::CLAMP);
   percentile_source input { source, region, Self->EdgeMode, {} };
   if (region.valid() and filter_resolves_taps(render.Transform, FEM::CLAMP)) {
      auto domain = producer ? producer->Subregion : render.FilterRegion;
      domain.shrinking(render.FilterRegion);
      if (domain.valid()) {
         input.Resolver = filter_region_resolver(render.Transform, domain, render.VectorClip.left - source.OriginX,
            render.VectorClip.top - source.OriginY, Self->EdgeMode, source.Format);
      }
      else input.Region = {};
   }

   if (Self->Scope IS PRS::IMAGE) {
      if (not input.Region.valid()) return ERR::Okay;
      if (scalar) return draw_percentile_global_scalar(Self, input, output, target, dest, control);
      return draw_percentile_global_colour(Self, input, output, control);
   }

   percentile_radius rx, ry;
   if (auto error = resolve_percentile_radii(*Self, render, rx, ry); error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
   }

   if (auto error = prepare_param_sampler(Self, PERCENTILE_PARAM_RADIUS_X, rx.Constant, control.RadiusX,
       rx.Reference, rx.UnitScale); error != ERR::Okay) return error;
   if (auto error = prepare_param_sampler(Self, PERCENTILE_PARAM_RADIUS_Y, ry.Constant, control.RadiusY,
       ry.Reference, ry.UnitScale); error != ERR::Okay) return error;

   if (not active_filter_step(Self)) return ERR::InvalidState;

   const auto variable = [](const filter_param_sampler &Map, int Maximum) {
      return Map.Bound and (round_percentile_radius(std::min({ Map.Constant, Map.Min, Map.Max })) != Maximum);
   };
   control.VariableFootprint = variable(control.RadiusX, rx.Maximum) or variable(control.RadiusY, ry.Maximum);
   const auto kernel = percentile_footprint(Self->KernelShape, rx.Maximum, ry.Maximum);
   const bool component_rank = (not scalar) and (Self->RankMode IS PRM::COMPONENTS);
   const int channels = component_rank ? ((Self->AlphaMode IS PAM::RANKED) ? 4 : 3) : 1;
   if ((kernel.samples() > 1) and (control.VariableFootprint or (not component_rank))) {
      if (use_sliding_percentile(output, kernel, control)) {
         const size_t row_reads = percentile_sliding_row_reads(output, kernel);
         if (size_t(output.height()) > PERCENTILE_MAX_SLIDING_WORK / row_reads) {
            kt::Log("PercentileFX").warning("The neighbourhood rank exceeds the work budget.");
            return ERR::OutOfRange;
         }
      }
      else if (size_t(output.width()) * output.height() > PERCENTILE_MAX_WORK / (kernel.samples() * channels)) {
         kt::Log("PercentileFX").warning("The neighbourhood rank exceeds the work budget.");
         return ERR::OutOfRange;
      }
   }

   const int workers = percentile_workers(output);
   if (scalar) return draw_percentile_scalar(Self, input, output, kernel, workers, target, dest, control);
   return draw_percentile_colour(Self, input, output, kernel, workers, control);
}

/*********************************************************************************************************************

-FIELD-
AlphaMode: Selects the alpha value written to a colour output.
Lookup: PAM

The default is `PRESERVE`, which keeps the alpha of the centre pixel and replaces only its colour.  This retains the
outline of the input while smoothing or reshaping what lies within it.  If the centre pixel lies beyond the input's
region, #EdgeMode applies locally.  In image mode its alpha is zero.

`RANKED` writes the alpha of the selected pixel when #RankMode is `LUMINANCE` or `ALPHA`, or ranks alpha
independently of the colour channels when #RankMode is `COMPONENTS`.  Use `RANKED` to erode or dilate the outline of
a shape.  `OPAQUE` writes full alpha even when the centre is transparent.
This field is ignored for floating-point inputs.

*********************************************************************************************************************/

static ERR PERCENTILEFX_SET_AlphaMode(extPercentileFX *Self, PAM Value)
{
   if ((Value < PAM::PRESERVE) or (Value > PAM::OPAQUE)) return ERR::OutOfRange;
   return update_effect(Self, Self->AlphaMode, Value);
}

/*********************************************************************************************************************

-FIELD-
EdgeMode: Controls samples that lie beyond the input's region.
Lookup: FEM

The region is the primitive subregion of @FilterEffect.Input, or the filter region for a standard source.  The
default is `CLAMP`, which extends the edge of the input.  `TRANSPARENT` includes samples of transparent black, or 0
for floating-point inputs, in the ranking, so that low percentiles erode the input from its boundary.  `REPEAT` and
`MIRROR` tile the input, which requires the input's whole region to be processed.

*********************************************************************************************************************/

static ERR PERCENTILEFX_SET_EdgeMode(extPercentileFX *Self, FEM Value)
{
   if ((Value < FEM::TRANSPARENT) or (Value > FEM::MIRROR)) return ERR::OutOfRange;
   return update_effect(Self, Self->EdgeMode, Value);
}

/*********************************************************************************************************************

-FIELD-
KernelShape: Selects the shape of the ranked neighbourhood.
Lookup: MKS

The default is `RECTANGLE`, which ranks every sample within #RadiusX and #RadiusY of the pixel.  `ELLIPSE` ranks the
samples within the ellipse defined by the two radii, giving rounded results that change little under rotation.
`CROSS` ranks only the centre row and column, which keeps the corners of shapes when removing noise with a median.

*********************************************************************************************************************/

static ERR PERCENTILEFX_SET_KernelShape(extPercentileFX *Self, MKS Value)
{
   if ((Value < MKS::RECTANGLE) or (Value > MKS::CROSS)) return ERR::OutOfRange;
   return update_effect(Self, Self->KernelShape, Value);
}

/*********************************************************************************************************************

-FIELD-
Percentile: Selects the rank of the output value within its neighbourhood.
Range: [0,100]

The value is in the range 0 to 100 and defaults to 50.  0 selects the smallest sample, 50 the median and 100 the
largest.  For a neighbourhood of `N` samples, the sample at zero-based index `floor(Percentile / 100 * (N - 1) + 0.5)`
in ascending order is selected.  Samples of equal value are ordered by their position in the neighbourhood, row by row
from the top left, so that an area of uniform value selects the centre pixel at a percentile of 50.

Non-finite values are rejected with `ERR::InvalidValue`, and values outside the range with `ERR::OutOfRange`.  This
field accepts a parameter map, whose values are clamped to the range 0 to 100.

*********************************************************************************************************************/

static ERR PERCENTILEFX_SET_Percentile(extPercentileFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if ((Value < 0) or (Value > 100)) return ERR::OutOfRange;
   return update_effect(Self, Self->Percentile, Value);
}

/*********************************************************************************************************************

-FIELD-
RadiusX: Sets the horizontal radius of the ranked neighbourhood.

The neighbourhood extends this distance either side of each pixel.  The value is expressed in
@VectorFilter.PrimitiveUnits, and in bounding box units it is a fraction of the client's bounding box width, or of its
normalised diagonal if @VectorFilter.AspectRatio is `NONE`.  A percentage refers to the width of the filter region.
The radius is converted to device pixels and rounded to the nearest whole pixel.

By default the radius is undefined and reads as NaN, in which case it is one device pixel.  Write NaN to restore the
default.  A radius of zero disables ranking on this axis, and if both radii are zero only alpha can change.
Negative values are rejected with `ERR::OutOfRange`.  Drawing fails with `ERR::OutOfRange` if either radius exceeds
127 device pixels.

-FIELD-
RadiusY: Sets the vertical radius of the ranked neighbourhood.

The value is expressed in @VectorFilter.PrimitiveUnits, and in bounding box units it is a fraction of the client's
bounding box height, or of its normalised diagonal if @VectorFilter.AspectRatio is `NONE`.  A percentage refers to
the height of the filter region.  Refer to #RadiusX for further details.

*********************************************************************************************************************/

template <Unit extPercentileFX::*Field>
static ERR PERCENTILEFX_SET_Radius(extPercentileFX *Self, Unit &Value)
{
   if (Value.defined() and (not std::isfinite(Value.Value))) return ERR::InvalidValue;
   if (Value.Value < 0) return ERR::OutOfRange;

   auto &field = Self->*Field;
   if ((field.defined() != Value.defined()) or
       (Value.defined() and ((field.Value != Value.Value) or (field.scaled() != Value.scaled())))) {
      field = Value.defined() ? Unit(Value.Value, Value.scaled() ? FD_SCALED : 0) : Unit();
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
RankMode: Selects how the pixels of a colour input are ordered.
Lookup: PRM

The default is `LUMINANCE`, which orders whole pixels by their linear luminance multiplied by their alpha and outputs
the colour of the selected pixel intact.  Transparent and faint pixels therefore rank below opaque ones.  `ALPHA`
orders whole pixels by alpha alone.

`COMPONENTS` ranks the red, green and blue channels independently, and alpha too if #AlphaMode is `RANKED`.  The
result can combine channels from different pixels.  A rectangular kernel is fastest for large neighbourhoods.
This field is ignored for floating-point inputs.

*********************************************************************************************************************/

static ERR PERCENTILEFX_SET_RankMode(extPercentileFX *Self, PRM Value)
{
   if ((Value < PRM::LUMINANCE) or (Value > PRM::COMPONENTS)) return ERR::OutOfRange;
   return update_effect(Self, Self->RankMode, Value);
}

/*********************************************************************************************************************

-FIELD-
Scope: Selects the region from which samples are ranked.
Lookup: PRS

In `IMAGE` mode, #RadiusX, #RadiusY, their parameter maps, #KernelShape and #EdgeMode are ignored.  Fully
transparent samples are excluded unless #RankMode is `ALPHA`.  Empty distributions produce transparent black
even with opaque output, or invalid samples for scalar fields.  If memory limits force a bounded redraw, the
distribution covers only the captured region.

*********************************************************************************************************************/

static ERR PERCENTILEFX_SET_Scope(extPercentileFX *Self, PRS Value)
{
   if ((Value < PRS::NEIGHBOURHOOD) or (Value > PRS::IMAGE)) return ERR::OutOfRange;
   if ((Value != Self->Scope) and Self->Filter) Self->Filter->GraphRevision++;
   return update_effect(Self, Self->Scope, Value);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:fePercentile`, with unprefixed attributes named after the fields.  Fields at their default values
are omitted.  The radii are written as `radius` when both are defined, or as `radiusX` or `radiusY` when only one is.
Use @VectorFilter.EffectXML to include the `in` reference and any `xvg:param` children.

-END-

*********************************************************************************************************************/

ERR percentile_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extPercentileFX &)Base;

   Element.Name = "xvg:fePercentile";
   if (Effect.RadiusX.defined() and Effect.RadiusY.defined()) {
      const auto x = format_filter_xml_unit(Element, Effect.RadiusX);
      const auto y = format_filter_xml_unit(Element, Effect.RadiusY);
      Element.attribute("radius", (x IS y) ? x : x + ' ' + y);
   }
   else if (Effect.RadiusX.defined()) write_filter_xml_unit(Element, "radiusX", Effect.RadiusX);
   else if (Effect.RadiusY.defined()) write_filter_xml_unit(Element, "radiusY", Effect.RadiusY);

   static constexpr CSTRING shapes[] = { "rectangle", "ellipse", "cross" };
   static constexpr CSTRING modes[] = { "luminance", "alpha", "components" };

   if (Effect.Percentile != 50.0) Element.attribute("percentile", Effect.Percentile);
   if (Effect.KernelShape != MKS::RECTANGLE) Element.attribute("kernelShape", shapes[int(Effect.KernelShape)]);
   if (Effect.RankMode != PRM::LUMINANCE) Element.attribute("rankMode", modes[int(Effect.RankMode)]);
   if (Effect.AlphaMode IS PAM::RANKED) Element.attribute("alphaMode", "ranked");
   if (Effect.AlphaMode IS PAM::OPAQUE) Element.attribute("alphaMode", "opaque");
   if (Effect.Scope IS PRS::IMAGE) Element.attribute("scope", "image");
   if (Effect.EdgeMode != FEM::CLAMP) Element.attribute("edgeMode", filter_xml_edge_name(Effect.EdgeMode));
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_percentile_def.c"

static const FieldArray clPercentileFXFields[] = {
   { "RadiusX",     FDF_UNIT|FDF_RW, nullptr, PERCENTILEFX_SET_Radius<&extPercentileFX::RadiusX> },
   { "RadiusY",     FDF_UNIT|FDF_RW, nullptr, PERCENTILEFX_SET_Radius<&extPercentileFX::RadiusY> },
   { "Percentile",  FDF_DOUBLE|FDF_RW, nullptr, PERCENTILEFX_SET_Percentile },
   { "KernelShape", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, PERCENTILEFX_SET_KernelShape, &clPercentileFXMKS },
   { "RankMode",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, PERCENTILEFX_SET_RankMode, &clPercentileFXPRM },
   { "AlphaMode",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, PERCENTILEFX_SET_AlphaMode, &clPercentileFXPAM },
   { "EdgeMode",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, PERCENTILEFX_SET_EdgeMode, &clPercentileFXFEM },
   { "Scope",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, PERCENTILEFX_SET_Scope, &clPercentileFXPRS },
   { "XMLDef",      FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_percentilefx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::PERCENTILEFX),
      fl::Name("PercentileFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clPercentileFXActions),
      fl::Fields(clPercentileFXFields),
      fl::Size(sizeof(extPercentileFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_percentilefx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) { return ((const extPercentileFX *)Step.Effect)->sampling(); },
      .Primary = filter_input_kind::SCALAR_MAP,
      .InputFormat = true,
      .ClampsInput = [](const extFilterEffect *Effect) {
         const auto &fx = (const extPercentileFX &)*Effect;
         return (fx.Scope IS PRS::NEIGHBOURHOOD) and (fx.EdgeMode IS FEM::CLAMP);
      }
   };
}
