#pragma once

#include <algorithm>
#include <array>
#include <span>
#include <string_view>
#include <kotuku/modules/vector.h>

namespace colour_adjustment {

// XVG uses the same spellings as feColorMatrix.
constexpr std::array<std::string_view, 10> glModeNames = {
   "none", "matrix", "saturate", "hueRotate", "luminanceToAlpha",
   "contrast", "brightness", "hue", "desaturate", "colourise"
};

constexpr int CM_SIZE = 20;
using MATRIX = std::array<double, CM_SIZE>;
constexpr MATRIX IDENTITY = { 1,0,0,0,0,   0,1,0,0,0,   0,0,1,0,0,   0,0,0,1,0 };

ERR validate(CM, std::span<const double>, bool, MATRIX &);
ERR build(CM, const MATRIX &, MATRIX &);

// Compiled for straight, encoded samples.  ColourFX uses the byte-domain builder directly.

struct Transform {
   MATRIX Matrix;
   bool ChangesAlpha;

   template<class T> T apply(T Colour) const {
      if (ChangesAlpha and (Colour.a IS 0.0)) Colour.r = Colour.g = Colour.b = 0.0;
      auto dot = [&](int I) {
         const auto m = Matrix.data() + I;
         return std::clamp(Colour.r * m[0] + Colour.g * m[1] + Colour.b * m[2] + Colour.a * m[3] + m[4], 0.0, 1.0);
      };
      return { dot(0), dot(5), dot(10), ChangesAlpha ? dot(15) : Colour.a };
   }
};

struct Settings {
   CM Mode = CM::NONE;
   MATRIX Values {};
   size_t Count = 0;

   std::span<double> values() { return { Values.data(), Count }; }
   std::span<const double> values() const { return { Values.data(), Count }; }

   bool operator==(const Settings &) const = default;
   ERR assign(CM, std::span<const double>, bool);
   ERR compile(Transform &) const;
};

} // namespace colour_adjustment
