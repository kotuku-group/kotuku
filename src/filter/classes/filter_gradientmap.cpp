/*********************************************************************************************************************

-CLASS-
GradientMapFX: Maps scalar fields or RGBA image channels through a colour ramp.

GradientMapFX maps an upstream scalar field (`SCALAR_F32`) or a selected channel or luminance of a colour image
through a colour ramp supplied by explicit #Stops, a named #ColourMap, or the horizontal centre row of an upstream
colour #Gradient filter effect, producing a colour image.  When no ramp source is active, a default black-to-white
ramp from `(0, 0, 0, 1)` to `(1, 1, 1, 1)` is used.

An HDR filter reads input and ramp images in linear light.  Interpolated strips and bands weight RGB by
alpha without clipping radiance to one.  With default interpolation, stops with any RGB component outside
the range zero to one supply linear RGB directly, as in @FloodFX.

For RGBA8 inputs, #Channel selects whether linear Rec. 709 luminance (`LUMINANCE`, the default), a colour channel
(`RED`, `GREEN`, `BLUE`), or the `ALPHA` channel supplies the scalar input value.  For `SCALAR_F32` inputs, #Channel
is ignored and uncovered or non-finite samples render as transparent black.

Scalar inputs are normalised across the range #InputMin to #InputMax, scaled by #Repeat, shifted by #Offset,
folded into `[0, 1]` according to #SpreadMethod (`PAD`, `REPEAT` or `REFLECT`), and optionally reversed with #Reverse.
The `CLIP` spread method leaves samples outside `[0, 1]` transparent instead.  Setting #InputMin greater than
#InputMax inverts the input domain; equal values are rejected at draw time with `ERR::InvalidValue`.

An optional #Profile remaps the resulting position before the ramp is sampled.
The ramp itself is shaped as it is by @Gradient: #Gamma remaps the ramp position, #Easing shapes the transition
between each pair of stops, and #Resolution reduces the ramp to bands of averaged colour.

Ramps use floating point in the working colour space (`SRGB` or `LINEAR_RGB`).  Only SDR output is quantised
to RGBA8.  When #Stops is active, #Interpolation can select perceptual CSS Color 4
`OKLAB` or `OKLCH` interpolation (with #HueMethod controlling the `OKLCH` hue arc), or `PIGMENT` mixing, taking
precedence over the working colour space for stop interpolation.  #AlphaMode selects how the input alpha or coverage
combines with the sampled ramp alpha (`MULTIPLY`, `INPUT` or `RAMP`).

-END-

*********************************************************************************************************************/

#include "../vector/gradient_oklab.h"
#include "../vector/gradient_pigment.h"

#include "filter_colour_ramp.h"

class extGradientMapFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTMAPFX;
   static constexpr CSTRING CLASS_NAME = "GradientMapFX";
   using create = kt::Create<extGradientMapFX>;

   // Exported fields are declared first, in the order of the field table, so that their concrete offsets match it.
   // Eight-byte aligned fields precede four-byte aligned fields to avoid padding between them.
   std::string ColourMap;
   kt::vector<GradientStop> Stops;
   double InputMin = 0.0;
   double InputMax = 1.0;
   double Repeat = 1.0;
   double Offset = 0.0;
   double Gamma = 1.0;
   double Resolution = 1.0;
   MCH Channel = MCH::LUMINANCE;
   VSPREAD SpreadMethod = VSPREAD::PAD;
   GMA AlphaMode = GMA::MULTIPLY;
   GCI Interpolation = GCI::DEFAULT;
   GHM HueMethod = GHM::SHORTER;
   GEZ Easing = GEZ::LINEAR;
   int Reverse = 0;

   colour_adjustment::Settings Adjustment;
   colour_adjustment::Transform Transform;

   // Named input slot for an optional upstream RGBA8 gradient image strip.
   std::array<filter_named_input, 1> MapInputs = {{
      { "Gradient", {
         .Kind = filter_input_kind::IMAGE,
         .ContributesRegion = false,
         .Optional = true,
         .ValidateProducerFormat = true,
         .WholeProducer = true
      }, "gradient", true }
   }};
   filter_named_input &GradientInput = MapInputs[0];
   extFilterCurve *ProfileCurve = nullptr;
   enum : uint16_t { PROFILE };
   static const std::array<filter_curve_slot, 1> CurveSlots;
   filter_effect_extension Extension = { .Inputs = MapInputs, .Curves = CurveSlots };

   extGradientMapFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }
};

const std::array<filter_curve_slot, 1> extGradientMapFX::CurveSlots {
   make_filter_curve_slot<extGradientMapFX, &extGradientMapFX::ProfileCurve>("Profile", "profile", PROFILE)
};

using GRADIENTMAPFX_Profile = filter_curve_fields<extGradientMapFX::PROFILE>;

//********************************************************************************************************************

struct gradientmap_rgba {
   double r, g, b, a;
};

struct gradientmap_stop {
   double Offset;
   gradientmap_rgba Colour;
   double InverseSpan = 0;
};

//********************************************************************************************************************
// Returns the ramp position of a scalar in [0, 1], or GRADIENTMAP_CLIPPED if the CLIP spread method excludes it.

static constexpr double GRADIENTMAP_CLIPPED = -1.0;

static double gradientmap_position(double Scalar, double InputMin, double InputMax, double InvSpan,
   double Repeat, double Offset, VSPREAD Spread, bool Reverse)
{
   const double u = std::isfinite(InvSpan) ?
      ((Scalar - InputMin) * InvSpan) :
      ((Scalar * 0.5 - InputMin * 0.5) / (InputMax * 0.5 - InputMin * 0.5));

   const double p = u * Repeat + Offset;
   double t;
   if (not std::isfinite(p)) {
      if (Spread IS VSPREAD::CLIP) return GRADIENTMAP_CLIPPED;
      if (Spread IS VSPREAD::PAD) t = (p > 0.0) ? 1.0 : 0.0;
      else t = 0.0;
   }
   else {
      switch (Spread) {
         case VSPREAD::CLIP:
            if ((p < 0.0) or (p > 1.0)) return GRADIENTMAP_CLIPPED;
            t = p;
            break;

         case VSPREAD::REPEAT:
            t = p - std::floor(p);
            if ((t < 0.0) or (t >= 1.0)) t = 0.0;
            break;

         case VSPREAD::REFLECT: {
            const double m = p - 2.0 * std::floor(p * 0.5);
            t = (m <= 1.0) ? m : (2.0 - m);
            t = std::clamp(t, 0.0, 1.0);
            break;
         }

         case VSPREAD::PAD:
         default:
            t = std::clamp(p, 0.0, 1.0);
            break;
      }
   }

   if (Reverse) t = 1.0 - t;
   return t;
}

//********************************************************************************************************************

static double gradientmap_alpha(GMA Mode, double InputAlpha, double RampAlpha)
{
   switch (Mode) {
      case GMA::INPUT: return InputAlpha;
      case GMA::RAMP:  return RampAlpha;
      case GMA::MULTIPLY:
      default:         return InputAlpha * RampAlpha;
   }
}

//********************************************************************************************************************

// Adding 0.5 to the double immediately below 0.5 rounds to 1.  Test the first threshold explicitly.

static unsigned gradientmap_round(double Value)
{
   return (Value < 0.5) ? 0 : unsigned(Value + 0.5);
}

// Piecewise-linear sRGB transfer indexed by sqrt(Value) above the linear toe.  The sqrt domain keeps curvature small
// near 0.0031308 so a 1024-entry table (8 KB) stays within 6e-7 of exact pow(Value, 1 / 2.4) across [0, 1].

struct gradientmap_srgb_table {
   static constexpr int Steps = 1024;
   std::array<double, Steps + 1> Values;

   gradientmap_srgb_table() {
      Values[0] = 0.0;
      for (int i = 1; i < Steps; i++) {
         const double u = double(i) / double(Steps);
         Values[i] = std::pow(u * u, 1.0 / 2.4) * 1.055 - 0.055;
      }
      Values[Steps] = 1.0;
   }

   double operator()(double Value) const {
      if (not (Value > 0.0)) return 0.0;
      if (Value >= 1.0) return 1.0;
      if (Value <= 0.0031308) return Value * 12.92;
      const double u = std::sqrt(Value);
      if (u >= 1.0) return 1.0;
      const double pos = u * double(Steps);
      const int idx = int(pos);
      const double lo = Values[idx];
      return lo + (Values[idx + 1] - lo) * (pos - double(idx));
   }
};

static const gradientmap_srgb_table glGradientMapEncodeSRGB;

template<bool LinearRGB, bool Clamped = false>
static uint32_t gradientmap_encode_rgb_t(const gradientmap_rgba &Colour,
   uint8_t R, uint8_t G, uint8_t B, uint8_t A)
{
   uint8_t out[4];
   if constexpr (LinearRGB) {
      out[R] = glLinearRGB.invert16(uint16_t(gradientmap_round(std::clamp(Colour.r, 0.0, 1.0) * 65535.0)));
      out[G] = glLinearRGB.invert16(uint16_t(gradientmap_round(std::clamp(Colour.g, 0.0, 1.0) * 65535.0)));
      out[B] = glLinearRGB.invert16(uint16_t(gradientmap_round(std::clamp(Colour.b, 0.0, 1.0) * 65535.0)));
   }
   else if constexpr (Clamped) {
      out[R] = uint8_t(gradientmap_round(Colour.r * 255.0));
      out[G] = uint8_t(gradientmap_round(Colour.g * 255.0));
      out[B] = uint8_t(gradientmap_round(Colour.b * 255.0));
   }
   else {
      out[R] = uint8_t(gradientmap_round(std::clamp(Colour.r, 0.0, 1.0) * 255.0));
      out[G] = uint8_t(gradientmap_round(std::clamp(Colour.g, 0.0, 1.0) * 255.0));
      out[B] = uint8_t(gradientmap_round(std::clamp(Colour.b, 0.0, 1.0) * 255.0));
   }
   out[A] = 0;
   return std::bit_cast<uint32_t>(out);
}

template<bool LinearRGB, bool Clamped = false>
static uint32_t gradientmap_encode_pixel_t(const gradientmap_rgba &Colour, double Alpha,
   uint8_t R, uint8_t G, uint8_t B, uint8_t A)
{
   const uint8_t a_byte = uint8_t(gradientmap_round(std::clamp(Alpha, 0.0, 1.0) * 255.0));
   if (not a_byte) return 0;
   return gradientmap_encode_rgb_t<LinearRGB, Clamped>(Colour, R, G, B, A) | (uint32_t(a_byte) << (A * 8));
}

static uint32_t gradientmap_encode_rgb(const gradientmap_rgba &Colour, bool LinearRGB,
   uint8_t R, uint8_t G, uint8_t B, uint8_t A)
{
   return LinearRGB ? gradientmap_encode_rgb_t<true>(Colour, R, G, B, A) :
      gradientmap_encode_rgb_t<false>(Colour, R, G, B, A);
}

static uint32_t gradientmap_encode_pixel(const gradientmap_rgba &Colour, double Alpha, bool LinearRGB,
   uint8_t R, uint8_t G, uint8_t B, uint8_t A)
{
   return LinearRGB ? gradientmap_encode_pixel_t<true>(Colour, Alpha, R, G, B, A) :
      gradientmap_encode_pixel_t<false>(Colour, Alpha, R, G, B, A);
}

//********************************************************************************************************************

static gradientmap_rgba gradientmap_alpha_lerp(const gradientmap_rgba &C0, const gradientmap_rgba &C1, double Frac)
{
   const double w0 = C0.a * (1.0 - Frac);
   const double w1 = C1.a * Frac;
   const double out_a = w0 + w1;
   if (out_a <= 0.0) return { 0.0, 0.0, 0.0, 0.0 };
   const double inv_a = 1.0 / out_a;
   return {
      (C0.r * w0 + C1.r * w1) * inv_a,
      (C0.g * w0 + C1.g * w1) * inv_a,
      (C0.b * w0 + C1.b * w1) * inv_a,
      out_a
   };
}

//********************************************************************************************************************
// Extracts the horizontal centre row of the upstream Gradient strip in the effect's working colour space.

static ERR prepare_gradient_strip(extGradientMapFX *Self, bool LinearRGB, std::vector<gradientmap_rgba> &Row)
{
   Row.clear();

   const auto input = planned_named_input(Self, Self->GradientInput.Name);
   if ((not input) or (not input->Producer)) return ERR::InvalidState;
   filter_surface_view raw_grad, grad_view;
   if (auto error = read_filter_input(Self, *input, raw_grad); error != ERR::Okay) return error;
   if (raw_grad.Format IS filter_surface_format::RGBA_F32) grad_view = raw_grad;
   else {
      if ((not raw_grad.Bitmap) or (raw_grad.Bitmap->BytesPerPixel != 4)) return ERR::InvalidState;
      if (auto error = working_input(Self, raw_grad, raw_grad.Encoding, filter_alpha::STRAIGHT, grad_view);
          error != ERR::Okay) return error;
      grad_view.Valid.shrinking(raw_grad.Valid);
      if ((not grad_view.Bitmap) or (grad_view.Bitmap->BytesPerPixel != 4)) return ERR::InvalidState;
   }

   auto bounds = input->Producer->Subregion;
   if ((not bounds.valid()) or (not transform_filter_region(bounds, Self->Filter->Render->Transform))) {
      return ERR::Okay;
   }

   const auto &valid = grad_view.Valid;
   const auto clamp_x = [&](double X) { return int(std::clamp(X, double(valid.left), double(valid.right))); };
   const auto clamp_y = [&](double Y) { return int(std::clamp(Y, double(valid.top), double(valid.bottom))); };
   const TClipRectangle<int> frame = {
      clamp_x(std::floor(bounds.left)),
      clamp_y(std::floor(bounds.top)),
      clamp_x(std::ceil(bounds.right)),
      clamp_y(std::ceil(bounds.bottom))
   };
   if (not frame.valid()) return ERR::Okay;

   if (grad_view.Format IS filter_surface_format::RGBA_F32) {
      const filter_float_sampler sampler { grad_view.Data, grad_view.Stride, 4, frame.left, frame.top,
         frame.right, frame.bottom };
      const double sy = 0.5 * (frame.top + frame.bottom - 1);
      Row.reserve(frame.width());
      for (int x=frame.left; x < frame.right; ++x) {
         float rgba[4];
         sampler.sample<filter_interpolation::BILINEAR>(rgba, x, sy);
         Row.push_back({ rgba[0], rgba[1], rgba[2], rgba[3] });
      }
      return ERR::Okay;
   }

   const auto fmt = grad_view.Bitmap->ColourFormat;
   const uint8_t gR = fmt->RedPos >> 3;
   const uint8_t gG = fmt->GreenPos >> 3;
   const uint8_t gB = fmt->BluePos >> 3;
   const uint8_t gA = fmt->AlphaPos >> 3;

   std::array<double, 256> to_working;
   const bool grad_srgb = grad_view.Encoding IS CS::SRGB;
   const bool grad_linear = grad_view.Encoding IS CS::LINEAR_RGB;
   for (int i = 0; i < 256; i++) {
      const double v = double(i) * (1.0 / 255.0);
      if (LinearRGB) to_working[i] = grad_srgb ? filter_srgb_to_linear(v) : v;
      else to_working[i] = grad_linear ? filter_linear_to_srgb(v) : v;
   }

   auto decode_pixel = [&](const uint8_t *Pixel) -> gradientmap_rgba {
      const uint8_t a = Pixel[gA];
      if (not a) return { 0.0, 0.0, 0.0, 0.0 };
      return { to_working[Pixel[gR]], to_working[Pixel[gG]], to_working[Pixel[gB]], double(a) * (1.0 / 255.0) };
   };

   const int width = frame.width();
   Row.resize(size_t(width));

   const double sy = 0.5 * double(frame.top + frame.bottom) - 0.5;
   const int y0 = std::clamp(int(std::floor(sy)), frame.top, frame.bottom - 1);
   const int y1 = std::min(y0 + 1, frame.bottom - 1);
   const double fy = std::clamp(sy - double(y0), 0.0, 1.0);

   const auto row0 = grad_view.row(y0);
   if ((y0 IS y1) or (fy <= 0.0)) {
      for (int i = 0; i < width; i++) {
         Row[size_t(i)] = decode_pixel(row0 + std::ptrdiff_t(frame.left + i) * 4);
      }
   }
   else {
      const auto row1 = grad_view.row(y1);
      for (int i = 0; i < width; i++) {
         const auto offset = std::ptrdiff_t(frame.left + i) * 4;
         Row[size_t(i)] = gradientmap_alpha_lerp(decode_pixel(row0 + offset), decode_pixel(row1 + offset), fy);
      }
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Prepares and evaluates a floating-point colour ramp in the effect's working colour space.  Gamma remaps the ramp
// position and Easing shapes each stop segment, or the whole ramp when it has no stops, as they do for Gradient.  A
// Resolution below 1 replaces the continuous ramp with a 256-entry table of averaged bands.

struct gradientmap_ramp {
   enum class source_kind { DEFAULT, STOPS, OK_STOPS, PIGMENT_STOPS, COLOURMAP, GRADIENT };

   source_kind Kind = source_kind::DEFAULT;
   const colour_adjustment::Transform *Transform = nullptr;
   double MaxByteError = 0.5;
   bool LinearOutput = false;
   bool HDR = false;
   bool ChannelLUT = false;
   GEZ Easing = GEZ::LINEAR;
   double Gamma = 1.0;
   std::vector<gradientmap_stop> Stops;
   std::vector<GradientOKSegment> OKSegments;
   std::vector<pigment::Stop> Pigments;
   std::array<gradientmap_rgba, 256> ColourMap = {};
   std::vector<gradientmap_rgba> Strip;
   std::vector<gradientmap_rgba> Bands;

   ERR prepare(extGradientMapFX *Self, bool LinearRGB, filter_surface_format Input, const filter_curve_sampler &Curve) {
      LinearOutput = false;
      ChannelLUT = (not HDR) and (Input IS filter_surface_format::RGBA8) and
         (Self->Channel != MCH::LUMINANCE) and (not Curve.Spatial);
      Easing = Self->Easing;
      Gamma = Self->Gamma;
      Bands.clear();

      if (auto error = prepare_source(Self, LinearRGB); error != ERR::Okay) return error;
      if ((Kind IS source_kind::STOPS) and (Stops.size() <= 16)) {
         for (size_t i = 1; i < Stops.size(); i++) {
            const double span = Stops[i].Offset - Stops[i - 1].Offset;
            if (span > 0) Stops[i - 1].InverseSpan = 1.0 / span;
         }
      }
      LinearOutput = LinearRGB or LinearOutput;
      Transform = Self->Adjustment.Mode IS CM::NONE ? nullptr : &Self->Transform;
      // The channel lookup table already applies the adjustment once per entry.
      if (not ChannelLUT) try_bake_transform(Curve.Program != nullptr);
      if (Self->Resolution < 1.0) prepare_bands(Self->Resolution, LinearOutput and (not Transform));
      else if (LinearOutput and Transform and (not ChannelLUT)) {
         // Bound the table error after each RGB dot product, in output bytes.  Include alpha and offset to
         // cover round-off from cancellation in matrices with very large coefficients.
         double gain = 0.0;
         for (int row = 0; row < 15; row += 5) {
            double sum = 0.0;
            for (int i = 0; i < 5; i++) sum += std::abs(Transform->Matrix[row + i]);
            gain = std::max(gain, sum);
         }
         MaxByteError = gain * (1e-6 * 255.0);
      }
      return ERR::Okay;
   }

   // Affine sRGB adjustments commute with convex stop interpolation when every transformed entry stays in [0, 1]^3.

   bool try_bake_transform(bool HasProfile) {
      if ((not Transform) or LinearOutput or HDR) return false;
      auto in_unit = [](const gradientmap_rgba &C) {
         return (C.r >= 0.0) and (C.r <= 1.0) and (C.g >= 0.0) and (C.g <= 1.0) and (C.b >= 0.0) and (C.b <= 1.0);
      };

      if (Kind IS source_kind::STOPS) {
         for (const auto &stop : Stops) {
            if (not in_unit(Transform->apply_rgb_unclamped(stop.Colour))) return false;
         }
         for (auto &stop : Stops) stop.Colour = Transform->apply_rgb_unclamped(stop.Colour);
         Transform = nullptr;
         return true;
      }

      if ((Kind IS source_kind::COLOURMAP) and (not HasProfile)) {
         for (const auto &entry : ColourMap) {
            if (not in_unit(Transform->apply_rgb_unclamped(entry))) return false;
         }
         for (auto &entry : ColourMap) entry = Transform->apply_rgb_unclamped(entry);
         Transform = nullptr;
         return true;
      }

      return false;
   }

   ERR prepare_source(extGradientMapFX *Self, bool LinearRGB) {
      if (Self->GradientInput.Source != VSF::NONE) {
         if (auto error = prepare_gradient_strip(Self, LinearRGB, Strip); error != ERR::Okay) return error;
         Kind = source_kind::GRADIENT;
         return ERR::Okay;
      }

      if (not Self->Stops.empty()) {
         Stops.clear();
         Stops.reserve(Self->Stops.size());
         OKSegments.clear();
         Pigments.clear();

         if (Self->Interpolation IS GCI::PIGMENT) {
            // Pigments mix in linear RGB, as they do for Gradient.

            Kind = source_kind::PIGMENT_STOPS;
            LinearOutput = true;
            Pigments.reserve(Self->Stops.size());
            for (const auto &stop : Self->Stops) {
               const agg::rgba linear(extended_srgb_to_linear(stop.RGB.Red), extended_srgb_to_linear(stop.RGB.Green),
                  extended_srgb_to_linear(stop.RGB.Blue), stop.RGB.Alpha);
               const auto &pigment = Pigments.emplace_back(linear);
               Stops.push_back({ stop.Offset,
                  { pigment.Colour.r, pigment.Colour.g, pigment.Colour.b, pigment.Colour.a } });
            }
            return ERR::Okay;
         }

         if (Self->Interpolation != GCI::DEFAULT) {
            Kind = source_kind::OK_STOPS;
            LinearOutput = true;
            OKSegments.reserve(Self->Stops.size() - 1);

            oklab::Lab prev_lab {};
            double prev_alpha = 0.0;
            for (size_t i = 0; i < Self->Stops.size(); i++) {
               const auto &stop = Self->Stops[i];
               const double lr = extended_srgb_to_linear(stop.RGB.Red);
               const double lg = extended_srgb_to_linear(stop.RGB.Green);
               const double lb = extended_srgb_to_linear(stop.RGB.Blue);
               const double a = std::clamp(double(stop.RGB.Alpha), 0.0, 1.0);
               const auto lab = oklab::from_linear_rgb(lr, lg, lb);
               const auto mapped = map_oklab_to_linear_rgb(lab, a);
               Stops.push_back({ stop.Offset, { mapped.r, mapped.g, mapped.b, mapped.a } });
               if (i > 0) {
                  OKSegments.emplace_back(prev_lab, lab, prev_alpha, a, Self->Interpolation, Self->HueMethod);
               }
               prev_lab = lab;
               prev_alpha = a;
            }
            return ERR::Okay;
         }

         Kind = source_kind::STOPS;
         for (const auto &stop : Self->Stops) {
            const auto &c = stop.RGB;
            const bool extended = HDR and ((std::min({ c.Red, c.Green, c.Blue }) < 0) or
               (std::max({ c.Red, c.Green, c.Blue }) > 1));
            auto decode = [extended, LinearRGB](double Value) {
               if (extended) return Value;
               return LinearRGB ? filter_srgb_to_linear(Value) : std::clamp(Value, 0.0, 1.0);
            };
            const double a = std::clamp(double(c.Alpha), 0.0, 1.0);
            Stops.push_back({ stop.Offset, { decode(c.Red), decode(c.Green), decode(c.Blue), a } });
         }
         return ERR::Okay;
      }

      if (not Self->ColourMap.empty()) {
         if (auto it = glColourMaps.find(Self->ColourMap); it != glColourMaps.end()) {
            Kind = source_kind::COLOURMAP;
            for (size_t i = 0; i < 256; i++) {
               const auto &c = it->second[i];
               if (LinearRGB) {
                  ColourMap[i] = {
                     filter_srgb_to_linear(c.Red),
                     filter_srgb_to_linear(c.Green),
                     filter_srgb_to_linear(c.Blue),
                     1.0
                  };
               }
               else {
                  ColourMap[i] = {
                     std::clamp(double(c.Red), 0.0, 1.0),
                     std::clamp(double(c.Green), 0.0, 1.0),
                     std::clamp(double(c.Blue), 0.0, 1.0),
                     1.0
                  };
               }
            }
            return ERR::Okay;
         }
      }

      Kind = source_kind::DEFAULT;
      return ERR::Okay;
   }

   // Only adjusted samples stay encoded through banding and the final writer.

   gradientmap_rgba adjust(gradientmap_rgba Colour) const {
      if (not Transform) return Colour;
      if (LinearOutput) {
         Colour.r = filter_linear_to_srgb(Colour.r);
         Colour.g = filter_linear_to_srgb(Colour.g);
         Colour.b = filter_linear_to_srgb(Colour.b);
      }
      return Transform->apply_rgb(Colour);
   }

   // Only approximate samples going straight to RGBA8, and only when the error cannot change the rounded byte.

   template<bool Linear>
   gradientmap_rgba adjust_for_byte(gradientmap_rgba Colour) const {
      if constexpr (not Linear) return Transform->apply_rgb(Colour);
      if (MaxByteError >= 0.5) return adjust(Colour);

      const auto out = Transform->apply_rgb(gradientmap_rgba {
         glGradientMapEncodeSRGB(Colour.r), glGradientMapEncodeSRGB(Colour.g), glGradientMapEncodeSRGB(Colour.b),
         Colour.a
      });
      auto ambiguous = [this](double Value) {
         const double byte = Value * 255.0;
         return std::abs(byte - int(byte) - 0.5) <= MaxByteError;
      };
      if (ambiguous(out.r) or ambiguous(out.g) or ambiguous(out.b)) return adjust(Colour);
      return out;
   }

   // Averages the ramp over blocks of (1 - Resolution) * 256 entries with the root mean square of each component, as
   // Gradient does.  Like Gradient, the average is taken over clamped sRGB and straight alpha, so a linear ramp is
   // encoded before averaging.  Unadjusted linear ramps return to linear light afterwards.

   void prepare_bands(double Resolution, bool Linear) {
      Bands.resize(256);
      const int block_size = std::max(1, int((1.0 - Resolution) * 256.0));
      auto encode = [this, Linear](double Value) {
         if (HDR) return Value;
         return Linear ? filter_linear_to_srgb(Value) : std::clamp(Value, 0.0, 1.0);
      };

      for (int i = 0; i < 256; i += block_size) {
         const int end = std::min(i + block_size, 256);
         gradientmap_rgba sum = { 0.0, 0.0, 0.0, 0.0 };
         for (int j = i; j < end; j++) {
            const auto c = adjust(evaluate(double(j) * (1.0 / 255.0)));
            const double r = encode(c.r), g = encode(c.g), b = encode(c.b), a = std::clamp(c.a, 0.0, 1.0);
            if (HDR) {
               sum.r += r * a;
               sum.g += g * a;
               sum.b += b * a;
               sum.a += a;
               continue;
            }
            sum.r += r * r;
            sum.g += g * g;
            sum.b += b * b;
            sum.a += a * a;
         }
         const double count = double(end - i);
         gradientmap_rgba band;
         if (HDR) {
            const double inv = sum.a > 0 ? 1.0 / sum.a : 0.0;
            band = { sum.r * inv, sum.g * inv, sum.b * inv, sum.a / count };
         }
         else {
            band = { std::sqrt(sum.r / count), std::sqrt(sum.g / count),
               std::sqrt(sum.b / count), std::sqrt(sum.a / count) };
         }
         if (Linear and (not HDR)) {
            band.r = filter_srgb_to_linear(band.r);
            band.g = filter_srgb_to_linear(band.g);
            band.b = filter_srgb_to_linear(band.b);
         }
         std::fill(Bands.begin() + i, Bands.begin() + end, band);
      }
   }

   // Small, linear ramps use a forward scan.  Skip all stops at an exact offset so the last duplicate wins.

   gradientmap_rgba linear_stops(double T) const {
      if (T < Stops.front().Offset) return Stops.front().Colour;
      if (T >= Stops.back().Offset) return Stops.back().Colour;
      size_t i = 1;
      while (Stops[i].Offset <= T) ++i;
      const auto &left = Stops[i - 1], &right = Stops[i];
      if (T IS left.Offset) return left.Colour;
      const double blend = std::isfinite(left.InverseSpan) ? (T - left.Offset) * left.InverseSpan :
         (T - left.Offset) / (right.Offset - left.Offset);
      return interpolate(left.Colour, right.Colour, blend);
   }

   static gradientmap_rgba interpolate(const gradientmap_rgba &Left, const gradientmap_rgba &Right, double Blend) {
      return {
         std::lerp(Left.r, Right.r, Blend), std::lerp(Left.g, Right.g, Blend),
         std::lerp(Left.b, Right.b, Blend), std::lerp(Left.a, Right.a, Blend)
      };
   }

   // Samples the ramp at a position from gradientmap_position().  Clipped positions are transparent.

   gradientmap_rgba sample(double T) const {
      if (T < 0.0) return { 0.0, 0.0, 0.0, 0.0 };
      if (not Bands.empty()) return Bands[size_t(gradientmap_round(std::min(T, 1.0) * 255.0))];
      return adjust(evaluate(T));
   }

   gradientmap_rgba evaluate(double T) const {
      if (Gamma != 1.0) T = std::pow(T, Gamma);

      switch (Kind) {
         case source_kind::GRADIENT: {
            if (Strip.empty()) return { 0.0, 0.0, 0.0, 0.0 };
            if (Strip.size() IS 1) return Strip[0];
            const int max_idx = int(Strip.size()) - 2;
            const double pos = gez_ease(Easing, T) * double(Strip.size() - 1);
            const int i = std::clamp(int(pos), 0, max_idx);
            const double frac = pos - double(i);
            return gradientmap_alpha_lerp(Strip[size_t(i)], Strip[size_t(i + 1)], frac);
         }

         case source_kind::STOPS:
         case source_kind::OK_STOPS:
         case source_kind::PIGMENT_STOPS: {
            if (T < Stops.front().Offset) return Stops.front().Colour;
            if (T >= Stops.back().Offset) return Stops.back().Colour;

            const auto upper = std::upper_bound(Stops.begin(), Stops.end(), T,
               [](double Value, const gradientmap_stop &Stop) { return Value < Stop.Offset; });
            const size_t idx = size_t(upper - Stops.begin());
            const auto &left = Stops[idx - 1];
            if (T IS left.Offset) return left.Colour;
            const auto &right = Stops[idx];
            const double span = right.Offset - left.Offset;
            if (span <= 0.0) return left.Colour;
            const double blend = gez_ease(Easing, (T - left.Offset) / span);

            if (Kind IS source_kind::OK_STOPS) {
               const auto sampled = OKSegments[idx - 1].sample(blend);
               return { sampled.r, sampled.g, sampled.b, sampled.a };
            }

            if (Kind IS source_kind::PIGMENT_STOPS) {
               const auto sampled = pigment::sample(Pigments[idx - 1], Pigments[idx], blend);
               return { sampled.r, sampled.g, sampled.b, sampled.a };
            }

            return interpolate(left.Colour, right.Colour, blend);
         }

         case source_kind::COLOURMAP: {
            const double pos = gez_ease(Easing, T) * 255.0;
            const int i = std::clamp(int(pos), 0, 254);
            const double frac = pos - double(i);
            const auto &c0 = ColourMap[i];
            const auto &c1 = ColourMap[i + 1];
            return {
               std::lerp(c0.r, c1.r, frac),
               std::lerp(c0.g, c1.g, frac),
               std::lerp(c0.b, c1.b, frac),
               1.0
            };
         }

         case source_kind::DEFAULT:
         default: {
            const double v = gez_ease(Easing, T);
            return { v, v, v, 1.0 };
         }
      }
   }
};

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.

Draw fails with `ERR::InvalidState` if the target bitmap is missing or does not use a 32-bit pixel format, with
`ERR::InvalidValue` if #InputMin and #InputMax are equal or a numeric parameter is invalid, and with `ERR::NoSupport`
if the primary input surface format is not supported.
-END-
*********************************************************************************************************************/

static ERR GRADIENTMAPFX_Draw(extGradientMapFX *Self, struct acDraw *Args)
{
   kt::Log log("GradientMapFX");

   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   auto target = Self->Target;
   const bool hdr = step->Format IS filter_surface_format::RGBA_F32;
   if (hdr and (Self->Adjustment.Mode != CM::NONE)) return ERR::NoSupport;
   if ((not hdr) and ((not target) or (target->BytesPerPixel != 4))) return ERR::InvalidState;

   if ((not std::isfinite(Self->InputMin)) or (not std::isfinite(Self->InputMax)) or
       (not std::isfinite(Self->Repeat)) or (Self->Repeat <= 0.0) or (not std::isfinite(Self->Offset))) {
      log.warning("#%d: Invalid GradientMapFX numeric parameters.", Self->UID);
      return ERR::InvalidValue;
   }

   if (Self->InputMin IS Self->InputMax) {
      log.warning("#%d: InputMin and InputMax cannot be equal (%.6g).", Self->UID, Self->InputMin);
      return ERR::InvalidValue;
   }

   filter_surface_view source;
   if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;

   filter_surface_view layout;
   float *data = nullptr;
   if (hdr) {
      if (auto error = get_hdr_target(Self, layout, data); error != ERR::Okay) return error;
   }
   else layout = filter_view(*Self->Filter->Render, target);
   auto clip = filter_image_clip(*Self->Filter->Render, step->Subregion, layout.Valid);
   if (not clip.valid()) return ERR::Okay;

   const bool linear_rgb = hdr or (effect_colour_space(Self) IS VCS::LINEAR_RGB);
   const double input_min = Self->InputMin;
   const double input_max = Self->InputMax;
   const double span = input_max - input_min;
   const double inv_span = std::isfinite(span) ? (1.0 / span) : std::numeric_limits<double>::infinity();
   const double repeat = Self->Repeat;
   const double offset = Self->Offset;
   const VSPREAD spread = Self->SpreadMethod;
   const bool reverse = Self->Reverse != 0;
   const GMA alpha_mode = Self->AlphaMode;

   filter_curve_sampler curve;
   if (auto profile = live_filter_curve(Self->ProfileCurve)) {
      if (auto error = prepare_curve_sampler(Self, extGradientMapFX::PROFILE, curve, profile);
          error != ERR::Okay) return error;
   }

   gradientmap_ramp ramp;
   ramp.HDR = hdr;
   if (auto error = ramp.prepare(Self, linear_rgb, source.Format, curve); error != ERR::Okay) return error;
   const bool encode_linear = ramp.LinearOutput and (not ramp.Transform);
   using kind = gradientmap_ramp::source_kind;
   const bool live_adjust = (ramp.Transform != nullptr) and ramp.Bands.empty() and (not ramp.ChannelLUT);
   const int cost = ((ramp.Kind IS kind::OK_STOPS) or (ramp.Kind IS kind::PIGMENT_STOPS)) ? PROCEDURAL_PIXEL_COST :
      ((live_adjust and ramp.LinearOutput) ? 16 : 8);
   const auto position = [&](double Scalar) {
      return gradientmap_position(Scalar, input_min, input_max, inv_span, repeat, offset, spread, reverse);
   };
   const auto profiled = [&](double T, int X, int Y) {
      if ((not curve.Program) or (T IS GRADIENTMAP_CLIPPED)) return T;
      const auto value = curve.eval_pixel(T, source.OriginX + X, source.OriginY + Y);
      return std::isfinite(value) ? double(value) : GRADIENTMAP_CLIPPED;
   };

   if (hdr) {
      const bool scalar = source.Format IS filter_surface_format::SCALAR_F32;
      if (scalar or (alpha_mode != GMA::RAMP)) clip.shrinking(source.Valid);
      filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
         for (int y=Start; y < End; ++y) {
            auto dest = data + y * (layout.Stride / sizeof(float));
            for (int x=clip.left; x < clip.right; ++x) {
               double value = 0, alpha = 0;
               if (source.Valid.hit_test(x, y)) {
                  const auto row = (const float *)source.row(y);
                  if (scalar) {
                     value = row[x];
                     alpha = 1;
                  }
                  else {
                     const auto p = row + 4 * x;
                     alpha = p[3];
                     if (Self->Channel IS MCH::LUMINANCE) value = 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
                     else value = p[int(Self->Channel)];
                  }
               }
               if (not std::isfinite(value)) continue;
               const auto t = profiled(position(value), x, y);
               if ((t IS GRADIENTMAP_CLIPPED) or (not std::isfinite(t))) continue;
               const auto c = ramp.sample(t);
               alpha = gradientmap_alpha(alpha_mode, alpha, c.a);
               write_hdr_pixel(dest + 4 * x, float(c.r), float(c.g), float(c.b), float(alpha));
            }
         }
      }, cost);
      return ERR::Okay;
   }

   const uint8_t dR = target->ColourFormat->RedPos >> 3;
   const uint8_t dG = target->ColourFormat->GreenPos >> 3;
   const uint8_t dB = target->ColourFormat->BluePos >> 3;
   const uint8_t dA = target->ColourFormat->AlphaPos >> 3;
   const uint32_t dA_shift = uint32_t(dA) * 8u;

   if (source.Format IS filter_surface_format::SCALAR_F32) {
      clip.shrinking(source.Valid);
      if (not clip.valid()) return ERR::Okay;
      auto draw = [&](auto Sample) {
         filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
            for (int y = Start; y < End; y++) {
               auto dest = (uint32_t *)(target->Data + std::ptrdiff_t(y) * target->LineWidth);
               const auto src = (const float *)source.row(y);
               for (int x = clip.left; x < clip.right; x++) {
                  dest[x] = std::isfinite(src[x]) ? Sample(src[x], x, y) : 0u;
               }
            }
         }, cost);
      };

      const bool fast_stops = (ramp.Kind IS kind::STOPS) and (ramp.Stops.size() <= 16) and ramp.Bands.empty() and
         (ramp.Gamma IS 1.0) and (ramp.Easing IS GEZ::LINEAR) and (not curve.Program) and
         (spread IS VSPREAD::PAD) and std::isfinite(inv_span);

      auto draw_scalar = [&]<bool EncodeLinear, bool Adjusted, bool LinearAdjust>() {
         auto encode = [&](const gradientmap_rgba &Colour) {
            const double alpha = (alpha_mode IS GMA::INPUT) ? 1.0 : Colour.a;
            return gradientmap_encode_pixel_t<EncodeLinear, Adjusted>(Colour, alpha, dR, dG, dB, dA);
         };

         if (fast_stops) {
            draw([&](double Value, int, int) {
               const double p = (Value - input_min) * inv_span * repeat + offset;
               const double t = std::clamp(p, 0.0, 1.0);
               const auto c = ramp.linear_stops(reverse ? 1.0 - t : t);
               if constexpr (Adjusted) return encode(ramp.adjust_for_byte<LinearAdjust>(c));
               else return encode(c);
            });
         }
         else if (not ramp.Bands.empty()) {
            draw([&](double Value, int X, int Y) {
               const double t = profiled(position(Value), X, Y);
               if (t IS GRADIENTMAP_CLIPPED) return 0u;
               return encode(ramp.Bands[size_t(gradientmap_round(std::min(t, 1.0) * 255.0))]);
            });
         }
         else {
            draw([&](double Value, int X, int Y) {
               const double t = profiled(position(Value), X, Y);
               if (t IS GRADIENTMAP_CLIPPED) return 0u;
               const auto c = ramp.evaluate(t);
               if constexpr (Adjusted) return encode(ramp.adjust_for_byte<LinearAdjust>(c));
               else return encode(c);
            });
         }
      };

      if (live_adjust) {
         if (ramp.LinearOutput) draw_scalar.template operator()<false, true, true>();
         else draw_scalar.template operator()<false, true, false>();
      }
      else if (encode_linear) draw_scalar.template operator()<true, false, false>();
      else draw_scalar.template operator()<false, false, false>();
      return ERR::Okay;
   }

   if (source.Format != filter_surface_format::RGBA8) return ERR::NoSupport;

   filter_surface_view straight_source;
   if (auto error = working_input(Self, source, source.Encoding, filter_alpha::STRAIGHT, straight_source);
       error != ERR::Okay) {
      return error;
   }
   straight_source.Valid.shrinking(source.Valid);
   if ((not straight_source.Bitmap) or (straight_source.Bitmap->BytesPerPixel != 4)) return ERR::InvalidState;

   const uint8_t sR = straight_source.Bitmap->ColourFormat->RedPos >> 3;
   const uint8_t sG = straight_source.Bitmap->ColourFormat->GreenPos >> 3;
   const uint8_t sB = straight_source.Bitmap->ColourFormat->BluePos >> 3;
   const uint8_t sA = straight_source.Bitmap->ColourFormat->AlphaPos >> 3;

   std::array<double, 256> to_linear;
   std::array<double, 256> to_channel;
   const bool src_srgb = straight_source.Encoding IS CS::SRGB;
   const bool src_linear = straight_source.Encoding IS CS::LINEAR_RGB;
   for (int i = 0; i < 256; i++) {
      const double v = double(i) * (1.0 / 255.0);
      to_linear[i] = src_srgb ? filter_srgb_to_linear(v) : v;
      if (linear_rgb) to_channel[i] = to_linear[i];
      else to_channel[i] = src_linear ? filter_linear_to_srgb(v) : v;
   }

   uint32_t empty_pixel = 0u;
   const double t0 = position(0.0);
   if ((alpha_mode IS GMA::RAMP) and (not curve.Spatial) and (not ramp.ChannelLUT)) {
      const auto rc0 = ramp.sample(profiled(t0, 0, 0));
      empty_pixel = gradientmap_encode_pixel(rc0, rc0.a, encode_linear, dR, dG, dB, dA);
   }

   const auto &valid = straight_source.Valid;
   const int x_begin = std::clamp(valid.left, clip.left, clip.right);
   const int x_end = std::clamp(valid.right, clip.left, clip.right);

   const bool luminance = Self->Channel IS MCH::LUMINANCE;
   const bool alpha_channel = Self->Channel IS MCH::ALPHA;
   const uint8_t chan_pos = (Self->Channel IS MCH::RED) ? sR :
      ((Self->Channel IS MCH::GREEN) ? sG : ((Self->Channel IS MCH::BLUE) ? sB : sA));

   if (ramp.ChannelLUT) {
      struct lut_entry {
         uint32_t Pixel;
         double RampAlpha;
         bool Clipped;
      };

      std::array<lut_entry, 256> lut;
      for (int i = 0; i < 256; i++) {
         const double s = alpha_channel ? (double(i) * (1.0 / 255.0)) : to_channel[i];
         const double t = profiled(position(s), 0, 0);
         const auto rc = ramp.sample(t);
         const bool clipped = t IS GRADIENTMAP_CLIPPED;
         if (alpha_mode IS GMA::RAMP) {
            lut[i] = { gradientmap_encode_pixel(rc, rc.a, encode_linear, dR, dG, dB, dA), rc.a, clipped };
         }
         else {
            lut[i] = { gradientmap_encode_rgb(rc, encode_linear, dR, dG, dB, dA), rc.a, clipped };
         }
      }
      if (alpha_mode IS GMA::RAMP) empty_pixel = lut[0].Pixel;

      filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
         for (int y = Start; y < End; y++) {
            auto dest = (uint32_t *)(target->Data + std::ptrdiff_t(y) * target->LineWidth);
            if ((y < valid.top) or (y >= valid.bottom) or (x_begin >= x_end)) {
               std::fill(dest + clip.left, dest + clip.right, empty_pixel);
               continue;
            }

            if (clip.left < x_begin) std::fill(dest + clip.left, dest + x_begin, empty_pixel);

            const auto src_row = straight_source.row(y);
            if (alpha_mode IS GMA::RAMP) {
               for (int x = x_begin; x < x_end; x++) {
                  const auto sp = src_row + std::ptrdiff_t(x) * 4;
                  dest[x] = sp[sA] ? lut[sp[chan_pos]].Pixel : empty_pixel;
               }
            }
            else if (alpha_mode IS GMA::INPUT) {
               for (int x = x_begin; x < x_end; x++) {
                  const auto sp = src_row + std::ptrdiff_t(x) * 4;
                  const uint8_t a = sp[sA];
                  const auto &entry = lut[sp[chan_pos]];
                  dest[x] = (a and (not entry.Clipped)) ? (entry.Pixel | (uint32_t(a) << dA_shift)) : 0u;
               }
            }
            else {
               for (int x = x_begin; x < x_end; x++) {
                  const auto sp = src_row + std::ptrdiff_t(x) * 4;
                  const uint8_t a = sp[sA];
                  if (not a) {
                     dest[x] = 0u;
                     continue;
                  }
                  const auto &entry = lut[sp[chan_pos]];
                  const double out_a = (double(a) * (1.0 / 255.0)) * entry.RampAlpha;
                  const uint8_t a_byte = uint8_t(gradientmap_round(std::clamp(out_a, 0.0, 1.0) * 255.0));
                  dest[x] = a_byte ? (entry.Pixel | (uint32_t(a_byte) << dA_shift)) : 0u;
               }
            }

            if (x_end < clip.right) std::fill(dest + x_end, dest + clip.right, empty_pixel);
         }
      }, cost);

      return ERR::Okay;
   }

   auto draw_rgba_general = [&]<bool EncodeLinear, bool Adjusted, bool LinearAdjust>() {
      filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
         auto sample_ramp = [&](double T) {
            if (not ramp.Bands.empty()) return ramp.Bands[size_t(gradientmap_round(std::min(T, 1.0) * 255.0))];
            const auto c = ramp.evaluate(T);
            if constexpr (Adjusted) return ramp.adjust_for_byte<LinearAdjust>(c);
            else return c;
         };
         const auto empty_at = [&](int X, int Y) {
            if ((alpha_mode != GMA::RAMP) or (not curve.Spatial)) return empty_pixel;
            const double t = profiled(t0, X, Y);
            if (t IS GRADIENTMAP_CLIPPED) return 0u;
            const auto rc = sample_ramp(t);
            return gradientmap_encode_pixel_t<EncodeLinear, Adjusted>(rc, rc.a, dR, dG, dB, dA);
         };
         for (int y = Start; y < End; y++) {
            auto dest = (uint32_t *)(target->Data + std::ptrdiff_t(y) * target->LineWidth);
            auto fill_empty = [&](int Left, int Right) {
               if ((alpha_mode IS GMA::RAMP) and curve.Spatial) {
                  for (int x = Left; x < Right; x++) dest[x] = empty_at(x, y);
               }
               else std::fill(dest + Left, dest + Right, empty_pixel);
            };
            if ((y < valid.top) or (y >= valid.bottom) or (x_begin >= x_end)) {
               fill_empty(clip.left, clip.right);
               continue;
            }

            fill_empty(clip.left, x_begin);
            const auto src_row = straight_source.row(y);
            for (int x = x_begin; x < x_end; x++) {
               const auto sp = src_row + std::ptrdiff_t(x) * 4;
               const double in_a = double(sp[sA]) * (1.0 / 255.0);
               if (in_a IS 0.0) {
                  dest[x] = empty_at(x, y);
                  continue;
               }
               const double s = luminance ?
                  (0.2126 * to_linear[sp[sR]] + 0.7152 * to_linear[sp[sG]] + 0.0722 * to_linear[sp[sB]]) :
                  (alpha_channel ? in_a : to_channel[sp[chan_pos]]);
               const double t = profiled(position(s), x, y);
               if (t IS GRADIENTMAP_CLIPPED) dest[x] = 0u;
               else {
                  const auto rc = sample_ramp(t);
                  const double out_a = gradientmap_alpha(alpha_mode, in_a, rc.a);
                  dest[x] = gradientmap_encode_pixel_t<EncodeLinear, Adjusted>(rc, out_a, dR, dG, dB, dA);
               }
            }

            fill_empty(x_end, clip.right);
         }
      }, cost);
   };

   if (live_adjust) {
      if (ramp.LinearOutput) draw_rgba_general.template operator()<false, true, true>();
      else draw_rgba_general.template operator()<false, true, false>();
   }
   else if (encode_linear) draw_rgba_general.template operator()<true, false, false>();
   else draw_rgba_general.template operator()<false, false, false>();

   return ERR::Okay;
}

//********************************************************************************************************************

static ERR set_gradientmap_adjustment(extGradientMapFX *Self, CM Mode, std::span<const double> Values, bool Validate)
{
   colour_adjustment::Settings next;
   if (auto error = next.assign(Mode, Values, Validate); error != ERR::Okay) return error;
   const bool changed = Self->Adjustment != next;
   if (Validate and (Mode != CM::NONE)) {
      if (Self->Filter and (Self->Filter->Precision IS VFP::HDR)) return ERR::NoSupport;
      if (Self->initialised() and (not changed)) return ERR::Okay;
      colour_adjustment::Transform transform;
      if (auto error = next.compile(transform); error != ERR::Okay) return error;
      if (transform.ChangesAlpha) return ERR::NoSupport;
      Self->Transform = transform;
   }

   if (changed) {
      Self->Adjustment = next;
      if (Self->initialised()) effect_modified(Self);
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR GRADIENTMAPFX_Init(extGradientMapFX *Self)
{
   return set_gradientmap_adjustment(Self, Self->Adjustment.Mode, Self->Adjustment.values(), true);
}

/*********************************************************************************************************************

-METHOD-
SetAdjustment: Replaces #ColourMode and #ColourValues together.

Use this method to change the number of parameters in one edit.  Invalid adjustments leave the current ramp
unchanged.  Pass NONE and an empty list to restore the original colours.

-INPUT-
int(CM) Mode: The colour adjustment to apply.
vector(double) Values: The parameters for the adjustment.

-ERRORS-
Okay
NullArgs
InvalidValue
BufferOverflow
Mismatch
OutOfRange
NoSupport

-END-

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SetAdjustment(extGradientMapFX *Self, struct gmfx::SetAdjustment *Args)
{
   if ((not Args) or (not Args->Values)) return ERR::NullArgs;
   return set_gradientmap_adjustment(Self, Args->Mode, *Args->Values, true);
}

/*********************************************************************************************************************

-FIELD-
AlphaMode: Controls how the input alpha or coverage combines with the sampled ramp alpha.
Lookup: GMA

Defaults to `MULTIPLY`.  When `RAMP` is selected and the primary input is an RGBA8 image, fully transparent input
pixels evaluate the ramp at scalar value 0.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_AlphaMode(extGradientMapFX *Self, GMA Value)
{
   if ((int(Value) < int(GMA::MULTIPLY)) or (int(Value) > int(GMA::RAMP))) return ERR::OutOfRange;
   return update_effect(Self, Self->AlphaMode, Value);
}

/*********************************************************************************************************************

-FIELD-
Channel: Selects the channel or luminance extracted from a colour input.
Lookup: MCH

Defaults to `LUMINANCE` (linear Rec. 709 luminance).  `RED`, `GREEN` and `BLUE` follow the effect's working colour
space, and `ALPHA` reads the stored alpha byte.  Ignored when the primary input is a `SCALAR_F32` surface.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_Channel(extGradientMapFX *Self, MCH Value)
{
   if ((int(Value) < int(MCH::RED)) or (int(Value) > int(MCH::LUMINANCE))) return ERR::OutOfRange;
   return update_effect(Self, Self->Channel, Value);
}

/*********************************************************************************************************************

-FIELD-
ColourMap: Selects a named colourmap as the active colour ramp.

Supply a registered colourmap name such as `cmap:viridis`.  An empty string clears the colourmap and restores the
default black-to-white ramp if no other ramp source is active.  Setting a valid colourmap clears #Stops and #Gradient;
an unknown name returns `ERR::NotFound` and leaves the active ramp unchanged.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_ColourMap(extGradientMapFX *Self, const std::string_view &Value)
{
   if (Value.empty()) {
      if (not Self->ColourMap.empty()) {
         Self->ColourMap.clear();
         effect_modified(Self);
      }
      return ERR::Okay;
   }

   if (glColourMaps.find(Value) IS glColourMaps.end()) return ERR::NotFound;

   const bool had_gradient = (Self->GradientInput.Source != VSF::NONE) or (Self->GradientInput.Reference != nullptr);
   if ((Self->ColourMap != Value) or (not Self->Stops.empty()) or had_gradient) {
      if (had_gradient) {
         if (auto error = set_named_filter_input(Self, Self->GradientInput.Name, VSF::NONE); error != ERR::Okay) {
            return error;
         }
      }
      Self->ColourMap = Value;
      Self->Stops.clear();
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ColourMode: Selects a colour adjustment for the ramp.
Lookup: CM

The adjustment acts on straight sRGB after interpolation, before resolution banding and #AlphaMode.  It preserves
the source ramp and its alpha.  Use NONE to disable it.  HDR filters, LUMINANCE_ALPHA and matrices whose last row
differs from `0 0 0 1 0` are unsupported.

-FIELD-
ColourValues: Parameters for #ColourMode.

MATRIX takes 20 row-major RGBA coefficients with normalised offsets.  BRIGHTNESS takes a byte offset, CONTRAST
an adjustment from -1 to 1, SATURATE a multiplier and HUE or HUE_ROTATE an angle in degrees.  COLOURISE takes
three RGB multipliers and an optional strength from 0 (unchanged) to 1 (full tint, the default).  Other modes
ignore the values.  Use #SetAdjustment() to replace both fields together.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_GET_ColourMode(extGradientMapFX *Self, CM *Value)
{
   *Value = Self->Adjustment.Mode;
   return ERR::Okay;
}

static ERR GRADIENTMAPFX_SET_ColourMode(extGradientMapFX *Self, CM Value)
{
   return set_gradientmap_adjustment(Self, Value, Self->Adjustment.values(), Self->initialised());
}

//********************************************************************************************************************

static ERR GRADIENTMAPFX_GET_ColourValues(extGradientMapFX *Self, std::span<double> &Array)
{
   Array = Self->Adjustment.values();
   return ERR::Okay;
}

static ERR GRADIENTMAPFX_SET_ColourValues(extGradientMapFX *Self, std::span<const double> &Array)
{
   return set_gradientmap_adjustment(Self, Self->Adjustment.Mode, Array, Self->initialised());
}

/*********************************************************************************************************************

-FIELD-
Easing: Selects the easing function for the transition between ramp colours.
Lookup: GEZ

Easing modifies the interpolation position between each adjacent pair of #Stops, as @Gradient.Easing does.  Ramps
sourced from #ColourMap, #Gradient or the default black-to-white ramp have no stops, so the easing function remaps
the whole ramp position instead.  Easing is applied after #Gamma.  The default `LINEAR` mode leaves the ramp
unchanged.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_Easing(extGradientMapFX *Self, GEZ Value)
{
   if ((int(Value) < int(GEZ::LINEAR)) or (int(Value) > int(GEZ::CIRCLE_IN_OUT))) return ERR::OutOfRange;
   return update_effect(Self, Self->Easing, Value);
}

/*********************************************************************************************************************

-FIELD-
Gamma: Applies a gamma curve to the ramp position.
Range: (0,)

Gamma remaps each ramp position `t` to `t^Gamma` after #SpreadMethod and #Reverse, and before #Easing and
#Resolution, matching @Gradient.Gamma.  Values greater than `1.0` bias the ramp toward the first colour, while values
between `0.0` and `1.0` bias it toward the last colour.  The value must be finite and greater than zero, or
`ERR::OutOfRange` is returned.  A value of `1.0`, the default, leaves the ramp unchanged.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_Gamma(extGradientMapFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value <= 0.0)) return ERR::OutOfRange;
   return update_effect(Self, Self->Gamma, Value);
}

/*********************************************************************************************************************

-FIELD-
Gradient: Optional upstream colour effect supplying a horizontal colour ramp strip.

Bind an earlier image-producing effect in the same filter to sample its horizontal centre row as the colour
ramp.  Setting a valid producer clears #Stops and #ColourMap and updates the filter pipeline graph.  Setting `NULL`
clears the binding and restores the default black-to-white ramp if no other ramp source is active.  Invalid
references (such as self-references or effects owned by another filter) fail without modifying the active ramp.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_GET_Gradient(extGradientMapFX *Self, objFilterEffect **Value)
{
   *Value = Self->GradientInput.Reference;
   return ERR::Okay;
}

static ERR GRADIENTMAPFX_SET_Gradient(extGradientMapFX *Self, objFilterEffect *Value)
{
   if (not Value) {
      if ((Self->GradientInput.Source != VSF::NONE) or (Self->GradientInput.Reference != nullptr)) {
         return set_named_filter_input(Self, Self->GradientInput.Name, VSF::NONE, nullptr);
      }
      return ERR::Okay;
   }

   if (auto error = set_named_filter_input(Self, Self->GradientInput.Name, VSF::REFERENCE, Value);
       error != ERR::Okay) {
      return error;
   }
   Self->Stops.clear();
   Self->ColourMap.clear();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
HueMethod: Selects the hue arc used when #Interpolation is `OKLCH`.
Lookup: GHM

Defaults to `SHORTER`.  Only applies when #Stops is active and #Interpolation is `OKLCH`; ignored for `ColourMap` and
`Gradient` ramps.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_HueMethod(extGradientMapFX *Self, GHM Value)
{
   if ((int(Value) < int(GHM::SHORTER)) or (int(Value) > int(GHM::DECREASING))) return ERR::OutOfRange;
   return update_effect(Self, Self->HueMethod, Value);
}

/*********************************************************************************************************************

-FIELD-
InputMax: Upper bound of the input scalar range mapped to ramp position 1.

Must be finite; defaults to 1.0.  Setting #InputMin greater than InputMax inverts the input domain.  Equal values are
rejected at draw time with `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_InputMax(extGradientMapFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_effect(Self, Self->InputMax, Value);
}

/*********************************************************************************************************************

-FIELD-
InputMin: Lower bound of the input scalar range mapped to ramp position 0.

Must be finite; defaults to 0.0.  Setting InputMin greater than #InputMax inverts the input domain.  Equal values are
rejected at draw time with `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_InputMin(extGradientMapFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_effect(Self, Self->InputMin, Value);
}

/*********************************************************************************************************************

-FIELD-
Interpolation: Selects the colour interpolation space for stop-based ramps.
Lookup: GCI

Defaults to `DEFAULT`, which follows the effect's working colour space (`SRGB` or `LINEAR_RGB`).  `OKLAB` and `OKLCH`
take precedence over the working colour space when #Stops is active, and are ignored by #ColourMap and #Gradient
ramps.

`PIGMENT` mixes adjacent stop colours as pigments with the Kubelka-Munk model, as @Gradient.Interpolation does.  Stop
opacity weights each pigment's contribution.  Like `OKLAB` and `OKLCH`, it applies only to #Stops.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_Interpolation(extGradientMapFX *Self, GCI Value)
{
   if ((int(Value) < int(GCI::DEFAULT)) or (int(Value) > int(GCI::PIGMENT))) return ERR::OutOfRange;
   return update_effect(Self, Self->Interpolation, Value);
}

/*********************************************************************************************************************

-FIELD-
Offset: Additive shift applied to the scaled ramp coordinate before #SpreadMethod.

Must be finite; defaults to 0.0.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_Offset(extGradientMapFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_effect(Self, Self->Offset, Value);
}

/*********************************************************************************************************************

-FIELD-
Profile: Remaps the normalised input position before the colour ramp is sampled.

Assign an expression, preset, or `#name` reference to a @FilterCurve owned by this filter.  Reading returns the
canonical expression.  Assign an empty string to clear it.

-FIELD-
ProfileCurve: Provides direct access to the @FilterCurve used by #Profile.

Assign a curve to share it with other effects.  Assign NULL to clear the profile.

-END-

-FIELD-
Repeat: Frequency multiplier applied to the normalised input scalar before #Offset and #SpreadMethod.
Range: (0,)

Must be finite and strictly positive; defaults to 1.0.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_Repeat(extGradientMapFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Value <= 0.0) return ERR::OutOfRange;
   return update_effect(Self, Self->Repeat, Value);
}

/*********************************************************************************************************************

-FIELD-
Resolution: Reduces the ramp to bands of averaged colour.
Range: [0,1]

By default the ramp is continuous.  Reducing Resolution to a fraction between 0 and 1.0 divides a 256-entry table
into blocks of `max(1, floor((1 - Resolution) * 256))` entries, giving about `1 / (1 - Resolution)` bands, and
replaces each block with the root mean square of its colours.  The average is taken over sRGB-encoded colours and
straight alpha in every colour space, matching @Gradient.Resolution.  Samples then take the colour of their block,
giving visible bands.  A value of 0 reduces the ramp to a single colour.  Values outside `[0, 1]` return
`ERR::OutOfRange`.  The default is 1.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_Resolution(extGradientMapFX *Self, double Value)
{
   if ((not std::isfinite(Value)) or (Value < 0.0) or (Value > 1.0)) return ERR::OutOfRange;
   return update_effect(Self, Self->Resolution, Value);
}

/*********************************************************************************************************************

-FIELD-
Reverse: Reverses the sampled ramp position (`1 - t`) when non-zero.

Defaults to 0 (false).  Non-zero values are normalised to 1.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_Reverse(extGradientMapFX *Self, int Value)
{
   const int normalised = (Value != 0) ? 1 : 0;
   if (Self->Reverse != normalised) {
      Self->Reverse = normalised;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
SpreadMethod: Controls how ramp coordinates outside `[0, 1]` are mapped.
Lookup: VSPREAD

Defaults to `PAD`, which clamps the ramp position to `[0, 1]`.  `REPEAT` wraps it and `REFLECT` mirrors it at each
whole number.  `CLIP` leaves samples outside `[0, 1]` transparent, whatever the #AlphaMode; the range is inclusive,
so values equal to #InputMin and #InputMax are drawn.  Other values return `ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_SpreadMethod(extGradientMapFX *Self, VSPREAD Value)
{
   if ((Value != VSPREAD::PAD) and (Value != VSPREAD::REPEAT) and (Value != VSPREAD::REFLECT) and
       (Value != VSPREAD::CLIP)) {
      return ERR::OutOfRange;
   }
   return update_effect(Self, Self->SpreadMethod, Value);
}

/*********************************************************************************************************************

-FIELD-
Stops: Explicit colour ramp stops evaluated in the effect's working colour space.

An empty span clears the stops and restores the default black-to-white ramp if no other ramp source is active.  A
non-empty span requires at least two stops with finite RGBA components and finite offsets in `[0, 1]` in
non-decreasing order (hard stops with equal adjacent offsets are permitted).  Invalid inputs return `ERR::InvalidValue`
and leave the active ramp unchanged.  Setting valid stops clears #ColourMap and #Gradient.

*********************************************************************************************************************/

static ERR GRADIENTMAPFX_SET_Stops(extGradientMapFX *Self, std::span<const GradientStop> &Value)
{
   if (Value.empty()) {
      if (not Self->Stops.empty()) {
         Self->Stops.clear();
         effect_modified(Self);
      }
      return ERR::Okay;
   }

   if (Value.size() < 2) return ERR::InvalidValue;

   double last_offset = 0.0;
   for (const auto &stop : Value) {
      if ((not std::isfinite(stop.Offset)) or (stop.Offset < 0.0) or (stop.Offset > 1.0) or
          (stop.Offset < last_offset)) {
         return ERR::InvalidValue;
      }
      if ((not std::isfinite(stop.RGB.Red)) or (not std::isfinite(stop.RGB.Green)) or
          (not std::isfinite(stop.RGB.Blue)) or (not std::isfinite(stop.RGB.Alpha))) {
         return ERR::InvalidValue;
      }
      last_offset = stop.Offset;
   }

   if ((Self->GradientInput.Source != VSF::NONE) or (Self->GradientInput.Reference != nullptr)) {
      if (auto error = set_named_filter_input(Self, Self->GradientInput.Name, VSF::NONE); error != ERR::Okay) {
         return error;
      }
   }

   kt::vector<GradientStop> stops;
   stops.assign(Value.begin(), Value.end());
   Self->Stops = std::move(stops);
   Self->ColourMap.clear();
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

#include "filter_gradientmap_def.c"

ERR gradientmap_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extGradientMapFX &)Base;
   Element.Name = "xvg:feGradientMap";

   write_filter_xml_channel(Element, "channel", Effect.Channel, MCH::LUMINANCE);

   if (Effect.Adjustment.Mode != CM::NONE) {
      Element.attribute("colourMode", colour_adjustment::glModeNames[int(Effect.Adjustment.Mode)]);
      if (Effect.Adjustment.Count) Element.list("colourValues", Effect.Adjustment.values());
   }

   if (Effect.InputMin != 0.0) Element.attribute("inputMin", Effect.InputMin);
   if (Effect.InputMax != 1.0) Element.attribute("inputMax", Effect.InputMax);
   if (Effect.Repeat != 1.0)   Element.attribute("repeat", Effect.Repeat);
   if (Effect.Offset != 0.0)   Element.attribute("offset", Effect.Offset);
   if (Effect.Reverse != 0)    Element.attribute("reverse", "true");

   if (Effect.SpreadMethod IS VSPREAD::REPEAT) Element.attribute("spreadMethod", "repeat");
   else if (Effect.SpreadMethod IS VSPREAD::REFLECT) Element.attribute("spreadMethod", "reflect");
   else if (Effect.SpreadMethod IS VSPREAD::CLIP) Element.attribute("spreadMethod", "clip");

   if (Effect.AlphaMode IS GMA::INPUT) Element.attribute("alphaMode", "input");
   else if (Effect.AlphaMode IS GMA::RAMP) Element.attribute("alphaMode", "ramp");

   if (Effect.Interpolation IS GCI::OKLAB) Element.attribute("interpolation", "oklab");
   else if (Effect.Interpolation IS GCI::PIGMENT) Element.attribute("interpolation", "pigment");
   else if (Effect.Interpolation IS GCI::OKLCH) {
      Element.attribute("interpolation", "oklch");
      if (Effect.HueMethod IS GHM::LONGER) Element.attribute("hueMethod", "longer");
      else if (Effect.HueMethod IS GHM::INCREASING) Element.attribute("hueMethod", "increasing");
      else if (Effect.HueMethod IS GHM::DECREASING) Element.attribute("hueMethod", "decreasing");
   }

   if (Effect.Easing != GEZ::LINEAR) {
      for (auto option = clGradientMapFXGEZ; option->Name; option++) {
         if (option->Value != int(Effect.Easing)) continue;
         std::string text(option->Name);
         text.front() = char(std::tolower(uint8_t(text.front())));
         Element.attribute("easing", text);
         break;
      }
   }

   if (Effect.Gamma != 1.0)      Element.attribute("gamma", Effect.Gamma);
   if (Effect.Resolution != 1.0) Element.attribute("resolution", Effect.Resolution);

   return colour_ramp_xml(Effect, Element);
}

//********************************************************************************************************************

static const FieldArray clGradientMapFXFields[] = {
   { "ColourMap",     FDF_CPPSTRING|FDF_RW, nullptr, GRADIENTMAPFX_SET_ColourMap },
   { "Stops",         FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, GRADIENTMAPFX_SET_Stops, "GradientStop" },
   { "InputMin",      FDF_DOUBLE|FDF_RW, nullptr, GRADIENTMAPFX_SET_InputMin },
   { "InputMax",      FDF_DOUBLE|FDF_RW, nullptr, GRADIENTMAPFX_SET_InputMax },
   { "Repeat",        FDF_DOUBLE|FDF_RW, nullptr, GRADIENTMAPFX_SET_Repeat },
   { "Offset",        FDF_DOUBLE|FDF_RW, nullptr, GRADIENTMAPFX_SET_Offset },
   { "Gamma",         FDF_DOUBLE|FDF_RW, nullptr, GRADIENTMAPFX_SET_Gamma },
   { "Resolution",    FDF_DOUBLE|FDF_RW, nullptr, GRADIENTMAPFX_SET_Resolution },
   { "Channel",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENTMAPFX_SET_Channel, &clGradientMapFXMCH },
   { "SpreadMethod",  FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENTMAPFX_SET_SpreadMethod, &clGradientMapFXVSPREAD },
   { "AlphaMode",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENTMAPFX_SET_AlphaMode, &clGradientMapFXGMA },
   { "Interpolation", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENTMAPFX_SET_Interpolation, &clGradientMapFXGCI },
   { "HueMethod",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENTMAPFX_SET_HueMethod, &clGradientMapFXGHM },
   { "Easing",        FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, GRADIENTMAPFX_SET_Easing, &clGradientMapFXGEZ },
   { "Reverse",       FDF_INT|FDF_RW, nullptr, GRADIENTMAPFX_SET_Reverse },
   // Virtual fields
   { "ColourMode",    FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW,
      GRADIENTMAPFX_GET_ColourMode, GRADIENTMAPFX_SET_ColourMode, &clGradientMapFXCM },
   { "ColourValues",  FDF_VIRTUAL|FDF_DOUBLE|FDF_ARRAY|FDF_RW|FDF_PURE,
      GRADIENTMAPFX_GET_ColourValues, GRADIENTMAPFX_SET_ColourValues },
   { "Gradient",      FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE,
      GRADIENTMAPFX_GET_Gradient, GRADIENTMAPFX_SET_Gradient, CLASSID::FILTEREFFECT },
   { "Profile",       FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW,
      GRADIENTMAPFX_Profile::get_expression, GRADIENTMAPFX_Profile::set_expression },
   { "ProfileCurve",  FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE,
      GRADIENTMAPFX_Profile::get_curve, GRADIENTMAPFX_Profile::set_curve, CLASSID::FILTERCURVE },
   { "XMLDef",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_gradientmapfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::GRADIENTMAPFX),
      fl::Name("GradientMapFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clGradientMapFXActions),
      fl::Methods(clGradientMapFXMethods),
      fl::Fields(clGradientMapFXFields),
      fl::Size(sizeof(extGradientMapFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

#ifdef UNIT_TESTS
#include "../tests/unit_filter_gradientmap.cpp"
#endif
