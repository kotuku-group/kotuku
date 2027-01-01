// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

// Light configuration that is shared by VectorLighting in the Vector module and LightingFX in the Filter module.
// This header is private to vector.h, which includes it after fast_inv_sqrt(), DEG2RAD and glLinearRGB are declared.

#pragma once

#include <cmath>
#include <limits>

class point3 {
   public:
   double  x, y, z;

   point3(double X, double Y, double Z) : x(X), y(Y), z(Z) {};
   point3() {};

   template <bool Exact = false> void normalise() {
      double len_sq = dot(*this); // Compute the length squared of the vector
      if constexpr (Exact) {
         if (len_sq <= 0) return;
      }
      else if (std::abs(len_sq - 1.0) < 1e-6) return; // Already normalised
      const double scale = Exact ? 1.0 / std::sqrt(len_sq) : fast_inv_sqrt(len_sq);
      x = x * scale;
      y = y * scale;
      z = z * scale;
   }

   // Returns the unit vector halfway between the light, unit vector STL, and the eye at (0, 0, 1).  It is undefined
   // for a light directly behind the surface, opposite the eye.  A zero vector is returned in that case so that no
   // specular light is reflected, as in web browsers.  The limit catches only rounding error: a light a tenth of a
   // degree away has a squared length of about 3e-6 and is lit normally.

   template <bool Exact = false> static point3 half_vector(const point3 &STL) {
      point3 half(STL.x, STL.y, STL.z + 1.0);
      if (half.dot(half) < 1e-12) return { 0, 0, 0 };
      half.normalise<Exact>();
      return half;
   }

   friend point3 operator-(const point3 &a, const point3 &b) {
      return { a.x - b.x, a.y - b.y, a.z - b.z };
   }

   double dot(const point3 &vec) const { // Compute the dot product between vectors
      return (this->x * vec.x) + (this->y * vec.y) + (this->z * vec.z);
   }
};

// Reuse the sRGB transfer function on magnitudes so subtractive lights use the same curve as positive lights.

static inline float signed_srgb_to_linear(float Value)
{
   const float magnitude = glLinearRGB.f_convert(std::abs(Value));
   return std::copysign(std::min(magnitude, std::numeric_limits<float>::max()), Value);
}

static inline FRGB linear_light_colour(FRGB Colour)
{
   Colour.Red = signed_srgb_to_linear(Colour.Red);
   Colour.Green = signed_srgb_to_linear(Colour.Green);
   Colour.Blue = signed_srgb_to_linear(Colour.Blue);
   return Colour;
}

// A configured light source.  For LightingFX, geometry is in the filter's primitive units; for VectorLighting it is in
// the units selected by VectorLighting.Units.  The first light of an effect also holds the value of the Intensity
// field.  An effect that has no configured light uses the implicit light, a distant light whose direction is zero,
// which lights nothing.

struct light_record {
   LS     Kind = LS::DISTANT;
   double Azimuth = 0, Elevation = 0;     // DISTANT, in degrees
   point3 Direction = { 0, 0, 0 };        // DISTANT: unit vector from the surface to the light
   point3 Position = { 0, 0, 0 };         // POINT and SPOT
   point3 Target = { 0, 0, 0 };           // SPOT: the point that the light is aimed at
   double SpotExponent = 1, ConeAngle = 0; // SPOT
   FRGB   Colour = { 1, 1, 1, 1 };        // Overrides the owner's Colour if HasColour is set
   FRGB   LinearColour = { 1, 1, 1, 1 };  // Colour in linear RGB
   double Intensity = 1.0;                // Multiplier of the light's colour
   double Range = 0;                      // POINT and SPOT: distance at which the light reaches zero, or 0
   bool   HasColour = false;
   bool   Shadows = true;                 // Distant lights cast shadows if the SHADOWS feature is enabled

   static light_record distant(double Azimuth, double Elevation) {
      light_record result;
      result.Azimuth   = Azimuth;
      result.Elevation = Elevation;
      result.Direction = point3(cos(Azimuth * DEG2RAD) * cos(Elevation * DEG2RAD),
         sin(Azimuth * DEG2RAD) * cos(Elevation * DEG2RAD), sin(Elevation * DEG2RAD));
      return result;
   }

   static light_record point(double X, double Y, double Z) {
      light_record result;
      result.Kind = LS::POINT;
      result.Position = point3(X, Y, Z);
      return result;
   }

   static light_record spot(double X, double Y, double Z, double PX, double PY, double PZ, double Exponent,
      double ConeAngle) {
      light_record result;
      result.Kind = LS::SPOT;
      result.Position = point3(X, Y, Z);
      result.Target = point3(PX, PY, PZ);
      result.SpotExponent = Exponent;
      result.ConeAngle = ConeAngle;
      return result;
   }
};

//********************************************************************************************************************
// Validates Options and applies them to Light, leaving Light unchanged if an error is returned.  Refer to
// LightingFX.SetLightOptions() for the rules.

inline ERR apply_light_options(light_record &Light, const LightOptions &Options)
{
   kt::Log log(__FUNCTION__);

   if ((not std::isfinite(Options.Intensity)) or (Options.Intensity < 0)) return log.warning(ERR::OutOfRange);
   if ((not std::isfinite(Options.Range)) or (Options.Range < 0)) return log.warning(ERR::OutOfRange);
   if ((Options.Flags & ~(LOF::COLOUR | LOF::NO_SHADOWS)) != LOF::NIL) return log.warning(ERR::InvalidValue);

   const bool has_colour = (Options.Flags & LOF::COLOUR) != LOF::NIL;
   if ((has_colour) and ((not std::isfinite(Options.Colour.Red)) or (not std::isfinite(Options.Colour.Green)) or
       (not std::isfinite(Options.Colour.Blue)))) return log.warning(ERR::InvalidValue);

   if ((Options.Range > 0) and (Light.Kind IS LS::DISTANT)) {
      log.warning("A distant light cannot have a range.");
      return ERR::InvalidValue;
   }

   Light.HasColour = has_colour;
   if (has_colour) {
      Light.Colour = { Options.Colour.Red, Options.Colour.Green, Options.Colour.Blue, 1.0f };
      Light.LinearColour = linear_light_colour(Light.Colour);
   }
   else Light.Colour = Light.LinearColour = { 1.0f, 1.0f, 1.0f, 1.0f };

   Light.Intensity = Options.Intensity;
   Light.Range = Options.Range;
   Light.Shadows = (Options.Flags & LOF::NO_SHADOWS) IS LOF::NIL;
   return ERR::Okay;
}

//********************************************************************************************************************
// Copies the options of Light to Options, in the form accepted by apply_light_options().

inline void read_light_options(const light_record &Light, LightOptions &Options)
{
   Options = LightOptions { };
   if (Light.HasColour) {
      Options.Colour = { Light.Colour.Red, Light.Colour.Green, Light.Colour.Blue, 1.0f };
      Options.Flags |= LOF::COLOUR;
   }
   else Options.Colour = { 1.0f, 1.0f, 1.0f, 1.0f };

   Options.Intensity = Light.Intensity;
   Options.Range = Light.Range;
   if (not Light.Shadows) Options.Flags |= LOF::NO_SHADOWS;
}

//********************************************************************************************************************
// Copies the geometry of Light to Geometry.  Members that do not apply to the type are set to zero.

inline void read_light_geometry(const light_record &Light, LightGeometry &Geometry)
{
   Geometry = LightGeometry { };
   Geometry.Type = Light.Kind;

   if (Light.Kind IS LS::DISTANT) {
      Geometry.Azimuth   = Light.Azimuth;
      Geometry.Elevation = Light.Elevation;
   }
   else {
      Geometry.X = Light.Position.x;
      Geometry.Y = Light.Position.y;
      Geometry.Z = Light.Position.z;
      if (Light.Kind IS LS::SPOT) {
         Geometry.PX        = Light.Target.x;
         Geometry.PY        = Light.Target.y;
         Geometry.PZ        = Light.Target.z;
         Geometry.Exponent  = Light.SpotExponent;
         Geometry.ConeAngle = Light.ConeAngle;
      }
   }
}

//********************************************************************************************************************
// Moves Light to Geometry without changing its kind or options.  Light is unchanged if an error is returned.  Refer to
// LightingFX.SetLight() for the rules.

inline ERR apply_light_geometry(light_record &Light, const LightGeometry &Geometry)
{
   kt::Log log(__FUNCTION__);

   if (Geometry.Type != Light.Kind) return log.warning(ERR::Mismatch);

   if (Light.Kind IS LS::DISTANT) {
      if ((not std::isfinite(Geometry.Azimuth)) or (not std::isfinite(Geometry.Elevation))) {
         return log.warning(ERR::InvalidValue);
      }
      const auto update = light_record::distant(Geometry.Azimuth, Geometry.Elevation);
      Light.Azimuth   = update.Azimuth;
      Light.Elevation = update.Elevation;
      Light.Direction = update.Direction;
      return ERR::Okay;
   }

   if ((not std::isfinite(Geometry.X)) or (not std::isfinite(Geometry.Y)) or (not std::isfinite(Geometry.Z))) {
      return log.warning(ERR::InvalidValue);
   }

   if ((Light.Kind IS LS::SPOT) and ((not std::isfinite(Geometry.PX)) or (not std::isfinite(Geometry.PY)) or
       (not std::isfinite(Geometry.PZ)) or (not std::isfinite(Geometry.Exponent)) or
       (not std::isfinite(Geometry.ConeAngle)))) {
      return log.warning(ERR::InvalidValue);
   }

   Light.Position = point3(Geometry.X, Geometry.Y, Geometry.Z);
   if (Light.Kind IS LS::SPOT) {
      Light.Target       = point3(Geometry.PX, Geometry.PY, Geometry.PZ);
      Light.SpotExponent = Geometry.Exponent;
      Light.ConeAngle    = Geometry.ConeAngle;
   }
   return ERR::Okay;
}
