#pragma once

#include <kotuku/main.h>

#include <ft2build.h>
#include FT_SIZES_H
#include FT_MULTIPLE_MASTERS_H
#include FT_FREETYPE_H
#include FT_SFNT_NAMES_H
#include FT_TRUETYPE_TABLES_H
#include FT_TRUETYPE_TAGS_H
#include FT_OUTLINE_H

#include "kerning.h"
#include "gsub.h"

#define CF_BITMAP 0
#define CF_FREETYPE 1

class common_font {
public:
   int type;
   common_font(int pType) : type(pType) { }
};

//********************************************************************************************************************

struct CaseInsensitiveMap {
   bool operator() (const std::string &lhs, const std::string &rhs) const {
      return ::strcasecmp(lhs.c_str(), rhs.c_str()) < 0;
   }
};

//********************************************************************************************************************
// Fonts are stored independently of VectorText objects so that they can be permanently cached.

class bmp_font : public common_font {
public:
   objFont *font = nullptr;

   explicit bmp_font(objFont *Font) : common_font(CF_BITMAP), font(Font) { }

   ~bmp_font() {
      if (font) { FreeResource(font); font = nullptr; }
   }
};

//********************************************************************************************************************
// Fonts are stored independently of VectorText objects so that they can be permanently cached.

class freetype_font {
   public:
      struct glyph {
         agg::path_storage path; // AGG vector path generated from the freetype glyph
         double adv_x, adv_y;    // Pixel advances, these values should not be rounded
         int   glyph_index;     // Freetype glyph index; saves having to call a function for conversion
      };

      using METRIC_GROUP = std::vector<FT_Fixed>;

      struct axis_info { // A variation axis of the face, in design units
         uint32_t tag;
         double minimum, def, maximum;
      };
      using GLYPH_TABLE = ankerl::unordered_dense::map<uint32_t, glyph>; // Glyph index to outline and advances

      class ft_point : public common_font {
         public:
            GLYPH_TABLE glyphs;
            freetype_font *font = nullptr;
            FT_Size ft_size = nullptr;

            // These values are measured in the same pixel units as the font size (VectorText FontSize).  Like the
            // glyph outlines, they are independent of the display density.
            // The metrics describe the face and may differ from the bounds of individual glyphs.

            double height;  // Full height equivalent to ascent + descent, does not include accents
            double ascent;  // Distance above the baseline in pixels
            double descent; // Number of pixels allocated below the baseline for glyphs, not including vertical whitespace
            double line_spacing; // Vertical advance between baselines before text-specific spacing
            double em_scale = 0; // Pixels per font unit, matching the scale of the glyph outlines
            double underline_position = 0, underline_thickness = 0; // Centre and thickness in pixel coordinates
            double strikeout_position = 0, strikeout_thickness = 0; // Top and thickness in pixel coordinates
            FT_Orientation outline_orientation = FT_ORIENTATION_NONE;
            METRIC_GROUP axis;
            gpos_kerning::instance kern_instance; // GPOS kerning state for this style instance
            std::vector<int> normalised_axes; // F2Dot14 coordinates shared by GSUB and GPOS
            bool axes_ready = false;
            bool kern_ready = false; // True once kern_instance has the design coordinates of this style
            bool kerning_enabled = true; // False if the font configuration sets Kerning = No
            int16_t size = 0; // Em size in pixels
            FT_Pos embolden_x = 0, embolden_y = 0; // Outline emboldening for small sizes, in 26.6 pixels
            int16_t weight = 400; // Weight of the style (100 - 1000), see detect_weight()

            static constexpr int SMALL_TEXT_LIMIT = 10; // Special rules apply to text at or below this size
            static constexpr int EMBOLDEN_TEXT_LIMIT = 14;
            static constexpr int EMBOLDEN_TEXT_FULL  = 8;
            static constexpr int CONTRAST_WEIGHT_LIMIT = 300; // Small text above this weight is not boosted

            glyph & get_glyph_by_index(uint32_t);
            glyph & get_glyph(uint32_t Unicode) {
               return get_glyph_by_index(FT_Get_Char_Index(font->face, Unicode));
            }
            std::span<const int> normalised_coordinates();
            gpos_kerning::adjustment positioning(int PrevGlyph, int Glyph);
            double kerning(int PrevGlyph, int Glyph) {
               auto value = positioning(PrevGlyph, Glyph);
               return value.first_advance + value.second_advance;
            }

            double first_placement(int Glyph, int NextGlyph) {
               return positioning(Glyph, NextGlyph).first_placement;
            }

            double first_placement(int Glyph, const std::string_view &Remaining) {
               if (Remaining.empty()) return 0;
               int length;
               auto unicode = UTF8ReadValue(Remaining, &length);
               if (unicode IS '\n') return 0;
               return first_placement(Glyph, FT_Get_Char_Index(font->face, unicode));
            }

            // Alias options take precedence over family settings.
            ft_point(freetype_font &Font, const METRIC_GROUP &Metrics, int Size, const ConfigKeys &Overrides);
            ft_point(freetype_font &Font, int Size, const ConfigKeys &Overrides);
            void set_size(int Size, const ConfigKeys &Overrides);
            int detect_weight();

            // Small text receives a coverage boost, except for heavier weights whose stems are already wide enough
            // to fill a pixel column; boosting them closes the counters.

            inline bool increase_contrast() {
               if (embolden_x or embolden_y) return false;
               return size <= SMALL_TEXT_LIMIT or ((size <= EMBOLDEN_TEXT_LIMIT) and (weight <= CONTRAST_WEIGHT_LIMIT));
            }
      };

      using SIZE_CACHE = std::map<int, ft_point>; // font-size = glyph cache
      using STYLE_CACHE = std::map<std::string, SIZE_CACHE, CaseInsensitiveMap>;
      using METRIC_TABLE = std::map<std::string, METRIC_GROUP, CaseInsensitiveMap>;

   public:
      FT_Face face = nullptr;
      STYLE_CACHE style_cache; // Lists all known styles and contains the glyph cache for each style
      METRIC_TABLE metrics; // For variable fonts, these are pre-defined metrics with style names
      std::vector<axis_info> axes; // For variable fonts, the variation axes in face order
      FMETA meta = FMETA::NIL;
      int glyph_flags = 0;
      uint32_t family_hash = 0; // strihash() of the resolved family name that first loaded this face
      ft_point *active_size = nullptr;
      std::optional<ot_reader::shared_gdef> gdef; // Cache absent and malformed tables as well
      gpos_kerning gpos; // GPOS pair kerning and mark positioning, loaded on first use by get_gpos()
      bool gpos_loaded = false;
      gsub_table gsub; // Opt-in substitution, independent of size and variable instance
      bool gsub_loaded = false;

      freetype_font(FT_Face Face, FMETA Meta, uint32_t FamilyHash, HINT Hint);
      ~freetype_font();

      void set_hinting(HINT Hint);
      ot_reader::shared_gdef get_gdef();
      gpos_kerning & get_gpos();
      gsub_table & get_gsub();
      std::vector<uint8_t> load_sfnt_table(FT_ULong Tag);
      void clear_glyphs();
      static bool stub_hinted(FT_Face Face);
};

extern ERR get_font(kt::Log &Log, std::string_view, std::string_view, int, int, common_font **);

// Caching note: Although it is policy for cached fonts to be permanently retained, it is not necessary for the
// glyphs themselves to be permanently cached.  Future resource management should therefore actively remove
// glyphs that have gone stale.

extern std::recursive_mutex glFontMutex;
extern ankerl::unordered_dense::map<uint32_t, std::unique_ptr<bmp_font>> glBitmapFonts;
extern ankerl::unordered_dense::map<uint32_t, std::unique_ptr<freetype_font>> glFreetypeFonts;
extern ankerl::unordered_dense::map<uint32_t, HINT> glHintOverrides; // Family name hash to SetFontHinting() value

extern objConfig *glFontConfig;
extern FT_Library glFTLibrary;
