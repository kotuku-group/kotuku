// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Periodic stripe coverage for GaborFX. Footprints are measured in turns per device pixel.

#pragma once

#include "flow_field.h"

namespace gabor {

// Integral of the even ridge height from its crest to signed distance Q in [-1, 1].
inline double profile_integral(FLP Profile, double Q)
{
   switch (Profile) {
      case FLP::CYLINDER: return 0.5 * (Q * std::sqrt(std::max(0.0, 1 - Q * Q)) + std::asin(Q));
      case FLP::PARABOLA: return Q * (1 - Q * Q / 3);
      case FLP::COSINE:   return 0.5 * (Q + std::sin(FLOW_PI * Q) / FLOW_PI);
      case FLP::LINEAR:   return Q * (1 - 0.5 * std::abs(Q));
      case FLP::FLAT:     return Q;
   }
   return 0;
}

inline double stripe_height(FLP Profile, double Width, double Turns, double Footprint)
{
   const double centre = std::remainder(Turns, 1.0);
   if (Footprint <= 0) {
      const double q = 2 * std::abs(centre) / Width;
      return q < 1 ? flow_profile_height(Profile, q) : 0;
   }

   const double mean = Width * profile_integral(Profile, 1);
   if (not std::isfinite(Footprint)) return mean;
   const double whole = std::floor(Footprint), tail = Footprint - whole;
   if (tail IS 0) return mean;

   // Remove whole cycles from one end. The remaining interval can touch at most two stripe interiors.
   const double mid = std::remainder(centre + 0.5 * std::fmod(whole, 2.0), 1.0);
   double height = 0;
   for (int crest = -1; crest <= 1; ++crest) {
      const double d = mid - crest;
      // Intersection of two centred intervals. Subtract the separation from the larger half-width
      // first, preserving both very thin stripes and very small footprints near a broad stripe's edge.
      const double shorter = std::min(Width, tail), longer = std::max(Width, tail);
      const double overlap = std::min(shorter, (0.5 * longer - std::abs(d)) + 0.5 * shorter);
      if (overlap <= 0) continue;
      const double coverage = overlap / tail;
      if (Profile IS FLP::FLAT) height += coverage;
      else {
         const double a = std::clamp((2 * d - tail) / Width, -1.0, 1.0);
         const double b = std::clamp((2 * d + tail) / Width, -1.0, 1.0);
         // In the point-sample limit the antiderivative difference loses precision.
         const double average = b - a < 1e-8 ? flow_profile_height(Profile, std::abs(0.5 * (a + b))) :
            (profile_integral(Profile, b) - profile_integral(Profile, a)) / (b - a);
         height += coverage * average;
      }
   }
   return std::clamp((whole / Footprint) * mean + (tail / Footprint) * height, 0.0, 1.0);
}

// Taper the remaining contrast between three and two device pixels per local cycle.
inline double filtered_stripe_height(FLP Profile, double Width, double Turns, double Footprint)
{
   constexpr double start = 1.0 / 3, nyquist = 0.5;
   if (Footprint <= start) return stripe_height(Profile, Width, Turns, Footprint);
   const double mean = Width * profile_integral(Profile, 1);
   if (not (Footprint < nyquist)) return mean;
   const double t = (Footprint - start) / (nyquist - start);
   const double blend = t * t * (3 - 2 * t);
   return std::lerp(stripe_height(Profile, Width, Turns, Footprint), mean, blend);
}

} // namespace gabor
