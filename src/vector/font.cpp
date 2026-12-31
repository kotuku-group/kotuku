// Shared font selection, FreeType size instances, glyph outlines and OpenType positioning.
// Callers hold glFontMutex while accessing the face and its caches.

#include "vector.h"
#include "font.h"
#include "font_style.h"
#include "text_shaping.h"
#include <charconv>

objConfig *glFontConfig = nullptr;

// Axis tags used by the friendly style descriptors.

static constexpr uint32_t TAG_WGHT = make_axis_tag("wght");
static constexpr uint32_t TAG_WDTH = make_axis_tag("wdth");
static constexpr uint32_t TAG_SLNT = make_axis_tag("slnt");
static constexpr uint32_t TAG_ITAL = make_axis_tag("ital");
static constexpr uint32_t TAG_OPSZ = make_axis_tag("opsz");

//********************************************************************************************************************
// Keep references to configuration groups inside the lock, including during alias traversal.

static void read_font_config(auto Read)
{
   if (not glFontConfig) return;
   kt::ScopedObjectLock<objConfig> config(glFontConfig, 500);
   if (not config.granted()) return;

   APTR data;
   if ((config->getData(data) IS ERR::Okay) and data) Read(*(const ConfigGroups *)data);
}

//********************************************************************************************************************
// Read the big-endian UTF-16 instance name.  Separate words in names such as "SemiBold".

static std::string instance_name(const FT_SfntName &Name)
{
   char buffer[100];
   int out = 0;
   const FT_Byte *str = Name.string;
   uint16_t previous = 0;
   for (FT_UInt i=0; (i < Name.string_len / 2) and (out < std::ssize(buffer) - 8); i++) {
      uint16_t unicode = uint16_t((str[i*2]<<8) | str[i*2+1]);
      if ((unicode >= 'A') and (unicode <= 'Z') and (previous >= 'a') and (previous <= 'z')) buffer[out++] = ' ';
      out += UTF8WriteValue(unicode, std::span<int8_t>((int8_t *)(buffer + out), std::size(buffer) - size_t(out)));
      previous = unicode;
   }
   return std::string(buffer, out);
}

//********************************************************************************************************************

freetype_font::freetype_font(FT_Face Face, FMETA Meta, uint32_t FamilyHash, HINT Hint)
   : face(Face), meta(Meta), family_hash(FamilyHash)
{
   set_hinting(Hint);
   if (not FT_HAS_MULTIPLE_MASTERS(face)) return;

   FT_MM_Var *mvar;
   if (FT_Get_MM_Var(face, &mvar)) return;
   auto release = kt::Defer([&]() { FT_Done_MM_Var(glFTLibrary, mvar); });

   for (FT_UInt a=0; a < mvar->num_axis; a++) {
      const auto &axis = mvar->axis[a];
      axes.push_back({ uint32_t(axis.tag), double(axis.minimum) / 65536.0,
         double(axis.def) / 65536.0, double(axis.maximum) / 65536.0 });
   }

   FT_UInt index;
   if (FT_Get_Default_Named_Instance(face, &index)) return;
   const auto count = FT_Get_Sfnt_Name_Count(face);
   for (FT_UInt s=0; s < mvar->num_namedstyles; s++) {
      const auto &style = mvar->namedstyle[s];
      for (FT_UInt n=count; n > 0; n--) {
         FT_SfntName name;
         if (FT_Get_Sfnt_Name(face, n-1, &name) or (name.name_id != style.strid)) continue;
         metrics.try_emplace(instance_name(name), style.coords, style.coords + mvar->num_axis);
         break;
      }
   }
}

//********************************************************************************************************************

freetype_font::~freetype_font()
{
   // FreeType also releases the sizes allocated by FT_New_Size().
   if (face) FT_Done_Face(face);
}

//********************************************************************************************************************
// Selects the glyph load flags.  A HINT value overrides the Hinting option from the font configuration, while
// HINT::NIL reverts to it.  Cached glyphs are not affected; see clear_glyphs().

void freetype_font::set_hinting(HINT Hint)
{
   if ((Hint IS HINT::INTERNAL) or ((Hint IS HINT::NIL) and ((meta & FMETA::HINT_INTERNAL) != FMETA::NIL))) {
      glyph_flags = FT_LOAD_TARGET_NORMAL|FT_LOAD_FORCE_AUTOHINT;
   }
   else if ((Hint IS HINT::LIGHT) or ((Hint IS HINT::NIL) and ((meta & FMETA::HINT_LIGHT) != FMETA::NIL))) {
      glyph_flags = FT_LOAD_TARGET_LIGHT;
   }
   else { // HINT::NORMAL and the default use the font's hinting information (FT_LOAD_TARGET_NORMAL is zero)
      glyph_flags = FT_LOAD_DEFAULT;
      if (stub_hinted(face)) glyph_flags |= FT_LOAD_NO_AUTOHINT;
   }
}

//********************************************************************************************************************

ot_reader::shared_gdef freetype_font::get_gdef()
{
   if (not gdef) gdef = ot_reader::read_gdef(load_sfnt_table(TTAG_GDEF), face->num_glyphs);
   return *gdef;
}

//********************************************************************************************************************
// Returns the GPOS reader for the face, loading it on the first call.  Pair kerning and mark positioning
// report their availability separately.

gpos_kerning & freetype_font::get_gpos()
{
   if (not gpos_loaded) {
      gpos_loaded = true;
      if (FT_IS_SFNT(face)) gpos.load_with_gdef(load_sfnt_table(TTAG_GPOS), get_gdef());
   }
   return gpos;
}

//********************************************************************************************************************

gsub_table & freetype_font::get_gsub()
{
   if (not gsub_loaded) {
      gsub_loaded = true;
      if (FT_IS_SFNT(face)) gsub.load_with_gdef(load_sfnt_table(TTAG_GSUB), get_gdef());
   }
   return gsub;
}

//********************************************************************************************************************

std::vector<uint8_t> freetype_font::load_sfnt_table(FT_ULong Tag)
{
   FT_ULong size = 0;
   if (FT_Load_Sfnt_Table(face, Tag, 0, nullptr, &size) or (not size)) return {};
   std::vector<uint8_t> table(size);
   if (FT_Load_Sfnt_Table(face, Tag, 0, table.data(), &size)) return {};
   return table;
}

//********************************************************************************************************************
// Discards the cached glyphs of every style and size, forcing them to be reloaded with the current flags.

void freetype_font::clear_glyphs()
{
   for (auto & [style, sizes] : style_cache) {
      for (auto & [size, point] : sizes) point.glyphs.clear();
   }
}

//********************************************************************************************************************
// FreeType 2.14 auto-hints TrueType fonts that have no 'fpgm' table and a 'prep' table of up to 7 bytes, where
// 2.13 required both to be empty.  Unhinted fonts that ship a stub 'prep' (e.g. Noto Sans) would otherwise
// switch to the auto-hinter, whose hinted advances change letter spacing.  This keeps such fonts on the native
// loader to retain the original glyph layout.

bool freetype_font::stub_hinted(FT_Face Face)
{
   if ((not FT_IS_SFNT(Face)) or (not FT_IS_SCALABLE(Face))) return false;

   // A null buffer with a valid length pointer only queries the table size.

   FT_ULong fpgm_size = 0, prep_size = 0, glyf_size = 0;
   FT_Load_Sfnt_Table(Face, TTAG_fpgm, 0, nullptr, &fpgm_size);
   FT_Load_Sfnt_Table(Face, TTAG_prep, 0, nullptr, &prep_size);
   if ((fpgm_size != 0) or (prep_size > 7)) return false;

   FT_Load_Sfnt_Table(Face, TTAG_glyf, 0, nullptr, &glyf_size);
   if (glyf_size IS 0) return false; // Not glyf-based, e.g. CFF or bitmap-only

   auto maxp = (TT_MaxProfile *)FT_Get_Sfnt_Table(Face, FT_SFNT_MAXP);
   return (prep_size > 0) or (maxp and (maxp->maxSizeOfInstructions > 0));
}

//********************************************************************************************************************

freetype_font::ft_point::ft_point(freetype_font &Font, const METRIC_GROUP &Metrics, int Size,
   const ConfigKeys &Overrides) : common_font(CF_FREETYPE), font(&Font), axis(Metrics)
{
   FT_Set_Var_Design_Coordinates(Font.face, axis.size(), axis.data());
   Font.active_size = this;
   set_size(Size, Overrides);
}

freetype_font::ft_point::ft_point(freetype_font &Font, int Size, const ConfigKeys &Overrides)
   : common_font(CF_FREETYPE), font(&Font)
{
   set_size(Size, Overrides);
}

//********************************************************************************************************************

void freetype_font::ft_point::set_size(int Size, const ConfigKeys &Overrides)
{
   if (FT_New_Size(font->face, &ft_size)) return;
   FT_Activate_Size(ft_size);

   // FreeType runs at 72 DPI so that 1pt = 1px and the em is exactly Size pixels.  The glyph outlines
   // in get_glyph() and generate_text() are produced at this same scale.

   FT_Set_Char_Size(font->face, 0, Size<<6, 72, 72);

   // Kerning is computed from font units and scaled without rounding.

   if (font->face->units_per_EM) em_scale = double(Size) / double(font->face->units_per_EM);

   // FreeType face metrics do not include variable-font MVAR adjustments.  LineWeight can override
   // their thickness; zero or missing font metrics use em-based fallbacks.

   underline_position = font->face->underline_position ?
      -double(font->face->underline_position) * em_scale : Size * 0.1;
   underline_thickness = font->face->underline_thickness > 0 ?
      double(font->face->underline_thickness) * em_scale : Size * 0.05;
   strikeout_position = -Size * 0.3;
   strikeout_thickness = Size * 0.05;
   if (auto os2 = (TT_OS2 *)FT_Get_Sfnt_Table(font->face, FT_SFNT_OS2);
       os2 and (os2->version != 0xffff)) {
      if (os2->yStrikeoutPosition) strikeout_position = -double(os2->yStrikeoutPosition) * em_scale;
      if (os2->yStrikeoutSize > 0) strikeout_thickness = double(os2->yStrikeoutSize) * em_scale;
   }

   size = Size;
   double embolden[2] = { 0, 0 };

   // The FreeType metrics are scaled by a fixed 72/96 (DISPLAY_DPI), which acts as a calibration
   // constant.  The display density must not be used here: the glyph outlines ignore it, so a
   // density-dependent factor would shrink the metrics relative to the glyphs on high DPI displays,
   // causing overlapping lines and misplaced bounds, carets and vertical alignment.  The Ascent,
   // Descent and LineSpacing modifiers in the font options.cfg were tuned with this factor in place,
   // so changing it requires those values to be re-tuned.

   const double metric_scale = 72.0 / DISPLAY_DPI;

   if (FT_HAS_VERTICAL(ft_size->face)) {
      line_spacing = std::trunc(int26p6_to_dbl(ft_size->face->max_advance_height) * metric_scale);
   }
   else {
      auto advance = ft_size->metrics.height + std::abs(ft_size->metrics.descender);
      line_spacing = std::trunc(int26p6_to_dbl(advance) * metric_scale * 1.15);
   }

   ascent  = int26p6_to_dbl(ft_size->metrics.ascender) * metric_scale;
   descent = std::abs(int26p6_to_dbl(ft_size->metrics.descender)) * metric_scale;

   // An invalid alias multiplier leaves the corresponding family setting in effect.

   ConfigKeys options;
   read_font_config([&](const ConfigGroups &Groups) {
      for (const auto &[group, keys] : Groups) {
         const auto name = keys.find("Name");
         if (kt::iequals(group, font->face->family_name) or
             ((name != keys.end()) and kt::iequals(name->second, font->face->family_name))) {
            options = keys;
            break;
         }
      }
   });

   auto multiplier = [&](std::string_view Key) {
      for (auto keys : { &Overrides, &std::as_const(options) }) {
         if (auto it = keys->find(Key); it != keys->end()) {
            if (auto value = kt::font_traits::parse_number(it->second)) return *value;
         }
      }
      return 1.0;
   };

   line_spacing *= multiplier("LineSpacing");
   descent *= multiplier("Descent");
   ascent *= multiplier("Ascent");

   for (const auto &[key, value] : Overrides) options[key] = value;
   if (auto it = options.find("Kerning"); it != options.end()) {
      kerning_enabled = not (kt::iequals(it->second, "No") or kt::iequals(it->second, "False") or (it->second IS "0"));
   }
   if (auto it = options.find("Embolden"); it != options.end()) {
      // Strength in pixels at EMBOLDEN_TEXT_FULL and below.  A missing Y defaults to a third of X.
      double x = 0, y = -1;
      if (sscanf(it->second.c_str(), "%lf , %lf", &x, &y) >= 1) {
         if (y < 0) y = x / 3.0;
         embolden[0] = std::max(0.0, x);
         embolden[1] = std::max(0.0, y);
      }
   }

   height  = ascent + descent;

   if (Size < EMBOLDEN_TEXT_LIMIT) {
      const double range = EMBOLDEN_TEXT_LIMIT - EMBOLDEN_TEXT_FULL;
      auto taper = std::clamp(double(EMBOLDEN_TEXT_LIMIT - Size) / range, 0.0, 1.0);
      embolden_x = FT_Pos(std::lround(embolden[0] * taper * 64.0));
      embolden_y = FT_Pos(std::lround(embolden[1] * taper * 64.0));
   }

   weight = detect_weight();
}

//********************************************************************************************************************
// Returns the weight of this style on the CSS scale of 100 - 1000.  A variable face reports the value of
// its wght axis, otherwise the OS/2 weight class is used.  The OS/2 value of a variable face describes
// its default instance only, so the axis takes precedence.

int freetype_font::ft_point::detect_weight()
{
   for (size_t i=0; (i < font->axes.size()) and (i < axis.size()); i++) {
      if (font->axes[i].tag IS TAG_WGHT) return int(std::lround(double(axis[i]) / 65536.0));
   }

   if (auto os2 = (TT_OS2 *)FT_Get_Sfnt_Table(font->face, FT_SFNT_OS2); os2 and (os2->version != 0xffff)) {
      // Some legacy fonts use the 1 - 9 scale of early Windows versions.
      if ((os2->usWeightClass >= 1) and (os2->usWeightClass <= 9)) return os2->usWeightClass * 100;
      if (os2->usWeightClass >= 100) return std::min(int(os2->usWeightClass), 1000);
   }

   return (font->face->style_flags & FT_STYLE_FLAG_BOLD) ? 700 : 400;
}

//********************************************************************************************************************
// Cache the advances and AGG outline of a glyph at the active FreeType size.

freetype_font::glyph & freetype_font::ft_point::get_glyph_by_index(uint32_t Glyph)
{
   if (auto it = glyphs.find(Glyph); it != glyphs.end()) return it->second;

   auto &path = glyphs[Glyph];

   path.glyph_index = Glyph;
   if (Glyph IS shaped_glyph::INVISIBLE) return path;

   if (font->face->size->metrics.height != ft_size->metrics.height) {
      FT_Set_Char_Size(font->face, 0, ft_size->metrics.height, 72, 72);
   }

   // Change the variable font metrics if necessary

   if ((font->active_size != this) and (!axis.empty())) {
      FT_Set_Var_Design_Coordinates(font->face, axis.size(), axis.data());
      font->active_size = this;
   }

   // Small sizes always receive grid fitting.  Fonts that would otherwise load without any (stub-hinted TrueType
   // fonts on the native loader) are switched to the light auto-hinter.  Layout is unaffected because the advances
   // are taken from the unhinted linear advance.

   auto load_flags = font->glyph_flags;
   if ((size <= EMBOLDEN_TEXT_LIMIT) and (load_flags & FT_LOAD_NO_AUTOHINT)) load_flags = FT_LOAD_TARGET_LIGHT;

   if (FT_Load_Glyph(font->face, path.glyph_index, load_flags|FT_LOAD_LINEAR_DESIGN)) return path;

   // The hinted advance is rounded to whole pixels, which accumulates as visible spacing errors and disagrees with
   // the unrounded kerning.  The linear advance is the unhinted value in font units, including any variations, and
   // is scaled in the same way as the kerning.  FreeType's own scaling of the linear advance is avoided because it
   // passes through a rounded 16.16 scale factor.

   if (FT_IS_SCALABLE(font->face) and (em_scale > 0)) {
      path.adv_x = double(font->face->glyph->linearHoriAdvance) * em_scale;
   }
   else path.adv_x = int26p6_to_dbl(font->face->glyph->advance.x);
   path.adv_y = int26p6_to_dbl(font->face->glyph->advance.y);

   // Emboldening widens stems so that they cover at least one full pixel column.  The vertical strength is kept
   // lower so that hinted horizontal stems stay on the grid.  The advances are left unchanged.

   if ((embolden_x or embolden_y) and (font->face->glyph->format IS FT_GLYPH_FORMAT_OUTLINE)) {
      FT_Outline_EmboldenXY(&font->face->glyph->outline, embolden_x, embolden_y);
   }

   const FT_Outline &outline = font->face->glyph->outline;
   if ((outline_orientation IS FT_ORIENTATION_NONE) and outline.n_points) {
      outline_orientation = FT_Outline_Get_Orientation(&font->face->glyph->outline);
   }

   auto midpoint = [](const FT_Vector &A, const FT_Vector &B) {
      return FT_Vector { (A.x + B.x) / 2, (A.y + B.y) / 2 };
   };

   int first = 0;
   for (int n=0; n < outline.n_contours; n++) {
      int last = outline.contours[n];
      int i = first;
      first = last + 1;

      // A leading conic control starts at the final on-curve point, or halfway between two controls.

      FT_Vector start = outline.points[i];
      const auto tag = FT_CURVE_TAG(outline.tags[i]);
      if (tag IS FT_CURVE_TAG_CUBIC) return path;
      if (tag IS FT_CURVE_TAG_CONIC) {
         if (FT_CURVE_TAG(outline.tags[last]) IS FT_CURVE_TAG_ON) start = outline.points[last--];
         else start = midpoint(start, outline.points[last]);
      }
      else i++;

      path.path.move_to(int26p6_to_dbl(start.x), -int26p6_to_dbl(start.y));
      while (i <= last) {
         const auto kind = FT_CURVE_TAG(outline.tags[i]);
         const auto &point = outline.points[i++];
         if (kind IS FT_CURVE_TAG_ON) {
            path.path.line_to(int26p6_to_dbl(point.x), -int26p6_to_dbl(point.y));
         }
         else if (kind IS FT_CURVE_TAG_CONIC) {
            FT_Vector end = start;
            if (i <= last) {
               const auto next = FT_CURVE_TAG(outline.tags[i]);
               if (next IS FT_CURVE_TAG_ON) end = outline.points[i++];
               else if (next IS FT_CURVE_TAG_CONIC) end = midpoint(point, outline.points[i]);
               else return path;
            }
            path.path.curve3(int26p6_to_dbl(point.x), -int26p6_to_dbl(point.y),
               int26p6_to_dbl(end.x), -int26p6_to_dbl(end.y));
         }
         else {
            if ((i > last) or (FT_CURVE_TAG(outline.tags[i]) != FT_CURVE_TAG_CUBIC)) return path;
            const auto &second = outline.points[i++];
            const auto &end = (i <= last) ? outline.points[i++] : start;
            path.path.curve4(int26p6_to_dbl(point.x), -int26p6_to_dbl(point.y),
               int26p6_to_dbl(second.x), -int26p6_to_dbl(second.y), int26p6_to_dbl(end.x), -int26p6_to_dbl(end.y));
         }
      }
      path.path.close_polygon();
   }

   return path;
}

//********************************************************************************************************************
// FreeType has already applied 'avar' mapping.  Read coordinates once per style, even when kerning is disabled.

std::span<const int> freetype_font::ft_point::normalised_coordinates()
{
   if (not axes_ready) {
      if (not axis.empty()) {
         if (font->active_size != this) {
            FT_Set_Var_Design_Coordinates(font->face, axis.size(), axis.data());
            font->active_size = this;
         }
         std::vector<FT_Fixed> blend(axis.size());
         if (not FT_Get_Var_Blend_Coordinates(font->face, blend.size(), blend.data())) {
            for (auto value : blend) normalised_axes.push_back(int(std::lround(double(value) / 4.0)));
         }
      }
      axes_ready = true;
   }
   return normalised_axes;
}

//********************************************************************************************************************
// Returns separate placement and advance adjustments in pixels, at the scale of the glyph outlines.
// Values are not rounded.  GPOS pair positioning takes priority; faces without it use a legacy 'kern' table.
//
// REQUIREMENT: The caller must have acquired a lock on glFontMutex.

gpos_kerning::adjustment freetype_font::ft_point::positioning(int PrevGlyph, int Glyph)
{
   if ((not PrevGlyph) or (not Glyph) or (not kerning_enabled)) return {};

   auto &gpos = font->get_gpos();
   if (gpos.enabled()) {
      if (not kern_ready) {
         kern_instance.set_coords(normalised_coordinates());
         kern_ready = true;
      }
      auto value = gpos.pair_adjustment(PrevGlyph, Glyph, kern_instance);
      value.first_advance *= em_scale;
      value.second_advance *= em_scale;
      value.first_placement *= em_scale;
      value.second_placement *= em_scale;
      return value;
   }
   else if (FT_HAS_KERNING(font->face)) {
      FT_Vector delta;
      if (!FT_Get_Kerning(font->face, PrevGlyph, Glyph, FT_KERNING_UNSCALED, &delta)) {
         return { double(delta.x) * em_scale };
      }
   }
   return {};
}

//********************************************************************************************************************
// The style cache key for static faces.  The file is the style, so all requests that select it share one entry.

static const std::string STATIC_STYLE_KEY("static");

struct resolved_style {
   std::string key;                      // Canonical coordinates, e.g. 'wdth=75;wght=550'
   freetype_font::METRIC_GROUP coords;   // Design coordinates in face axis order
   int auto_opsz = -1;                   // Index of the opsz axis if the optical size follows the font size
};

//********************************************************************************************************************
// Resolves the design coordinates of a variable face for a parsed style.  The precedence, from lowest to highest, is:
// the face defaults, the named instance, the Weight value, friendly descriptors and raw axis tags.  Values are
// clamped to the axis range, and axes that the face does not have are ignored.
//
// The key is built from the coordinates at 16.16 precision, sorted by tag, so that equivalent style strings share a
// cache entry.  An automatic optical size depends on the font size, so it is excluded from the key and applied by
// the caller.

static resolved_style resolve_style(kt::Log &Log, freetype_font &Font, const font_style_spec &Spec, int Weight)
{
   std::vector<double> coords(Font.axes.size());
   for (size_t i=0; i < Font.axes.size(); i++) coords[i] = Font.axes[i].def;

   auto set_axis = [&Font, &coords](uint32_t Tag, double Value) {
      for (size_t i=0; i < Font.axes.size(); i++) {
         if (Font.axes[i].tag IS Tag) {
            coords[i] = std::clamp(Value, Font.axes[i].minimum, Font.axes[i].maximum);
            return true;
         }
      }
      return false;
   };

   if (not Spec.named.empty()) {
      if (auto it = Font.metrics.find(Spec.named); it != Font.metrics.end()) {
         for (size_t i=0; (i < it->second.size()) and (i < coords.size()); i++) {
            coords[i] = double(it->second[i]) / 65536.0;
         }
      }
      else if (auto traits = kt::font_traits::name_traits(Spec.named); traits.recognised) {
         // The face has no instance of this name, e.g. 'Bold' in an italic file that names it 'Bold Italic', so the
         // coordinates are derived from the traits of the name.
         set_axis(TAG_WGHT, traits.weight);
         set_axis(TAG_WDTH, traits.width);
         if (traits.italic) set_axis(TAG_ITAL, 1);
      }
      else Log.warning("Font metrics do not support style '%s'", Spec.named.c_str());
   }

   if (Weight) set_axis(TAG_WGHT, Weight);

   if (Spec.weight) set_axis(TAG_WGHT, *Spec.weight);
   if (Spec.width) set_axis(TAG_WDTH, *Spec.width);
   if (Spec.slant) set_axis(TAG_SLNT, -*Spec.slant); // CSS oblique angles lean right, slnt values lean left
   if (Spec.italic) set_axis(TAG_ITAL, *Spec.italic ? 1 : 0);

   for (auto & [ tag, value ] : Spec.tags) {
      if (not set_axis(tag, value)) Log.trace("Face has no '%s' axis.", axis_tag_name(tag).c_str());
   }

   if (Spec.opsz_mode IS font_style_spec::OPSZ::FIXED) set_axis(TAG_OPSZ, Spec.opsz);

   resolved_style result;
   result.coords.resize(coords.size());
   for (size_t i=0; i < coords.size(); i++) result.coords[i] = FT_Fixed(std::lround(coords[i] * 65536.0));

   std::vector<std::pair<std::string, std::string>> entries;
   for (size_t i=0; i < Font.axes.size(); i++) {
      std::string value;
      if ((Font.axes[i].tag IS TAG_OPSZ) and (Spec.opsz_mode IS font_style_spec::OPSZ::AUTO)) {
         result.auto_opsz = int(i);
         value = "auto";
      }
      else {
         char buffer[32];
         auto end = std::to_chars(buffer, buffer + sizeof(buffer), double(result.coords[i]) / 65536.0).ptr;
         value.assign(buffer, end);
      }
      entries.emplace_back(axis_tag_name(Font.axes[i].tag), std::move(value));
   }

   std::sort(entries.begin(), entries.end());
   for (auto & [ tag, value ] : entries) {
      if (not result.key.empty()) result.key.push_back(';');
      result.key.append(tag).append("=").append(value);
   }

   return result;
}

//********************************************************************************************************************
// Options that a family alias in fonts:options.cfg applies to the family that it refers to.  An alias can refer to
// another alias, in which case the outer alias takes precedence for any option that both declare.

struct alias_options {
   std::string name;        // The style name of the outermost alias that declares one
   std::string descriptors; // Style descriptors of all aliases, innermost first so that outer aliases win
   ConfigKeys metrics;      // Metric options that override those of the family
};

static constexpr std::array<std::string_view, 5> ALIAS_METRIC_KEYS = {
   "LineSpacing", "Descent", "Ascent", "Kerning", "Embolden"
};

static alias_options read_alias_options(kt::Log &Log, const std::string &Alias)
{
   alias_options result;
   if (Alias.empty()) return result;

   read_font_config([&](const ConfigGroups &Groups) {
      // Collect the alias groups from the outermost inwards.  The chain ends at a group that has no Alias key, which
      // is the target family.  The depth limit guards against cyclic aliases, which ResolveFamilyName() rejects.

      std::vector<const ConfigKeys *> chain;
      std::string name(Alias);
      while (chain.size() < 8) {
         const ConfigKeys *match = nullptr;
         for (auto & [group, keys] : Groups) {
            if (auto it = keys.find("Name"); (it != keys.end()) and kt::wildcmp(name, it->second)) {
               match = &keys;
               break;
            }
         }

         if (not match) break;
         auto it = match->find("Alias");
         if ((it IS match->end()) or (it->second.empty())) break;
         chain.push_back(match);
         name = it->second;
      }

      for (auto keys = chain.rbegin(); keys != chain.rend(); keys++) {
         if (auto it = (*keys)->find("Style"); it != (*keys)->end()) {
            kt::font_traits::for_each_descriptor(kt::font_traits::style_part(it->second),
               [&result](std::string_view Key, std::string_view Value, bool HasValue) {
                  if (HasValue) result.descriptors.append(Key).append("=").append(Value).append(";");
                  else result.name.assign(Value);
               });
         }

         for (auto key : ALIAS_METRIC_KEYS) {
            if (auto it = (*keys)->find(key); it != (*keys)->end()) result.metrics[std::string(key)] = it->second;
         }
      }
   });

   if ((not result.descriptors.empty()) or (not result.name.empty()) or (not result.metrics.empty())) {
      Log.trace("Alias '%s' style: '%s%s%s'", Alias.c_str(), result.name.c_str(),
         result.descriptors.empty() ? "" : ";", result.descriptors.c_str());
   }
   return result;
}

//********************************************************************************************************************
// Merges the style of an alias with the client's style.  The client's style name is used unless it is absent or
// 'Regular', in which case the alias's name applies.  The alias's descriptors precede the client's so that the
// client takes precedence for any descriptor that both declare.

static std::string merge_alias_style(const alias_options &Alias, std::string_view Style)
{
   if ((Alias.name.empty()) and (Alias.descriptors.empty())) return std::string(Style);

   std::string_view name;
   std::string descriptors;
   kt::font_traits::for_each_descriptor(Style, [&](std::string_view Key, std::string_view Value, bool HasValue) {
      if (HasValue) descriptors.append(Key).append("=").append(Value).append(";");
      else if (name.empty()) name = Value;
   });

   auto normal = kt::font_traits::normalise(name);
   std::string result;
   if ((normal.empty()) or (normal IS "regular") or (normal IS "normal")) {
      result = Alias.name.empty() ? std::string("Regular") : Alias.name;
   }
   else result = name;

   if (not Alias.descriptors.empty()) result.append(";").append(Alias.descriptors);
   if (not descriptors.empty()) {
      if (Alias.descriptors.empty()) result.append(";");
      result.append(descriptors);
   }
   if (result.ends_with(';')) result.pop_back();
   return result;
}

//********************************************************************************************************************
// Returns a cached font handle for a family, style string and pixel size.  See the VectorText FontStyle field for
// the style string syntax.  A Weight of 0 or 400 is treated as unset.

ERR get_font(kt::Log &Log, std::string_view Family, std::string_view Style, int Weight, int Size, common_font **Handle)
{
   Log.branch("Family: %.*s, Style: %.*s, Weight: %d, Size: %d", int(Family.size()), Family.data(),
      int(Style.size()), Style.data(), Weight, Size);

   if (Style.empty()) return Log.warning(ERR::NullArgs);

   const std::lock_guard lock{glFontMutex};

   std::string family(Family.empty() ? "*" : Family);
   if (not family.ends_with("*")) family.append(",*");
   std::string_view final_name, alias_name;
   std::string alias;
   if (!fnt::ResolveFamilyName(family, &final_name, &alias_name)) {
      alias.assign(alias_name);
      family.assign(final_name);
   }

   // An alias can declare a Style that is merged with the client's, and metric options that override those of the
   // family.  The metric options are applied per alias, so they are included in the style cache key.

   auto alias_opts = read_alias_options(Log, alias);

   // A definition that has only non-style keys is the same request as an unstyled font.

   auto style_keys = kt::font_traits::style_part(Style);
   std::string style = merge_alias_style(alias_opts, style_keys.empty() ? "Regular" : style_keys);

   auto spec = parse_font_style(style);
   for (auto &warning : spec.warnings) Log.warning("%s", warning.c_str());

   if (Weight IS 400) Weight = 0;

   // Preserve numeric traits until SelectFont() matches them against the family's actual styles.  The Weight
   // argument seeds the request, while descriptors in Style retain their higher precedence.

   if (Weight) style = "weight=" + std::to_string(Weight) + ";" + style;

   std::string metric_key;
   if (not alias_opts.metrics.empty()) metric_key = ";alias=" + alias;

   const int point_size = std::round(Size * (72.0 / DISPLAY_DPI));
   std::string location;
   FMETA meta = FMETA::NIL;
   int face_index = 0;
   if (auto error = fnt::SelectFontFace(family, style, &location, &meta, &face_index); !error) {
      if ((meta & FMETA::SCALED) IS FMETA::NIL) { // Bitmap font
         auto key = strihash(style + ":" + std::to_string(point_size) + ":" + location);

         if (glBitmapFonts.contains(key)) {
            *Handle = glBitmapFonts[key].get();
            return ERR::Okay;
         }
         else if (auto font = objFont::create::global(fl::Name("vector_cached_font"),
               fl::Owner(glVectorModule->UID),
               fl::Face(family),
               fl::Style(style),
               fl::Point(point_size),
               fl::Path(location))) {
            auto bmp_font_ptr = std::make_unique<bmp_font>(font);
            glBitmapFonts.emplace(key, std::move(bmp_font_ptr));
            *Handle = glBitmapFonts[key].get();
            return ERR::Okay;
         }
         else return ERR::CreateObject;
      }
      else {
         // Each face in a collection has its own glyph and variation caches.  Variable styles within a face
         // continue to share that face's cache.

         auto key = strihash(location + ":" + std::to_string(face_index));

         if (!glFreetypeFonts.contains(key)) {
            std::string resolved;
            if (!ResolvePath(location, RSF::NIL, &resolved)) {
               FT_Face ftface;
               FT_Open_Args openargs = { .flags = FT_OPEN_PATHNAME, .pathname = resolved.data() };
               if (FT_Open_Face(glFTLibrary, &openargs, face_index, &ftface)) {
                  Log.warning("Fatal error in attempting to load font \"%s\".", resolved.c_str());
                  return ERR::File;
               }

               const auto family_hash = strihash(family);
               auto hint = HINT::NIL;
               if (auto it = glHintOverrides.find(family_hash); it != glHintOverrides.end()) hint = it->second;
               glFreetypeFonts.try_emplace(key,
                  std::make_unique<freetype_font>(ftface, meta, family_hash, hint));
            }
            else return Log.warning(ERR::ResolvePath);
         }

         auto &font = *glFreetypeFonts[key];

         if (font.axes.empty()) { // Static face: the file is the style, so there are no coordinates to resolve
            if (not spec.tags.empty()) Log.trace("Axis tags are ignored by static faces.");

            auto &sizes = font.style_cache[STATIC_STYLE_KEY + metric_key];
            if (auto it = sizes.find(Size); it != sizes.end()) {
               *Handle = &it->second;
               return ERR::Okay;
            }

            auto new_size = sizes.try_emplace(Size, font, Size, alias_opts.metrics);
            if (!new_size.first->second.ft_size) return ERR::CreateResource; // Verify success
            *Handle = &new_size.first->second;
            return ERR::Okay;
         }
         else {
            auto resolved = resolve_style(Log, font, spec, Weight);
            auto &sizes = font.style_cache[resolved.key + metric_key];
            if (auto it = sizes.find(Size); it != sizes.end()) {
               *Handle = &it->second;
               return ERR::Okay;
            }

            if (resolved.auto_opsz >= 0) {
               // The optical size follows the font size in points, as defined by OpenType.
               auto &axis = font.axes[resolved.auto_opsz];
               auto opsz = std::clamp(Size * 72.0 / DISPLAY_DPI, axis.minimum, axis.maximum);
               resolved.coords[resolved.auto_opsz] = FT_Fixed(std::lround(opsz * 65536.0));
            }

            Log.trace("Resolved style '%s' for size %d.", resolved.key.c_str(), Size);
            auto new_size = sizes.try_emplace(Size, font, resolved.coords, Size, alias_opts.metrics);
            if (!new_size.first->second.ft_size) return ERR::CreateResource; // Verify success
            *Handle = &new_size.first->second;
            return ERR::Okay;
         }
      }
   }
   else return error;
}
