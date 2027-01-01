// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Direction sampling shared by filters that consume external orientation maps.

#pragma once

#include "flow_field.h"

// Vectors are interpolated bilinearly by the map view.  Angles are read at the nearest pixel centres and
// interpolated as unit vectors by flow_direction_field, which avoids a false sweep across the 0/360 degree wrap.

inline void set_flow_field_contract(filter_input_contract &Contract, bool Angle, MCH Channel)
{
   Contract.Edge = FEM::CLAMP;
   if (Angle) {
      Contract.Kind = filter_input_kind::SCALAR_MAP;
      Contract.XChannel = map_channel(Channel);
      Contract.Interpolation = filter_interpolation::NEAREST;
   }
   else {
      Contract.Kind = filter_input_kind::VECTOR_MAP;
      Contract.XChannel = filter_map_channel::RED;
      Contract.YChannel = filter_map_channel::GREEN;
      Contract.Interpolation = filter_interpolation::BILINEAR;
   }
}

//********************************************************************************************************************
// Unit vectors of decoded INPUT_ANGLE samples, which keep trigonometry out of the tracing loops.  Straight RGBA8
// channels are decoded through a table of the 256 byte values.  Other maps are decoded once per source pixel.  The
// dense table uses doubles when steering phase-sensitive kernels.  Invalid samples are NaN and are skipped.

constexpr double FLOW_ANGLE_INDEX_LIMIT = 0x1p40; // Lattice coordinates indexed exactly by the decoded table

struct flow_angle_pixel { float X, Y; };

struct flow_angle_table {
   std::array<flow_vec2, 256> Units;        // Unit vector of each channel byte, for RGBA8 Data
   flow_vec2 Fallback;                      // Unit vector of the contract fallback, for empty RGBA8 pixels
   const flow_angle_pixel *Pixels = nullptr;// Decoded unit vectors over the valid region, row by row
   const flow_vec2 *Precise = nullptr;      // Double precision alternative for oscillating carriers
   filter_surface *Storage = nullptr;       // Checked-out storage for Pixels
   const uint8_t *Data = nullptr;           // RGBA8 source pixels decoded through Units
   std::ptrdiff_t Stride = 0;               // Source row stride in bytes
   int Channel = 0, Alpha = 0;              // Byte offsets of the angle channel and alpha in an RGBA8 pixel
   bool CheckEmpty = false;                 // Colour channels of pixels with zero alpha read as the fallback
   TClipRectangle<int> Valid = { 0 };       // Half-open source region, in local source pixels
   int64_t OriginX = 0, OriginY = 0;        // Scene position of source pixel (0, 0)

   bool active() const { return Pixels or Precise or Data; }

   // Source pixel (X, Y), clamped to the valid region in the manner of FEM::CLAMP.

   flow_vec2 unit(int64_t X, int64_t Y) const {
      const int x = int(std::clamp(X, int64_t(Valid.left), int64_t(Valid.right) - 1));
      const int y = int(std::clamp(Y, int64_t(Valid.top), int64_t(Valid.bottom) - 1));
      if (Pixels or Precise) {
         const auto index = std::ptrdiff_t(y - Valid.top) * Valid.width() + (x - Valid.left);
         if (Precise) return Precise[index];
         const auto &p = Pixels[index];
         return { p.X, p.Y };
      }
      const uint8_t *pixel = Data + (std::ptrdiff_t(y) * Stride) + (std::ptrdiff_t(x) * 4);
      if (CheckEmpty and (not pixel[Alpha])) return Fallback;
      return Units[pixel[Channel]];
   }
};

void prepare_flow_angles(extVectorFilter *Filter, const filter_map_view &Map, size_t Evaluations,
   flow_angle_table &Table, bool Precise = false);

//********************************************************************************************************************
// Unit flow direction at a point in primitive coordinates, from the built-in noise field or an external map.  The
// external map is sampled at the scene pixel that the point projects to.  Vectors and angles are expressed in
// primitive coordinates (angles clockwise from +X), and are blended with the base direction by the field strength.

struct flow_direction_field {
   const flow_field_sampler *Builtin = nullptr; // Built-in CURL or PERLIN_ANGLE field
   const filter_map_view *Map = nullptr;        // External INPUT_VECTOR or INPUT_ANGLE field
   const flow_angle_table *Angles = nullptr;    // Decoded INPUT_ANGLE samples, if prepared
   agg::trans_affine ToScene;                   // Primitive coordinates to scene pixels
   bool Angle = false;                          // The map holds angles in [0, 1) rather than vectors
   bool Encoded = false;                        // Colour vector channels store (v + 1) / 2

   flow_vec2 operator()(double X, double Y, const flow_base_direction &Base, double FieldStrength) const {
      if (Builtin) return Builtin->eval_direction(X, Y, Base, FieldStrength);
      if (FieldStrength <= 0.0) return Base.Unit;

      double sx = X, sy = Y;
      ToScene.transform(&sx, &sy);
      if (Angle) return flow_blend_direction(Base.Unit, sample_angle(sx, sy), FieldStrength);

      const auto value = Map->sample(sx, sy);
      double vx = value[0], vy = value[1];
      if (Encoded) {
         vx = (2.0 * vx) - 1.0;
         vy = (2.0 * vy) - 1.0;
      }
      return flow_blend_vector(Base.Unit, { vx, vy }, FieldStrength);
   }

   // Bilinear blend of the unit vectors of the four angle samples around scene point (SX, SY).

   flow_vec2 sample_angle(double SX, double SY) const {
      const double x = SX - 0.5, y = SY - 0.5;
      if ((not (std::abs(x) < FLOW_LATTICE_LIMIT)) or (not (std::abs(y) < FLOW_LATTICE_LIMIT))) return { };
      const double fx = std::floor(x), fy = std::floor(y);
      const double tx = x - fx, ty = y - fy;

      flow_vec2 sum;
      if (Angles and (std::abs(fx) < FLOW_ANGLE_INDEX_LIMIT) and (std::abs(fy) < FLOW_ANGLE_INDEX_LIMIT)) {
         // Integer lattice indices are exact here, matching the nearest-pixel taps of the map view.
         const int64_t ix = int64_t(fx) - Angles->OriginX, iy = int64_t(fy) - Angles->OriginY;
         for (int j = 0; j < 2; j++) {
            for (int i = 0; i < 2; i++) {
               const double weight = (i ? tx : (1.0 - tx)) * (j ? ty : (1.0 - ty));
               if (weight <= 0.0) continue;
               const auto unit = Angles->unit(ix + i, iy + j);
               if (std::isnan(unit.X)) continue;
               sum.X += weight * unit.X;
               sum.Y += weight * unit.Y;
            }
         }
         return sum;
      }

      for (int j = 0; j < 2; j++) {
         for (int i = 0; i < 2; i++) {
            const double weight = (i ? tx : (1.0 - tx)) * (j ? ty : (1.0 - ty));
            if (weight <= 0.0) continue;
            const double turns = Map->sample(fx + double(i) + 0.5, fy + double(j) + 0.5)[0];
            if (not std::isfinite(turns)) continue;
            const double theta = turns * FLOW_TWO_PI;
            sum.X += weight * std::cos(theta);
            sum.Y += weight * std::sin(theta);
         }
      }
      return sum;
   }
};
