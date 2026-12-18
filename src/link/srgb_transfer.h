// IEC 61966-2-1 transfer curves shared by the byte converters and float filter kernels.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace srgb_transfer {

inline double to_linear(double Value) noexcept
{
   return (Value <= 0.04045) ? (Value / 12.92) : std::pow((Value + 0.055) / 1.055, 2.4);
}

inline const std::array<float, 256> & linear_lut()
{
   static const auto linear = [] {
      std::array<float, 256> table;
      for (size_t i = 0; i < table.size(); ++i) table[i] = float(to_linear(double(i) / 255.0));
      return table;
   }();
   return linear;
}

inline double to_srgb(double Value) noexcept
{
   return (Value <= 0.0031308) ? (Value * 12.92) : (std::pow(Value, 1.0 / 2.4) * 1.055 - 0.055);
}

inline uint8_t encode_byte(double Linear) noexcept
{
   return uint8_t(std::lround(std::clamp(to_srgb(Linear), 0.0, 1.0) * 255.0));
}

// Sample the centre of a 12-bit bucket so every sRGB byte survives a 16-bit round trip.
inline uint8_t encode_linear_bucket(unsigned Bucket) noexcept
{
   return encode_byte(double((Bucket << 4) + 8) * (1.0 / 65535.0));
}

} // namespace srgb_transfer
