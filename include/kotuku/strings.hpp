// NB: Keep this code as pure C++ (no external library dependencies)

#pragma once

#include <sstream>
#include <algorithm>
#include <array>
#include <cctype>
#include <string_view>
#include <charconv>
#include <concepts>
#include <cstring>
#include <ranges>
#include <span>
#include <cstdint>
#include <type_traits>

#if defined(_MSC_VER) && defined(_M_X64)
   #include <intrin.h>
   #define PF_HAS_HW_CRC32C 1
   #define PF_CRC32C_RUNTIME_CHECK 1
#elif defined(__x86_64__) && defined(__SSE4_2__)
   #include <nmmintrin.h>
   #define PF_HAS_HW_CRC32C 1
#elif defined(__aarch64__) && defined(__ARM_FEATURE_CRC32)
   #include <arm_acle.h>
   #define PF_HAS_HW_CRC32C 1
#endif

namespace kt {

// USAGE: std::vector<std::string> list; kt::split(value, std::back_inserter(list));

template <class InType, class OutIt>
void split(InType Input, OutIt Output, char Sep = ',') noexcept
{
   auto begin = Input.begin();
   auto end = Input.end();
   auto current = begin;
   while (begin != end) {
      if (*begin == Sep) {
         *Output++ = std::string(current, begin);
         current = ++begin;
      }
      else ++begin;
   }
   *Output++ = std::string(current, begin);
}

inline void ltrim(std::string_view &String, const std::string &Whitespace = " \n\r\t") noexcept
{
   const auto start = String.find_first_not_of(Whitespace);
   if (start != std::string::npos) String.remove_prefix(start);
}

inline void ltrim(std::string &String, const std::string &Whitespace = " \n\r\t") noexcept
{
   const auto start = String.find_first_not_of(Whitespace);
   if (start != std::string::npos) String.erase(0, start);
}

inline void rtrim(std::string &String, const std::string &Whitespace = " \n\r\t") noexcept
{
   const auto end = String.find_last_not_of(Whitespace);
   if (end != std::string::npos) String.erase(end + 1);
}

inline void trim(std::string &String, const std::string &Whitespace = " \n\r\t") noexcept
{
   ltrim(String, Whitespace);
   rtrim(String, Whitespace);
}

inline void camelcase(std::string &s) noexcept {
   bool raise = true;
   for (auto &ch : s) {
      if (raise) {
         ch = std::toupper(ch);
         raise = false;
      }
      else if (unsigned(ch) <= 0x20) raise = true;
   }
}

// Case-insensitive string comparison, both of which must be the same length.

[[nodiscard]] inline bool iequals(const std::string_view lhs, const std::string_view rhs) noexcept
{
   if (lhs.size() != rhs.size()) return false;
   return std::equal(lhs.begin(), lhs.end(), rhs.begin(), rhs.end(), [](char a, char b) {
       return std::tolower((uint8_t)(a)) == std::tolower((uint8_t)(b));
   });
}

// Match a String against one wildcard pattern, without support for '|' alternatives.  On a mismatch, the most recent
// '*' is extended by one character and the comparison resumes from there.  An earlier '*' never needs revisiting.

[[nodiscard]] inline bool wildcmp_single(const std::string_view Wildcard, const std::string_view String,
   bool Case) noexcept
{
   auto match = [Case](char A, char B) {
      return Case ? (A == B) : (std::tolower((uint8_t)(A)) == std::tolower((uint8_t)(B)));
   };

   std::size_t w = 0, s = 0;
   auto star_w = std::string_view::npos; // Position following the most recent '*'
   std::size_t star_s = 0; // The '*' currently covers everything in String up to this position

   while (true) {
      if ((w < Wildcard.size()) and (Wildcard[w] == '*')) {
         star_w = ++w;
         star_s = s;
         if (w == Wildcard.size()) return true; // Wildcard terminated with a '*'; rest of String will match.
         continue;
      }

      if (s == String.size()) return w == Wildcard.size(); // Extending a '*' cannot help once String is consumed

      if (w < Wildcard.size()) {
         if (Wildcard[w] == '?') {
            w++;
            s++;
            continue;
         }

         // A backslash escapes the next character, or is a literal if it terminates the pattern.

         const std::size_t escape = ((Wildcard[w] == '\\') and (w + 1 < Wildcard.size())) ? 1 : 0;
         if (match(Wildcard[w + escape], String[s])) {
            w += escape + 1;
            s++;
            continue;
         }
      }

      if (star_w == std::string_view::npos) return false;
      w = star_w;
      s = ++star_s;
   }
}

// Wildcard string comparison.  '*' matches any number of characters, '?' matches any one character, '\' escapes the
// character that follows it and '|' separates alternative patterns.  The entire String must be matched.  An empty
// Wildcard matches everything.  If '|' is the last character then it can also match itself.

[[nodiscard]] inline bool wildcmp(const std::string_view Wildcard, const std::string_view String,
   bool Case = false) noexcept
{
   if (Wildcard.empty()) return true;

   std::size_t start = 0;
   for (std::size_t i = 0; i < Wildcard.size(); i++) {
      if (Wildcard[i] == '\\') i++; // The next character is escaped
      else if (Wildcard[i] == '|') {
         if (wildcmp_single(Wildcard.substr(start, i - start), String, Case)) return true;
         if (i + 1 == Wildcard.size()) break;
         start = i + 1;
      }
   }

   return wildcmp_single(Wildcard.substr(start), String, Case);
}

// A case insensitive alternative to std::string_view.starts_with()

[[nodiscard]] inline bool startswith(const std::string_view Prefix, const std::string_view String) noexcept
{
   if (Prefix.size() > String.size()) return false;
   return std::ranges::equal(Prefix, String.substr(0, Prefix.size()),
                            [](char a, char b) { return std::tolower((uint8_t)(a)) == std::tolower((uint8_t)(b)); });
}

[[nodiscard]] inline bool startswith(const std::string_view Prefix, const char * String) noexcept
{
   for (std::size_t i = 0; i < Prefix.size(); i++) {
      if (std::tolower(Prefix[i]) != std::tolower(String[i])) return false;
   }
   return true;
}

namespace detail {

inline constexpr uint32_t crc32c_init = 0xffffffffu;

[[nodiscard]] consteval std::array<uint32_t, 256> make_crc32c_table() noexcept
{
   std::array<uint32_t, 256> table = { };
   for (std::size_t i = 0; i < table.size(); i++) {
      uint32_t crc = uint32_t(i);
      for (int j = 0; j < 8; j++) {
         if (crc & 1u) crc = (crc >> 1) ^ 0x82f63b78u;
         else crc >>= 1;
      }
      table[i] = crc;
   }
   return table;
}

inline constexpr auto glCRC32cTable = make_crc32c_table();

[[nodiscard]] inline bool has_hw_crc32c() noexcept
{
#if defined(PF_CRC32C_RUNTIME_CHECK)
   static const bool available = []() noexcept {
      int cpu_info[4] = { };
      __cpuid(cpu_info, 1);
      return (cpu_info[2] & (1 << 20)) ? true : false;
   }();
   return available;
#elif defined(PF_HAS_HW_CRC32C)
   return true;
#else
   return false;
#endif
}

[[nodiscard]] constexpr inline uint32_t crc32c_finalise(const uint32_t Crc) noexcept
{
   return Crc ^ crc32c_init;
}

[[nodiscard]] constexpr inline uint8_t to_lower_ascii(const char Value) noexcept
{
   auto byte = uint8_t(Value);
   if ((byte >= 'A') and (byte <= 'Z')) return byte - 'A' + 'a';
   return byte;
}

[[nodiscard]] constexpr inline uint32_t crc32c_byte(const uint32_t Crc, const uint8_t Byte) noexcept
{
   return (Crc >> 8) ^ glCRC32cTable[(Crc ^ Byte) & 0xffu];
}

[[nodiscard]] constexpr inline uint32_t crc32c_constexpr(const std::string_view String) noexcept
{
   uint32_t crc = crc32c_init;
   for (char value : String) {
      crc = crc32c_byte(crc, uint8_t(value));
   }
   return crc32c_finalise(crc);
}

[[nodiscard]] inline uint32_t crc32c_runtime_byte(const uint32_t Crc, const uint8_t Byte) noexcept
{
   if (has_hw_crc32c()) {
      #if defined(PF_HAS_HW_CRC32C)
         #if defined(__aarch64__) && defined(__ARM_FEATURE_CRC32)
            return __crc32cb(Crc, Byte);
         #else
            return uint32_t(_mm_crc32_u8(Crc, Byte));
         #endif
      #endif
   }

   return crc32c_byte(Crc, Byte);
}

[[nodiscard]] inline uint32_t crc32c_runtime(const std::string_view String) noexcept
{
   uint32_t crc = crc32c_init;

   if (has_hw_crc32c()) {
      #if defined(PF_HAS_HW_CRC32C)
         auto data = (const uint8_t *)String.data();
         auto size = String.size();
         while (size >= sizeof(uint64_t)) {
            uint64_t chunk = 0;
            std::memcpy(&chunk, data, sizeof(chunk));
            #if defined(__aarch64__) && defined(__ARM_FEATURE_CRC32)
               crc = __crc32cd(crc, chunk);
            #else
               crc = uint32_t(_mm_crc32_u64(crc, chunk));
            #endif
            data += sizeof(uint64_t);
            size -= sizeof(uint64_t);
         }

         while (size > 0) {
            #if defined(__aarch64__) && defined(__ARM_FEATURE_CRC32)
               crc = __crc32cb(crc, *data++);
            #else
               crc = uint32_t(_mm_crc32_u8(crc, *data++));
            #endif
            size--;
         }
      #endif
   }
   else {
      for (char value : String) {
         crc = crc32c_byte(crc, uint8_t(value));
      }
   }

   return crc32c_finalise(crc);
}

} // namespace detail

// Standardised hash functions, case sensitive and insensitive versions

[[nodiscard]] constexpr inline uint32_t strhash(const std::string_view String) noexcept
{
   if (std::is_constant_evaluated()) return detail::crc32c_constexpr(String);
   else return detail::crc32c_runtime(String);
}

[[nodiscard]] constexpr inline uint32_t strihash(const std::string_view String) noexcept
{
   uint32_t crc = detail::crc32c_init;
   if (std::is_constant_evaluated()) {
      for (char value : String) {
         crc = detail::crc32c_byte(crc, detail::to_lower_ascii(value));
      }
   }
   else {
      for (char value : String) {
         crc = detail::crc32c_runtime_byte(crc, detail::to_lower_ascii(value));
      }
   }
   return detail::crc32c_finalise(crc);
}

// Hash designed to handle conversion from `UID` -> `uid` and `RGBValue` -> `rgbValue`.  This keeps hashes compatible
// with Tiri naming conventions for field names.

[[nodiscard]] constexpr inline uint32_t fieldhash(const std::string_view String) noexcept
{
   uint32_t crc = detail::crc32c_init;
   size_t k = 0;
   while ((k < String.size()) and (String[k] >= 'A') and (String[k] <= 'Z')) {
      auto value = detail::to_lower_ascii(String[k]);
      if (std::is_constant_evaluated()) crc = detail::crc32c_byte(crc, value);
      else crc = detail::crc32c_runtime_byte(crc, value);
      if (++k >= String.size()) break;
      if ((k + 1 >= String.size()) or ((String[k+1] >= 'A') and (String[k+1] <= 'Z'))) continue;
      else break;
   }
   while (k < String.size()) {
      if (std::is_constant_evaluated()) crc = detail::crc32c_byte(crc, uint8_t(String[k]));
      else crc = detail::crc32c_runtime_byte(crc, uint8_t(String[k]));
      k++;
   }
    return detail::crc32c_finalise(crc);
}

// Simple string copy.  Supports std::string and CSTRING only

template <class T> inline int strcopy(T &&Source, char *Dest, int Length = 0x7fffffff) noexcept
{
   const char *src;
   if constexpr (std::is_pointer_v<std::decay_t<T>>) src = Source;
   else src = Source.c_str();  // Works for std::string.

   if ((Length > 0) and (src) and (Dest)) {
      int i = 0;
      while (*src) {
         if (i == Length) {
            Dest[i-1] = 0;
            return i;
         }
         Dest[i++] = *src++;
      }

      Dest[i] = 0;
      return i;
   }
   else return 0;
}

// String copy using std::span for better memory safety

template <class T, std::size_t N>
inline int strcopy(T &&Source, std::span<char, N> Dest) noexcept
{
   const char *src;
   if constexpr (std::is_pointer_v<std::decay_t<T>>) src = Source;
   else src = Source.c_str()();  // Works for std::string

   if (src and not Dest.empty()) {
      std::size_t i = 0;
      while (*src and i < Dest.size() - 1) Dest[i++] = *src++;
      Dest[i] = 0;
      return int(i);
   }
   else return 0;
}

// Case-sensitive keyword search

[[nodiscard]] inline int strsearch(const std::string_view Keyword, const char * String) noexcept
{
   size_t i;
   size_t pos = 0;
   while (String[pos]) {
      for (i=0; i < Keyword.size(); i++) if (String[pos+i] != Keyword[i]) break;
      if (i == Keyword.size()) return int(pos);
      for (++pos; (String[pos] & 0xc0) == 0x80; pos++);
   }

   return -1;
}

// Case-insensitive keyword search

[[nodiscard]] inline int strisearch(const std::string_view Keyword, const char * String) noexcept
{
   size_t i;
   size_t pos = 0;
   while (String[pos]) {
      for (i=0; i < Keyword.size(); i++) if (std::toupper(String[pos+i]) != std::toupper(Keyword[i])) break;
      if (i == Keyword.size()) return int(pos);
      for (++pos; (String[pos] & 0xc0) == 0x80; pos++);
   }

   return -1;
}

[[nodiscard]] inline int strisearch(const std::string_view Keyword, const std::string_view String) noexcept
{
   if (Keyword.size() > String.size()) return -1;
   size_t string_pos = 0;
   while (string_pos < String.size()) {
      size_t keyword_pos;
      for (keyword_pos=0; keyword_pos < Keyword.size(); keyword_pos++) {
         if (string_pos + keyword_pos >= String.size()) break;
         if (std::toupper(uint8_t(String[string_pos + keyword_pos])) != std::toupper(uint8_t(Keyword[keyword_pos]))) {
            break;
         }
      }
      if (keyword_pos == Keyword.size()) return int(string_pos);
      for (++string_pos; (string_pos < String.size()) and ((uint8_t(String[string_pos]) & 0xc0) == 0x80);
         string_pos++);
   }

   return -1;
}

// std::string_view conversion to numeric type.  Returns zero on error.
// Leading whitespace, an optional '+' sign and an optional '0x' hex prefix are
// all supported to match strtol() and strtod() behaviour.

template <class T>
requires std::is_arithmetic_v<T>
[[nodiscard]] T svtonum(std::string_view String) noexcept {
   std::size_t i = 0;
   while ((i < String.size()) and (unsigned(String[i]) <= 0x20)) i++;
   String.remove_prefix(i);

   // std::from_chars rejects a leading '+', whereas strtol()/strtod() accept it.

   bool negative = false;
   if (not String.empty()) {
      if (String.front() == '+') String.remove_prefix(1);
      else if (String.front() == '-') { negative = true; String.remove_prefix(1); }
   }

   // Detect and strip an '0x' / '0X' prefix.  std::from_chars does not consume the
   // prefix itself, so hexadecimal parsing requires us to remove it first.

   bool hex = false;
   if ((String.size() >= 2) and (String[0] == '0') and ((String[1] == 'x') or (String[1] == 'X'))) {
      hex = true;
      String.remove_prefix(2);
   }

   T val;
   std::errc error;
   if constexpr (std::is_floating_point_v<T>) {
      const auto fmt = hex ? std::chars_format::hex : std::chars_format::general;
      error = std::from_chars(String.data(), String.data() + String.size(), val, fmt).ec;
   }
   else {
      const int base = hex ? 16 : 10;
      error = std::from_chars(String.data(), String.data() + String.size(), val, base).ec;
   }

   if (error != std::errc()) return 0;
   return negative ? T(-val) : val;
}

// Output-parameter variant.  Deduces the numeric type from the destination, so the caller
// can write svtonum(string, value) without an explicit template argument.

template <class T>
requires std::is_arithmetic_v<T>
void svtonum(std::string_view String, T &Result) noexcept {
   Result = svtonum<T>(String);
}

} // namespace
