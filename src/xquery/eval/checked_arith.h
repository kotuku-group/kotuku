// Minimal checked arithmetic helpers for 64-bit operations
// Portable across MSVC and GCC/Clang without relying on __int128.

#pragma once

#include <cstdint>
#include <compare>
#include <limits>
#include <optional>

[[nodiscard]] static inline bool checked_add_u64(uint64_t A, uint64_t B, uint64_t &Out) noexcept
{
   if (A > (std::numeric_limits<uint64_t>::max)() - B) return false;
   Out = A + B;
   return true;
}

[[nodiscard]] static inline bool compute_range_length_s64(int64_t Start, int64_t End, uint64_t &Out) noexcept
{
   if (Start > End) { Out = 0u; return true; }
   // The non-negative difference fits in uint64_t even when the endpoints straddle zero.
   return checked_add_u64(uint64_t(End) - uint64_t(Start), 1u, Out);
}

// Signed magnitude covers both XML Schema 64-bit families without negating INT64_MIN or
// relying on a wider native integer. Zero always has a positive sign.

struct XPathInteger {
   uint64_t magnitude;
   bool negative;

   explicit XPathInteger(uint64_t Magnitude = 0, bool Negative = false)
      : magnitude(Magnitude), negative(Negative and Magnitude) {}

   std::strong_ordering operator<=>(const XPathInteger &Right) const {
      if (negative != Right.negative) return Right.negative <=> negative;
      return negative ? Right.magnitude <=> magnitude : magnitude <=> Right.magnitude;
   }

   std::optional<XPathInteger> add(XPathInteger Right) const {
      if (negative != Right.negative) {
         if (magnitude >= Right.magnitude) return XPathInteger(magnitude - Right.magnitude, negative);
         return XPathInteger(Right.magnitude - magnitude, Right.negative);
      }
      uint64_t sum;
      if (not checked_add_u64(magnitude, Right.magnitude, sum)) return std::nullopt;
      return XPathInteger(sum, negative);
   }

   std::optional<XPathInteger> multiply(XPathInteger Right) const {
      if (Right.magnitude and (magnitude > UINT64_MAX / Right.magnitude)) return std::nullopt;
      return XPathInteger(magnitude * Right.magnitude, negative != Right.negative);
   }
};
