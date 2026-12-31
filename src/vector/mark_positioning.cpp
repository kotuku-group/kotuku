// MarkToBase positioning shares the face's GPOS/GDEF storage and variation resolver with pair kerning.

#include "kerning.h"
#include "text_shaping.h"

#include <algorithm>

namespace {

using namespace ot_reader;

bool consume(uint32_t &Budget, uint64_t Count = 1)
{
   if (Count > Budget) return false;
   Budget -= uint32_t(Count);
   return true;
}

bool anchor(const reader &R, uint32_t Offset, uint32_t &Budget)
{
   if (not consume(Budget)) return false;
   const auto format = R.u16(Offset);
   if ((format < 1) or (format > 3) or (not R.has(Offset, (format IS 1) ? 6 : (format IS 2) ? 8 : 10))) {
      return false;
   }
   if (format != 3) return true;
   for (auto field : { 6u, 8u }) {
      if (const auto relative = R.u16(Offset + field)) {
         const auto device = child(R, Offset, relative, 10);
         if (not R.has(device, 6)) return false;
         const auto type = R.u16(device + 4);
         if (type IS DELTA_VARIATION_INDEX) continue; // VariationIndex; unknown indices resolve to zero
         if ((type < 1) or (type > 3)) return false;
         const auto first = R.u16(device), last = R.u16(device + 2);
         if (last < first) return false;
         const uint32_t per_word = 16u >> type;
         const uint32_t words = (uint32_t(last) - first + per_word) / per_word;
         if (not R.has(uint64_t(device) + 6, uint64_t(words) * 2)) return false;
      }
   }
   return not R.bad;
}

} // namespace

//********************************************************************************************************************

bool gpos_kerning::validate_mark(const reader &R, uint32_t Offset, uint32_t &Budget) const
{
   if ((R.u16(Offset) != 1) or (not R.has(Offset, 12))) return false;
   const auto classes = R.u16(Offset + 6);
   if (not classes) return false;
   const auto marks = child(R, Offset, R.u16(Offset + 8), 12);
   const auto bases = child(R, Offset, R.u16(Offset + 10), 12);
   const auto mark_count = R.u16(marks), base_count = R.u16(bases);
   const uint64_t base_records = uint64_t(base_count) * classes;
   if (R.bad or (not consume(Budget, mark_count)) or (not consume(Budget, base_records)) or
       (not R.has(uint64_t(marks) + 2, uint64_t(mark_count) * 4)) or
       (not R.has(uint64_t(bases) + 2, base_records * 2))) return false;
   const auto mark_coverage = child(R, Offset, R.u16(Offset + 2), 12);
   const auto base_coverage = child(R, Offset, R.u16(Offset + 4), 12);
   if ((coverage_size(R, mark_coverage, gdef->glyph_count, Budget) != mark_count) or
       (coverage_size(R, base_coverage, gdef->glyph_count, Budget) != base_count)) return false;
   for (uint32_t i=0; i < mark_count; i++) {
      const auto rec = marks + 2 + i * 4;
      if ((R.u16(rec) >= classes) or
          (not anchor(R, child(R, marks, R.u16(rec + 2), 2 + uint32_t(mark_count) * 4), Budget))) return false;
   }
   for (uint32_t i=0; i < base_records; i++) {
      if (const auto relative = R.u16(bases + 2 + i * 2)) {
         if (not anchor(R, child(R, bases, relative, 2 + uint32_t(base_records) * 2), Budget)) return false;
      }
   }
   return not R.bad;
}

//********************************************************************************************************************
// Anchor formats 1/2 use design coordinates.  As with pair positioning, pixel Device corrections are ignored;
// format 3 VariationIndex corrections follow the selected variable instance.

double gpos_kerning::anchor_component(uint32_t Anchor, bool Vertical, instance &Instance) const
{
   const reader r(gpos);
   double value = r.s16(Anchor + (Vertical ? 4 : 2));
   if (r.u16(Anchor) IS 3) {
      if (const auto relative = r.u16(Anchor + (Vertical ? 8 : 6))) {
         value += device_delta(Anchor + relative, Instance);
      }
   }
   return value;
}

//********************************************************************************************************************

void gpos_kerning::position_marks(std::span<shaped_glyph> Glyphs, uint32_t Script, instance &Instance) const
{
   auto selected = mark_lookups.find(Script);
   if (selected IS mark_lookups.end()) selected = mark_lookups.find(ot_reader::SCRIPT_DEFAULT);
   if ((selected IS mark_lookups.end()) or selected->second.empty() or Glyphs.empty()) return;
   const reader r(gpos), def(gdef->data);
   const auto glyph_class_def = gdef->glyph_classes;
   uint32_t budget = uint32_t(std::min(size_t(4000000), size_t(4096) + Glyphs.size() * 128));

   // Without GDEF, recognise marks across all selected lookups before finding bases.  A mark covered only by a
   // later lookup must not replace the base of another mark in an earlier lookup.

   std::vector<bool> covered_marks;
   if (not glyph_class_def) {
      covered_marks.resize(Glyphs.size());
      for (size_t i=0; i < Glyphs.size(); i++) {
         if (Glyphs[i].glyph IS shaped_glyph::INVISIBLE) continue;
         for (const auto &entry : selected->second) {
            for (auto sub : entry.subtables) {
               if (not consume(budget)) return;
               if (coverage_index(r, sub + r.u16(sub + 2), Glyphs[i].glyph) >= 0) {
                  covered_marks[i] = true;
                  break;
               }
            }
            if (covered_marks[i]) break;
         }
      }
   }

   for (const auto &entry : selected->second) {
      size_t base = Glyphs.size();
      for (size_t i=0; i < Glyphs.size(); i++) {
         if (not consume(budget)) break;
         auto &glyph = Glyphs[i];
         if (glyph.glyph IS shaped_glyph::INVISIBLE) continue;
         if ((glyph.unicode IS '\n') or (glyph.unicode IS '\r') or (glyph.unicode IS '\t')) {
            base = Glyphs.size();
            continue;
         }
         const auto cls = glyph_class_def ? glyph_class(def, glyph_class_def, glyph.glyph) : 0;
         bool mark = (cls IS GLYPH_CLASS_MARK) or ((not glyph_class_def) and covered_marks[i]) or
            (glyph.attachment != shaped_glyph::INVISIBLE);
         for (auto sub : entry.subtables) {
            if (not consume(budget)) break;
            const auto index = coverage_index(r, sub + r.u16(sub + 2), glyph.glyph);
            if (index < 0) continue;
            mark = true; // Coverage also recognises marks in fonts without GDEF classes
            if ((base IS Glyphs.size()) or skip_glyph(entry, glyph.glyph) or
                skip_glyph(entry, Glyphs[base].glyph)) continue;
            const auto base_index = coverage_index(r, sub + r.u16(sub + 4), Glyphs[base].glyph);
            if (base_index < 0) continue;
            const auto marks = sub + r.u16(sub + 8), bases = sub + r.u16(sub + 10);
            const auto rec = marks + 2 + uint32_t(index) * 4;
            const auto mark_anchor = marks + r.u16(rec + 2);
            const auto base_relative = r.u16(bases + 2 +
               (uint32_t(base_index) * r.u16(sub + 6) + r.u16(rec)) * 2);
            if (not base_relative) continue;
            const auto base_anchor = bases + base_relative;
            glyph.attachment = uint32_t(base);
            glyph.mark_x = anchor_component(base_anchor, false, Instance) -
               anchor_component(mark_anchor, false, Instance);
            glyph.mark_y = anchor_component(base_anchor, true, Instance) -
               anchor_component(mark_anchor, true, Instance);
            break; // First matching subtable; later lookups may replace this attachment
         }
         if (not mark) base = (cls IS GLYPH_CLASS_LIGATURE) ? Glyphs.size() : i;
      }
      if (not budget) break;
   }

   // Merge attachment ranges into source clusters in linear time.  This preserves all source counts and keeps
   // both direct combining sequences and GSUB decompositions intact under spacing and anywhere wrapping.

   std::vector<size_t> owners(Glyphs.size()), ends(Glyphs.size());
   size_t owner = 0;
   for (size_t i=0; i < Glyphs.size(); i++) {
      if (i and (Glyphs[i].cluster != Glyphs[i - 1].cluster)) owner = i;
      owners[i] = owner;
      ends[owner] = i + 1;
   }
   for (size_t i=0; i < Glyphs.size(); i++) {
      if (Glyphs[i].attachment < i) {
         auto &end = ends[owners[Glyphs[i].attachment]];
         end = std::max(end, i + 1);
      }
   }
   for (size_t start=0; start < Glyphs.size();) {
      size_t end = ends[start];
      uint32_t count = 0;
      for (size_t i=start; i < end; i++) {
         end = std::max(end, ends[owners[i]]);
         count += Glyphs[i].codepoints;
         Glyphs[i].cluster = Glyphs[start].cluster;
         Glyphs[i].codepoints = 0;
      }
      Glyphs[start].codepoints = count;
      start = end;
   }
}
