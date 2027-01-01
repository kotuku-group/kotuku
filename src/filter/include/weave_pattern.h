// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
//
// Analytic yarn geometry and interlacing for WeaveFX. Coordinates and pixel footprints are in yarn pitches,
// with crossings at half-integer cell centres.

#pragma once

#include <array>
#include <numeric>
#include "flow_field.h"
#include "filter_oklch.h"

constexpr double WEAVE_LATTICE_LIMIT = 4503599627370496.0; // 2^52, where double loses sub-cell precision
constexpr int WEAVE_MAX_PERIOD = 1 << 20;
constexpr int WEAVE_MAX_DRAFT = 64;

struct weave_draft {
   int Width = 0, Height = 0;
   std::array<uint64_t, WEAVE_MAX_DRAFT> Rows = {};
};

//********************************************************************************************************************
// Parses binary rows separated by whitespace or slashes, allowing whitespace around a slash.

inline ERR parse_weave_draft(std::string_view Text, weave_draft &Result)
{
   constexpr std::string_view whitespace = " \t\r\n\f\v";
   weave_draft draft;
   size_t start = Text.find_first_not_of(whitespace);
   while (start != std::string_view::npos) {
      if (draft.Height >= WEAVE_MAX_DRAFT) return ERR::InvalidValue;
      size_t end = start;
      uint64_t bits = 0;
      while ((end < Text.size()) and ((Text[end] IS '0') or (Text[end] IS '1'))) {
         if (end - start >= WEAVE_MAX_DRAFT) return ERR::InvalidValue;
         bits = (bits << 1) | uint64_t(Text[end] IS '1');
         end++;
      }
      const int width = int(end - start);
      if ((not width) or (draft.Width and (width != draft.Width))) return ERR::InvalidValue;
      draft.Width = width;
      draft.Rows[draft.Height++] = bits;

      start = Text.find_first_not_of(whitespace, end);
      if ((start != std::string_view::npos) and (Text[start] IS '/')) {
         start = Text.find_first_not_of(whitespace, start + 1);
         if (start IS std::string_view::npos) return ERR::InvalidValue;
      }
   }
   if (not draft.Height) return ERR::InvalidValue;
   Result = draft;
   return ERR::Okay;
}

//********************************************************************************************************************

struct weave_pattern {
   WVP Pattern = WVP::PLAIN;
   int FloatOver = 1;
   int FloatUnder = 1;
   int Step = 1;
   int ChevronWidth = 4;
   int RepeatX = 2;
   int RepeatY = 2;
   const weave_draft *Draft = nullptr;

   bool warp_over(int64_t I, int64_t J) const;
   double warp_over_fraction() const;
};

//********************************************************************************************************************
// Resolves the pattern defaults and reports each structural repeat in warp columns and weft rows.

inline ERR resolve_weave_pattern(WVP Pattern, int FloatOver, int FloatUnder, int Step, int ChevronWidth,
   weave_pattern &Result, const weave_draft *Draft = nullptr)
{
   Result = { .Pattern = Pattern, .ChevronWidth = ChevronWidth };

   switch (Pattern) {
      case WVP::PLAIN:
         return ERR::Okay;

      case WVP::TWILL:
      case WVP::HERRINGBONE: {
         Result.FloatOver = FloatOver ? FloatOver : 2;
         Result.FloatUnder = FloatUnder ? FloatUnder : 2;
         Result.Step = Step ? Step : 1;
         const int period = Result.FloatOver + Result.FloatUnder;
         Result.RepeatX = (Pattern IS WVP::TWILL) ? period : 2 * ChevronWidth;
         Result.RepeatY = period / std::gcd(Result.Step, period);
         return ERR::Okay;
      }

      case WVP::SATIN: {
         Result.FloatOver = FloatOver ? FloatOver : 4;
         const int harness = Result.FloatOver + 1;
         if (harness < 4) return ERR::InvalidValue;

         // Four-harness satin uses a fixed broken repeat. Regular satin needs a coprime, non-adjacent move.
         if (harness > 4) {
            auto valid_step = [harness](int Move) {
               const int distance = std::abs(Move);
               return (distance > 1) and (distance < harness - 1) and (std::gcd(distance, harness) IS 1);
            };
            if (not Step) {
               for (int move = 2; move < harness - 1; move++) {
                  if (valid_step(move)) {
                     Step = move;
                     break;
                  }
               }
            }
            if (not valid_step(Step)) return ERR::InvalidValue;
            Result.Step = Step;
         }

         Result.RepeatX = Result.RepeatY = harness;
         return ERR::Okay;
      }

      case WVP::BASKET:
         Result.FloatOver = FloatOver ? FloatOver : 2;
         Result.FloatUnder = FloatUnder ? FloatUnder : 2;
         Result.RepeatX = 2 * Result.FloatOver;
         Result.RepeatY = 2 * Result.FloatUnder;
         return ERR::Okay;

      case WVP::CUSTOM:
         if ((not Draft) or (not Draft->Width) or (not Draft->Height)) return ERR::InvalidValue;
         Result.RepeatX = Draft->Width;
         Result.RepeatY = Draft->Height;
         Result.Draft = Draft;
         return ERR::Okay;

      default:
         return ERR::NoSupport;
   }
}

//********************************************************************************************************************

inline bool weave_pattern::warp_over(int64_t I, int64_t J) const
{
   const int i = int(cellular_wrap(I, RepeatX));
   const int j = int(cellular_wrap(J, RepeatY));

   switch (Pattern) {
      case WVP::PLAIN:
         return ((i + j) & 1) IS 0;

      case WVP::TWILL:
         return cellular_wrap(i - Step * j, RepeatX) < FloatOver;

      case WVP::HERRINGBONE: {
         const int column = i % ChevronWidth;
         const int reflected = (i < ChevronWidth) ? column : ChevronWidth - 1 - column + FloatOver;
         return cellular_wrap(reflected - Step * j, FloatOver + FloatUnder) < FloatOver;
      }

      case WVP::SATIN:
         if (RepeatX IS 4) {
            constexpr int tie_down[] = { 3, 1, 0, 2 };
            return i != tie_down[j];
         }
         return cellular_wrap(i - Step * j, RepeatX) != 0;

      case WVP::BASKET:
         return ((i / FloatOver + j / FloatUnder) & 1) IS 0;

      case WVP::CUSTOM:
         return (Draft->Rows[j] & (uint64_t(1) << (RepeatX - 1 - i))) != 0;

      default:
         return false;
   }
}

inline double weave_pattern::warp_over_fraction() const
{
   int count = 0;
   for (int j = 0; j < RepeatY; j++) {
      for (int i = 0; i < RepeatX; i++) count += warp_over(i, j);
   }
   return double(count) / (RepeatX * RepeatY);
}

inline bool valid_weave_period(const weave_pattern &Pattern, int X, int Y, double Angle)
{
   if ((not X) and (not Y)) return true;
   return (std::fmod(Angle, 360.0) IS 0.0) and ((X % Pattern.RepeatX) IS 0) and ((Y % Pattern.RepeatY) IS 0);
}

//********************************************************************************************************************
// Raised-cosine interpolation has zero derivative at every crossing centre, including where a float ends.

inline double weave_crimp(const weave_pattern &Pattern, int64_t Across, double Along, bool Warp)
{
   const double shifted = Along - 0.5;
   const double start = std::floor(shifted);
   const int64_t crossing = int64_t(start);
   auto is_over = [&](int64_t Index) {
      return Warp ? Pattern.warp_over(Across, Index) : not Pattern.warp_over(Index, Across);
   };

   const bool over = is_over(crossing);
   if (over IS is_over(crossing + 1)) return double(over);
   const double t = 0.5 * (1.0 - std::cos(FLOW_PI * (shifted - start)));
   return over ? 1.0 - t : t;
}

//********************************************************************************************************************

struct weave_geometry {
   double WarpWidth, WeftWidth;    // Fractions of their respective pitches, clamped to [0, 1]
   double PixelX, PixelY;          // Directional pixel footprints in yarn pitches
   FLP Profile;
   double Crimp;
   int PeriodX = 0, PeriodY = 0;
   uint64_t Seed = 0;
   double Slub = 0.0, TwistDepth = 0.0, FibreDepth = 0.0, FibreScale = 6.0;
   int TwistPlies = 2;
   const filter_curve_sampler *ProfileCurve = nullptr;
   int SceneX = 0, SceneY = 0;
   double ProfileMean = 0.0;
};

struct weave_yarn {
   int64_t Index;                  // Yarn identity wrapped to its configured period
   double Coverage;
   double Height;                  // Normalised cross-section and crimp
   double U = 0.5, V = 0.5;       // Coordinates within the yarn's crossing cell
   double HeightScale = 1.0;      // Correlated slub variation
   bool Averaged = false;         // Yarn identity has been averaged by minification
   double CrossHeight = 0.0;      // Cross-section and fine relief before crimp
};

struct weave_sample {
   weave_yarn Warp, Weft;
   bool WarpOnTop;
};

inline uint64_t weave_yarn_key(uint64_t Seed, int64_t Index, bool Warp)
{
   return cellular_cell_key(Seed, Index, Warp ? 0 : 1);
}

inline double weave_yarn_jitter(uint64_t Key, int Draw)
{
   return 2.0 * cellular_hash(Key, Draw) - 1.0;
}

inline double weave_smoothstep(double Start, double End, double Value)
{
   const double t = std::clamp((Value - Start) / (End - Start), 0.0, 1.0);
   return t * t * (3.0 - 2.0 * t);
}

inline double weave_repeat(double Coordinate, int Period)
{
   if (not Period) return Coordinate;
   // The affine transform can put equivalent pixel centres on opposite sides of an exact crossing boundary.
   const double boundary = std::round(Coordinate);
   const double tolerance = std::min(1e-9,
      4.0 * std::numeric_limits<double>::epsilon() * std::max(1.0, std::abs(Coordinate)));
   if (std::abs(Coordinate - boundary) <= tolerance) Coordinate = boundary;
   double remainder = std::fmod(Coordinate, double(Period));
   if (remainder < 0.0) remainder += Period;
   return (remainder < Period) ? remainder : 0.0;
}

//********************************************************************************************************************
// Resolves a non-negative frequency in lattice cells per yarn pitch. The bound keeps periodic lattice counts
// exactly representable even for very small requested wavelengths.

struct weave_noise_axis {
   double Rate;
   int64_t Cells;
};

inline weave_noise_axis weave_axis(double Rate, int Period)
{
   const double limit = (WEAVE_LATTICE_LIMIT * 0.5) / std::max(1, Period);
   if (not Period) return { std::min(Rate, limit), 0 };
   double spacing;
   int64_t cells;
   flow_grain_axis(1.0 / std::clamp(Rate, std::numeric_limits<double>::min(), limit), Period, 1.0, spacing, cells);
   return { 1.0 / spacing, cells };
}

//********************************************************************************************************************
// Two decorrelated Perlin potentials displace the pattern in yarn-pitch units.

class weave_wobble {
   double m_amount;
   int m_period_x, m_period_y;
   flow_field_sampler m_x, m_y;

   static flow_field_params field(double RateX, double RateY, int PeriodX, int PeriodY, uint64_t Seed) {
      const auto x = weave_axis(RateX, PeriodX), y = weave_axis(RateY, PeriodY);
      return {
         .Seed = int64_t(Seed),
         .WavelengthX = 1.0 / x.Rate,
         .WavelengthY = 1.0 / y.Rate,
         .Octaves = 1,
         .NoisePeriodX = x.Cells,
         .NoisePeriodY = y.Cells
      };
   }

public:
   weave_wobble(double Amount, double RateX, double RateY, int PeriodX, int PeriodY, uint64_t Seed) :
      m_amount(Amount), m_period_x(PeriodX), m_period_y(PeriodY),
      m_x(field(RateX, RateY, PeriodX, PeriodY, Seed)),
      m_y(field(RateX, RateY, PeriodX, PeriodY, cellular_mix(Seed + CELLULAR_GOLDEN))) { }

   flow_vec2 displace(double X, double Y) const { return displace(X, Y, m_amount); }

   // Amount overrides the constructed displacement, for example when it is varied by a parameter map.
   flow_vec2 displace(double X, double Y, double Amount) const {
      if (Amount <= 0.0) return { X, Y };
      const double x = weave_repeat(X, m_period_x), y = weave_repeat(Y, m_period_y);
      const double dx = std::clamp(m_x.eval_potential(x, y).Value, -1.0, 1.0);
      const double dy = std::clamp(m_y.eval_potential(x, y).Value, -1.0, 1.0);
      return { X + Amount * dx, Y + Amount * dy };
   }
};

//********************************************************************************************************************

struct weave_yarn_detail {
   weave_noise_axis Slub, Fibre;
   double PlyRate, FibreShift;
   int64_t FibreWrap;
};

inline weave_yarn_detail weave_detail(const weave_geometry &Geometry, double Twist, double PitchRatio, int Period)
{
   weave_yarn_detail detail = {};
   if (Geometry.Slub > 0.0) detail.Slub = weave_axis(0.25 * PitchRatio, Period);
   if (Twist != 0.0) {
      const double rate = std::abs(Twist) * Geometry.TwistPlies * PitchRatio;
      detail.PlyRate = std::copysign(weave_axis(rate, Period).Rate, Twist);
   }
   if (Geometry.FibreDepth > 0.0) {
      detail.Fibre = weave_axis(0.15 * Geometry.FibreScale * PitchRatio, Period);
      detail.FibreShift = 0.5 * detail.PlyRate / Geometry.TwistPlies;
      if (Period) {
         const double shift = std::round(detail.FibreShift * Period);
         // A single-cell wrap is constant across the yarn, so omit such a small shear.
         if (std::abs(shift) < 2.0) detail.FibreShift = 0.0;
         else {
            detail.FibreShift = shift / Period;
            detail.FibreWrap = int64_t(std::abs(shift));
         }
      }
   }
   return detail;
}

//********************************************************************************************************************
// Applies the helical ply and fibre relief, fading both as their screen-space frequency approaches Nyquist.

inline double weave_detail_height(const weave_geometry &Geometry, const weave_yarn_detail &Detail, uint64_t Key,
   double Along, double V, double Width, double AcrossPixel, double AlongPixel)
{
   double height = 1.0;
   if ((Detail.PlyRate != 0.0) and (Geometry.TwistDepth > 0.0)) {
      const double arc_scale = std::sqrt(std::max(1.0 - V * V, 1e-6));
      const double lateral_rate = Geometry.TwistPlies / (FLOW_PI * Width * arc_scale);
      const double cycles = std::abs(Detail.PlyRate) * AlongPixel + lateral_rate * AcrossPixel;
      const double depth = Geometry.TwistDepth * weave_smoothstep(1.5, 3.5, 1.0 / cycles);
      if (depth > 0.0) {
         const double turns = std::fmod(Detail.PlyRate * Along, 1.0);
         const double phase = Geometry.TwistPlies * std::asin(V) + FLOW_TWO_PI * (turns + cellular_hash(Key, 4));
         height *= 1.0 - depth * (1.0 - std::abs(std::sin(phase * 0.5)));
      }
   }
   if (Geometry.FibreDepth > 0.0) {
      const double lateral_rate = 2.0 * Geometry.FibreScale / Width;
      const double cycles = lateral_rate * AcrossPixel +
         (Detail.Fibre.Rate + std::abs(Detail.FibreShift)) * AlongPixel;
      const double depth = Geometry.FibreDepth * weave_smoothstep(2.0, 4.0, 1.0 / cycles);
      if (depth > 0.0) {
         const flow_grain_noise grain {
            .Seed = cellular_mix(Key + CELLULAR_GOLDEN),
            .InvSpacingY = Detail.Fibre.Rate,
            .PeriodX = Detail.FibreWrap,
            .PeriodY = Detail.Fibre.Cells
         };
         const double ridge = 0.5 * (1.0 + grain.eval(V * Geometry.FibreScale + Detail.FibreShift * Along, Along));
         height *= 1.0 - depth * (1.0 - ridge);
      }
   }
   return height;
}

//********************************************************************************************************************

inline weave_yarn sample_weave_yarn(const weave_pattern &Pattern, const weave_geometry &Geometry,
   const weave_yarn_detail &Detail, int64_t Index, double Offset, double Along, bool Warp, double FootprintScale)
{
   weave_yarn yarn { cellular_wrap(Index, Warp ? Geometry.PeriodX : Geometry.PeriodY), 0.0, 0.0 };
   double width = Warp ? Geometry.WarpWidth : Geometry.WeftWidth;
   if (width <= 0.0) return yarn;

   const bool detailed = (Geometry.Slub > 0.0) or (Detail.PlyRate != 0.0) or (Geometry.FibreDepth > 0.0);
   const uint64_t key = detailed ? weave_yarn_key(Geometry.Seed, yarn.Index, Warp) : 0;
   if (Geometry.Slub > 0.0) {
      const flow_grain_noise noise { .Seed = key, .InvSpacingX = Detail.Slub.Rate, .PeriodX = Detail.Slub.Cells };
      const double modulation = Geometry.Slub * noise.eval(Along, 0.0);
      width = std::min(width * (1.0 + modulation), 1.0);
      yarn.HeightScale += 0.25 * modulation;
   }
   if (width <= 0.0) return yarn;

   const double across_pixel = Warp ? Geometry.PixelX : Geometry.PixelY;
   const double along_pixel = Warp ? Geometry.PixelY : Geometry.PixelX;
   // Full-width yarns meet at their edges, giving complete coverage.
   yarn.Coverage = (width >= 1.0) ? 1.0 : std::clamp(
      (width * 0.5 - std::abs(Offset)) / std::max(across_pixel * FootprintScale, 1e-6) + 0.5, 0.0, 1.0);
   if (yarn.Coverage <= 0.0) return yarn;

   const double v = std::clamp(2.0 * Offset / width, -1.0, 1.0);
   yarn.CrossHeight = Geometry.ProfileCurve ?
      Geometry.ProfileCurve->eval_pixel(1.0 - std::abs(v), Geometry.SceneX, Geometry.SceneY) :
      flow_profile_height(Geometry.Profile, std::abs(v));
   if (detailed and (yarn.CrossHeight > 0.0)) {
      yarn.CrossHeight *= weave_detail_height(Geometry, Detail, key, Along, v, width, across_pixel, along_pixel);
   }
   const double lift = (Geometry.Crimp > 0.0) ? weave_crimp(Pattern, Index, Along, Warp) : 1.0;
   yarn.Height = yarn.CrossHeight * (1.0 - Geometry.Crimp * (1.0 - lift));
   yarn.U = Along - std::floor(Along);
   yarn.V = 0.5 * (1.0 + (Warp ? -v : v));
   return yarn;
}

inline weave_sample sample_weave(const weave_pattern &Pattern, const weave_geometry &Geometry, double X, double Y,
   const weave_yarn_detail &Warp = {}, const weave_yarn_detail &Weft = {}, double FootprintScale = 1.0)
{
   const double x = weave_repeat(X, Geometry.PeriodX), y = weave_repeat(Y, Geometry.PeriodY);
   const double column = std::floor(x), row = std::floor(y);
   const int64_t i = int64_t(column), j = int64_t(row);
   return {
      sample_weave_yarn(Pattern, Geometry, Warp, i, x - column - 0.5, y, true, FootprintScale),
      sample_weave_yarn(Pattern, Geometry, Weft, j, y - row - 0.5, x, false, FootprintScale),
      Pattern.warp_over(i, j)
   };
}

//********************************************************************************************************************
// The area average of the cross-section, multiplied by the mean lift along each family.

inline double weave_mean_profile(FLP Profile)
{
   switch (Profile) {
      case FLP::CYLINDER: return FLOW_PI * 0.25;
      case FLP::PARABOLA: return 2.0 / 3.0;
      case FLP::COSINE:
      case FLP::LINEAR: return 0.5;
      case FLP::FLAT: return 1.0;
   }
   return 0.0;
}

inline double weave_mean_profile(const weave_geometry &Geometry)
{
   return Geometry.ProfileCurve ? Geometry.ProfileMean : weave_mean_profile(Geometry.Profile);
}

struct weave_minification {
   double WarpBlend, WeftBlend, SubsampleBlend, WarpOver;
   double WarpLift, WeftLift;
   weave_yarn Warp, Weft;

   // WarpOverFraction is weave_pattern::warp_over_fraction() if minified(Geometry), otherwise 0.  The caller computes
   // it once so that geometry varying per pixel does not recount the pattern.
   weave_minification(double WarpOverFraction, const weave_geometry &Geometry) :
      WarpBlend(weave_smoothstep(0.25, 1.0, Geometry.PixelX)),
      WeftBlend(weave_smoothstep(0.25, 1.0, Geometry.PixelY)),
      SubsampleBlend(weave_smoothstep(0.25, 0.5, std::max(Geometry.PixelX, Geometry.PixelY))),
      WarpOver(WarpOverFraction),
      WarpLift(1.0 - Geometry.Crimp * (1.0 - WarpOver)), WeftLift(1.0 - Geometry.Crimp * WarpOver),
      Warp { .Index = 0, .Coverage = Geometry.WarpWidth, .Height = weave_mean_profile(Geometry) * WarpLift,
         .Averaged = true },
      Weft { .Index = 0, .Coverage = Geometry.WeftWidth, .Height = weave_mean_profile(Geometry) * WeftLift,
         .Averaged = true } { }

   // True if either yarn family is fine enough to blend toward its mean.
   static bool minified(const weave_geometry &Geometry) {
      return (Geometry.PixelX > 0.25) or (Geometry.PixelY > 0.25);
   }
};

//********************************************************************************************************************

inline double weave_mask(const weave_sample &Sample)
{
   return Sample.Warp.Coverage + Sample.Weft.Coverage * (1.0 - Sample.Warp.Coverage);
}

inline double weave_id(const weave_sample &Sample, uint64_t Seed)
{
   const auto &top = Sample.WarpOnTop ? Sample.Warp : Sample.Weft;
   const auto &bottom = Sample.WarpOnTop ? Sample.Weft : Sample.Warp;
   const bool top_visible = top.Coverage >= 0.5;
   if ((not top_visible) and (bottom.Coverage < 0.5)) return 0.0;
   const int64_t index = top_visible ? top.Index : bottom.Index;
   const uint64_t key = weave_yarn_key(Seed, index, top_visible IS Sample.WarpOnTop);
   // Keep both endpoints distinct even after conversion to a float.
   return std::clamp(cellular_hash(key, 5), double(std::numeric_limits<float>::epsilon()),
      double(std::nextafter(1.0f, 0.0f)));
}

inline flow_vec2 weave_direction(const weave_sample &Sample, double Cos, double Sin)
{
   const double x = Sample.Weft.Coverage * (Sample.WarpOnTop ? 1.0 - Sample.Warp.Coverage : 1.0);
   const double y = Sample.Warp.Coverage * (Sample.WarpOnTop ? 1.0 : 1.0 - Sample.Weft.Coverage);
   const double length = std::hypot(x, y);
   if (length <= 0.0) return { 0.0, 0.0 };
   return { (x * Cos - y * Sin) / length, (x * Sin + y * Cos) / length };
}

inline double weave_height(const weave_sample &Sample, double Peak, double Gap, double Jitter, uint64_t Seed)
{
   auto over = [&](const weave_yarn &Yarn, bool Warp, double Under) {
      if (Yarn.Coverage <= 0.0) return Under;
      const double variation = ((Jitter > 0.0) and (not Yarn.Averaged)) ?
         weave_yarn_jitter(weave_yarn_key(Seed, Yarn.Index, Warp), 0) : 0.0;
      const double peak = (Peak * (1.0 + Jitter * variation)) * Yarn.HeightScale;
      return std::lerp(Under, std::lerp(Gap, peak, Yarn.Height), Yarn.Coverage);
   };

   if (Sample.WarpOnTop) return over(Sample.Warp, true, over(Sample.Weft, false, Gap));
   else return over(Sample.Weft, false, over(Sample.Warp, true, Gap));
}

//********************************************************************************************************************

struct weave_rgba {
   double R, G, B, A;
};

inline double weave_lerp(double A, double B, double T) { return std::lerp(A, B, T); }

inline weave_rgba weave_lerp(const weave_rgba &A, const weave_rgba &B, double T)
{
   return { std::lerp(A.R, B.R, T), std::lerp(A.G, B.G, T), std::lerp(A.B, B.B, T), std::lerp(A.A, B.A, T) };
}

struct weave_base_colour {
   weave_rgba SRGB;
   oklab::LinearRGB Linear;
   filter_oklch::lch LCH;

   weave_base_colour(weave_rgba Colour, bool Varied) :
      SRGB(Colour),
      Linear { filter_srgb_to_linear(SRGB.R), filter_srgb_to_linear(SRGB.G),
         filter_srgb_to_linear(SRGB.B) },
      LCH(Varied ? filter_oklch::from_linear(Linear.r, Linear.g, Linear.b) : filter_oklch::lch{}) { }

   explicit weave_base_colour(const FRGB &Colour) :
      weave_base_colour({ Colour.Red, Colour.Green, Colour.Blue, Colour.Alpha }, true) { }

   weave_rgba working(bool LinearRGB) const {
      return LinearRGB ? weave_rgba { Linear.r, Linear.g, Linear.b, SRGB.A } : SRGB;
   }
};

struct weave_colour_params {
   double Shading, HueJitter, ChromaJitter, LightJitter;
   uint64_t Seed;
   bool LinearRGB;

   bool varied() const { return (HueJitter != 0.0) or (ChromaJitter != 0.0) or (LightJitter != 0.0); }
};

//********************************************************************************************************************
// Shade and vary yarns in linear RGB, then composite in the filter's working colour space.

inline weave_rgba weave_yarn_colour(const weave_yarn &Yarn, const weave_base_colour &Base,
   const weave_colour_params &Params, bool Warp)
{
   const double alpha = Base.SRGB.A * Yarn.Coverage;
   if (alpha <= 0.0) return {};

   const double shade = 1.0 - Params.Shading * (1.0 - std::min(Yarn.Height * Yarn.HeightScale, 1.0));
   const bool varied = (not Yarn.Averaged) and Params.varied();
   if ((not Params.LinearRGB) and (not varied) and (shade IS 1.0)) {
      return { Base.SRGB.R * alpha, Base.SRGB.G * alpha, Base.SRGB.B * alpha, alpha };
   }

   auto rgb = Base.Linear;
   if (varied) {
      const uint64_t key = weave_yarn_key(Params.Seed, Yarn.Index, Warp);
      const double hue_unit = cellular_hash(key, 1);
      rgb = filter_oklch::adjust(Base.LCH, Params.LightJitter * weave_yarn_jitter(key, 2),
         Params.ChromaJitter * weave_yarn_jitter(key, 3), Params.HueJitter * (2.0 * hue_unit - 1.0), hue_unit,
         Params.HueJitter != 0.0);
   }

   if (Params.LinearRGB) {
      const double weight = shade * alpha;
      return { rgb.r * weight, rgb.g * weight, rgb.b * weight, alpha };
   }

   return { filter_linear_to_srgb(rgb.r * shade) * alpha, filter_linear_to_srgb(rgb.g * shade) * alpha,
      filter_linear_to_srgb(rgb.b * shade) * alpha, alpha };
}

inline weave_rgba weave_over(const weave_rgba &Top, const weave_rgba &Bottom)
{
   const double visible = 1.0 - Top.A;
   return { Top.R + visible * Bottom.R, Top.G + visible * Bottom.G, Top.B + visible * Bottom.B,
      Top.A + visible * Bottom.A };
}

template<class YarnColour>
inline weave_rgba weave_colour(const weave_sample &Sample, const weave_rgba &Gap, YarnColour ColourOf)
{
   const auto top = Sample.WarpOnTop ? ColourOf(Sample.Warp, true) : ColourOf(Sample.Weft, false);
   if (top.A >= 1.0) return top;

   const auto bottom = Sample.WarpOnTop ? ColourOf(Sample.Weft, false) : ColourOf(Sample.Warp, true);
   return weave_over(top, weave_over(bottom, Gap));
}

inline weave_rgba weave_colour(const weave_sample &Sample, const weave_base_colour &Warp,
   const weave_base_colour &Weft, const weave_rgba &Gap, const weave_colour_params &Params)
{
   return weave_colour(Sample, Gap, [&](const weave_yarn &Yarn, bool IsWarp) {
      return weave_yarn_colour(Yarn, IsWarp ? Warp : Weft, Params, IsWarp);
   });
}
