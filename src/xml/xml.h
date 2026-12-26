
#pragma once

#include <array>
#include <memory>
#include <string>
#include <vector>
#include <string_view>
#include <functional>
#include <optional>
#include <ankerl/unordered_dense.h>

#include "schema/schema_parser.h"
#include "../link/simd.h"
#include <kotuku/modules/xquery.h>

#include <ranges>
#include <algorithm>
#include <bit>

// Lookup table for XML character escaping
constexpr std::array<const char*, 256> xml_escape_table = []() {
   std::array<const char*, 256> table{};
   for (int i = 0; i < 256; ++i) {
      table[i] = nullptr; // Most characters don't need escaping
   }
   table['&'] = "&amp;";
   table['<'] = "&lt;";
   table['>'] = "&gt;";
   table['"'] = "&quot;";
   return table;
}();

template<typename Value> using XMLStringLookupMap = xml::schema::SchemaStringMap<Value>;
using XMLStringMap = XMLStringLookupMap<std::string>;

enum class XMLEntityKind { INTERNAL, EXTERNAL, UNPARSED };

struct XMLEntityValue {
   std::string Text;
   std::vector<size_t> ParameterReferences; // Offsets of parameter references left unresolved in the declaration.
};

struct XMLEntity {
   XMLEntityValue Value;
   XMLEntityKind Kind;
};

struct XMLDeclarations {
   XMLStringLookupMap<XMLEntity> Entities;
   XMLStringLookupMap<XMLEntityValue> ParameterEntities;
   XMLStringMap Notations;
   bool Skipped = false;
   bool Parsed = false;
};

struct ParseState {
   std::string_view cursor;
   int   Balance;  // Indicates that the tag structure is correctly balanced if zero

   // Namespace context for this parsing scope
   XMLStringLookupMap<uint32_t> PrefixMap;  // Prefix -> namespace URI hash
   uint32_t DefaultNamespace;                  // Default namespace URI hash
   std::string CurrentBase;
   inline char current() const { return cursor.empty() ? '\0' : cursor.front(); }
   inline bool done() const { return cursor.empty(); }
   inline void next(size_t n = 1) { cursor.remove_prefix(n); }

   inline bool startsWith(std::string_view str) const {
      return cursor.starts_with(str);
   }

#ifdef KOTUKU_SSE42
   // Count '\n' bytes in the leading Len bytes of Block (Len in 0..16).  Used to keep the line counter accurate as
   // the SIMD scanners skip over blocks of text in bulk rather than one byte at a time.  The caller passes the
   // block it has already loaded so the same 16 bytes are not read and compared twice per iteration.
   static inline int countNewlines(__m128i Block, int Len) {
      __m128i eq = _mm_cmpeq_epi8(Block, _mm_set1_epi8('\n'));
      unsigned mask = unsigned(_mm_movemask_epi8(eq)) & ((1u << Len) - 1);
      return int(std::popcount(mask));
   }
#endif

   inline void skipTo(char ch, int &line) {
#ifdef KOTUKU_SSE42
      // Advance 16 bytes per iteration until 'ch' is located, tallying any newlines that were skipped.  A plain
      // SSE2 equality compare with a movemask locates the byte; every value (including embedded nulls) is treated
      // as ordinary data, matching the scalar loop's behaviour.
      const __m128i needle = _mm_set1_epi8(ch);
      while (cursor.size() >= 16) {
         __m128i block = _mm_loadu_si128((const __m128i *)cursor.data());
         unsigned mask = unsigned(_mm_movemask_epi8(_mm_cmpeq_epi8(block, needle)));
         if (mask) {
            int idx = int(std::countr_zero(mask));
            line += countNewlines(block, idx);
            next(idx);
            return;
         }
         line += countNewlines(block, 16);
         next(16);
      }
#endif
      while ((not done()) and (current() != ch)) {
         if (current() == '\n') line++;
         next();
      }
   }

   inline void skipTo(std::string_view Seq, int &line) {
      while ((not done()) and (not cursor.starts_with(Seq))) {
         if (current() == '\n') line++;
         next();
      }
   }

   inline char skipWhitespace(int &line) {
#ifdef KOTUKU_SSE42
      // Find the first byte that is NOT whitespace/control (i.e. > 0x20), 16 bytes at a time.  An SSE2 unsigned
      // compare is used here rather than a PCMPESTRI range scan because it has unambiguous semantics for every byte
      // value (including embedded nulls) and no dependence on string-termination behaviour.  Bytes are biased by
      // 0x80 so the signed _mm_cmpgt_epi8 acts as an unsigned '> 0x20' test.
      const __m128i bias = _mm_set1_epi8((char)0x80);
      const __m128i threshold = _mm_set1_epi8((char)(0x20 - 0x80)); // 0x20 biased into signed space
      while (cursor.size() >= 16) {
         __m128i block = _mm_loadu_si128((const __m128i *)cursor.data());
         __m128i gt = _mm_cmpgt_epi8(_mm_sub_epi8(block, bias), threshold); // 0xFF where byte > 0x20
         unsigned mask = unsigned(_mm_movemask_epi8(gt));
         if (mask) {
            int idx = int(std::countr_zero(mask));
            line += countNewlines(block, idx);
            next(idx);
            return current();
         }
         line += countNewlines(block, 16);
         next(16);
      }
#endif
      while ((not done()) and (uint8_t(current()) <= 0x20)) {
         if (current() == '\n') line++;
         next();
      }
      return current();
   }

   ParseState() : cursor(), Balance(0), DefaultNamespace(0), CurrentBase() { }
   ParseState(std::string_view Text) : cursor(Text), Balance(0), DefaultNamespace(0), CurrentBase() { }

   // Copy constructor for inheriting namespace context from parent scope
   ParseState(const ParseState& parent) : cursor(parent.cursor), Balance(parent.Balance),
                                          PrefixMap(parent.PrefixMap), DefaultNamespace(parent.DefaultNamespace),
                                          CurrentBase(parent.CurrentBase) { }

   inline size_t operator-(ParseState const &rhs) const {
      return (cursor.data() - rhs.cursor.data());
   }
};

using TAGS = objXML::TAGS;
using CURSOR = kt::vector<XTag>::iterator;

//********************************************************************************************************************

template<typename Map, typename SearchKey>
[[nodiscard]] inline auto find_in_map(Map &SourceMap, const SearchKey &Key) noexcept -> typename Map::mapped_type *
{
   auto it = SourceMap.find(Key);
   return (it != SourceMap.end()) ? &it->second : nullptr;
}

//********************************************************************************************************************

using URI_STR = std::string;

class extXML : public objXML {
   public:
   ankerl::unordered_dense::map<int, XTag *> Map; // Lookup for any indexed tag.
   ankerl::unordered_dense::map<int, std::string> BaseURIMap;
   std::string Statement;
   bool   StaleMap;         // True if map requires a rebuild

   std::shared_ptr<xml::schema::SchemaContext> SchemaContext;
   XMLDeclarations Declarations;

   // Namespace registry using kt::strhash() values, this allows us to store URIs in compact form in XTag structures.
   ankerl::unordered_dense::map<uint32_t, std::string> NSRegistry; // hash(URI) -> URI

   // Link prefixes to namespace URIs
   // WARNING: If the XML document overwrites namespace URIs on the same prefix name (legal!)
   // then this lookup table returns the most recently assigned URI.
   XMLStringLookupMap<uint32_t> Prefixes; // hash(Prefix) -> hash(URI)

   extXML(objMetaClass *ClassPtr, OBJECTID ObjectID) : objXML(ClassPtr, ObjectID), StaleMap(true) {
      LineNo = 1;
      ParseError = ERR::Okay;
   }

   [[nodiscard]] ankerl::unordered_dense::map<int, XTag *> & getMap() {
      if (StaleMap) {
         Map.clear();
         updateIDs(Tags, 0);
         StaleMap = false;
      }

      return Map;
   }

   // Return the tag for a particular ID.

   [[nodiscard]] inline XTag * getTag(int ID) noexcept {
      auto &map = getMap();
      auto it = map.find(ID);
      if (it IS map.end()) return nullptr;
      else return it->second;
   }

   [[nodiscard]] inline TAGS * getInsert(int ID, CURSOR &Iterator) {
      if (auto tag = getTag(ID)) {
         return getInsert(tag, Iterator);
      }
      else return nullptr;
   }

   // For a given tag, return its vector array

   [[nodiscard]] inline TAGS * getTags(XTag *Tag) {
      if (!Tag->ParentID) return &Tags;
      else if (auto parent = getTag(Tag->ParentID)) return &parent->Children;
      else return nullptr;
   }

   // For a given tag, return its vector array and cursor position.

   [[nodiscard]] TAGS * getInsert(XTag *Tag, CURSOR &Iterator) {
      auto tags = getTags(Tag);
      if (not tags) return nullptr;

      for (auto it = tags->begin(); it != tags->end(); it++) {
         if (it->ID IS Tag->ID) {
            Iterator = it;
            return tags;
         }
      }

      return nullptr;
   }

   inline void modified() {
      StaleMap = true;
      Modified++;
   }

   // Namespace utility methods

   inline uint32_t registerNamespace(std::string_view URI) {
      if (URI.empty()) return 0;
      auto hash = kt::strhash(URI);
      NSRegistry[hash] = std::string(URI);
      return hash;
   }

   [[nodiscard]] inline std::string * getNamespaceURI(uint32_t Hash) {
      return find_in_map(NSRegistry, Hash);
   }

   // The schema validator also needs the URI text when namespace tracking is disabled.

   [[nodiscard]] static const std::string * resolvePrefix(std::string_view Prefix, const XTag &Tag, bool CaseSensitive)
   {
      auto matches = [CaseSensitive](std::string_view Name, std::string_view Expected) {
         return CaseSensitive ? (Name IS Expected) : kt::iequals(Name, Expected);
      };

      for (const auto &attrib : Tag.Attribs | std::views::drop(1)) {
         std::string_view name = attrib.Name;
         if (Prefix.empty()) {
            if (matches(name, "xmlns")) return &attrib.Value;
         }
         else if (matches(name.substr(0, 6), "xmlns:") and matches(name.substr(6), Prefix)) return &attrib.Value;
      }

      return nullptr;
   }

   [[nodiscard]] inline ERR resolvePrefix(std::string_view Prefix, int TagID, uint32_t &Result) {
      for (auto tag = getTag(TagID); tag; tag = getTag(tag->ParentID)) {
         if (auto uri = resolvePrefix(Prefix, *tag, true)) {
            Result = kt::strhash(*uri);
            return ERR::Okay;
         }
         if (not tag->ParentID) break;
      }

      return ERR::Search;
   }

   inline void updateIDs(TAGS &List, int ParentID) {
      for (auto &tag : List) {
         Map[tag.ID] = &tag;
         tag.ParentID = ParentID;
         if (!tag.Children.empty()) updateIDs(tag.Children, tag.ID);
      }
   }

   // Nullify references in the map to make it safe, without incurring performance penalties
   // that arise from the removal of tags.

   inline void nullifyMap(XTag &Tag) {
      Map[Tag.ID] = nullptr;
      if (!Tag.Children.empty()) {
         for (auto &child : Tag.Children) nullifyMap(child);
      }
   }

   // Appends a tag and its children to the XML structure, updating IDs as necessary.

   inline void appendTags(XTag &Tag) {
      Tags.push_back(Tag);
      auto &added_tag = *(Tags.end() - 1);
      Map[added_tag.ID] = &added_tag;
      added_tag.ParentID = 0;
      if (!added_tag.Children.empty()) updateIDs(added_tag.Children, added_tag.ID);
   }

   inline const std::string * findBaseURI(int TagID) const
   {
      auto it = BaseURIMap.find(TagID);
      if (it != BaseURIMap.end()) return &it->second;
      return nullptr;
   }
};

constexpr std::array<uint64_t, 4> name_char_table = []() {
   std::array<uint64_t, 4> table{0, 0, 0, 0};
   auto set_bit = [&](unsigned int c) { table[c >> 6] |= (uint64_t{1} << (c & 63)); };
   for (uint8_t c = 'A'; c <= 'Z'; ++c) set_bit(c);
   for (uint8_t c = 'a'; c <= 'z'; ++c) set_bit(c);
   for (uint8_t c = '0'; c <= '9'; ++c) set_bit(c);
   set_bit('.');
   set_bit('-');
   set_bit('_');
   set_bit(':');
   return table;
}();

constexpr std::array<uint64_t, 4> name_start_table = []() {
   std::array<uint64_t, 4> table{0, 0, 0, 0};
   auto set_bit = [&](unsigned int c) { table[c >> 6] |= (uint64_t{1} << (c & 63)); };
   for (uint8_t c = 'A'; c <= 'Z'; ++c) set_bit(c);
   for (uint8_t c = 'a'; c <= 'z'; ++c) set_bit(c);
   set_bit('_');
   set_bit(':');
   return table;
}();

constexpr std::array<char, 256> to_lower_table = []() {
   std::array<char, 256> table{};
   for (int i = 0; i < 256; ++i) {
      char ch = char(i);
      table[i] = ((ch >= 'A') and (ch <= 'Z')) ? ch + 0x20 : ch;
   }
   return table;
}();

[[maybe_unused]] constexpr bool is_name_char(char ch) noexcept
{
   return (name_char_table[uint8_t(ch) >> 6] & (uint64_t{1} << (ch & 63))) != 0;
}

[[maybe_unused]] constexpr bool is_name_start(char ch) noexcept
{
   return (name_start_table[uint8_t(ch) >> 6] & (uint64_t{1} << (ch & 63))) != 0;
}

[[maybe_unused]] constexpr char to_lower(char ch) noexcept
{
   return to_lower_table[uint8_t(ch)];
}

[[maybe_unused]] static bool is_string_uri(std::string_view Value)
{
   return not Value.rfind("string:", 0);
}

//********************************************************************************************************************
// Returns a lower-case copy of the input string. Operates on bytes; suitable for ASCII and Latin-1 strings.

[[maybe_unused]] inline std::string lowercase_copy(const std::string &Value)
{
   std::string result = Value;
   std::transform(result.begin(), result.end(), result.begin(), [](unsigned char Ch) { return char(std::tolower(Ch)); });
   return result;
}

//*********************************************************************************************************************
// Normalise newlines in a text resource to just LF (\n).

[[maybe_unused]] static std::string normalise_newlines(const std::string &Input)
{
   std::string output;
   output.reserve(Input.length());

   size_t index = 0;
   while (index < Input.length()) {
      if (char ch = Input[index]; ch IS '\r') {
         output.push_back('\n');
         if ((index + 1 < Input.length()) and (Input[index + 1] IS '\n')) index++;
      }
      else output.push_back(ch);
      index++;
   }

   return output;
}

using NODES = kt::vector<XTag *>;
