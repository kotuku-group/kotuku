#pragma once

#include "../../link/diffusion_blur.h"
#include <kotuku/modules/vector.h>
#include <bit>

namespace diffusion {

// Field keys fold the high bits after each FNV-1a step so paired sign changes cannot cancel.

struct FieldFingerprint {
   uint64_t value = 0xcbf29ce484222325ULL;

   void mix(uint64_t Bits) noexcept {
      value = (value ^ Bits) * 0x100000001b3ULL;
      value ^= value >> 32;
   }

   void number(double Value) noexcept {
      mix(std::bit_cast<uint64_t>(Value IS 0.0 ? 0.0 : Value));
   }
};

inline uint64_t blur_fingerprint(uint64_t Geometry, const Grid &Domain, std::span<const DiffusionCurveRecord> Curves)
{
   constexpr uint64_t version = 1;
   FieldFingerprint hash { Geometry };
   hash.mix(version);
   hash.mix(Domain.pad_x);
   hash.mix(Domain.pad_y);
   hash.number(Domain.scale_x);
   hash.number(Domain.scale_y);
   hash.number(Domain.cap);
   for (const auto &curve : Curves) {
      hash.number(curve.BlurStart);
      hash.number(curve.BlurEnd);
   }
   return hash.value;
}

} // namespace diffusion
