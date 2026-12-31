// GPOS pair kerning reader.  See kerning.h for an overview.
//
// References: OpenType specification, chapters 'GPOS', 'GDEF', 'OpenType Layout Common Table Formats' and
// 'OpenType Font Variations Common Table Formats'.

#include "kerning.h"
#include <algorithm>
#include <bit>
#include <bitset>
#include <iterator>

using ot_reader::reader;
using ot_reader::coverage_index;
using ot_reader::glyph_class;
using ot_reader::validate_class_def;

namespace {

constexpr uint16_t LOOKUP_PAIR_POS  = 2;
constexpr uint16_t LOOKUP_MARK_BASE = 4;
constexpr uint16_t LOOKUP_EXTENSION = 9;

constexpr uint16_t VF_X_PLACEMENT  = 0x0001;
constexpr uint16_t VF_X_PLA_DEVICE = 0x0010;
constexpr uint16_t VF_X_ADVANCE    = 0x0004;
constexpr uint16_t VF_X_ADV_DEVICE = 0x0040;

// The size of a ValueRecord in bytes.  Each bit of the ValueFormat adds one 16-bit field.

inline uint32_t value_size(uint16_t Format) { return uint32_t(std::popcount(uint16_t(Format & 0xff))) * 2; }

// Device and VariationIndex tables have the same 6-byte header.

bool validate_value(const reader &R, uint32_t Base, uint32_t Record, uint16_t Format)
{
   if (not R.has(Record, value_size(Format))) return false;
   for (auto bit : { VF_X_PLA_DEVICE, VF_X_ADV_DEVICE }) {
      if (not (Format & bit)) continue;
      const auto device = R.u16(Record + uint32_t(std::popcount(uint16_t(Format & (bit - 1)))) * 2);
      if (device and not R.has(uint64_t(Base) + device, 6)) return false;
   }
   return true;
}

bool validate_pair(const reader &R, uint32_t Sub, uint32_t GlyphCount, uint32_t &Budget)
{
   const auto format = R.u16(Sub);
   if ((format != 1) and (format != 2)) return false;
   const auto vf1 = R.u16(Sub + 4);
   const auto vf2 = R.u16(Sub + 6);
   const uint16_t set_count = (format IS 1) ? R.u16(Sub + 8) : 0;
   const uint32_t header = (format IS 1) ? 10 + uint32_t(set_count) * 2 : 16;
   const auto coverage = child(R, Sub, R.u16(Sub + 2), header);
   const auto covered = coverage_size(R, coverage, GlyphCount, Budget);
   if (covered < 0) return false;
   const uint32_t record_size = value_size(vf1) + value_size(vf2);

   if (format IS 1) {
      if ((covered != set_count) or (not R.has(Sub, header))) return false;
      for (uint32_t p=0; p < set_count; p++) {
         const auto set = child(R, Sub, R.u16(Sub + 10 + p * 2), header);
         const auto pair_count = R.u16(set);
         if (R.bad or (not R.has(uint64_t(set) + 2, uint64_t(pair_count) * (2 + record_size)))) return false;
         for (uint32_t v=0; v < pair_count; v++) {
            const uint32_t rec = set + 2 + v * (2 + record_size);
            if (not validate_value(R, set, rec + 2, vf1)) return false;
            if (not validate_value(R, set, rec + 2 + value_size(vf1), vf2)) return false;
         }
      }
   }
   else {
      const auto class_def1 = child(R, Sub, R.u16(Sub + 8), header);
      const auto class_def2 = child(R, Sub, R.u16(Sub + 10), header);
      const auto class1_count = R.u16(Sub + 12);
      const auto class2_count = R.u16(Sub + 14);
      if (R.bad or (not validate_class_def(R, class_def1)) or (not validate_class_def(R, class_def2))) return false;
      const uint64_t records = uint64_t(class1_count) * class2_count;
      if (not R.has(uint64_t(Sub) + 16, records * record_size)) return false;
      if ((vf1 | vf2) & (VF_X_PLA_DEVICE | VF_X_ADV_DEVICE)) {
         for (uint32_t v=0; v < records; v++) {
            const uint32_t rec = Sub + 16 + v * record_size;
            if (not validate_value(R, Sub, rec, vf1)) return false;
            if (not validate_value(R, Sub, rec + value_size(vf1), vf2)) return false;
         }
      }
   }

   return not R.bad;
}

// Select a feature from the default LangSys.  A bit per lookup removes duplicates and preserves LookupList order.

bool select_feature(const reader &R, const ot_reader::layout_lists &Lists, uint32_t Lang, uint32_t Tag,
   std::bitset<ot_reader::MAX_LOOKUPS> &Selected, uint32_t &Budget)
{
   const auto count = R.u16(Lang + 4);
   if ((R.u16(Lang) != 0) or (not R.has(Lang, 6 + uint64_t(count) * 2))) return false;

   auto add_feature = [&](uint16_t Index) {
      if (Index >= Lists.feature_count) return false;
      const auto rec = Lists.features + 2 + uint32_t(Index) * 6;
      if (R.u32(rec) != Tag) return true;
      const auto feature = child(R, Lists.features, R.u16(rec + 4), 2 + uint32_t(Lists.feature_count) * 6);
      const auto size = R.u16(feature + 2);
      if (R.bad or (size > Budget) or (not R.has(feature, 4 + uint64_t(size) * 2))) return false;
      Budget -= size;
      for (uint32_t i=0; i < size; i++) {
         const auto index = R.u16(feature + 4 + i * 2);
         if (index >= Lists.lookup_count) return false;
         Selected[index] = true;
      }
      return true;
   };

   if (const auto required = R.u16(Lang + 2); (required != 0xffff) and (not add_feature(required))) return false;
   for (uint32_t i=0; i < count; i++) {
      if (not add_feature(R.u16(Lang + 6 + i * 2))) return false;
   }
   return not R.bad;
}

} // namespace

//********************************************************************************************************************

bool gpos_kerning::load(std::vector<uint8_t> GPOS, std::vector<uint8_t> GDEF)
{
   return load_with_gdef(std::move(GPOS), ot_reader::read_gdef(std::move(GDEF)));
}

//********************************************************************************************************************

bool gpos_kerning::load_with_gdef(std::vector<uint8_t> GPOS, ot_reader::shared_gdef GDEF)
{
   gpos = std::move(GPOS);
   gdef = std::move(GDEF);
   lookups.clear();
   mark_lookups.clear();
   region_count = 0;

   if ((gpos.size() > ot_reader::MAX_TABLE) or (not gdef) or (not parse_lookups()) or
       (not enabled() and not marks_enabled()) or (not validate_var_store())) {
      lookups.clear();
      mark_lookups.clear();
      gpos.clear();
      gdef.reset();
      return false;
   }
   return true;
}

//********************************************************************************************************************
// Kerning prefers the Latin default language system and falls back to DFLT.  Marks retain each supported script's
// default language system, including an empty one that prevents DFLT fallback.

bool gpos_kerning::parse_lookups()
{
   using namespace ot_reader;

   const reader r(gpos);
   layout_lists lists;
   if (not lists.read(r)) return false;

   std::map<uint32_t, uint32_t> languages;
   for (uint32_t i=0; i < lists.script_count; i++) {
      const auto rec = lists.scripts + 2 + i * 6;
      const auto script_tag = r.u32(rec);
      if ((script_tag != SCRIPT_DEFAULT) and
          (std::ranges::find(SUPPORTED_SCRIPTS, script_tag) IS std::end(SUPPORTED_SCRIPTS))) continue;
      const auto script = child(r, lists.scripts, r.u16(rec + 4), 2 + uint32_t(lists.script_count) * 6);
      const uint32_t header = 4 + uint32_t(r.u16(script + 2)) * 6;
      if (r.bad or (not r.has(script, header)) or languages.contains(script_tag)) return false;
      if (const auto offset = r.u16(script)) languages[script_tag] = child(r, script, offset, header);
   }
   if (r.bad) return false;

   uint32_t budget = MAX_RECORDS, total = 0;
   auto collect = [&](uint32_t Lang, uint32_t Tag, uint16_t Type, std::vector<lookup> &Entries) {
      std::bitset<MAX_LOOKUPS> selected;
      if (not select_feature(r, lists, Lang, Tag, selected, budget)) return false;
      for (uint32_t i=0; i < lists.lookup_count; i++) {
         if (not selected[i]) continue;
         lookup entry;
         auto visit = [&](uint16_t RealType, uint32_t Sub) {
            if (RealType != Type) return true;
            if (Type IS LOOKUP_PAIR_POS) {
               if (not validate_pair(r, Sub, gdef->glyph_count, budget)) return false;
            }
            else if (not validate_mark(r, Sub, budget)) return false;
            entry.subtables.push_back(Sub);
            return true;
         };
         if (not lists.read_lookup<LOOKUP_EXTENSION>(r, i, gdef->mark_set_count, total, entry, visit)) return false;
         if (not entry.subtables.empty()) Entries.push_back(std::move(entry));
      }
      return true;
   };

   auto kern = languages.find(SCRIPT_LATIN);
   if (kern IS languages.end()) kern = languages.find(SCRIPT_DEFAULT);
   if ((kern != languages.end()) and (not collect(kern->second, TAG_KERN, LOOKUP_PAIR_POS, lookups))) return false;

   // Pair and mark validation have independent work limits.

   budget = MAX_RECORDS;
   total = 0;
   for (const auto &[script, lang] : languages) {
      if (not collect(lang, TAG_MARK, LOOKUP_MARK_BASE, mark_lookups[script])) return false;
   }
   return not r.bad;
}

//********************************************************************************************************************
// Validate the optional GDEF ItemVariationStore used by both pair adjustments and mark anchors.

bool gpos_kerning::validate_var_store()
{
   const auto var_store = gdef->var_store;
   if (not var_store) return true;
   const reader r(gdef->data);
   if (r.u16(var_store) != 1) return false;
   const uint64_t region_list = uint64_t(var_store) + r.u32(var_store + 2);
   const auto data_count = r.u16(var_store + 6);
   if (r.bad or (region_list > 0xffffffff)) return false;

   const auto axis_count = r.u16(region_list);
   region_count = r.u16(region_list + 2);
   if (not r.has(region_list + 4, uint64_t(axis_count) * region_count * 6)) return false;

   for (uint32_t d=0; d < data_count; d++) {
      const uint64_t data = uint64_t(var_store) + r.u32(var_store + 8 + d * 4);
      if (data > 0xffffffff) return false;
      const auto item_count = r.u16(data);
      const auto word_delta_count = r.u16(data + 2);
      const auto index_count = r.u16(data + 4);
      const uint32_t word_count = word_delta_count & 0x7fff;
      const bool long_words = word_delta_count & 0x8000;
      if (word_count > index_count) return false;
      for (uint32_t i=0; i < index_count; i++) {
         if (r.u16(data + 6 + i * 2) >= region_count) return false;
      }
      const uint64_t row = word_count * (long_words ? 4 : 2) + (index_count - word_count) * (long_words ? 2 : 1);
      if (not r.has(data + 6 + uint64_t(index_count) * 2, row * item_count)) return false;
   }

   return not r.bad;
}

//********************************************************************************************************************
// Returns true if the lookup flags exclude a glyph from matching.

bool gpos_kerning::skip_glyph(const lookup &Lookup, uint32_t Glyph) const
{
   return ot_reader::skip_glyph(*gdef, Lookup.flags, Lookup.mark_set, Glyph);
}

//********************************************************************************************************************
// Region scalars follow the ItemVariationStore algorithm in the OpenType specification.

float gpos_kerning::region_scalar(uint16_t Region, instance &Instance) const
{
   if (Instance.scalars.empty()) Instance.scalars.assign(region_count, -1.0f);
   if (Region >= Instance.scalars.size()) return 0;
   if (Instance.scalars[Region] >= 0) return Instance.scalars[Region];

   const reader r(gdef->data);
   const auto var_store = gdef->var_store;
   const uint32_t region_list = var_store + r.u32(var_store + 2);
   const auto axis_count = r.u16(region_list);
   float scalar = 1.0f;
   for (uint32_t a=0; (a < axis_count) and (scalar > 0); a++) {
      const uint32_t rec = region_list + 4 + (uint32_t(Region) * axis_count + a) * 6;
      const int start = r.s16(rec), peak = r.s16(rec + 2), end = r.s16(rec + 4);
      const int coord = (a < Instance.coords.size()) ? Instance.coords[a] : 0;

      if ((start > peak) or (peak > end)) continue; // Invalid axis ranges are ignored
      if ((start < 0) and (end > 0) and (peak != 0)) continue;
      if ((peak IS 0) or (coord IS peak)) continue;
      if ((coord <= start) or (end <= coord)) scalar = 0;
      else if (coord < peak) scalar *= float(coord - start) / float(peak - start);
      else scalar *= float(end - coord) / float(end - peak);
   }

   if (r.bad) scalar = 0;
   Instance.scalars[Region] = scalar;
   return scalar;
}

//********************************************************************************************************************
// Resolves a VariationIndex to a delta in font units for the instance.  Unknown indices (including the 0xffff/0xffff
// 'no variation' index) resolve to zero.

float gpos_kerning::variation_delta(uint16_t Outer, uint16_t Inner, instance &Instance) const
{
   const auto var_store = gdef->var_store;
   if ((not var_store) or (not Instance.variable)) return 0;

   const uint32_t key = (uint32_t(Outer)<<16) | Inner;
   if (auto it = Instance.deltas.find(key); it != Instance.deltas.end()) return it->second;

   const reader r(gdef->data);
   float delta = 0;
   if (Outer < r.u16(var_store + 6)) {
      const uint32_t data = var_store + r.u32(var_store + 8 + uint32_t(Outer) * 4);
      const auto item_count = r.u16(data);
      const auto word_delta_count = r.u16(data + 2);
      const auto index_count = r.u16(data + 4);
      const uint32_t word_count = word_delta_count & 0x7fff;
      const bool long_words = word_delta_count & 0x8000;
      if (Inner < item_count) {
         const uint32_t row_size = word_count * (long_words ? 4 : 2) +
            (index_count - word_count) * (long_words ? 2 : 1);
         uint32_t pos = data + 6 + uint32_t(index_count) * 2 + uint32_t(Inner) * row_size;
         for (uint32_t i=0; i < index_count; i++) {
            int value;
            if (i < word_count) {
               if (long_words) { value = int32_t(r.u32(pos)); pos += 4; }
               else { value = r.s16(pos); pos += 2; }
            }
            else if (long_words) { value = r.s16(pos); pos += 2; }
            else { value = r.has(pos, 1) ? int8_t(r.data[pos]) : 0; pos += 1; }

            if (value) delta += float(value) * region_scalar(r.u16(data + 6 + i * 2), Instance);
         }
      }
   }

   if (r.bad) delta = 0;
   Instance.deltas[key] = delta;
   return delta;
}

//********************************************************************************************************************
// Only VariationIndex records supply design-space deltas.  Ignore pixel Device corrections.

float gpos_kerning::device_delta(uint32_t Device, instance &Instance) const
{
   const reader r(gpos);
   if (r.u16(Device + 4) != ot_reader::DELTA_VARIATION_INDEX) return 0;
   return variation_delta(r.u16(Device), r.u16(Device + 2), Instance);
}

//********************************************************************************************************************
// Reads a horizontal placement or advance component, including its variation delta.
// Device offsets are relative to the PairSet (format 1) or PairPos subtable (format 2).

double gpos_kerning::value_component(uint32_t Base, uint32_t Record, uint16_t Format, uint16_t Bit,
   instance &Instance) const
{
   const reader r(gpos);
   double value = 0;
   if (Format & Bit) value = r.s16(Record + uint32_t(std::popcount(uint16_t(Format & (Bit - 1)))) * 2);
   const uint16_t device_bit = Bit << 4;
   if ((Format & device_bit) and Instance.variable) {
      if (auto device = r.u16(Record + uint32_t(std::popcount(uint16_t(Format & (device_bit - 1)))) * 2)) {
         value += device_delta(Base + device, Instance);
      }
   }
   return r.bad ? 0 : value;
}

//********************************************************************************************************************
// Returns true if the subtable applies to the pair, with the advance adjustment in Value.  As in OpenType layout
// engines, a format 1 subtable applies only if it lists the pair, while a format 2 subtable applies to any pair whose
// first glyph it covers, even if the class pair has no adjustment.

bool gpos_kerning::apply_subtable(uint32_t Offset, uint32_t First, uint32_t Second, instance &Instance,
   adjustment &Value) const
{
   const reader r(gpos);
   const int index = coverage_index(r, Offset + r.u16(Offset + 2), First);
   if (index < 0) return false;

   const auto format = r.u16(Offset);
   const auto vf1 = r.u16(Offset + 4);
   const auto vf2 = r.u16(Offset + 6);
   const uint32_t size1 = value_size(vf1);
   const uint32_t record_size = size1 + value_size(vf2);

   if (format IS 1) {
      if (index >= r.u16(Offset + 8)) return false;
      const uint32_t set = Offset + r.u16(Offset + 10 + uint32_t(index) * 2);
      int lo = 0, hi = int(r.u16(set)) - 1;
      while (lo <= hi) {
         const int mid = (lo + hi)>>1;
         const uint32_t rec = set + 2 + uint32_t(mid) * (2 + record_size);
         const auto glyph = r.u16(rec);
         if (r.bad) return false;
         if (glyph < Second) lo = mid + 1;
         else if (glyph > Second) hi = mid - 1;
         else {
            Value = { value_component(set, rec + 2, vf1, VF_X_ADVANCE, Instance),
               value_component(set, rec + 2 + size1, vf2, VF_X_ADVANCE, Instance),
               value_component(set, rec + 2, vf1, VF_X_PLACEMENT, Instance),
               value_component(set, rec + 2 + size1, vf2, VF_X_PLACEMENT, Instance) };
            return true;
         }
      }
      return false;
   }
   else if (format IS 2) {
      const auto class1 = glyph_class(r, Offset + r.u16(Offset + 8), First);
      const auto class2 = glyph_class(r, Offset + r.u16(Offset + 10), Second);
      const auto class1_count = r.u16(Offset + 12);
      const auto class2_count = r.u16(Offset + 14);
      if ((class1 >= class1_count) or (class2 >= class2_count) or r.bad) return false;
      const uint32_t rec = Offset + 16 + (uint32_t(class1) * class2_count + class2) * record_size;
      Value = { value_component(Offset, rec, vf1, VF_X_ADVANCE, Instance),
         value_component(Offset, rec + size1, vf2, VF_X_ADVANCE, Instance),
         value_component(Offset, rec, vf1, VF_X_PLACEMENT, Instance),
         value_component(Offset, rec + size1, vf2, VF_X_PLACEMENT, Instance) };
      return true;
   }
   return false;
}

//********************************************************************************************************************

// Computes a pair that is not in the instance cache, and stores the result.

gpos_kerning::adjustment gpos_kerning::compute_pair(uint32_t Key, instance &Instance) const
{
   if (lookups.empty()) return {};

   using inst = instance;
   if (Instance.pairs.empty()) Instance.pairs.resize(size_t(1)<<inst::PAIR_CACHE_BITS);

   const uint32_t first = Key>>16, second = Key & 0xffff;
   adjustment total;
   for (auto &lk : lookups) {
      if (skip_glyph(lk, first) or skip_glyph(lk, second)) continue;
      for (auto sub : lk.subtables) {
         adjustment value;
         if (apply_subtable(sub, first, second, Instance, value)) {
            total.first_advance += value.first_advance;
            total.second_advance += value.second_advance;
            total.first_placement += value.first_placement;
            total.second_placement += value.second_placement;
            break; // Only the first applicable subtable of a lookup is used
         }
      }
   }

   if (Key != inst::EMPTY_PAIR) Instance.pairs[(Key * 2654435761u)>>(32 - inst::PAIR_CACHE_BITS)] = { Key, total };
   return total;
}
