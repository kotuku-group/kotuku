// GradientColours builds the 256 entry colour ramps used by gradients and by the colour ramps of filter effects.  It
// is compiled into the vector_common library so that the Vector and Filter modules can both construct ramps.  This
// file must not reference Vector module globals.

#include "../vector.h"
#include "../gradient_pigment.h"
#include "../../link/srgb_transfer.h"

//********************************************************************************************************************
// IEC 61966-2-1 transfer functions, mirrored for negative components in extended sRGB.

static agg::rgba gradient_stop_colour(const FRGB &Colour, bool Linear)
{
   if (not Linear) return { Colour.Red, Colour.Green, Colour.Blue, Colour.Alpha };
   return { extended_srgb_to_linear(Colour.Red), extended_srgb_to_linear(Colour.Green),
      extended_srgb_to_linear(Colour.Blue), Colour.Alpha };
}

static agg::rgba interpolate_ramp_colour(const agg::rgba &Start, const agg::rgba &End, double Blend)
{
   return { std::lerp(Start.r, End.r, Blend), std::lerp(Start.g, End.g, Blend),
      std::lerp(Start.b, End.b, Blend), std::lerp(Start.a, End.a, Blend) };
}

static agg::rgba encode_ramp_colour(const agg::rgba &Colour, bool Linear)
{
   using srgb_transfer::to_srgb;
   auto unit = [](double Value) { return (Value > 0.0) ? std::min(Value, 1.0) : 0.0; };

   return { unit(Linear ? to_srgb(Colour.r) : Colour.r), unit(Linear ? to_srgb(Colour.g) : Colour.g),
      unit(Linear ? to_srgb(Colour.b) : Colour.b), unit(Colour.a) };
}

static void store_colour_ramp(GRADIENT_TABLE &Table, std::array<agg::rgba, 256> &Ramp, bool Linear,
   double Resolution, const colour_adjustment::Transform *Transform)
{
   for (auto &colour : Ramp) colour = encode_ramp_colour(colour, Linear);

   if (Transform) {
      for (auto &colour : Ramp) colour = Transform->apply(colour);
   }

   // Preserve the existing RMS banding in sRGB and straight alpha, but average before rounding to bytes.
   const int block_size = std::max(1, int((1.0 - Resolution) * Ramp.size()));
   for (int i=0; i < std::ssize(Ramp); i += block_size) {
      const int end = std::min(i + block_size, int(Ramp.size()));
      auto colour = Ramp[i];
      if (end - i > 1) {
         agg::rgba sum(0.0, 0.0, 0.0, 0.0);
         for (int j=i; j < end; j++) {
            const auto &sample = Ramp[j];
            sum.r += sample.r * sample.r;
            sum.g += sample.g * sample.g;
            sum.b += sample.b * sample.b;
            sum.a += sample.a * sample.a;
         }
         const double count = end - i;
         colour = { std::sqrt(sum.r / count), std::sqrt(sum.g / count), std::sqrt(sum.b / count),
            std::sqrt(sum.a / count) };
      }

      const agg::rgba8 pixel(colour);
      for (int j=i; j < end; j++) Table[j] = pixel;
   }
}

//********************************************************************************************************************

GradientColours::GradientColours(const kt::vector<GradientStop> &Stops, VCS ColourSpace, GCI Interpolation,
   GHM HueMethod, double Resolution, double Gamma, GEZ Easing,
   const colour_adjustment::Transform *Transform)
{
   const bool use_oklab = (Interpolation IS GCI::OKLAB) or (Interpolation IS GCI::OKLCH);
   const bool use_pigment = Interpolation IS GCI::PIGMENT;
   const bool linear = use_oklab or use_pigment or (ColourSpace IS VCS::LINEAR_RGB);
   std::array<agg::rgba, 256> ramp;
   ramp.fill(agg::rgba(0, 0, 0, 0));

   std::array<double, 256> positions;
   for (int i=0; i < std::ssize(positions); i++) {
      positions[i] = (Gamma IS 1.0) ? double(i) : std::pow(double(i) / 255.0, Gamma) * 255.0;
   }

   auto stop_index = [](double Offset) {
      return (Offset > 0.0) ? int(255.0 * std::min(Offset, 1.0)) : 0;
   };

   // Evaluate the original segments at the gamma-remapped positions. Resampling adjacent table entries
   // would blend across a hard stop and apply the sRGB transfer function before interpolation.

   auto first = positions.begin();
   auto begin = gradient_stop_colour(Stops.front().RGB, linear);
   oklab::Lab begin_lab {};
   std::optional<pigment::Stop> begin_pigment;
   if (use_oklab) {
      begin_lab = oklab::from_linear_rgb(begin.r, begin.g, begin.b);
      begin = map_oklab_to_linear_rgb(begin_lab, begin.a);
   }
   else if (use_pigment) begin_pigment.emplace(begin);
   const auto first_colour = begin;

   for (int stop=0; stop < std::ssize(Stops)-1; stop++) {
      const int i1 = stop_index(Stops[stop].Offset);
      const int i2 = stop_index(Stops[stop + 1].Offset);
      auto end = gradient_stop_colour(Stops[stop + 1].RGB, linear);
      std::optional<GradientOKSegment> segment;
      std::optional<pigment::Stop> end_pigment;
      if (use_oklab) {
         const auto end_lab = oklab::from_linear_rgb(end.r, end.g, end.b);
         segment.emplace(begin_lab, end_lab, begin.a, end.a, Interpolation, HueMethod);
         end = map_oklab_to_linear_rgb(end_lab, end.a);
         begin_lab = end_lab;
      }
      else if (use_pigment) end_pigment.emplace(end);

      auto start = std::lower_bound(first, positions.end(), double(i1));
      if (stop IS 0) std::fill(ramp.begin(), ramp.begin() + (start - first), begin);

      if (i1 < i2) {
         const auto finish = std::upper_bound(start, positions.end(), double(i2));
         for (auto pos=start; pos != finish; ++pos) {
            const double blend = gez_ease(Easing, (*pos - i1) / (i2 - i1));
            if (segment) ramp[pos - first] = segment->sample(blend);
            else if (use_pigment) ramp[pos - first] = pigment::sample(*begin_pigment, *end_pigment, blend);
            else ramp[pos - first] = interpolate_ramp_colour(begin, end, blend);
         }
      }
      else if (i1 IS i2) {
         for (auto pos=start; (pos != positions.end()) and (*pos IS i1); ++pos) ramp[pos - first] = end;
      }

      if (stop IS std::ssize(Stops)-2) {
         auto finish = std::lower_bound(first, positions.end(), double(i2));
         std::fill(ramp.begin() + (finish - first), ramp.end(), end);
      }
      begin = end;
      if (use_pigment) begin_pigment = end_pigment;
   }

   store_colour_ramp(table, ramp, linear, Resolution, Transform);
   table.before_start = table[0];
   if ((Stops.size() > 1) and (Stops.front().Offset IS 0.0) and (Stops[1].Offset IS 0.0)) {
      const auto colour = encode_ramp_colour(first_colour, linear);
      table.before_start = agg::rgba8(Transform ? Transform->apply(colour) : colour);
   }
}

GradientColours::GradientColours(const std::array<FRGB, 256> &Map, double Resolution, double Gamma, GEZ Easing,
   const colour_adjustment::Transform *Transform)
{
   std::array<agg::rgba, 256> ramp;
   for (int i=0; i < std::ssize(ramp); i++) {
      const double position = (Gamma IS 1.0) ? double(i) / 255.0 : std::pow(double(i) / 255.0, Gamma);
      const double source = ((Gamma IS 1.0) and (Easing IS GEZ::LINEAR)) ?
         double(i) : gez_ease(Easing, position) * 255.0;
      const int index = int(source);
      const auto begin = gradient_stop_colour(Map[index], false);
      const auto end = gradient_stop_colour(Map[std::min(index + 1, 255)], false);
      ramp[i] = interpolate_ramp_colour(begin, end, source - index);
   }

   store_colour_ramp(table, ramp, false, Resolution, Transform);
   table.before_start = table[0];
}
