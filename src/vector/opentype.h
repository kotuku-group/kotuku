#pragma once

// Shared OpenType table access for the GPOS positioning and GSUB substitution readers.

#include <kotuku/main.h>
#include <charconv>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace ot_reader {

constexpr uint32_t tag(char A, char B, char C, char D) {
   return (uint32_t(uint8_t(A))<<24) | (uint32_t(uint8_t(B))<<16) | (uint32_t(uint8_t(C))<<8) | uint8_t(D);
}

constexpr uint32_t MAX_TABLE = 64 * 1024 * 1024;
constexpr uint32_t MAX_RECORDS = 1000000; // Total records visited during validation
constexpr uint32_t MAX_LOOKUPS = 1024;
constexpr uint32_t MAX_SUBTABLES = 4096;
constexpr uint32_t MAX_GLYPHS = 65536;

constexpr uint32_t SCRIPT_DEFAULT = tag('D','F','L','T');
constexpr uint32_t SCRIPT_LATIN = tag('l','a','t','n');
constexpr uint32_t SCRIPT_GREEK = tag('g','r','e','k');
constexpr uint32_t SCRIPT_CYRILLIC = tag('c','y','r','l');
constexpr uint32_t SUPPORTED_SCRIPTS[] = { SCRIPT_LATIN, SCRIPT_GREEK, SCRIPT_CYRILLIC };

constexpr uint32_t TAG_KERN = tag('k','e','r','n');
constexpr uint32_t TAG_MARK = tag('m','a','r','k');
constexpr uint16_t DELTA_VARIATION_INDEX = 0x8000;

// Lookup flags shared by GPOS and GSUB.

constexpr uint16_t LF_IGNORE_BASE_GLYPHS     = 0x0002;
constexpr uint16_t LF_IGNORE_LIGATURES       = 0x0004;
constexpr uint16_t LF_IGNORE_MARKS           = 0x0008;
constexpr uint16_t LF_USE_MARK_FILTERING_SET = 0x0010;
constexpr uint16_t LF_RESERVED               = 0x00e0;
constexpr uint16_t LF_MARK_ATTACHMENT_TYPE   = 0xff00;
constexpr uint16_t LF_SKIP_MASK = LF_IGNORE_BASE_GLYPHS | LF_IGNORE_LIGATURES | LF_IGNORE_MARKS |
   LF_USE_MARK_FILTERING_SET | LF_MARK_ATTACHMENT_TYPE;

// GDEF glyph classes.

constexpr uint16_t GLYPH_CLASS_BASE      = 1;
constexpr uint16_t GLYPH_CLASS_LIGATURE  = 2;
constexpr uint16_t GLYPH_CLASS_MARK      = 3;
constexpr uint16_t GLYPH_CLASS_COMPONENT = 4;

// Bounds-checked big-endian reader.  Any out-of-range read returns zero and sets the sticky 'bad' flag, so that a
// sequence of reads can be validated with a single check.

struct reader {
   const uint8_t *data;
   uint32_t size;
   mutable bool bad = false;

   reader(const std::vector<uint8_t> &Table) : data(Table.data()), size(uint32_t(Table.size())) { }

   bool has(uint64_t Offset, uint64_t Length) const {
      if ((Offset <= size) and (Length <= size - Offset)) return true;
      bad = true;
      return false;
   }

   uint16_t u16(uint64_t Offset) const {
      if (not has(Offset, 2)) return 0;
      return uint16_t((data[Offset]<<8) | data[Offset+1]);
   }

   int16_t s16(uint64_t Offset) const { return int16_t(u16(Offset)); }

   uint32_t u32(uint64_t Offset) const {
      if (not has(Offset, 4)) return 0;
      return (uint32_t(data[Offset])<<24) | (uint32_t(data[Offset+1])<<16) | (uint32_t(data[Offset+2])<<8) |
         uint32_t(data[Offset+3]);
   }
};

// Structural offsets must point beyond their parent's header, never back into it.  Shared child tables are valid.

inline uint32_t child(const reader &R, uint32_t Base, uint32_t Relative, uint32_t Header)
{
   const uint64_t offset = uint64_t(Base) + Relative;
   if ((Relative < Header) or (not R.has(offset, 2))) { R.bad = true; return 0; }
   return uint32_t(offset);
}

// GSUB and GPOS use the same layout header and lookup structure.  Each reader selects the lookups it needs and
// validates the resolved subtables according to its own lookup types.

struct layout_lists {
   uint32_t header, scripts, features, lookups;
   uint16_t script_count, feature_count, lookup_count;

   bool read(const reader &R) {
      if ((R.u16(0) != 1) or (R.u16(2) > 1)) return false;
      header = (R.u16(2) IS 1) ? 14 : 10;
      if (not R.has(0, header)) return false;
      scripts = child(R, 0, R.u16(4), header);
      features = child(R, 0, R.u16(6), header);
      lookups = child(R, 0, R.u16(8), header);
      script_count = R.u16(scripts);
      feature_count = R.u16(features);
      lookup_count = R.u16(lookups);
      return (not R.bad) and (lookup_count <= MAX_LOOKUPS) and R.has(scripts + 2, uint64_t(script_count) * 6) and
         R.has(features + 2, uint64_t(feature_count) * 6) and R.has(lookups + 2, uint64_t(lookup_count) * 2);
   }

   template<uint16_t Extension, uint16_t MaxType = Extension, class T, class Visitor>
   bool read_lookup(const reader &R, uint32_t Index, uint16_t MarkSetCount, uint32_t &Total, T &Lookup,
      Visitor Visit) const
   {
      if (Index >= lookup_count) return false;
      const auto offset = child(R, lookups, R.u16(lookups + 2 + Index * 2), 2 + uint32_t(lookup_count) * 2);
      const auto type = R.u16(offset), count = R.u16(offset + 4);
      Lookup.flags = R.u16(offset + 2);
      const bool filtered = Lookup.flags & LF_USE_MARK_FILTERING_SET;
      const uint32_t lookup_header = 6 + uint32_t(count) * 2 + (filtered ? 2 : 0);
      if (R.bad or (not type) or (type > MaxType) or (Lookup.flags & LF_RESERVED) or
          (not R.has(offset, lookup_header)) or ((Total += count) > MAX_SUBTABLES)) return false;
      if (filtered) {
         Lookup.mark_set = R.u16(offset + 6 + uint32_t(count) * 2);
         if (Lookup.mark_set >= MarkSetCount) return false;
      }

      uint16_t extension_type = 0;
      for (uint32_t i=0; i < count; i++) {
         auto sub = child(R, offset, R.u16(offset + 6 + i * 2), lookup_header);
         if (R.bad) return false;
         auto real_type = type;
         if (type IS Extension) {
            if ((R.u16(sub) != 1) or (not R.has(sub, 8))) return false;
            real_type = R.u16(sub + 2);
            if ((not real_type) or (real_type > MaxType) or (real_type IS Extension) or
                (extension_type and (extension_type != real_type))) return false;
            extension_type = real_type;
            sub = child(R, sub, R.u32(sub + 4), 8);
         }
         if (R.bad or (not Visit(real_type, sub))) return false;
      }
      return not R.bad;
   }
};

// Returns the coverage index of a glyph, or -1 if the glyph is not covered.

inline int coverage_index(const reader &R, uint32_t Offset, uint32_t Glyph)
{
   if (Glyph > 0xffff) return -1;
   const auto format = R.u16(Offset);
   const auto count = R.u16(Offset + 2);
   if (format IS 1) {
      int lo = 0, hi = int(count) - 1;
      while (lo <= hi) {
         const int mid = (lo + hi)>>1;
         const auto g = R.u16(Offset + 4 + uint32_t(mid) * 2);
         if (R.bad) return -1;
         if (g < Glyph) lo = mid + 1;
         else if (g > Glyph) hi = mid - 1;
         else return mid;
      }
   }
   else if (format IS 2) {
      int lo = 0, hi = int(count) - 1;
      while (lo <= hi) {
         const int mid = (lo + hi)>>1;
         const uint32_t rec = Offset + 4 + uint32_t(mid) * 6;
         const auto start = R.u16(rec), end = R.u16(rec + 2);
         if (R.bad) return -1;
         if (end < Glyph) lo = mid + 1;
         else if (start > Glyph) hi = mid - 1;
         else return int(R.u16(rec + 4)) + int(Glyph - start);
      }
   }
   return -1;
}

inline bool validate_coverage(const reader &R, uint32_t Offset)
{
   const auto format = R.u16(Offset);
   const auto count = R.u16(Offset + 2);
   if (format IS 1) return R.has(Offset + 4, uint64_t(count) * 2);
   else if (format IS 2) return R.has(Offset + 4, uint64_t(count) * 6);
   else return false;
}

// Require ordered, disjoint ranges with consecutive indices.  Return the glyph count or -1 on failure.

inline int coverage_size(const reader &R, uint32_t Offset, uint32_t GlyphCount, uint32_t &Budget)
{
   const auto format = R.u16(Offset), count = R.u16(Offset + 2);
   if ((count > Budget) or (not validate_coverage(R, Offset))) return -1;
   Budget -= count;
   int last = -1, total = 0;
   for (uint32_t i=0; i < count; i++) {
      if (format IS 1) {
         const auto glyph = R.u16(Offset + 4 + i * 2);
         if ((glyph <= last) or (glyph >= GlyphCount)) return -1;
         last = glyph;
         total++;
      }
      else {
         const auto rec = Offset + 4 + i * 6;
         const auto first = R.u16(rec), end = R.u16(rec + 2);
         if ((first <= last) or (end < first) or (end >= GlyphCount) or (R.u16(rec + 4) != total)) return -1;
         last = end;
         total += end - first + 1;
      }
   }
   return R.bad ? -1 : total;
}

// Returns the class of a glyph.  Glyphs that the ClassDef does not list are in class zero.

inline uint16_t glyph_class(const reader &R, uint32_t Offset, uint32_t Glyph)
{
   if (Glyph > 0xffff) return 0;
   const auto format = R.u16(Offset);
   if (format IS 1) {
      const auto start = R.u16(Offset + 2);
      const auto count = R.u16(Offset + 4);
      if ((Glyph >= start) and (Glyph < uint32_t(start) + count)) return R.u16(Offset + 6 + (Glyph - start) * 2);
   }
   else if (format IS 2) {
      int lo = 0, hi = int(R.u16(Offset + 2)) - 1;
      while (lo <= hi) {
         const int mid = (lo + hi)>>1;
         const uint32_t rec = Offset + 4 + uint32_t(mid) * 6;
         const auto start = R.u16(rec), end = R.u16(rec + 2);
         if (R.bad) return 0;
         if (end < Glyph) lo = mid + 1;
         else if (start > Glyph) hi = mid - 1;
         else return R.u16(rec + 4);
      }
   }
   return 0;
}

inline bool validate_class_def(const reader &R, uint32_t Offset)
{
   const auto format = R.u16(Offset);
   if (format IS 1) return R.has(Offset + 6, uint64_t(R.u16(Offset + 4)) * 2);
   else if (format IS 2) return R.has(Offset + 4, uint64_t(R.u16(Offset + 2)) * 6);
   else return false;
}

inline bool valid_classes(const reader &R, uint32_t Offset, uint32_t GlyphCount, uint32_t Maximum, uint32_t &Budget)
{
   if (not validate_class_def(R, Offset)) return false;
   const auto format = R.u16(Offset);
   const auto count = R.u16(Offset + ((format IS 1) ? 4 : 2));
   if (count > Budget) return false;
   Budget -= count;
   if ((format IS 1) and (uint32_t(R.u16(Offset + 2)) + count > GlyphCount)) return false;
   int last = -1;
   for (uint32_t i=0; i < count; i++) {
      uint16_t cls;
      if (format IS 1) cls = R.u16(Offset + 6 + i * 2);
      else {
         const auto rec = Offset + 4 + i * 6;
         const auto first = R.u16(rec), end = R.u16(rec + 2);
         if ((first <= last) or (end < first) or (end >= GlyphCount)) return false;
         last = end;
         cls = R.u16(rec + 4);
      }
      if (cls > Maximum) return false;
   }
   return not R.bad;
}

// GSUB and GPOS share immutable GDEF data and validated offsets.  Only GPOS interprets the ItemVariationStore.

struct glyph_definitions {
   std::vector<uint8_t> data;
   uint32_t glyph_count = 0;
   uint32_t glyph_classes = 0;
   uint32_t mark_classes = 0;
   uint32_t mark_sets = 0;
   uint16_t mark_set_count = 0;
   uint32_t var_store = 0;
};

using shared_gdef = std::shared_ptr<const glyph_definitions>;

// Missing GDEF is valid.  A null result indicates malformed definitions.

inline shared_gdef read_gdef(std::vector<uint8_t> Data, uint32_t GlyphCount = MAX_GLYPHS)
{
   if ((Data.size() > MAX_TABLE) or (not GlyphCount) or (GlyphCount > MAX_GLYPHS)) return {};
   auto def = std::make_shared<glyph_definitions>();
   def->data = std::move(Data);
   def->glyph_count = GlyphCount;
   if (def->data.empty()) return def;

   const reader r(def->data);
   const auto minor = r.u16(2);
   if ((r.u16(0) != 1) or ((minor != 0) and (minor != 2) and (minor != 3))) return {};
   const uint32_t header = (minor IS 3) ? 18 : ((minor IS 2) ? 14 : 12);
   if (not r.has(0, header)) return {};

   uint32_t budget = MAX_RECORDS;
   if (const auto offset = r.u16(4)) {
      def->glyph_classes = child(r, 0, offset, header);
      if (not valid_classes(r, def->glyph_classes, GlyphCount, GLYPH_CLASS_COMPONENT, budget)) return {};
   }

   if (const auto offset = r.u16(10)) {
      def->mark_classes = child(r, 0, offset, header);
      if (not valid_classes(r, def->mark_classes, GlyphCount, 255, budget)) return {};
   }

   if ((minor >= 2) and r.u16(12)) {
      const auto sets = child(r, 0, r.u16(12), header);
      const auto count = r.u16(sets + 2);
      if ((r.u16(sets) != 1) or (not r.has(sets + 4, uint64_t(count) * 4))) return {};
      for (uint32_t i=0; i < count; i++) {
         const auto coverage = child(r, sets, r.u32(sets + 4 + i * 4), 4 + uint32_t(count) * 4);
         if (coverage_size(r, coverage, GlyphCount, budget) < 0) return {};
      }
      def->mark_sets = sets;
      def->mark_set_count = count;
   }

   if (minor IS 3) def->var_store = r.u32(14);
   if (r.bad) return {};
   return def;
}

// Reads a setting from the canonical MergeStyle feature string.  Missing features are deliberately opt-in.

inline std::optional<uint32_t> feature_value(std::string_view Features, uint32_t Tag)
{
   while (not Features.empty()) {
      const auto comma = Features.find(',');
      auto item = Features.substr(0, comma);
      while ((not item.empty()) and (item.front() IS ' ')) item.remove_prefix(1);
      if ((item.size() >= 6) and (tag(item[0], item[1], item[2], item[3]) IS Tag) and (item[4] IS ' ')) {
         item.remove_prefix(5);
         uint32_t value = 0;
         const auto result = std::from_chars(item.data(), item.data() + item.size(), value);
         if ((result.ec IS std::errc()) and (result.ptr IS item.data() + item.size())) return value;
         return std::nullopt;
      }
      if (comma IS std::string_view::npos) break;
      Features.remove_prefix(comma + 1);
   }
   return std::nullopt;
}

// Returns true if a lookup with the given flags ignores the glyph.  Mark filtering sets take precedence over the mark
// attachment type.

inline bool skip_glyph(const glyph_definitions &Def, uint16_t Flags, uint16_t MarkSet, uint32_t Glyph)
{
   if ((not Def.glyph_classes) or (not (Flags & LF_SKIP_MASK))) return false;

   const reader r(Def.data);
   const auto cls = glyph_class(r, Def.glyph_classes, Glyph);
   if ((cls IS GLYPH_CLASS_BASE) and (Flags & LF_IGNORE_BASE_GLYPHS)) return true;
   if ((cls IS GLYPH_CLASS_LIGATURE) and (Flags & LF_IGNORE_LIGATURES)) return true;
   if (cls IS GLYPH_CLASS_MARK) {
      if (Flags & LF_IGNORE_MARKS) return true;
      if (Flags & LF_USE_MARK_FILTERING_SET) {
         if (MarkSet >= Def.mark_set_count) return true;
         const auto coverage = Def.mark_sets + r.u32(Def.mark_sets + 4 + uint32_t(MarkSet) * 4);
         return coverage_index(r, coverage, Glyph) < 0;
      }
      if (auto type = (Flags & LF_MARK_ATTACHMENT_TYPE)>>8) {
         return (not Def.mark_classes) or (glyph_class(r, Def.mark_classes, Glyph) != type);
      }
   }
   return false;
}

} // namespace ot_reader
