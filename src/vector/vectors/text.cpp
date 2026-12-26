/*********************************************************************************************************************

-CLASS-
VectorText: Extends the Vector class with support for generating text.

To create text along a path, set the @Vector.GuidePath field with a reference to any @Vector object that generates a path.  The
following extract illustrates the SVG equivalent of this feature:

<pre>
&lt;defs&gt;
  &lt;path id="myTextPath2" d="M75,20 l100,0 l100,30 q0,100 150,100"/&gt;
&lt;/defs&gt;

&lt;text x="10" y="100" stroke="#000000"&gt;
  &lt;textPath xlink:href="#myTextPath2"/&gt;
&lt;/text&gt;
</pre>

Stroked text is painted stroke first by default, so that the inner half of an outline does not cover the glyph shapes.
The @Vector.PaintOrder default for this class is `STROKE_FILL_MARKERS`, which can be changed to `NORMAL` to paint the
stroke over the fill.

Support for bitmap fonts is included.  This feature is implemented by drawing bitmap characters to an internal @VectorImage
and then rendering that to the viewport as a rectangular path.  It is recommended that this feature is only used for
fast `1:1` rendering without transforms.  The user is otherwise better served through the use of scalable fonts.

Scalable fonts are laid out with unhinted glyph advances, which are fractional and are not rounded to the pixel grid.
Hinting only affects the glyph outlines, so the width of a string scales linearly with its font size.

Scalable fonts are kerned by default, using the pair kerning that the font defines in its OpenType `GPOS` table, or in a
legacy `kern` table.  Kerning follows the font's variable instance, so a bold style can kern differently to a regular
one.  Like the advances, it is computed from font units without rounding, so it remains accurate when the text is scaled
by transforms or viewBoxes.  Kerning applies to every adjacent pair of characters within a line, including spaces, but
not across line breaks.  Set `NO_KERNING` in #TextFlags to disable it, which is the equivalent of the SVG `font-kerning`
property having a value of `none`.  A font can also be excluded by setting `Kerning = No` in its section of
`fonts:options.cfg`.

Single, multiple, alternate, ligature and contextual OpenType substitutions are available through the `features` key
of #MergeStyle for Latin, Greek and Cyrillic text, using the font's default language system.  As in web browsers,
glyph composition and decomposition (`ccmp`), required variation alternates (`rvrn`), localised forms (`locl`),
standard and contextual ligatures (`liga`, `clig`), contextual alternates (`calt`) and mark-to-base positioning
(`mark`) are enabled by default.  Other features, such as `tnum`, `smcp` and `frac`, are opt-in.  The defaults apply
only where the font defines them, so text in a font without these features is unchanged.
Variable fonts can select alternate lookups and mark anchors according to their axes.  Mark positioning attaches
combining glyphs to base anchors after substitution, independently of the kerning controls, in both ordinary text and
text along a guide path.  Mark-to-mark, mark-to-ligature and contextual positioning, contextual kerning and complex
script shaping are not performed.  Kerning lookups use the font's Latin script definition if it has one, otherwise
its default script.  Mark anchors use unrounded design coordinates and variation deltas; contour-point hinting and
pixel Device corrections are not applied.

-END-

Some notes about font rendering:

* Font glyphs should always be positioned with a rounded vertical baseline when drawn.  That is to say a Y coordinate of
  385 is fine and 385.76 is not.  The Freetype glyphs are hinted based on this assumption.  If a glyph's
  baseline can adopt any position, the hinting may as well be turned off.

* Whether or not a glyph's X coordinate should be rounded is a matter of preference.  An aligned glyph will be less
  blurry than its counterpart, but it will come at a cost of less accurate kerning.  If you're not rounding the X
  coordinate, the HINT_LIGHT option should probably be used because hinting will only be performed vertically in
  that case, while character widths and spacing remain unchanged.

* Some variable fonts may have hinting defined internally that does not harmonise with the Freetype settings.  It may
  be necessary to alter the 'Hinting' option for affected fonts in "fonts:options.cfg".

TODO
----
* ShapeInside and ShapeSubtract require implementation
* The use of globally shared Font objects currently isn't thread-safe.

*********************************************************************************************************************/

/*
textPath warping could be more accurate if the character angles were calculated on the mid-point of the character
rather than the bottom left corner.  However, this would be more computationally intensive and only useful in situations
where large glyphs were oriented around sharp corners.  The process would look something like this:

+ Compute the (x,y) of the character's middle vertex in context of the guide path.
+ Compute the angle from the middle vertex to the first vertex (start_x, start_y)
+ Compute the angle from the middle vertex to the last vertex (end_x, end_y)
+ Interpolate the two angles
+ Rotate the character around its mid point.
+ The final character position is moved to the mid-point rather than start_x,start_y
*/

#include <kotuku/modules/filesystem.h>

#include "agg_path_length.h"
#include "text_word_ranges.h"
#include "../font_def.h"
#include "../text_shaping.h"
#include "../opentype.h"
#include "../../link/composite_modes.h"

const int DEFAULT_WEIGHT = 400;

objConfig *glFontConfig = nullptr;

//********************************************************************************************************************

class TextCursor {
private:
   void position(extVectorText *, int, int, bool);
   int  mColumn, mRow; // The column is the character position after taking UTF8 sequences into account.

public:
   APTR  timer;
   extVectorPolygon *vector;
   int  flash;
   int  preferredColumn; // Retained across consecutive vertical moves, including selection extension
   std::optional<double> preferredX; // Horizontal position retained across wrapped visual lines
   int  selectColumn, selectRow;

   TextCursor() :
      mColumn(0), mRow(0),
      timer(nullptr), vector(nullptr), flash(0), preferredColumn(-1),
      selectColumn(0), selectRow(0) { }

   ~TextCursor() {
      if (vector) { FreeResource(vector); vector = nullptr; }
      if (timer) { UpdateTimer(timer, 0); timer = 0; }
   }

   inline int column() { return mColumn; }
   inline int row() { return mRow; }

   inline void resetFlash() { flash = 0; }

   void selectedArea(extVectorText *Self, int *Row, int *Column, int *EndRow, int *EndColumn) const {
      if (selectRow < mRow) {
         *Row       = selectRow;
         *EndRow    = mRow;
         *Column    = selectColumn;
         *EndColumn = mColumn;
      }
      else if (selectRow IS mRow) {
         *Row       = selectRow;
         *EndRow    = mRow;
         if (selectColumn < mColumn) {
            *Column    = selectColumn;
            *EndColumn = mColumn;
         }
         else {
            *Column    = mColumn;
            *EndColumn = selectColumn;
         }
      }
      else {
         *Row       = mRow;
         *EndRow    = selectRow;
         *Column    = mColumn;
         *EndColumn = selectColumn;
      }
   }

   void move(extVectorText *, int, int, bool ValidateWidth = false);
   void extend(extVectorText *, int, int);
   void reset_vector(extVectorText *) const;
   void validate_position(extVectorText *) const;
};

//********************************************************************************************************************

class CharPos {
public:
   double x1, y1, x2, y2;
   double lineTop, lineHeight; // Full ascent-to-descent box, independent of the visible caret stroke.
   CharPos(double X1, double Y1, double X2, double Y2) :
      x1(X1), y1(Y1), x2(X2), y2(Y2), lineTop(Y1), lineHeight(Y2 - Y1) { }
};

//********************************************************************************************************************

enum class TextCharClass : uint8_t { WORD, SPACE, SEPARATOR };

class TextLine : public std::string {
public:
   TextLine() : std::string { } { }
   TextLine(const char *Value) : std::string{ Value } { }
   TextLine(const char *Value, size_t Total) : std::string{ Value, Total } { }
   TextLine(std::string Value) : std::string{ Value } { }

   std::vector<CharPos> chars;
   std::vector<agg::point_d> advances; // Positioned trailing edges are independent of the next insertion point.
   std::vector<int> wrapOffsets; // Byte offsets at which word-wrapping starts a new visual line
   std::vector<TextCharClass> characterClasses;
   bool classesValid = false;
   shaped_line_cache shaping;

   void invalidate_text() {
      classesValid = false;
      shaping.invalidate();
      chars.clear(); // Retain layout storage for the next generation.
      advances.clear();
      wrapOffsets.clear();
   }

   inline int charLength(uint32_t Offset = 0) const { // Total number of bytes used by the char at Offset
      return UTF8CharLength(c_str() + Offset);
   }

   inline int utf8CharOffset(uint32_t Char) const { // Convert a character index to its byte offset
      return UTF8CharOffset(c_str(), Char);
   }

   inline int utf8Length() const { // Total number of unicode characters in the string
      return classesValid ? int(characterClasses.size()) : UTF8Length(c_str());
   }

   inline int lastChar() const { // Return a direct offset to the start of the last character.
      return length() - UTF8PrevLength(c_str(), length());
   }

   inline int prevChar(uint32_t Offset) const { // Return the direct offset to a previous character.
      return Offset - UTF8PrevLength(c_str(), Offset);
   }
};

//********************************************************************************************************************

static ERR cursor_timer(class extVectorText *, int64_t, int64_t);
static std::string selected_text(class extVectorText *);
static void clear_selection(class extVectorText *);
static void selection_changed(class extVectorText *);
static void report_cursor_move(class extVectorText *);
static void rebuild_selection(class extVectorText *);
static bool replace_selection(class extVectorText *, std::string_view);
static void insert_char(class extVectorText *, int);
static void generate_text(class extVectorText *, agg::path_storage &Path);
static void raster_text_to_bitmap(class extVectorText *);
static bool key_event(evKey *, int, class extVectorText *);
static ERR routed_text_key(const evKey *, APTR);
static ERR reset_font(class extVectorText *, bool = false);
static ERR update_text_effects(class extVectorText *);
static void update_text_effect_region(class extVectorText *);
static ERR text_input_events(class extVector *Vector, const InputEvent *Events);
static ERR text_focus_event(class extVector *Vector, FM Event, OBJECTPTR EventObject, APTR Meta);
static void activate_text_input(class extVectorText *);

//********************************************************************************************************************

class extVectorText : public extVectorTextBase {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORTEXT;
   static constexpr CSTRING CLASS_NAME = "VectorText";
   using create = kt::Create<extVectorText>;

   std::vector<TextLine> txLines;
   std::vector<std::array<agg::point_d, 4>> txPointerCells;
   TClipRectangle<double> txPointerBounds = TCR_EXPANDING;
   TClipRectangle<double> txPaintBounds = { 0, 0, 0, 0 }; // Bounds extended to the descent and every contour
   FUNCTION txOnChange;
   FUNCTION txOnCursorMove;
   int txCursorUpdateDepth = 0;
   int txReportedRow = 0, txReportedColumn = 0, txReportedSelectRow = 0, txReportedSelectColumn = 0;
   bool txReportedSelection = false, txCursorChanged = false, txReportingCursor = false;
   double txInlineSize; // Enables word-wrapping
   double txParagraphSpacing = 0; // Extra distance after each hard line break, in pixels
   VTW txWrapMode = VTW::WORD; // Permitted break points when word-wrapping
   Unit txX = Unit(0), txY = Unit(0);
   double txTextLength;
   double txFontSize;  // Em size in pixels (CSS px; FreeType runs at 72 DPI so 1pt = 1px).  Always a whole number.
   double txWidth; // Width of the text computed by path generation.  Not for client use as GetBoundary() can be used for that.
   TClipRectangle<double> txMorphGlyphBounds = { 0, 0, 0, 0 }; // Stretch alignment excludes decoration contours
   double txStartOffset; // TODO
   double txSpacing; // TODO
   double txXOffset, txYOffset; // X,Y adjustment for ensuring that the cursor is visible.
   std::vector<double> txCharX, txCharY; // Absolute coordinates indexed by Unicode code point.
   std::vector<double> txDX, txDY; // A series of spacing adjustments that apply on a per-character level.
   std::vector<double> txRotate; // A series of angles that will rotate each individual character.
   objFont *txBitmapFont;
   objBitmap *txAlphaBitmap; // Host for the bitmap font texture
   extVectorImage *txBitmapImage;
   common_font *txHandle;
   TextCursor txCursor;
   extVectorPath *txSelection;
   std::string txSelectFill = "rgba(0,120,215,0.35)";
   bool txSelectionHidden = false;
   bool txHasFocus = false;
   bool txDragging = false, txDragPending = false, txMouseShift = false;
   APTR txDragTimer = nullptr;
   double txDragX = 0, txDragY = 0, txClickX = 0, txClickY = 0;
   int64_t txClickTime = 0;
   int txClickCount = 0, txClickSlop = 4;
   std::string txFamily; // Family name(s) as requested by the client
   std::string txAlias;  // The alias that txFamily was resolved through, if any
   std::string txFontStyle;
   std::string txFontSizeString;
   std::string txMergeStyle;  // Storage for reading the MergeStyle field
   std::string txCaretFill;
   font_def txDefinition;    // Current font definition.  Sole store for line height and spacing
   objVectorFilter *txEffects = nullptr; // Built from the shadow, glow and blend keys
   double txEffectMargin = 0; // The reach of the effects beyond the text's bounds
   double txDescent = 0; // Distance from the last baseline to the end of its cells.  Zero for bitmap fonts
   bool txEffectsPending = false;
   int     txKeyEvent;
   OBJECTID txFocusID;
   OBJECTID txShapeInsideID;   // Enable word-wrapping within this shape
   OBJECTID txShapeSubtractID; // Subtract this shape from the path defined by shape-inside
   int  txWrappedLines = 0; // Extra lines created by InlineSize word-wrapping, computed by path generation
   int  txLineLimit, txCharLimit;
   int  txWeight; // 100 - 300 (Light), 400 (Normal), 700 (Bold), 900 (Boldest)
   ALIGN txAlignFlags;
   VTXF  txFlags;
   bool txScaledFontSize;
   bool txPositionWarning = false;
// bool txSpacingAndGlyphs:1;

   bool has_positions() const {
      return not (txCharX.empty() and txCharY.empty() and txDX.empty() and txDY.empty() and txRotate.empty());
   }

   bool positioned_text() const {
      return has_positions() and not (txInlineSize or GuidePath or txBitmapFont);
   }

   bool needs_caret_geometry() const {
      return (txFlags & (VTXF::EDITABLE|VTXF::SELECTABLE)) != VTXF::NIL;
   }

   bool needs_pointer_cells() const {
      return (pointer_events() != VPE::AUTO) and has_input_boundary(this);
   }

   // The distance between baselines, given the natural pitch of the font.  A lineHeight with no unit is a multiple of
   // the em size.  The result is a whole number so that baselines stay on the pixel grid.

   double line_pitch(double Natural) const {
      if (not txDefinition.line_height) return Natural;
      auto &height = *txDefinition.line_height;
      const bool multiple = height.unit IS font_length::UNIT::NONE;
      const auto pitch = multiple ? height.value * txFontSize : height.pixels(txFontSize);
      return std::max(1.0, std::round(pitch));
   }

   double letter_spacing() const {
      return txDefinition.letter_spacing ? txDefinition.letter_spacing->pixels(txFontSize) : 0.0;
   }

   double word_spacing() const {
      return txDefinition.word_spacing ? txDefinition.word_spacing->pixels(txFontSize) : 0.0;
   }

   std::string_view features() const {
      return txDefinition.features ? std::string_view(*txDefinition.features) : std::string_view();
   }

   bool use_kerning() const {
      return ((txFlags & VTXF::NO_KERNING) IS VTXF::NIL) and
         (ot_reader::feature_value(features(), ot_reader::tag('k','e','r','n')).value_or(1) != 0);
   }

   // The requested features with VectorText's defaults added for any feature that is not stated.  Optional ligatures
   // (liga, clig) are not a default when letter spacing is non-zero, following CSS.  The result depends only on the
   // definition, so a change of font size or spacing distance doesn't invalidate the shaped lines.

   std::string effective_features() const {
      std::string settings(features());
      if (settings IS "none") return settings;
      const bool spaced = txDefinition.letter_spacing and (txDefinition.letter_spacing->value != 0);
      static constexpr std::pair<std::string_view, bool> DEFAULTS[] = { // Tag, optional ligature
         { "ccmp", false }, { "rvrn", false }, { "locl", false }, { "liga", true }, { "clig", true }, { "calt", false }
      };
      for (auto [ tag, ligature ] : DEFAULTS) {
         if (spaced and ligature) continue;
         if (ot_reader::feature_value(settings, ot_reader::tag(tag[0], tag[1], tag[2], tag[3])).has_value()) continue;
         if (not settings.empty()) settings += ", ";
         settings.append(tag).append(" 1");
      }
      return settings;
   }

   // REQUIREMENT: glFontMutex is held.  Size-only and layout-only changes reuse the shaped line.

   const std::vector<shaped_glyph> & shaped_line(TextLine &Line) {
      auto &point = *(freetype_font::ft_point *)txHandle;
      const auto settings = effective_features();
      auto table = (settings IS "none") ? nullptr : &point.font->get_gsub();
      auto positioning = (settings IS "none") ? nullptr : &point.font->get_gpos();
      const auto coordinates = ((table and table->has_variations()) or
         (positioning and positioning->marks_enabled())) ? point.normalised_coordinates() :
         std::span<const int>();
      return Line.shaping.get(point.font->face, Line, point.axis, settings, table, coordinates, positioning);
   }

   // Changes the em size.  Text effects and a stroke width in `em` units follow it, unless StrokeWidth has been
   // set directly since.

   void change_font_size(double Size) {
      const auto &width = txDefinition.stroke_width;
      const bool follow = width and (width->unit IS font_length::UNIT::EM);
      txFontSize = Size;
      if (txDefinition.shadow or txDefinition.glow) txEffectsPending = true;
      if (follow) {
         Unit value(width->pixels(txFontSize));
         VECTOR_SET_StrokeWidth(this, value);
      }
   }

   // Paragraph spacing is a whole number so that baselines stay on the pixel grid.

   double paragraph_spacing() const {
      return std::round(txParagraphSpacing);
   }

   // The wrap mode used by layout.  SECRET text always wraps at whitespace, so that the line breaks do not reveal
   // where symbols occur in the hidden string.

   VTW effective_wrap_mode() const {
      return ((txFlags & VTXF::SECRET) != VTXF::NIL) ? VTW::WORD : txWrapMode;
   }

   extVectorText(objMetaClass *ClassPtr, OBJECTID ObjectID) : extVectorTextBase(ClassPtr, ObjectID) {
      txFontStyle     = "Regular";
      GeneratePath    = (void (*)(extVector *, agg::path_storage &))&generate_text;
      StrokeWidth     = 0.0;
      txWeight        = DEFAULT_WEIGHT;
      txFontSize      = 16; // Pixel units, equivalent to 12pt
      txCharLimit     = 0x7fffffff;
      txFamily        = "Noto Sans";
      Fill.Colour     = FRGB(1, 1, 1, 1);
      PaintOrder      = uint8_t(VPO::STROKE_FILL_MARKERS); // Outlines sit beneath the glyphs by default
      DisableHitTesting = true;
   }

   ~extVectorText() {
      if (txHandle) {
         // TODO: This would be a good opportunity to garbage-collect stale glyphs
      }

      auto parent_view = ((extVector *)this)->ParentView;
      if ((parent_view) and (not parent_view->terminating()) and (parent_view->Scene) and
            (parent_view->Scene->SurfaceID)) {
         parent_view->subscribeInput(JTYPE::NIL, C_FUNCTION(text_input_events));
      }

      if (txDragTimer) UpdateTimer(txDragTimer, 0);
      if (txEffects) {
         if (Filter IS (extVectorFilter *)txEffects) assign_filters(this, {});
         FreeResource(txEffects);
      }
      if (txSelection) FreeResource(txSelection);
      if (txBitmapImage)  FreeResource(txBitmapImage);
      if (txAlphaBitmap)  FreeResource(txAlphaBitmap);
      if (txKeyEvent)     gfx::UnsubscribeKeyboard(txKeyEvent);
      release_callback(txOnChange);
      release_callback(txOnCursorMove);

      if (txFocusID) {
         if (kt::ScopedObjectLock<extVector> focus(txFocusID, 5000); focus.granted()) {
            focus->subscribeFeedback(FM::NIL, C_FUNCTION(text_focus_event));
         }
      }
   }
};

//********************************************************************************************************************

const int * text_fill_gamma(extVector *Vector)
{
   if (Vector->classID() != CLASSID::VECTORTEXT) return nullptr;
   auto font = ((extVectorText *)Vector)->txHandle;
   if (font and (font->type IS CF_FREETYPE) and ((freetype_font::ft_point *)font)->increase_contrast()) {
      return small_text_gamma();
   }
   return nullptr;
}

//********************************************************************************************************************
static constexpr auto glTextDecorationFlags = VTXF::UNDERLINE|VTXF::OVERLINE|VTXF::LINE_THROUGH;

// The length fields are shortcuts for the equivalent MergeStyle keys.  A scaled Unit is relative to the font size,
// and corresponds to a key in the unit given by ScaledUnit.

static void get_length_unit(extVectorText *Self, const std::optional<font_length> &Length, Unit &Value)
{
   if (not Length) Value = Unit(0);
   else if ((Length->unit IS font_length::UNIT::EM) or (Length->unit IS font_length::UNIT::NONE)) {
      Value = Unit(Length->value, FD_SCALED);
   }
   else Value = Unit(Length->pixels(Self->txFontSize));
}

static void set_length_unit(extVectorText *Self, std::optional<font_length> &Length, const Unit &Value,
   font_length::UNIT ScaledUnit)
{
   if ((not Value.defined()) or (Value.Value IS 0)) Length.reset();
   else Length = font_length { Value.Value, Value.scaled() ? ScaledUnit : font_length::UNIT::PX };
   reset_path(Self);
}

//********************************************************************************************************************
// Nested editing helpers may move both endpoints several times.  Report only their final state, after OnChange.

class CursorUpdate {
   extVectorText *mText;

public:
   explicit CursorUpdate(extVectorText *Text) : mText(Text) { mText->txCursorUpdateDepth++; }
   ~CursorUpdate() {
      if (--mText->txCursorUpdateDepth IS 0) report_cursor_move(mText);
   }
};

//********************************************************************************************************************

freetype_font::~freetype_font() {
   if (face) { FT_Done_Face(face); face = nullptr; }
}

//********************************************************************************************************************

inline void report_change(extVectorText *Self)
{
   Self->txCursorChanged = true;
   if (Self->txOnChange.stale()) release_callback(Self->txOnChange);
   else if (Self->txOnChange.isC()) {
      auto routine = (void (*)(extVectorText *))Self->txOnChange.Routine;
      kt::SwitchContext context(Self->txOnChange.Context);
      routine(Self);
   }
   else if (Self->txOnChange.isScript()) {
      sc::Call(Self->txOnChange, std::to_array<ScriptArg>({
         { "VectorText", Self, FD_OBJECTPTR }
      }));
   }
}

//********************************************************************************************************************
// Measure the word at the start of String, for word-wrapping.  The word ends at whitespace, a control character or
// the end of the string.  Bytes are compared unsigned, so that the bytes of multi-byte UTF-8 characters belong to the
// word.  Returns the length of the word in bytes and in characters.

struct WordExtent {
   int bytes, chars;
};

static WordExtent word_extent(const char *String)
{
   WordExtent word = { 0, 0 };
   while ((String[word.bytes]) and (uint8_t(String[word.bytes]) > 0x20)) {
      for (++word.bytes; (String[word.bytes] & 0xc0) IS 0x80; word.bytes++);
      word.chars++;
   }
   return word;
}

//********************************************************************************************************************
// Symbols after which a line may break in VTW::SYMBOL and VTW::ANYWHERE modes.  Changes to this list must be
// reflected in the WrapMode documentation.

static constexpr bool is_break_symbol(char Char)
{
   switch (Char) {
      case '/': case '\\': case '-': case '_': case '?': case '&': case '=': return true;
      default: return false;
   }
}

//********************************************************************************************************************
// Measure the wrapping segment at the start of String.  A segment is the unit that word-wrapping measures and moves
// to a new line.  In VTW::WORD mode a segment is a whole word, as for word_extent().  In the other modes a word is
// also split after each break symbol, unless:
//
//   1. The symbol is the last character of the word.
//   2. The next character is also a break symbol, so that runs such as // and -- stay together.
//   3. The symbol is a '-' in the run of hyphens that starts a word, as in -5 and --log-warning.
//   4. The symbol is a '-' that is followed by a digit, as in x-1.
//
// WordStart is true if String is the start of a word rather than the continuation of one.  Returns the length of the
// segment in bytes and in characters.

static WordExtent segment_extent(const char *String, VTW Mode, bool WordStart)
{
   if (Mode IS VTW::WORD) return word_extent(String);

   WordExtent segment = { 0, 0 };
   bool leading_hyphens = WordStart;
   while ((String[segment.bytes]) and (uint8_t(String[segment.bytes]) > 0x20)) {
      const char current = String[segment.bytes];
      for (++segment.bytes; (String[segment.bytes] & 0xc0) IS 0x80; segment.bytes++);
      segment.chars++;

      if ((leading_hyphens) and (current != '-')) leading_hyphens = false;

      if (!is_break_symbol(current)) continue;

      const char next = String[segment.bytes];
      if (uint8_t(next) <= 0x20) break; // Rule 1: the end of the word also ends the segment
      if (is_break_symbol(next)) continue; // Rule 2
      if (current IS '-') {
         if (leading_hyphens) continue; // Rule 3
         if ((next >= '0') and (next <= '9')) continue; // Rule 4
      }
      break;
   }
   return segment;
}

//********************************************************************************************************************

// True for the characters that receive word spacing.

static constexpr bool is_word_gap(uint32_t Unicode)
{
   return (Unicode IS 0x20) or (Unicode IS 0xa0);
}

//********************************************************************************************************************
// Letter spacing is applied between characters and not after the last character of a line.  Zero-advance glyphs such
// as combining marks receive none, so that they stay attached to their base character.

static double string_width(extVectorText *Self, std::span<const shaped_glyph> Glyphs)
{
   const std::lock_guard lock(glFontMutex);

   auto pt = (freetype_font::ft_point *)Self->txHandle;

   FT_Activate_Size(pt->ft_size);

   const bool kern = Self->use_kerning();
   double len     = 0;
   double widest  = 0;
   int prev_glyph = 0;
   const double letter_spacing = Self->letter_spacing();
   const double word_spacing = Self->word_spacing();
   bool line_started = false;
   uint32_t previous_cluster = 0xffffffff;
   uint32_t spaced_cluster = 0xffffffff;
   for (const auto &shaped : Glyphs) {
      if (shaped.unicode IS '\n') {
         if (widest < len) widest = len;
         len = 0;
         prev_glyph = 0; // Kerning does not apply across lines
         line_started = false;
      }
      else {
         auto &glyph = pt->get_glyph_by_index(shaped.glyph);
         len += glyph.adv_x;
         if (glyph.adv_x != 0) {
            if (line_started and (shaped.cluster != spaced_cluster)) len += letter_spacing;
            line_started = true;
            spaced_cluster = shaped.cluster;
         }
         if ((shaped.cluster != previous_cluster) and is_word_gap(shaped.unicode)) len += word_spacing;
         if (shaped.glyph != shaped_glyph::INVISIBLE) {
            if (kern) len += pt->kerning(prev_glyph, glyph.glyph_index);
            prev_glyph = glyph.glyph_index;
         }
      }
      previous_cluster = shaped.cluster;
   }

   if (widest > len) return widest;
   else return len;
}

static double string_width(extVectorText *Self, TextLine &Line)
{
   const std::lock_guard lock(glFontMutex);
   return string_width(Self, Self->shaped_line(Line));
}

//********************************************************************************************************************

static ERR set_text_components(extVectorText *Self, std::vector<double> &Values, std::span<const double> Array)
{
   if (not std::ranges::all_of(Array, [](double Value) { return std::isfinite(Value); })) return ERR::InvalidValue;
   Values.assign(Array.begin(), Array.end());
   reset_path(Self);
   return ERR::Okay;
}

//********************************************************************************************************************
// Returns the width of the codepoint at ByteOffset.  A ligature's advance is divided equally between the codepoints
// of its cluster.

static double codepoint_width(extVectorText *Self, TextLine &Line, uint32_t ByteOffset)
{
   const std::lock_guard lock(glFontMutex);
   const auto &shaped = Self->shaped_line(Line);
   auto found = std::upper_bound(shaped.begin(), shaped.end(), ByteOffset,
      [](uint32_t Offset, const shaped_glyph &Glyph) { return Offset < Glyph.cluster; });

   size_t first = (found IS shaped.begin()) ? 0 : size_t(found - shaped.begin() - 1);
   while (first and (shaped[first - 1].cluster IS shaped[first].cluster)) first--;

   size_t end = first;
   uint32_t count = 0;
   while ((end < shaped.size()) and (shaped[end].cluster IS shaped[first].cluster)) {
      count += shaped[end++].codepoints;
   }

   if (not count) return 0;
   return string_width(Self, std::span<const shaped_glyph>(shaped).subspan(first, end - first)) / count;
}

/*********************************************************************************************************************
-ACTION-
Clipboard: Copies, cuts or pastes selected text through the system clipboard.

`CLIPMODE::COPY` copies #SelectedText as UTF-8.  `CLIPMODE::CUT` copies the selection and removes it only after the
clipboard accepts the text.  Both operations leave the clipboard and text unchanged when nothing is selected or
`VTXF::SECRET` is set in #TextFlags.

`CLIPMODE::PASTE` replaces the selection, or inserts at the cursor when nothing is selected.  CRLF and CR line endings
are normalised to LF.  With #LineLimit set to 1, each line ending becomes a space.  Other line limits reject a paste
that would exceed the limit after replacing the selected rows.  #CharLimit truncates each resulting line in character
columns, matching keyboard editing.  Text after a null byte is ignored.

Cut and paste require `VTXF::EDITABLE`.  Copy does not change the selection or call #OnChange.  Cut and paste call
#OnChange once if the text changes.

-ERRORS-
Okay: The operation completed, or there was nothing to copy or change.
NullArgs
Args: The clipboard mode is not supported.
ReadOnly: Cut or paste was requested for non-editable text.
NoData: No text is available to paste.
CreateObject: The Clipboard object could not be created.
OpenFile: The clipboard file could not be opened.
OutOfRange: The clipboard file is too large to read.
-END-

*********************************************************************************************************************/

static ERR VECTORTEXT_Clipboard(extVectorText *Self, struct acClipboard *Args)
{
   CursorUpdate update(Self);
   if ((not Args) or (Args->Mode IS CLIPMODE::NIL)) return ERR::NullArgs;
   if ((Args->Mode != CLIPMODE::COPY) and (Args->Mode != CLIPMODE::CUT) and
       (Args->Mode != CLIPMODE::PASTE)) return ERR::Args;
   if ((Args->Mode != CLIPMODE::COPY) and ((Self->txFlags & VTXF::EDITABLE) IS VTXF::NIL)) {
      return ERR::ReadOnly;
   }

   if (Args->Mode != CLIPMODE::PASTE) {
      const auto text = selected_text(Self);
      if (text.empty()) return ERR::Okay;
      objClipboard::create clipboard = { };
      if (not clipboard.ok()) return ERR::CreateObject;
      if (auto error = clipboard->addText(text); error != ERR::Okay) return error;
      if ((Args->Mode IS CLIPMODE::CUT) and replace_selection(Self, "")) report_change(Self);
      return ERR::Okay;
   }

   objClipboard::create clipboard = { };
   if (not clipboard.ok()) return ERR::CreateObject;
   kt::vector<std::string> files;
   if (auto error = clipboard->getFiles(CLIPTYPE::TEXT, 0, nullptr, files, nullptr);
       error != ERR::Okay) return error;
   if (files.empty()) return ERR::NoData;

   objFile::create file = { fl::Path(files[0]), fl::Flags(FL::READ) };
   if (not file.ok()) return ERR::OpenFile;
   int64_t size;
   if (auto error = file->getSize(size); error != ERR::Okay) return error;
   if (size <= 0) return ERR::NoData;
   if (size > 0x7fffffff) return ERR::OutOfRange;

   std::string content(size_t(size), '\0');
   int length;
   if (auto error = file->read(std::span<int8_t>((int8_t *)content.data(), content.size()), &length);
       error != ERR::Okay) return error;
   content.resize(size_t(length));
   if (auto end = content.find('\0'); end != std::string::npos) content.resize(end);
   if (content.empty()) return ERR::NoData;

   std::string text;
   text.reserve(content.size());
   for (size_t i=0; i < content.size(); i++) {
      auto ch = content[i];
      if (ch IS '\r') {
         if ((i + 1 < content.size()) and (content[i + 1] IS '\n')) i++;
         ch = '\n';
      }
      if ((ch IS '\n') and (Self->txLineLimit IS 1)) ch = ' ';
      text += ch;
   }
   if (replace_selection(Self, text)) report_change(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
DeleteLine: Deletes any line number.

This method deletes lines from a text object.  You only need to specify the line number to have it deleted.  If the
line number does not exist, then the call will fail.  The text graphic will be updated as a result of calling this
method.

-INPUT-
int Line: The line number that you want to delete.  If negative, the last line will be deleted.

-ERRORS-
Okay: The line was deleted.
Args: The Line value was out of the valid range.

-TAGS-
mutates-object
-END-

*********************************************************************************************************************/

static ERR VECTORTEXT_DeleteLine(extVectorText *Self, struct vt::DeleteLine *Args)
{
   CursorUpdate update(Self);
   if (Self->txLines.empty()) return ERR::Okay;
   const bool changed = (Self->txLines.size() > 1) or not Self->txLines.front().empty();

   if ((not Args) or (Args->Line < 0)) Self->txLines.pop_back();
   else if ((size_t)Args->Line < Self->txLines.size()) Self->txLines.erase(Self->txLines.begin() + Args->Line);
   else return ERR::Args;

   Self->txCursorChanged |= changed;
   mark_dirty(Self, RC::BASE_PATH);

   if ((Args) and (Self->txCursor.row() IS Args->Line)) {
      Self->txCursor.move(Self, Self->txCursor.row(), 0);
   }
   else if ((size_t)Self->txCursor.row() >= Self->txLines.size()) {
      Self->txCursor.move(Self, Self->txLines.size()-1, Self->txCursor.column());
   }

   clear_selection(Self);

   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
SelectArea: Selects an area of text.

SelectArea() marks a region of text as selected, starting at the position given by `Row` and `Column`.  The cursor is
moved to the end of the region at `EndRow` and `EndColumn`, which may come before the start for a reversed selection.
Columns are character positions, so UTF-8 sequences count as one column each.  A negative `EndRow` refers to the
last line and a negative `EndColumn` refers to the end of its line, so `SelectArea(0, 0, -1, -1)` selects all of the
text.  Positions beyond the text are clamped to its limits.

While an area is selected the `AREA_SELECTED` bit is set in #TextFlags.  For editable text, the next character typed,
or a press of Backspace, Delete, Clear or Enter, will replace or delete the selected text.  Moving the cursor without
extending the selection deselects the area.

Text with `VTXF::EDITABLE` or `VTXF::SELECTABLE` displays the selected area with the #SelectFill painter.  The highlight
is hidden when focus is lost and restored when focus returns; the selection range is retained.

If the start and end positions are identical, the cursor is moved and no area is selected.

-INPUT-
int Row: The line at which the selection starts.
int Column: The character column at which the selection starts.
int EndRow: The line at which the selection ends.  If negative, the last line is used.
int EndColumn: The character column at which the selection ends.  If negative, the end of the line is used.

-ERRORS-
Okay: The area was selected.
NullArgs: No arguments were provided.
NoData: The object contains no text.

-TAGS-
mutates-object
-END-

*********************************************************************************************************************/

static ERR VECTORTEXT_SelectArea(extVectorText *Self, struct vt::SelectArea *Args)
{
   CursorUpdate update(Self);
   if (not Args) return ERR::NullArgs;
   if (Self->txLines.empty()) return ERR::NoData;

   auto last_row = int(Self->txLines.size()) - 1;

   auto row = std::clamp(Args->Row, 0, last_row);
   auto column = std::clamp(Args->Column, 0, Self->txLines[row].utf8Length());

   auto end_row = (Args->EndRow < 0) ? last_row : std::min(Args->EndRow, last_row);
   auto end_length = Self->txLines[end_row].utf8Length();
   auto end_column = (Args->EndColumn < 0) ? end_length : std::min(Args->EndColumn, end_length);

   Self->txCursor.move(Self, row, column);
   Self->txCursor.extend(Self, end_row, end_column);

   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
GetCaretBounds: Returns the line box at a character position.

Use GetCaretBounds to find where the caret sits at a given character position, for example to position a popup or
scroll a container so that the cursor stays in view.  The result describes a vertical line: X is the caret position,
and Y and Height cover the line from the font's ascent to its descent.

Coordinates are in the parent viewport's coordinate space and include the scroll offset that keeps the cursor visible.
Transforms applied to the VectorText are not included.

Out-of-range Row and Column values are clamped to the nearest valid position.  A Column equal to the length of the line
returns the position after the last character.

Caret geometry is only maintained when `VTXF::EDITABLE` or `VTXF::SELECTABLE` is set in #TextFlags.  The text layout
is regenerated if necessary before the bounds are read.

-INPUT-
int Row: Logical row, or a negative value for the current cursor row.
int Column: Character column, or a negative value for the current cursor column.
&double X: Receives the horizontal caret position.
&double Y: Receives the top of the line box.
&double Height: Receives the full ascent-to-descent height.

-ERRORS-
Okay
NullArgs
NoData: Neither `EDITABLE` nor `SELECTABLE` is set in #TextFlags, or no caret positions have been calculated.
NoSupport: The text follows a guide path.
-END-

*********************************************************************************************************************/

static ERR VECTORTEXT_GetCaretBounds(extVectorText *Self, struct vt::GetCaretBounds *Args)
{
   if (not Args) return ERR::NullArgs;

   validate_object_link(Self->GuidePath);
   if (Self->GuidePath) return ERR::NoSupport;
   if (not Self->needs_caret_geometry()) return ERR::NoData;

   gen_vector_tree(Self);

   if (Self->txLines.empty()) return ERR::NoData;

   const auto row = std::clamp(Args->Row < 0 ? Self->txCursor.row() : Args->Row, 0, int(Self->txLines.size()) - 1);
   const auto &line = Self->txLines[row];

   if (line.chars.empty()) return ERR::NoData;

   const auto column = std::clamp(Args->Column < 0 ? Self->txCursor.column() : Args->Column,
      0, int(line.chars.size()) - 1);
   const auto &caret = line.chars[column];

   Args->X = Self->FinalX - Self->txXOffset + caret.x1;
   Args->Y = Self->FinalY - Self->txYOffset + caret.lineTop;
   Args->Height = caret.lineHeight;
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR VECTORTEXT_Init(extVectorText *Self)
{
   if (Self->needs_caret_geometry()) {
      if (not Self->txFocusID) {
         if (Self->ParentView) Self->txFocusID = Self->ParentView->UID;
      }

      if (kt::ScopedObjectLock<extVector> focus(Self->txFocusID, 5000); focus.granted()) {
         focus->subscribeFeedback(FM::HAS_FOCUS|FM::CHILD_HAS_FOCUS|FM::LOST_FOCUS, C_FUNCTION(text_focus_event));
      }

      // The editing cursor inherits transforms from the VectorText as a direct child.

      if ((Self->txFlags & VTXF::EDITABLE) != VTXF::NIL) {
         Self->txCursor.vector = extVectorPolygon::create::global(
            fl::Name("VTCaret"),
            fl::X1(0), fl::Y1(0), fl::X2(1), fl::Y2(1),
            fl::Closed(false),
            fl::Stroke(Self->txCaretFill.empty() ? Self->FillString : Self->txCaretFill),
            fl::StrokeWidth(1.25),
            fl::Visibility(VIS::HIDDEN));
         if (not Self->txCursor.vector) return ERR::CreateObject;
         if (Self->txCaretFill.empty() and Self->FillString.empty()) {
            Self->txCursor.vector->setStrokeColour(Self->Fill.Colour);
         }
      }

      Self->txSelection = extVectorPath::create::global(
         fl::Name("VTSelection"), fl::Owner(Self->UID), fl::Fill(Self->txSelectFill),
         fl::StrokeWidth(0), fl::Visibility(VIS::HIDDEN));
      if (not Self->txSelection) return ERR::CreateObject;
      Self->txSelection->DisableHitTesting = true;
      if (Self->txCursor.vector) acMoveToFront(Self->txCursor.vector);

      if (Self->txLines.empty()) Self->txLines.emplace_back(std::string(""));

      if ((Self->ParentView) and (Self->ParentView->Scene->SurfaceID)) {
         Self->ParentView->subscribeInput(JTYPE::BUTTON|JTYPE::MOVEMENT, C_FUNCTION(text_input_events));
      }
   }

   if (auto error = reset_font(Self, true); error != ERR::Okay) return error;
   return Self->txEffectsPending ? update_text_effects(Self) : ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Align: Defines the alignment of the text string.

This field specifies the horizontal alignment of the text string.  The standard alignment flags are supported in the
form of `ALIGN::LEFT`, `ALIGN::HORIZONTAL` and `ALIGN::RIGHT`.

Each line of multi-line or word-wrapped text is aligned individually about #X, so right-aligned rows end at #X and
centred rows are centred on it.  Whitespace at the end of a word-wrapped row is ignored, and the alignment has no
effect on text that follows a guide path.  To justify text, set `VTXF::JUSTIFY` in #TextFlags.

In addition, the SVG equivalent values of `start`, `middle` and `end` are supported and map directly to the formerly
mentioned align flags.

*********************************************************************************************************************/

static ERR TEXT_GET_Align(extVectorText *Self, ALIGN *Value)
{
   *Value = Self->txAlignFlags;
   return ERR::Okay;
}

static ERR TEXT_SET_Align(extVectorText *Self, ALIGN Value)
{
   Self->txAlignFlags = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
CaretFill: Defines a custom painter for the caret in editing mode.

Setting the CaretFill overrides the default painter used for the caret.

*********************************************************************************************************************/

static ERR TEXT_GET_CaretFill(extVectorText *Self, std::string_view &Value)
{
   Value = Self->txCaretFill;
   return ERR::Okay;
}

static ERR TEXT_SET_CaretFill(extVectorText *Self, const std::string_view &Value)
{
   if (Value.empty()) Self->txCaretFill.clear();
   else Self->txCaretFill = Value;

   if (Self->txCursor.vector) Self->txCursor.vector->setStroke(Value);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
CharLimit: Limits the characters allowed on each logical line during editing.
Range: [0,)

CharLimit sets the maximum number of characters on each logical line, counted in UTF-8 characters rather than bytes.
The limit applies to each line separately, not to the text as a whole.  Use #LineLimit to restrict the number of lines.

The limit applies to keyboard input and to pastes made through the #Clipboard() action.  If an edit would exceed the
limit, the line is cut off at the limit and any characters past that point are discarded.  Deletions are always
permitted.

Writing to the #String field bypasses the limit, and reducing CharLimit does not shorten existing text.  The default
value is the maximum positive 32-bit integer, so there is effectively no limit.  A value of 0 prevents any characters
from being entered.  Negative values are rejected with `ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR TEXT_GET_CharLimit(extVectorText *Self, int *Value)
{
   *Value = Self->txCharLimit;
   return ERR::Okay;
}

static ERR TEXT_SET_CharLimit(extVectorText *Self, int Value)
{
   if (Value < 0) return ERR::OutOfRange;

   Self->txCharLimit = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
CursorColumn: The current column position of the cursor.
Range: [0,)

*********************************************************************************************************************/

static ERR TEXT_GET_CursorColumn(extVectorText *Self, int *Value)
{
   *Value = Self->txCursor.column();
   return ERR::Okay;
}

static ERR TEXT_SET_CursorColumn(extVectorText *Self, int Value)
{
   if (Value >= 0) {
      Self->txCursor.move(Self, Self->txCursor.row(), Value, true);
      return ERR::Okay;
   }
   else return ERR::InvalidValue;
}

/*********************************************************************************************************************
-FIELD-
CursorRow: The current line position of the cursor.
Range: [0,)

*********************************************************************************************************************/

static ERR TEXT_GET_CursorRow(extVectorText *Self, int *Value)
{
   *Value = Self->txCursor.row();
   return ERR::Okay;
}

static ERR TEXT_SET_CursorRow(extVectorText *Self, int Value)
{
   if (Value >= 0) {
      Self->txCursor.move(Self, Value, Self->txCursor.column(), true);
      return ERR::Okay;
   }
   else return ERR::InvalidValue;
}

/*********************************************************************************************************************
-FIELD-
Descent: The font descent measured in pixels.

Use Descent to retrieve the height of the font descent region, which is the space reserved below the baseline.  The
value is measured in the same pixel units as #FontSize, so it is unaffected by the display density and is subject to
the same transforms as the text.

*********************************************************************************************************************/

static ERR TEXT_GET_Descent(extVectorText *Self, int *Value)
{
   if (not Self->txHandle) {
      if (auto error = reset_font(Self); error != ERR::Okay) return error;
   }

   if (Self->txHandle->type IS CF_BITMAP) *Value = Self->txBitmapFont->Gutter;
   else if (Self->txHandle->type IS CF_FREETYPE) {
      *Value = ((freetype_font::ft_point *)Self->txHandle)->descent;
   }
   else *Value = 1;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
DisplayHeight: The font height measured in pixels.

Use DisplayHeight to retrieve the height of the font, measured in the same pixel units as #FontSize.  For scalable
fonts the value is the sum of the ascent and #Descent.  The value does not account for the display density or for
transforms applied to the text.

*********************************************************************************************************************/

static ERR TEXT_GET_DisplayHeight(extVectorText *Self, int *Value)
{
   if (not Self->txHandle) {
      if (auto error = reset_font(Self); error != ERR::Okay) return error;
   }

   if (Self->txBitmapFont) *Value = Self->txBitmapFont->MaxHeight;
   else if (Self->txHandle->type IS CF_FREETYPE) {
      *Value = ((freetype_font::ft_point *)Self->txHandle)->height;
   }
   else *Value = 1;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
DisplaySize: The FontSize converted to points.

DisplaySize returns the #FontSize converted from pixels to points at the fixed reference density of 96 DPI, calculated
as `FontSize * 72 / 96` and truncated to an integer.  For example, a #FontSize of `16` returns `12`.  The display
density is not taken into account.

This value matches #Point, except that #Point is rounded to the nearest integer rather than truncated.

*********************************************************************************************************************/

static ERR TEXT_GET_DisplaySize(extVectorText *Self, int *Value)
{
   if (not Self->txHandle) {
      if (auto error = reset_font(Self); error != ERR::Okay) return error;
   }

   *Value = int(Self->txFontSize * 72.0 / DISPLAY_DPI);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
CharX: Absolute X coordinates for individual characters in straight outline text.

Index by Unicode code point in #String, counting line breaks.  An entry overrides #X for the corresponding
character in user coordinates.  NaN or a missing entry leaves that axis at its current pen position.  Positions
apply at shaping cluster boundaries in unwrapped text.

*********************************************************************************************************************/

static ERR TEXT_GET_CharX(extVectorText *Self, std::span<double> &Array)
{
   Array = Self->txCharX;
   return ERR::Okay;
}

static ERR TEXT_SET_CharX(extVectorText *Self, std::span<const double> &Array)
{
   Self->txCharX.assign(Array.begin(), Array.end());
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
CharY: Absolute Y coordinates for individual characters in straight outline text.

Index by Unicode code point in #String, counting line breaks.  An entry overrides #Y for the corresponding
character in user coordinates.  NaN or a missing entry leaves that axis at its current pen position.  Positions
apply at shaping cluster boundaries in unwrapped text.

*********************************************************************************************************************/

static ERR TEXT_GET_CharY(extVectorText *Self, std::span<double> &Array)
{
   Array = Self->txCharY;
   return ERR::Okay;
}

static ERR TEXT_SET_CharY(extVectorText *Self, std::span<const double> &Array)
{
   Self->txCharY.assign(Array.begin(), Array.end());
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
DX: Horizontal displacements for individual characters in straight, unwrapped outline text.

Values are incremental shifts in user coordinates, indexed by Unicode code point in #String, counting line breaks.
Each value moves the pen before drawing the corresponding character.  Missing entries add no shift.  A new absolute
#CharX coordinate resets that axis before the displacement is applied.  Within a shaping cluster, displacements
after the first code point carry forward to the next cluster.

*********************************************************************************************************************/

static ERR TEXT_GET_DX(extVectorText *Self, std::span<double> &Array)
{
   if (not Self->txRelativeDX.empty()) gen_vector_tree(Self);
   Array = Self->txDX;
   return ERR::Okay;
}

static ERR TEXT_SET_DX(extVectorText *Self, std::span<const double> &Array)
{
   auto error = set_text_components(Self, Self->txDX, Array);
   if (error IS ERR::Okay) Self->txRelativeDX.clear();
   return error;
}

/*********************************************************************************************************************
-FIELD-
DY: Adjusts vertical spacing on a per-character basis.

This field follows the same rules described in #DX.

*********************************************************************************************************************/

static ERR TEXT_GET_DY(extVectorText *Self, std::span<double> &Array)
{
   if (not Self->txRelativeDY.empty()) gen_vector_tree(Self);
   Array = Self->txDY;
   return ERR::Okay;
}

static ERR TEXT_SET_DY(extVectorText *Self, std::span<const double> &Array)
{
   auto error = set_text_components(Self, Self->txDY, Array);
   if (error IS ERR::Okay) Self->txRelativeDY.clear();
   return error;
}

/*********************************************************************************************************************
-FIELD-
Face: Defines the font face/family to use in rendering the text string.

The family name of the principal font for rendering text is specified here.

It is possible to list multiple fonts in CSV format in case the first-choice font is unavailable.  For instance,
`Arial,Noto Sans` would select the Noto Sans font if Arial was unavailable in the font database.  The name of the
closest matching font will be stored as the Face value.

*********************************************************************************************************************/

static ERR TEXT_GET_Face(extVectorText *Self, std::string_view &Value)
{
   Value = Self->txFamily;
   return ERR::Okay;
}

static ERR TEXT_SET_Face(extVectorText *Self, const std::string_view &Value)
{
   if (Value.empty()) return ERR::InvalidValue;

   std::string_view name, alias;
   if (!fnt::ResolveFamilyName(Value, &name, &alias)) {
      Self->txFamily = name.empty() ? "Noto Sans" : name;
      Self->txAlias  = alias;
   }
   else {
      Self->txFamily = "Noto Sans"; // Better to resort to a default than fail completely
      Self->txAlias.clear();
   }

   if (Self->initialised()) return reset_font(Self);

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Fill: Defines the fill painter using SVG's IRI format.

The painter used for filling a vector path can be defined through this field using SVG compatible formatting.  The
string is parsed through the ~Vector.ReadPainter() function.  Please refer to it for further details on
valid formatting.

Fallback colours and layered fill painters are supported in the same way as the @Vector.Fill field.  Please refer to it
for further details.

*********************************************************************************************************************/

// Override the existing Vector Fill field - this is required for bitmap fonts as they need a path reset to be
// triggered when decorative changes occur.

static ERR TEXT_GET_Fill(extVectorText *Self, std::string_view &Value)
{
   Value = Self->FillString;
   return ERR::Okay;
}

static ERR TEXT_SET_Fill(extVectorText *Self, const std::string_view &Value)
{
   Self->FillString.clear();
   Self->reset_fill();

   if (Value.empty()) {
      return ERR::Okay;
   }

   bool painted;
   if (auto error = read_fill_painters(Self->Scene, Value, Self->Fill, Self->ExtFill, painted); !error) {
      Self->FillPainted = painted;
      Self->FillString = Value;

      // Bitmap font reset/redraw required
      if (Self->txBitmapFont) reset_path(Self);

      return ERR::Okay;
   }
   else {
      Self->reset_fill();
      return error;
   }
}

/*********************************************************************************************************************
-FIELD-
Focus: Refers to the object that will be monitored for user focussing.

A VectorText object with `VTXF::EDITABLE` or `VTXF::SELECTABLE` becomes active when its nearest viewport receives the
focus.  Setting the Focus field to a different vector in the scene graph redirects monitoring to it.

Changing this value post-initialisation has no effect.

*********************************************************************************************************************/

static ERR TEXT_GET_Focus(extVectorText *Self, OBJECTID *Value)
{
   *Value = Self->txFocusID;
   return ERR::Okay;
}

static ERR TEXT_SET_Focus(extVectorText *Self, OBJECTID Value)
{
   Self->txFocusID = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Font: Copies key meta information from a Font or other VectorText to create a matching text object.

To create a VectorText object that uses a matching typeset from another @Font or VectorText object, set this field
with a reference to that object.  This can only be done prior to initialisation and the other object must have been
initialised.

*********************************************************************************************************************/

static ERR TEXT_SET_Font(extVectorText *Self, OBJECTPTR Value)
{
   // Setting the Font with a reference to an external font object will copy across the configuration of
   // that font.  It is recommended that the external font is initialised beforehand.

   if (Value->baseClassID() IS CLASSID::FONT) {
      auto other = (objFont *)Value;

      Self->txFamily         = other->Face.empty() ? "Noto Sans" : other->Face;
      Self->txAlias.clear();
      Self->change_font_size(std::max(1.0, std::round(other->Point * (96.0 / 72.0))));
      Self->txScaledFontSize = false;
      Self->txFontStyle      = other->Style.empty() ? "Regular" : other->Style;

      if (Self->initialised()) return reset_font(Self);
      else return ERR::Okay;
   }
   else if (Value->classID() IS CLASSID::VECTORTEXT) {
      auto other = (extVectorText *)Value;

      Self->txFamily         = other->txFamily;
      Self->txAlias          = other->txAlias;
      Self->change_font_size(other->txFontSize);
      Self->txScaledFontSize = false;
      Self->txFontStyle      = other->txFontStyle;

      if (Self->initialised()) return reset_font(Self);
      else return ERR::Okay;
   }
   else return ERR::NoSupport;
}

/*********************************************************************************************************************
-FIELD-
FontSize: Defines the vertical size of the font.

The FontSize is equivalent to the SVG `font-size` attribute and refers to the height of the font from the dominant
baseline to the hanging baseline.  This would mean that a capitalised letter without accents should fill the entire
vertical space defined by FontSize.

The default unit of FontSize is the pixel, and the value defines the em size of the font.  A FontSize of `16` produces
an em that is 16 pixels high in the text's coordinate space, which matches the behaviour of CSS and SVG.  The display
density is not applied, so the size on the display only changes if the text is transformed.

Standard unit measurements such as `px`, `pt`, `pc`, `in`, `cm`, `mm` and `em` are supported by appending them after
the numeric value.  Physical units are converted to pixels at a fixed reference density of 96 DPI, irrespective of the
display, so `12pt` is equivalent to `16px`.  Clients that need a physical size on a high density display must scale
the value themselves, for example by multiplying a point size by `DisplayDPI / 96`.  The `em` unit is fixed at 16
pixels.  The final value is rounded to the nearest whole pixel, so `11pt` (14.67px) becomes `15px`.  A size that
rounds to less than one pixel is rejected with `ERR::OutOfRange`.

Reading FontSize returns the pixel size as a numeric string without a unit suffix.

NOTE: The FontSize is derived from information defined by the font author.  Due to opinionated views on how font
height is determined, the value is not transferrable between fonts.  The primary difference is that some fonts will
include the space for accents in the FontSize value, while others will not.

*********************************************************************************************************************/

static ERR TEXT_GET_FontSize(extVectorText *Self, std::string_view &Value)
{
   Self->txFontSizeString = std::to_string(Self->txFontSize);
   Value = Self->txFontSizeString;
   return ERR::Okay;
}

static ERR TEXT_SET_FontSize(extVectorText *Self, const std::string_view &Value)
{
   bool pct;

   CSTRING val = Value.data();
   auto size = read_unit(val, pct);

   // TODO: With respect to supporting sub-pixel point sizes and being cache-friendly, we could try caching fonts
   // at pre-determined point sizes (4,6,8,10,12,14,20,30,40,50,60,...) and then use scaling to cater to other
   // 'non-standard' sizes.  This would allow for hinting to remain effective when regular point sizes are being chosen.

   // Rounding ensures that physical units resolve to the nearest pixel, e.g. 11pt is 14.67px and becomes 15px.

   if (auto new_size = std::round(size); new_size >= 1) {
      if (Self->txFontSize IS new_size) return ERR::Okay;
      Self->change_font_size(new_size);
      Self->txScaledFontSize = pct;
      if (Self->initialised()) return reset_font(Self);
      else return ERR::Okay;
   }
   else return ERR::OutOfRange;
}

/*********************************************************************************************************************

-FIELD-
MergeStyle: A portable font definition that describes the complete appearance of the text.

MergeStyle reads and writes the whole font selection as a single string, for instance
`face=Noto Sans; size=15px; weight=650; fill=#1d2433; shadow=3px 4px 0 rgba(0,0,0,0.4)`.  The keys are listed in the
Font Definitions manual, and ~Vector.NormaliseTextStyle() can be used to validate them.  The field can be set before
or after initialisation.

Assignment overwrites the declared keys only, and an empty string has no effect.  Style keys update individually, so
`italic=yes` retains an earlier `weight=650`.  An absent `fill` or `stroke` leaves the existing value unchanged and
`stroke=none` clears the stroke.  A `strokeWidth` in `em` units follows later changes to #FontSize, until #StrokeWidth
is set directly.  If the string contains a malformed value then `ERR::Syntax` is returned and the
settings are unchanged.

The `decoration` key accepts a space-separated list of `underline`, `overline` and `line-through`, or `none` on its
own.  A list is returned in that order and replaces only the three decoration bits in #TextFlags.  An absent key
leaves those bits unchanged; direct changes to #TextFlags are reflected when reading #MergeStyle.
The `lineWeight` key sets #LineWeight using a non-negative length in `px`, `pt` or `em`; a unitless number is in
pixels.  An `em` weight follows #FontSize.  Zero restores the font's thickness and removes `lineWeight` from readback.

The `shadow`, `glow` and `blend` keys are rendered through a @VectorFilter that belongs to the text, which replaces the
value of #Filter while any of them is active.  `blend` requires a backdrop, which is provided by setting the
`ISOLATED` flag on an enclosing viewport.  A `kerning` value of `optical`, and any `strokeAlign` other than `centre`,
are stored and returned but are not rendered at present.

For scalable fonts, `features=smcp 1, onum 1` requests small capitals and old-style figures when the face supports
them.  Single, multiple, alternate, ligature and contextual substitutions are supported for Latin, Greek and
Cyrillic script runs.  Other scripts retain their direct character mapping.  The features `ccmp`, `rvrn`, `locl`,
`liga`, `clig`, `calt` and `mark` are enabled by default; other features require an explicit request.  A value of
zero disables a feature, e.g. `features=liga 0, calt 0`, and `features=none` disables every substitution and mark
positioning.  The defaults are not part of the definition, so reading #MergeStyle returns only the features that were
stated.  ~Vector.GetFontFeatures() lists the features that a face provides.  For an alternate
substitution, a value of N selects alternate N, starting at one; an unavailable alternate leaves the glyph
unchanged.  `features=kern 0` disables pair kerning, while `features=none` leaves kerning controlled by #TextFlags
and the `kerning` key.  Bitmap fonts ignore substitution.
~Vector.DrawText(), ~Vector.StringWidth() and ~Vector.CharWidth() retain direct character mapping, so their advances
can differ from a VectorText with substitutions enabled.

Use `features=ccmp 0` to disable composition/decomposition, or `features=mark 0` to disable mark positioning.
Attached marks share their base's cluster, so letter spacing and wrapping cannot separate them.  Source columns are
retained, with the cluster's advance divided equally between its codepoints.  Mark attachment changes glyph placement
without changing advances, and remains enabled when pair kerning is disabled.  Mark-to-mark stacking, attachment to
ligatures and contextual positioning are not supported.

Standard ligatures such as fi and ffi are formed by default where the font provides them; `features=liga 0` keeps
the letters separate.  Cursor and selection columns remain source codepoints; a ligature's advance is divided equally
between its components.  Editing a component reshapes the line.  Wrapping keeps each substituted cluster intact,
including in `ANYWHERE` mode.  Letter spacing applies between clusters.  When letter spacing is non-zero, the
optional ligatures `liga` and `clig` are not applied by default, following CSS, but an explicit request such as
`features=liga 1` still enables them.  Discretionary ligatures (`dlig`) always require a request.

Contextual alternates (`calt`) apply by default, and `features=frac 1` requests fractions such as 12/345 when the
font supports them.  Matching uses the complete hard line before wrapping.  Variable fonts use their normalised axis
coordinates to select feature variations, and required variation alternates (`rvrn`) are applied before other
substitutions.  Changing the axes regenerates the shaped text even if kerning is disabled.

Reading the field returns the canonical form of the current state, including changes that have been made through
fields such as #Face and #FontSize.  The result can be assigned to another VectorText or saved.

*********************************************************************************************************************/

static ERR TEXT_GET_MergeStyle(extVectorText *Self, std::string_view &Value)
{
   font_def def = Self->txDefinition;
   def.style = parse_font_style(kt::font_traits::style_part(Self->txFontStyle));
   if ((not def.style.weight) and (Self->txWeight) and (Self->txWeight != DEFAULT_WEIGHT)) {
      def.style.weight = Self->txWeight;
   }

   def.face = Self->txFamily;

   // The declared unit is retained for as long as it still describes the current size.

   if ((not def.size) or (std::round(def.size->pixels(0)) != Self->txFontSize)) {
      def.size = font_length { double(Self->txFontSize), font_length::UNIT::PX };
   }

   if (not Self->FillString.empty()) def.fill = Self->FillString;
   else def.fill.reset();

   if (not Self->StrokeString.empty()) def.stroke = Self->StrokeString;
   else def.stroke.reset();

   if ((not def.stroke_width) or (def.stroke_width->pixels(Self->txFontSize) != Self->StrokeWidth.Value)) {
      if (Self->StrokeWidth.Value > 0) {
         def.stroke_width = font_length { Self->StrokeWidth.Value, font_length::UNIT::PX };
      }
      else def.stroke_width.reset();
   }

   if ((Self->Opacity != 1.0) or def.opacity) def.opacity = Self->Opacity;

   if ((Self->txFlags & VTXF::NO_KERNING) != VTXF::NIL) def.kerning = "none";
   else if (def.kerning and (*def.kerning IS "none")) def.kerning = "metrics";

   std::string decoration;
   for (auto [ flag, name ] : { std::pair { VTXF::UNDERLINE, "underline" },
         { VTXF::OVERLINE, "overline" }, { VTXF::LINE_THROUGH, "line-through" } }) {
      if ((Self->txFlags & flag) IS VTXF::NIL) continue;
      if (not decoration.empty()) decoration.push_back(' ');
      decoration.append(name);
   }
   if (not decoration.empty()) def.decoration = std::move(decoration);
   else if (def.decoration and (*def.decoration != "none")) def.decoration.reset();

   if ((Self->LineJoin != VLJ::MITER) or def.line_join) {
      switch (Self->LineJoin) {
         case VLJ::ROUND: def.line_join = "round"; break;
         case VLJ::BEVEL: def.line_join = "bevel"; break;
         default:         def.line_join = "miter"; break;
      }
   }

   Self->txMergeStyle = def.serialise();
   Value = Self->txMergeStyle;
   return ERR::Okay;
}

static ERR apply_text_style(extVectorText *Self, const std::string_view &Value, bool Merge)
{
   kt::Log log;

   font_def def;
   if (auto error = parse_font_def(log, Value, def); error != ERR::Okay) return log.warning(error);

   if (Merge) {
      font_def merged;
      merged.style = parse_font_style(kt::font_traits::style_part(Self->txFontStyle));
      merged.style.warnings.clear();
      merged.merge(def);
      auto style = merged.style_string();
      Self->txFontStyle = style.empty() ? "Regular" : style;
   }
   else Self->txFontStyle = Value.empty() ? "Regular" : Value;

   if (def.size) {
      Self->change_font_size(std::max(1.0, std::round(def.size->pixels(0))));
      Self->txScaledFontSize = false;
   }

   Self->txDefinition.merge(def);
   if (def.line_weight and (def.line_weight->value IS 0)) Self->txDefinition.line_weight.reset();

   // TEXT_SET_Face() reloads the font, so that the size and style above are applied together with it.

   if (def.face) {
      if (auto error = TEXT_SET_Face(Self, *def.face); error != ERR::Okay) return error;
   }
   else if (Self->initialised()) {
      if (auto error = reset_font(Self); error != ERR::Okay) return error;
   }

   if (def.fill) {
      if (auto error = Self->setFill(*def.fill); error != ERR::Okay) return error;
   }

   if (def.opacity) Self->setOpacity(*def.opacity);
   if (def.stroke) Self->setStroke(*def.stroke);
   if (def.stroke_width) {
      Unit width(def.stroke_width->pixels(Self->txFontSize));
      VECTOR_SET_StrokeWidth(Self, width);
   }

   if (def.line_join) {
      if (*def.line_join IS "round") Self->setLineJoin(VLJ::ROUND);
      else if (*def.line_join IS "bevel") Self->setLineJoin(VLJ::BEVEL);
      else Self->setLineJoin(VLJ::MITER);
   }

   if (def.kerning) {
      if (*def.kerning IS "none") Self->txFlags |= VTXF::NO_KERNING;
      else Self->txFlags &= ~VTXF::NO_KERNING;
   }

   if (def.decoration) {
      Self->txFlags &= ~glTextDecorationFlags;
      if (def.decoration->find("underline") != std::string::npos) Self->txFlags |= VTXF::UNDERLINE;
      if (def.decoration->find("overline") != std::string::npos) Self->txFlags |= VTXF::OVERLINE;
      if (def.decoration->find("line-through") != std::string::npos) Self->txFlags |= VTXF::LINE_THROUGH;
   }

   if (def.line_height or def.letter_spacing or def.word_spacing or def.kerning or def.features or
       def.decoration or def.line_weight) reset_path(Self);

   if (def.shadow or def.glow or def.blend) {
      if (Self->initialised()) return update_text_effects(Self);
      Self->txEffectsPending = true;
   }

   return ERR::Okay;
}

static ERR TEXT_SET_MergeStyle(extVectorText *Self, const std::string_view &Value)
{
   return apply_text_style(Self, Value, true);
}

/*********************************************************************************************************************
-FIELD-
FontStyle: Determines font styling.

The FontStyle selects a style from the font family.  It can be a style name, a list of style descriptors, or a style
name followed by descriptors.  Descriptors are separated by `;` and take the form `key=value`.  Whitespace around
each part is ignored.  Examples:

<pre>
Bold Italic
weight=Medium;width=ExtraCondensed
Semi Bold;width=87.5%
weight=550;slant=12;GRAD=-50
italic=yes;weight=Light
</pre>

Conventional style names are `Regular` (the default), `Bold`, `Italic` and `Bold Italic`.  Fonts can use any style
name that the designer chooses, such as `Thin` or `Condensed Bold`; read `fonts:fonts.cfg` for the styles that are
installed.

The following descriptors are supported.  Keys and keywords are case-insensitive, and spaces, hyphens and underscores
in keywords are ignored, so `ExtraCondensed` and `extra-condensed` are equivalent.

<list type="bullet">
<li>`weight`: A number from 1 to 1000, or a keyword: `Thin` or `Hairline` (100), `ExtraLight` or `UltraLight` (200),
`Light` (300), `Regular`, `Normal` or `Book` (400), `Medium` (500), `SemiBold` or `DemiBold` (600), `Bold` (700),
`ExtraBold` or `UltraBold` (800), `Black` or `Heavy` (900), `ExtraBlack` or `UltraBlack` (950).  Sets the `wght`
axis.</li>
<li>`width`: A percentage such as `75%`, a plain number that is read as a percentage, or a keyword: `UltraCondensed`
(50), `ExtraCondensed` (62.5), `Condensed` (75), `SemiCondensed` (87.5), `Normal` (100), `SemiExpanded` (112.5),
`Expanded` (125), `ExtraExpanded` (150), `UltraExpanded` (200).  Sets the `wdth` axis.</li>
<li>`italic`: `yes`, `no`, `true`, `false`, `on`, `off`, `1` or `0`.  Selects the italic file of the family, and sets
the `ital` axis if the font has one.</li>
<li>`slant`: An oblique angle in degrees, where positive values lean to the right as in CSS.  Sets the `slnt` axis to
the negated value.</li>
<li>`opsz`: The optical size, which is a number, `auto` or `none`.  The default, `auto`, sets the optical size to the
font size in points.  `none` uses the value of the named style or font default.</li>
</list>

A four-character key that is a registered axis (`wght`, `wdth`, `ital`, `slnt`, `opsz`) or has no lower-case letters
is an OpenType axis tag, e.g. `GRAD=-50`.  Axis tags are case-sensitive.  Other lower-case keys are reserved.

For variable fonts, the design coordinates are resolved in the following order, with later values taking precedence:
the font defaults, the named style, the #Weight field, the descriptors listed above, and finally axis tags.  Values
are clamped to the range of each axis, and axes that the font does not have are ignored.  Strings that resolve to the
same coordinates share the same cached font, so `weight=Bold` and `Bold` are equivalent.

For fonts that are not variable, the family's file that is the nearest match is chosen with the CSS font matching
order of width, then italic, then weight.  For instance, `weight=SemiBold` on a family that has no semi-bold file
resolves to `Bold`.  Axis tags are ignored and no synthetic styles are produced.

A complete font definition, as described for #MergeStyle, is also accepted.  Both fields apply the same keys,
including face, size, paint, spacing, decorations, effects and OpenType features.  `style=Semi Bold` is an explicit
spelling of a leading style name.  FontStyle can be set before or after initialisation.

Assignment replaces the font-selection descriptors; use #MergeStyle to retain descriptors omitted from an assignment.
Other definition keys update only when declared.  An empty string restores the `Regular` style without changing
other settings.  Reading FontStyle returns the same canonical current-state definition as #MergeStyle, including
changes made through fields such as #Face, #FontSize and #Fill.

Malformed known values return `ERR::Syntax` without changing the settings.  Unknown descriptors are logged and ignored;
unavailable style names use the font family's fallback selection.

*********************************************************************************************************************/

static ERR TEXT_GET_FontStyle(extVectorText *Self, std::string_view &Value)
{
   return TEXT_GET_MergeStyle(Self, Value);
}

static ERR TEXT_SET_FontStyle(extVectorText *Self, const std::string_view &Value)
{
   return apply_text_style(Self, Value, false);
}

/*********************************************************************************************************************
-FIELD-
InlineSize: Enables word-wrapping at a fixed area size.

The inline-size property allows the client to set the wrapping area to a rectangular shape. The computed value of the
property sets the width of the rectangle for horizontal text and the height of the rectangle for vertical text.
The other dimension (height for horizontal text, width for vertical text) is of infinite length. A value of zero
(the default) disables the creation of a wrapping area.

By default, lines only break at whitespace and a word that is wider than the wrapping area will overflow it.  Set
#WrapMode to allow lines to break within long words such as file paths and URLs.

The #WrappedLines field reports the number of lines that are displayed after wrapping.

*********************************************************************************************************************/

static ERR TEXT_GET_InlineSize(extVectorText *Self, double *Value)
{
   *Value = Self->txInlineSize;
   return ERR::Okay;
}

static ERR TEXT_SET_InlineSize(extVectorText *Self, double Value)
{
   Self->txInlineSize = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
LetterSpacing: Additional space between characters.

LetterSpacing adds a fixed distance between each pair of characters.  A number is a distance in pixels and a scaled
value is relative to #FontSize, for example `2%` is 2% of the font size and follows any change to it.  Negative values
bring the characters closer together.  The default of zero adds no spacing.

No space is added after the last character of a line, and combining marks stay attached to their base character.
#TextWidth and word-wrapping both include the spacing.  The field corresponds to the `letterSpacing` key of #MergeStyle,
in which a scaled value is expressed with the `em` unit.  It has no effect on bitmap fonts.

*********************************************************************************************************************/

static ERR TEXT_GET_LetterSpacing(extVectorText *Self, Unit &Value)
{
   get_length_unit(Self, Self->txDefinition.letter_spacing, Value);
   return ERR::Okay;
}

static ERR TEXT_SET_LetterSpacing(extVectorText *Self, Unit &Value)
{
   set_length_unit(Self, Self->txDefinition.letter_spacing, Value, font_length::UNIT::EM);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
LineWeight: Overrides the thickness of text decoration lines.
Range: [0,)

A number is a thickness in pixels and a scaled value is relative to #FontSize.  The field corresponds to the
`lineWeight` key of #MergeStyle, where a scaled value uses the `em` unit.  Zero restores the font's own thickness and
removes the key from #MergeStyle.  Negative values are rejected with `ERR::OutOfRange`.

Decorations are rendered for scalable text, including guide paths and transitions, and for straight bitmap text.
Scalable text uses an explicit thickness without rounding; bitmap fonts round the thickness to whole pixels.
Bitmap thickness and the default scalable thickness are at least one pixel.  Underlines grow downward from their
top edge, overlines grow upward from their bottom edge, and strikeout lines retain their centre to the nearest
pixel for bitmap fonts.

Lines cover internal spaces but exclude trailing whitespace and whitespace-only rows.  They follow row alignment
and, for scalable text, justification.  Their geometry extends the text's bounds without changing its layout width
or caret positions.

Guide paths and transitions apply each character's transform to its decoration.  Small gaps and overlaps can occur
on tight curves.  Stretch guides bend subdivided row contours along the guide.

The lines share the text's fill and transforms.  Use the default `NON_ZERO` @Vector.FillRule to avoid holes where lines
overlap glyphs; `EVEN_ODD` cancels those overlaps.  A stroke outlines each contour separately, so its edges cross the
glyphs.
Default line metrics do not follow variable-font MVAR adjustments; use LineWeight to override the thickness.

*********************************************************************************************************************/

static ERR TEXT_GET_LineWeight(extVectorText *Self, Unit &Value)
{
   get_length_unit(Self, Self->txDefinition.line_weight, Value);
   return ERR::Okay;
}

static ERR TEXT_SET_LineWeight(extVectorText *Self, Unit &Value)
{
   if (Value.defined() and (Value.Value < 0)) return ERR::OutOfRange;
   set_length_unit(Self, Self->txDefinition.line_weight, Value, font_length::UNIT::EM);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
LineHeight: Overrides the distance between the baselines of consecutive lines.
Range: [0,)

LineHeight replaces the font's natural line pitch.  A number is a distance in pixels and a scaled value is relative to
#FontSize, for example `145%` is 1.45 times the font size and follows any change to it.  The default of zero uses the
natural pitch of the font.  Negative values are not permitted.

The pitch is rounded to a whole number of pixels and has a minimum of 1.  The first baseline remains at #Y, so the
setting does not move the first line.  #LineSpacing reports the resulting pitch.

The field corresponds to the `lineHeight` key of #MergeStyle.  Note that a number with no unit is a multiple of the font
size in that key, so `lineHeight=1.45` is equivalent to a field value of `145%`.

*********************************************************************************************************************/

static ERR TEXT_GET_LineHeight(extVectorText *Self, Unit &Value)
{
   get_length_unit(Self, Self->txDefinition.line_height, Value);
   return ERR::Okay;
}

static ERR TEXT_SET_LineHeight(extVectorText *Self, Unit &Value)
{
   if (Value.defined() and (Value.Value < 0)) return ERR::OutOfRange;
   set_length_unit(Self, Self->txDefinition.line_height, Value, font_length::UNIT::NONE);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
LineLimit: Restricts the total number of lines allowed in a text object.

Set the LineLimit field to restrict the maximum number of lines permitted in a text object.  It is common to set this
field to a value of 1 for input boxes that have a limited amount of space available.

*********************************************************************************************************************/

static ERR TEXT_GET_LineLimit(extVectorText *Self, int *Value)
{
   *Value = Self->txLineLimit;
   return ERR::Okay;
}

static ERR TEXT_SET_LineLimit(extVectorText *Self, int Value)
{
   Self->txLineLimit = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
LineSpacing: The number of pixels from one line to the next.

This field can be queried for the vertical advance between each line of text, which reflects #LineHeight if it is set.
The value is measured in the same pixel units as #FontSize, so it is unaffected by the display density and is subject
to the same transforms as the text.

*********************************************************************************************************************/

static ERR TEXT_GET_LineSpacing(extVectorText *Self, int *Value)
{
   if (not Self->txHandle) {
      if (auto error = reset_font(Self); error != ERR::Okay) return error;
   }

   if (Self->txBitmapFont) {
      *Value = int(Self->line_pitch(Self->txBitmapFont->LineSpacing));
      return ERR::Okay;
   }
   else if (Self->txHandle->type IS CF_FREETYPE) {
      *Value = int(Self->line_pitch(((freetype_font::ft_point *)Self->txHandle)->line_spacing));
      return ERR::Okay;
   }
   else {
      *Value = 1;
      return ERR::InvalidState;
   }
}

/*********************************************************************************************************************

-FIELD-
OnChange: Receive notifications for changes to the text string.

Set this field with a function reference to receive notifications whenever the text string changes.

The callback function prototype is `void Function(*VectorText)`.

*********************************************************************************************************************/

static ERR TEXT_GET_OnChange(extVectorText *Self, FUNCTION * &Value)
{
   if (Self->txOnChange.defined()) {
      Value = &Self->txOnChange;
      return ERR::Okay;
   }
   else return ERR::FieldNotSet;
}

static ERR TEXT_SET_OnChange(extVectorText *Self, FUNCTION *Value)
{
   release_callback(Self->txOnChange);
   if (Value) {
      Self->txOnChange = *Value;
      if (Self->txOnChange.defined()) Self->txOnChange.pin();
   }
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
OnCursorMove: Receives notifications after cursor or selection changes.

Set this field with a function reference to be notified when the cursor position, selected area or text content
changes.  This is commonly used to update status displays or to keep the cursor in view with #GetCaretBounds().

An operation that moves the cursor or selection more than once triggers a single notification, which reports the
final state.  When the text changes, #OnChange is called first.  Text layout is regenerated before the callback runs,
so caret geometry and cursor fields are up to date.  Cursor or selection changes made from inside the callback do not
trigger another notification.

Notifications are only sent after initialisation, and only when `VTXF::EDITABLE` or `VTXF::SELECTABLE` is set in
#TextFlags.

The callback function prototype is `void Function(*VectorText)`.

*********************************************************************************************************************/

static ERR TEXT_GET_OnCursorMove(extVectorText *Self, FUNCTION * &Value)
{
   if (Self->txOnCursorMove.defined()) {
      Value = &Self->txOnCursorMove;
      return ERR::Okay;
   }
   return ERR::FieldNotSet;
}

static ERR TEXT_SET_OnCursorMove(extVectorText *Self, FUNCTION *Value)
{
   release_callback(Self->txOnCursorMove);
   if (Value) {
      Self->txOnCursorMove = *Value;
      if (Self->txOnCursorMove.defined()) Self->txOnCursorMove.pin();
   }
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
ParagraphSpacing: Additional distance between paragraphs.
Range: [0,)

ParagraphSpacing adds a fixed distance in pixels after each hard line break, on top of the normal distance between
baselines.  Lines created by word-wrapping are unaffected, and no space is added after the last line.  The default of
zero adds no spacing.  Negative values are not permitted.

The distance is rounded to a whole number of pixels when applied, so that baselines stay on the pixel grid.  It is
applicable to both scalable and bitmap fonts, and has no effect on guide paths.

*********************************************************************************************************************/

static ERR TEXT_GET_ParagraphSpacing(extVectorText *Self, double *Value)
{
   *Value = Self->txParagraphSpacing;
   return ERR::Okay;
}

static ERR TEXT_SET_ParagraphSpacing(extVectorText *Self, double Value)
{
   if (Value < 0) return ERR::OutOfRange;
   if (Value != Self->txParagraphSpacing) {
      Self->txParagraphSpacing = Value;
      reset_path(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Point: Returns the point-size of the font.

Reading the Point value will return the point-size of the font, calculated as `FontSize * 72 / 96` and rounded to the
nearest integer.  The conversion uses the fixed reference density of 96 DPI that applies to all #FontSize units, not
the density of the display.

*********************************************************************************************************************/

static ERR TEXT_GET_Point(extVectorText *Self, int *Value)
{
   *Value = std::round(Self->txFontSize * (72.0 / DISPLAY_DPI));
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
SelectColumn: Indicates the column position of a selection's beginning.

If the user has selected an area of text, the starting column of that area will be indicated by this field.  If an area
has not been selected, the value of the SelectColumn field is undefined.

To check whether or not an area has been selected, test the `AREA_SELECTED` bit in the #TextFlags field.

*********************************************************************************************************************/

static ERR TEXT_GET_SelectColumn(extVectorText *Self, int *Value)
{
   *Value = Self->txCursor.selectColumn;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
SelectRow: Indicates the line position of a selection's beginning.

If the user has selected an area of text, the starting row of that area will be indicated by this field.  If an area
has not been selected, the value of the SelectRow field is undefined.

To check whether or not an area has been selected, test the `AREA_SELECTED` bit in the #TextFlags field.

*********************************************************************************************************************/

static ERR TEXT_GET_SelectRow(extVectorText *Self, int *Value)
{
   *Value = Self->txCursor.selectRow;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Spacing: Private.  Not currently implemented.

*********************************************************************************************************************/

static ERR TEXT_GET_Spacing(extVectorText *Self, double *Value)
{
   *Value = Self->txSpacing;
   return ERR::Okay;
}

static ERR TEXT_SET_Spacing(extVectorText *Self, double Value)
{
   Self->txSpacing = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
StartOffset: Private.  Not currently implemented.

*********************************************************************************************************************/

static ERR TEXT_GET_StartOffset(extVectorText *Self, double *Value)
{
   *Value = Self->txStartOffset;
   return ERR::Okay;
}

static ERR TEXT_SET_StartOffset(extVectorText *Self, double Value)
{
   Self->txStartOffset = Value;
   reset_path(Self);
   return ERR::Okay;
}

//********************************************************************************************************************
// This shim ensures that a direct assignment to StrokeWidth clears the definition's relative width.

static ERR TEXT_SET_StrokeWidth(extVectorText *Self, Unit &Value)
{
   auto error = VECTOR_SET_StrokeWidth(Self, Value);
   if (error IS ERR::Okay) Self->txDefinition.stroke_width.reset();
   return error;
}

/*********************************************************************************************************************
-FIELD-
TextFlags: Controls text presentation, editing and selection.

Combine `UNDERLINE`, `OVERLINE` and `LINE_THROUGH` to draw text decorations.  #LineWeight controls their thickness;
the `decoration` key of #MergeStyle reads and writes the same bits.

Text can be justified with `VTXF::JUSTIFY`, which requires #InlineSize.  Bitmap fonts and guide paths ignore the flag.

-END-
*********************************************************************************************************************/

static ERR TEXT_GET_Flags(extVectorText *Self, VTXF *Value)
{
   *Value = Self->txFlags;
   return ERR::Okay;
}

static ERR TEXT_SET_Flags(extVectorText *Self, VTXF Value)
{
   CursorUpdate update(Self);
   const auto previous_flags = Self->txFlags;
   constexpr auto input_flags = VTXF::EDITABLE|VTXF::SELECTABLE;
   const bool had_caret_geometry = Self->needs_caret_geometry();
   Self->txFlags = Value;

   if (((previous_flags ^ Value) & (VTXF::NO_KERNING|VTXF::JUSTIFY|glTextDecorationFlags)) != VTXF::NIL) {
      reset_path(Self);
   }

   if ((Value & VTXF::NO_AUTO_OFFSET) != VTXF::NIL) {
      Self->txXOffset = 0;
      Self->txYOffset = 0;
      reset_path(Self);
   }

   if (Self->needs_caret_geometry() and not had_caret_geometry) reset_path(Self);
   if ((Value & VTXF::EDITABLE) IS VTXF::NIL) {
      if (Self->txCursor.vector) Self->txCursor.vector->setVisibility(VIS::HIDDEN);
      if (Self->txCursor.timer) { UpdateTimer(Self->txCursor.timer, 0); Self->txCursor.timer = nullptr; }
   }

   if (Self->initialised() and Self->txHasFocus and Self->needs_caret_geometry() and
       ((previous_flags & input_flags) != (Value & input_flags))) {
      activate_text_input(Self);
   }
   else selection_changed(Self);

   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
WordSpacing: Additional space at the end of each word.

WordSpacing adds a fixed distance to each space (U+0020) and non-breaking space (U+00A0).  A number is a distance in
pixels and a scaled value is relative to #FontSize, for example `25%` is a quarter of the font size and follows any
change to it.  The value can be negative.  The default of zero adds no spacing.

#TextWidth and word-wrapping both include the spacing.  The field corresponds to the `wordSpacing` key of #MergeStyle,
in which a scaled value is expressed with the `em` unit.  It has no effect on bitmap fonts.

*********************************************************************************************************************/

static ERR TEXT_GET_WordSpacing(extVectorText *Self, Unit &Value)
{
   get_length_unit(Self, Self->txDefinition.word_spacing, Value);
   return ERR::Okay;
}

static ERR TEXT_SET_WordSpacing(extVectorText *Self, Unit &Value)
{
   set_length_unit(Self, Self->txDefinition.word_spacing, Value, font_length::UNIT::EM);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
WrapMode: Controls where word-wrapping may break a line.
Lookup: VTW

WrapMode determines where a line may be broken when #InlineSize enables word-wrapping.  It has no effect if
#InlineSize is zero.

The default, `WORD`, only breaks lines at whitespace.  A word that is wider than the wrapping area stays on a line of
its own and overflows it.

In `SYMBOL` mode, a word is also divided into segments after each of the following symbols, and a line may break
between any two segments:

<types type="Symbol">
<type name="/ \">File and URL paths, e.g. `/usr/` `share/` `kotuku`</type>
<type name="-">Hyphenated words, e.g. `well-` `known`</type>
<type name="_">Identifiers, e.g. `field_` `name`</type>
<type name="? &amp; =">URL queries, e.g. `page?` `id=` `4&amp;` `x=` `2`</type>
</types>

A break after a symbol is suppressed if the symbol is the last character of the word, or the next character is also
a break symbol (so `//` and `--` are never split).  A `-` does not permit a break if it is part of the hyphens that
start a word, as in `--log-warning`, or if it is followed by a digit, as in `x-1`.  Periods, commas, colons and
semi-colons are not break symbols, so numbers such as `3.14`, times and file extensions are kept whole.  The symbol
always remains at the end of the earlier line and no hyphen is inserted at the break.

`ANYWHERE` mode extends `SYMBOL` by breaking between characters when a segment is too wide to fit on a line of its
own, so that no line overflows the wrapping area.  A segment is only divided in this way when it cannot fit on an
empty line.  At least one character is always placed on each line, so a glyph that is wider than the wrapping area
will overflow it.  Breaks are made between UTF-8 characters, but combining marks are not treated specially and can
be separated from the character that they modify.

Text with the `SECRET` flag in #TextFlags is always wrapped in `WORD` mode, so that the line breaks do not reveal the
positions of symbols in the hidden string.  Text that follows a guide path is not wrapped.

*********************************************************************************************************************/

static ERR TEXT_GET_WrapMode(extVectorText *Self, VTW *Value)
{
   *Value = Self->txWrapMode;
   return ERR::Okay;
}

static ERR TEXT_SET_WrapMode(extVectorText *Self, VTW Value)
{
   if ((int(Value) < int(VTW::WORD)) or (int(Value) > int(VTW::ANYWHERE))) return ERR::OutOfRange;
   if (Self->txWrapMode != Value) {
      Self->txWrapMode = Value;
      reset_path(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
X: The x coordinate of the text.

The x-axis coordinate of the text is specified here as a fixed value.  Scaled coordinates are not supported.

*********************************************************************************************************************/

static ERR TEXT_GET_X(extVectorText *Self, Unit &Value)
{
   Value = Self->txX;
   return ERR::Okay;
}

static ERR TEXT_SET_X(extVectorText *Self, Unit &Value)
{
   Self->txX = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Y: The base-line y coordinate of the text.

The Y-axis coordinate of the text is specified here as a fixed value.  Scaled coordinates are not supported.

Unlike other vector shapes, the Y coordinate positions the text from its base line rather than the top of the shape.

*********************************************************************************************************************/

static ERR TEXT_GET_Y(extVectorText *Self, Unit &Value)
{
   Value = Self->txY;
   return ERR::Okay;
}

static ERR TEXT_SET_Y(extVectorText *Self, Unit &Value)
{
   Self->txY = Value;
   reset_path(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Rotate: Rotates individual characters about their pen origins in straight, unwrapped outline text.

Angles are in degrees and indexed by Unicode code point as for #DX.  The last angle repeats for the remaining
characters.  All glyphs of a shaping cluster use its first angle, without rotating the pen advance.

*********************************************************************************************************************/

static ERR TEXT_GET_Rotate(extVectorText *Self, std::span<double> &Array)
{
   Array = std::span<double>(Self->txRotate.data(), Self->txRotate.size());
   return ERR::Okay;
}

static ERR TEXT_SET_Rotate(extVectorText *Self, std::span<const double> &Array)
{
   return set_text_components(Self, Self->txRotate, Array);
}

/*********************************************************************************************************************
-FIELD-
SelectFill: The painter used to highlight selected editable text.

Accepts the same colours, paint servers and layered painters as @Vector.Fill.  The default is
`rgba(0,120,215,0.35)`.  The highlight is drawn over the glyphs, so a translucent painter keeps them legible.
Selection highlights follow the text's transforms and are hidden while focus is lost.

*********************************************************************************************************************/

static ERR TEXT_GET_SelectFill(extVectorText *Self, std::string_view &Value)
{
   Value = Self->txSelectFill;
   return ERR::Okay;
}

static ERR TEXT_SET_SelectFill(extVectorText *Self, const std::string_view &Value)
{
   if (Self->txSelection) {
      if (auto error = Self->txSelection->setFill(Value); error != ERR::Okay) {
         Self->txSelection->setFill(Self->txSelectFill);
         return error;
      }
   }
   Self->txSelectFill = Value;
   selection_changed(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
SelectedText: The selected text, with line breaks separating selected lines.

Returns an empty string when there is no selection or the `SECRET` flag is set in #TextFlags.

*********************************************************************************************************************/

static ERR TEXT_GET_SelectedText(extVectorText *Self, std::string &Value)
{
   Value = selected_text(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
ShapeInside: Reference a vector shape to define a content area that enables word-wrapping.

This property enables word-wrapping in which the text will conform to the path of a @Vector shape.  Internally this is
achieved by rendering the vector path as a mask and then fitting the text within the mask without crossing its
boundaries.

This feature is computationally expensive and the use of #InlineSize is preferred if the text can be wrapped to
a rectangular area.

*********************************************************************************************************************/

static ERR TEXT_GET_ShapeInside(extVectorText *Self, OBJECTID *Value)
{
   *Value = Self->txShapeInsideID;
   return ERR::Okay;
}

static ERR TEXT_SET_ShapeInside(extVectorText *Self, OBJECTID Value)
{
   Self->txShapeInsideID = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
ShapeSubtract: Excludes a portion of the content area from the wrapping area.

This property can be used in conjunction with #ShapeInside to further restrict the content area that is available
for word-wrapping.  It has no effect if #ShapeInside is undefined.

*********************************************************************************************************************/

static ERR TEXT_GET_ShapeSubtract(extVectorText *Self, OBJECTID *Value)
{
   *Value = Self->txShapeSubtractID;
   return ERR::Okay;
}

static ERR TEXT_SET_ShapeSubtract(extVectorText *Self, OBJECTID Value)
{
   Self->txShapeSubtractID = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
String: The string to use for drawing the glyphs is defined here.

The string for drawing the glyphs is defined here in UTF-8 format.  Lines are separated by line feeds.

The retrieved string contains every line of the text, separated by line feeds, including any changes made by the user
while editing.  Line breaks introduced by word-wrapping (see #InlineSize) are not included.

*********************************************************************************************************************/

static ERR TEXT_GET_String(extVectorText *Self, std::string &Value)
{
   Value.clear();
   for (size_t i=0; i < Self->txLines.size(); i++) {
      if (i > 0) Value.push_back('\n');
      Value.append(Self->txLines[i]);
   }
   return ERR::Okay;
}

static ERR TEXT_SET_String(extVectorText *Self, const std::string_view &Value)
{
   CursorUpdate update(Self);
   std::string previous;
   TEXT_GET_String(Self, previous);
   Self->txCursorChanged |= previous != Value;
   Self->txLines.clear();

   if (not Value.empty()) {
      std::string_view scan(Value);
      while (not scan.empty()) {
         size_t total;
         for (total=0; (total < scan.size()) and (scan[total] != '\n'); total++);
         Self->txLines.emplace_back(std::string(scan.data(), total));
         scan.remove_prefix(total);
         if ((not scan.empty()) and (scan[0] IS '\n')) scan.remove_prefix(1);
      }
      if (Value.back() IS '\n') Self->txLines.emplace_back();
   }

   reset_path(Self);
   Self->txCursor.move(Self, Self->txCursor.row(), Self->txCursor.column(), true);
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
TextLength: The expected length of the text after all computations have been taken into account.

The purpose of this attribute is to allow exact alignment of the text graphic in the computed result.  If the computed
text width does not match this value, then the text will be scaled to match the TextLength.

*********************************************************************************************************************/

// NB: Internally we can fulfil TextLength requirements simply by checking the width of the text path boundary
// and if they don't match, apply a rescale transformation just prior to drawing (Width * (TextLength / Width))

static ERR TEXT_GET_TextLength(extVectorText *Self, double *Value)
{
   *Value = Self->txTextLength;
   return ERR::Okay;
}

static ERR TEXT_SET_TextLength(extVectorText *Self, double Value)
{
   Self->txTextLength = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
TextWidth: The pixel width of the widest line in the #String field.

This field will return the pixel width of the widest line in the #String field.  The result is not modified by
transforms.  Kerning is included unless `NO_KERNING` is set in #TextFlags.  For scalable fonts the width is
fractional and is not rounded, so it can be used to position adjacent text exactly.  Round the value up if a whole
pixel width that contains the text is required.

For positioned outline text, this measures the horizontal extent of the anchored advances on each line.  Relative
displacements between characters affect that extent.  #Rotate changes the outline without changing the advance.

*********************************************************************************************************************/

static ERR TEXT_GET_TextWidth(extVectorText *Self, double *Value)
{
   if (not Self->initialised()) return ERR::NotInitialised;

   if (not Self->txHandle) {
      if (auto error = reset_font(Self); error != ERR::Okay) return error;
   }

   if (Self->positioned_text()) {
      gen_vector_tree(Self);
      *Value = Self->txWidth;
      return ERR::Okay;
   }

   double width = 0;
   for (auto &line : Self->txLines) {
      if (Self->txBitmapFont) {
         auto w = fnt::StringWidth(Self->txBitmapFont, line, -1);
         if (w > width) width = w;
      }
      else {
         auto w = string_width(Self, line);
         if (w > width) width = w;
      }
   }
   *Value = width;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
TotalLines: The total number of lines stored in the object.

*********************************************************************************************************************/

static ERR TEXT_GET_TotalLines(extVectorText *Self, int *Value)
{
   *Value = Self->txLines.size();
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
WrappedLines: The total number of lines after word-wrapping is applied.

WrappedLines reports the number of lines that are displayed by the text, including the additional lines created when
#InlineSize wraps a line of the #String.  If word-wrapping is disabled, the value is the same as #TotalLines.

Reading this field will update the text layout if it is out of date, which can be expensive for large blocks of text.

*********************************************************************************************************************/

static ERR TEXT_GET_WrappedLines(extVectorText *Self, int *Value)
{
   if (Self->initialised()) gen_vector_tree(Self);
   *Value = int(Self->txLines.size()) + Self->txWrappedLines;
   return ERR::Okay;
}

/*********************************************************************************************************************
-FIELD-
Weight: Defines the level of boldness in the text.
Range: [1,1000]

The Weight is equivalent to the CSS `font-weight` value, ranging from 1 to 1000.  The default of 400 renders text in
its normal state.  Lower values such as 300 render light text, while higher values such as 700 render bold text.

For variable fonts, the Weight sets the `wght` axis and takes precedence over the weight of a named #FontStyle.  A
`weight` descriptor in the #FontStyle takes precedence over the Weight.  For other fonts, the Weight is used to choose
the nearest matching file of the family.

A Weight of 400 is treated as unset, and therefore cannot reset the weight of a named style such as `Bold`.
-END-
*********************************************************************************************************************/

static ERR TEXT_GET_Weight(extVectorText *Self, int *Value)
{
   *Value = Self->txWeight;
   return ERR::Okay;
}

static ERR TEXT_SET_Weight(extVectorText *Self, int Value)
{
   if ((Value >= 1) and (Value <= 1000)) {
      if (Self->txWeight IS Value) return ERR::Okay;
      Self->txWeight = Value;
      if (Self->initialised()) return reset_font(Self);
      else return ERR::Okay;
   }
   else return ERR::OutOfRange;
}

//********************************************************************************************************************
// Calculate the cursor that would be displayed at this character position and save it to the
// line's chars array.

static void calc_caret_position(TextLine &Line, agg::trans_affine &Transform, double Ascent, double Descent)
{
   agg::path_storage cursor_path;
   double cx1, cy1, cx2, cy2;

   cursor_path.move_to(0, -Ascent * 1.2);
   cursor_path.line_to(0, Ascent * 0.1);
   agg::conv_transform<agg::path_storage, agg::trans_affine> trans_cursor(cursor_path, Transform);

   trans_cursor.vertex(&cx1, &cy1);
   trans_cursor.vertex(&cx2, &cy2);
   Line.chars.emplace_back(cx1, cy1, cx2, cy2);
   double top_x = 0, top_y = -Ascent, bottom_x = 0, bottom_y = Descent;
   Transform.transform(&top_x, &top_y);
   Transform.transform(&bottom_x, &bottom_y);
   Line.chars.back().lineTop = std::min(top_y, bottom_y);
   Line.chars.back().lineHeight = std::abs(bottom_y - top_y);
}

//********************************************************************************************************************
// One visual line of multi-line text, recorded so that it can be aligned once the width of the block is known.

struct TextGap {
   unsigned vertex; // First path vertex of the word that follows the gap
   size_t column;   // Entry in TextLine::chars of the word that follows the gap
   size_t cell;     // First pointer cell of the word that follows the gap
};

struct TextRow {
   TextLine *line;
   size_t first_char, end_char;       // Range of entries in line->chars
   unsigned first_vertex, end_vertex; // Range of path vertices, not used by bitmap fonts
   double width;                      // Excludes the trailing whitespace of a soft-wrapped line
   bool soft_wrapped = false;         // True if the row was ended by word-wrapping, not a hard break
   std::vector<TextGap> gaps = {};    // Only recorded for justified text
   double baseline = 0;
   double visible_width = 0;          // Advance to the last glyph with an outline, excluding trailing whitespace
   size_t first_cell = 0, end_cell = 0;
};

//********************************************************************************************************************

static std::array<agg::point_d, 4> make_text_cell(const agg::trans_affine &Transform, double Width,
   double Top, double Bottom)
{
   std::array<agg::point_d, 4> cell {
      agg::point_d(0, Top), agg::point_d(Width, Top), agg::point_d(Width, Bottom), agg::point_d(0, Bottom)
   };
   for (auto &point : cell) Transform.transform(&point.x, &point.y);
   return cell;
}

static void add_text_cell(extVectorText *Vector, const agg::trans_affine &Transform, double Width,
   double Top, double Bottom)
{
   if ((Width <= 0) or (not Vector->needs_pointer_cells())) return;

   Vector->txPointerCells.push_back(make_text_cell(Transform, Width, Top, Bottom));
}

void sync_text_pointer_cells(extVector *Self, bool HadPointerCells)
{
   if (Self->classID() != CLASSID::VECTORTEXT) return;

   auto text = (extVectorText *)Self;
   const bool needs = text->needs_pointer_cells();
   if (needs IS HadPointerCells) return;
   if (needs) reset_path(Self);
   else {
      text->txPointerCells.clear();
      text->txPointerCells.shrink_to_fit();
      text->txPointerBounds = TCR_EXPANDING;
   }
}

static void merge_text_cells(extVectorText *Vector)
{
   auto &cells = Vector->txPointerCells;
   if (cells.size() < 2) return;

   auto is_axis_rect = [](const std::array<agg::point_d, 4> &Cell) {
      return (Cell[0].y IS Cell[1].y) and (Cell[2].y IS Cell[3].y) and
             (Cell[0].x IS Cell[3].x) and (Cell[1].x IS Cell[2].x) and
             (Cell[0].x <= Cell[1].x) and (Cell[0].y <= Cell[2].y);
   };

   size_t out = 0;
   bool prev_rect = is_axis_rect(cells[0]);
   for (size_t i=1; i < cells.size(); i++) {
      const auto &next = cells[i];
      const bool next_rect = is_axis_rect(next);
      auto &prev = cells[out];
      if (prev_rect and next_rect and
          (std::abs(prev[0].y - next[0].y) <= 1e-6) and
          (std::abs(prev[2].y - next[2].y) <= 1e-6) and
          (next[0].x <= prev[1].x + 1e-6) and
          (next[1].x >= prev[0].x - 1e-6)) {
         const double left = std::min(prev[0].x, next[0].x);
         const double right = std::max(prev[1].x, next[1].x);
         prev[0].x = prev[3].x = left;
         prev[1].x = prev[2].x = right;
      }
      else {
         if (++out != i) cells[out] = next;
         prev_rect = next_rect;
      }
   }
   cells.resize(out + 1);
}

static void update_text_cell_bounds(extVectorText *Vector)
{
   auto bounds = TCR_EXPANDING;
   for (const auto &cell : Vector->txPointerCells) {
      for (const auto &point : cell) bounds.expanding({ point.x, point.y, point.x, point.y });
   }
   Vector->txPointerBounds = bounds;
}

TClipRectangle<double> text_cell_bounds(extVectorText *Vector)
{
   if (not Vector->txPointerBounds.valid()) return { -1, -1, -1, -1 };

   const auto &source = Vector->txPointerBounds;
   const auto &transform = Vector->Transform;
   if ((transform.shx IS 0) and (transform.shy IS 0)) {
      const auto a = transform.transform({ source.left, source.top });
      const auto b = transform.transform({ source.right, source.bottom });
      return { std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y) };
   }

   const std::array<agg::point_d, 4> corners {
      transform.transform({ source.left, source.top }),
      transform.transform({ source.right, source.top }),
      transform.transform({ source.right, source.bottom }),
      transform.transform({ source.left, source.bottom })
   };
   auto bounds = TCR_EXPANDING;
   for (const auto &point : corners) bounds.expanding({ point.x, point.y, point.x, point.y });
   return bounds;
}

bool text_cell_hit(const extVectorText *Vector, double X, double Y)
{
   if (Vector->txPointerCells.empty() or (Vector->Transform.determinant() IS 0)) return false;
   Vector->Transform.inverse_transform(&X, &Y);
   if (not Vector->txPointerBounds.hit_test(X, Y)) return false;

   for (const auto &cell : Vector->txPointerCells) {
      bool inside = false;
      auto previous = cell.back();
      for (const auto &point : cell) {
         if (((point.y > Y) != (previous.y > Y)) and
             (X < point.x + (previous.x - point.x) * (Y - point.y) / (previous.y - point.y))) inside = not inside;
         previous = point;
      }
      if (inside) return true;
   }
   return false;
}

//********************************************************************************************************************
// Justification adjusts individual words, which isn't possible for bitmap fonts because they draw whole lines.

static bool needs_justification(extVectorText *Vector)
{
   return ((Vector->txFlags & VTXF::JUSTIFY) != VTXF::NIL) and (Vector->txInlineSize > 0) and
      (not Vector->GuidePath) and (not Vector->txBitmapFont);
}

//********************************************************************************************************************
// True if each visual line has to be positioned within the block.  Guide paths have no rows to align.

static bool needs_row_alignment(extVectorText *Vector)
{
   if (needs_justification(Vector)) return true;
   return (not Vector->GuidePath) and ((Vector->txAlignFlags & (ALIGN::RIGHT|ALIGN::HORIZONTAL)) != ALIGN::NIL);
}

//********************************************************************************************************************
// Bitmap fonts are drawn at whole pixels, so their shift has to be identical for the glyphs and the caret entries.

static double row_alignment_shift(extVectorText *Vector, double Block, double Width)
{
   if ((Vector->txAlignFlags & ALIGN::RIGHT) != ALIGN::NIL) return Block - Width;
   if ((Vector->txAlignFlags & ALIGN::HORIZONTAL) IS ALIGN::NIL) return 0;
   return Vector->txBitmapFont ? std::floor((Block - Width) * 0.5) : (Block - Width) * 0.5;
}

//********************************************************************************************************************
// Moves a range of glyphs and caret entries.  Only X changes, which remains valid under a transition because each
// glyph's transform is complete before it is appended.

static void shift_text_range(agg::path_storage *Path, unsigned FirstVertex, unsigned EndVertex, TextLine &Line,
   size_t FirstChar, size_t EndChar, double Shift)
{
   if (Path) {
      for (auto vertex=FirstVertex; vertex < EndVertex; vertex++) {
         double x, y;
         if (agg::is_vertex(Path->vertex(vertex, &x, &y))) Path->modify_vertex(vertex, x + Shift, y);
      }
   }

   for (auto i=FirstChar; i < EndChar; i++) {
      Line.chars[i].x1 += Shift;
      Line.chars[i].x2 += Shift;
   }
}

//********************************************************************************************************************
static void shift_text_cells(extVectorText *Vector, size_t First, size_t End, double Shift)
{
   for (auto index = First; index < End; index++) {
      for (auto &point : Vector->txPointerCells[index]) point.x += Shift;
   }
}

//********************************************************************************************************************
// Stretches each soft-wrapped row to the inline size by dividing the spare width across its gaps.  Each word's shift
// is derived from the total so that rounding errors cannot accumulate along the row.  Whitespace trailing the row
// moves with the last word.

static void justify_text_rows(extVectorText *Vector, std::vector<TextRow> &Rows, agg::path_storage &Path)
{
   for (auto &row : Rows) {
      const auto spare = Vector->txInlineSize - row.width;
      if ((not row.soft_wrapped) or row.gaps.empty() or (spare <= 0)) continue;

      for (size_t g=0; g < row.gaps.size(); g++) {
         const bool last = g + 1 IS row.gaps.size();
         const auto shift = spare * double(g + 1) / double(row.gaps.size());
         shift_text_range(&Path, row.gaps[g].vertex, last ? row.end_vertex : row.gaps[g + 1].vertex, *row.line,
            row.gaps[g].column, last ? row.end_char : row.gaps[g + 1].column, shift);
         shift_text_cells(Vector, row.gaps[g].cell, last ? row.end_cell : row.gaps[g + 1].cell, shift);
      }
      if (row.visible_width > 0) row.visible_width += spare;
      row.width = Vector->txInlineSize;
   }
}

//********************************************************************************************************************
// Moves the caret entries of each row, and its glyphs if a Path is provided.

static void align_text_rows(extVectorText *Vector, std::vector<TextRow> &Rows, double Block, agg::path_storage *Path)
{
   for (auto &row : Rows) {
      const auto shift = row_alignment_shift(Vector, Block, row.width);
      if (shift IS 0) continue;
      shift_text_range(Path, row.first_vertex, row.end_vertex, *row.line, row.first_char, row.end_char, shift);
      shift_text_cells(Vector, row.first_cell, row.end_cell, shift);
   }
}

//********************************************************************************************************************

extern void set_text_final_xy(extVectorText *Vector)
{
   Unit x = Vector->txX, y = Vector->txY;

   if (x.scaled()) x = Unit(x * get_parent_width(Vector));
   if (y.scaled()) y = Unit(y * get_parent_height(Vector));

   // Positioned chunks have already been anchored independently in the generated path.
   if (not Vector->positioned_text()) {
      if ((Vector->txAlignFlags & ALIGN::RIGHT) != ALIGN::NIL) x = x - Vector->txWidth;
      else if ((Vector->txAlignFlags & ALIGN::HORIZONTAL) != ALIGN::NIL) x = x - (Vector->txWidth * 0.5);
   }

   if (Vector->txBitmapFont) {
      // Rastered fonts need an adjustment because the Y coordinate corresponds to the base-line.
      y = y - (Vector->txBitmapFont->Height + Vector->txBitmapFont->Leading);
   }

   Vector->FinalX = x + Vector->txXOffset;
   Vector->FinalY = y + Vector->txYOffset;
}

//********************************************************************************************************************
// Bitmap fonts are drawn from a texture rendered at their native size.  If the final transform is a plain translation,
// it is rounded to whole pixels so that the texture is copied 1:1.  A fractional offset, such as a parent viewport at
// x = 1.5, would otherwise cause the texture to be resampled, which blurs the glyphs and leaves filter artifacts.

extern void align_raster_text(extVectorText *Vector)
{
   if (!Vector->txBitmapFont) return;

   auto &t = Vector->Transform;
   if ((t.sx IS 1.0) and (t.sy IS 1.0) and (t.shx IS 0.0) and (t.shy IS 0.0)) {
      t.tx = std::round(t.tx);
      t.ty = std::round(t.ty);
   }
}

//********************************************************************************************************************
// Replaces the filter that renders the text's shadow, glow and blend keys.  The filter is owned by the scene, as
// filters must be, and is released with the text.

static OP blend_operator(std::string_view Name)
{
   return composite_modes::read(Name).value_or(OP::OVER);
}

//********************************************************************************************************************

template <class T> static T * new_text_effect(objVectorFilter *Filter, CLASSID Class)
{
   T *effect;
   if (NewObject(Class, &effect) != ERR::Okay) return nullptr;
   SetOwner(effect, Filter);
   return effect;
}

//********************************************************************************************************************
// Appends a tinted copy of the text's alpha channel that has been offset and blurred.

static objFilterEffect * add_text_effect_layer(objVectorFilter *Filter, double X, double Y, double Blur,
   const std::string &Colour)
{
   VectorPainter painter;
   if (vec::ReadPainter(nullptr, Colour, &painter, nullptr) != ERR::Okay) return nullptr;

   auto offset = new_text_effect<objTransformFX>(Filter, CLASSID::TRANSFORMFX);
   if (not offset) return nullptr;
   offset->setSourceType(VSF::ALPHA);
   offset->setXOffset(X);
   offset->setYOffset(Y);
   if (offset->init() != ERR::Okay) return nullptr;
   objFilterEffect *shape = offset;

   if (Blur > 0) {
      auto blur = new_text_effect<objBlurFX>(Filter, CLASSID::BLURFX);
      if (not blur) return nullptr;
      blur->setSX(Blur * 0.5); // CSS defines a blur radius as twice the standard deviation
      blur->setSY(Blur * 0.5);
      blur->setInput(shape);
      if (blur->init() != ERR::Okay) return nullptr;
      shape = blur;
   }

   auto flood = new_text_effect<objFloodFX>(Filter, CLASSID::FLOODFX);
   if (not flood) return nullptr;
   flood->setColour(painter.Colour);
   if (flood->init() != ERR::Okay) return nullptr;

   auto tint = new_text_effect<objCompositeFX>(Filter, CLASSID::COMPOSITEFX);
   if (not tint) return nullptr;
   tint->setOperator(OP::IN);
   tint->setInput(flood);
   tint->setMix(shape);
   if (tint->init() != ERR::Okay) return nullptr;
   return tint;
}

//********************************************************************************************************************
// Filter regions are relative to the bounding box, so the margin that the effects need is converted to that scale
// whenever the bounds change.

static void update_text_effect_region(extVectorText *Self)
{
   if (not Self->txEffects) return;
   const double width  = std::max(1.0, Self->txPaintBounds.width());
   const double height = std::max(1.0, Self->txPaintBounds.height());
   const double margin = Self->txEffectMargin + 1.0;
   Self->txEffects->X = Unit(-margin / width, FD_SCALED);
   Self->txEffects->Y = Unit(-margin / height, FD_SCALED);
   Self->txEffects->Width  = Unit(1.0 + (margin * 2.0 / width), FD_SCALED);
   Self->txEffects->Height = Unit(1.0 + (margin * 2.0 / height), FD_SCALED);
}

//********************************************************************************************************************
// The Bounds of scalable text stop at the last baseline because clients align text with them.  Painting, clipping and
// filtering need the descenders too, and any contours that a guide path or transition has moved out of the line box.

void update_text_paint_bounds(extVectorText *Self)
{
   auto bounds = Self->Bounds;
   bounds.bottom += Self->txDescent;
   if (Self->BasePath.total_vertices()) bounds.expanding(get_bounds(Self->BasePath));
   Self->txPaintBounds = bounds;
   update_text_effect_region(Self);
}

const TClipRectangle<double> & text_paint_bounds(const extVectorText *Self)
{
   return Self->txPaintBounds;
}

//********************************************************************************************************************

static ERR update_text_effects(extVectorText *Self)
{
   kt::Log log(__FUNCTION__);

   Self->txEffectsPending = false;

   if (Self->txEffects) {
      if (Self->Filter IS (extVectorFilter *)Self->txEffects) assign_filters(Self, {});
      FreeResource(Self->txEffects);
      Self->txEffects = nullptr;
   }

   auto &def = Self->txDefinition;
   auto shadows = def.shadow ? decode_shadow(*def.shadow) : std::vector<font_shadow_layer>();
   font_length glow_radius;
   std::string glow_colour;
   const bool glow = def.glow and (*def.glow != "none") and decode_glow(*def.glow, glow_radius, glow_colour);
   const bool blended = def.blend and (*def.blend != "normal");

   if (shadows.empty() and (not glow) and (not blended)) return ERR::Okay;

   objVectorFilter *filter;
   if (NewObject(CLASSID::VECTORFILTER, &filter) != ERR::Okay) return log.warning(ERR::NewObject);
   SetOwner(filter, Self->Scene);

   // The effects are composited to the target in linear light, so they must also be merged in linear light.  Otherwise
   // a glow is visibly weaker where it overlaps an opaque shadow than where it falls directly on the backdrop.

   filter->setColourSpace(VCS::LINEAR_RGB);

   if (filter->init() != ERR::Okay) {
      FreeResource(filter);
      return log.warning(ERR::Init);
   }

   Self->txEffects = filter;
   Self->txEffectMargin = 0;

   std::vector<MergeSource> sources;

   auto add = [&](double X, double Y, double Blur, const std::string &Colour) {
      if (auto layer = add_text_effect_layer(filter, X, Y, Blur, Colour)) {
         sources.emplace_back(VSF::REFERENCE, layer);
         Self->txEffectMargin = std::max({ Self->txEffectMargin, std::abs(X) + (Blur * 1.5),
            std::abs(Y) + (Blur * 1.5) });
         return true;
      }
      return false;
   };

   bool built = true;

   // As in CSS, the first shadow in a list is drawn on top.

   for (auto layer = shadows.rbegin(); built and (layer != shadows.rend()); layer++) {
      built = add(layer->x.pixels(Self->txFontSize), layer->y.pixels(Self->txFontSize),
         layer->blur.pixels(Self->txFontSize), layer->colour);
   }

   // Merge from back to front: shadows, glow, then the text itself.

   if (built and glow) built = add(0, 0, glow_radius.pixels(Self->txFontSize), glow_colour);

   objFilterEffect *result = nullptr;
   if (built and (not sources.empty())) {
      sources.emplace_back(VSF::GRAPHIC);
      auto merge = new_text_effect<objMergeFX>(filter, CLASSID::MERGEFX);
      if (merge and (merge->setSourceList(sources) IS ERR::Okay) and (merge->init() IS ERR::Okay)) result = merge;
      else built = false;
   }

   if (built and blended) {
      auto composite = new_text_effect<objCompositeFX>(filter, CLASSID::COMPOSITEFX);
      if (composite) {
         composite->setOperator(blend_operator(*def.blend));
         if (result) composite->setInput(result);
         else composite->setSourceType(VSF::GRAPHIC);
         composite->setMixType(VSF::BKGD);
         if (composite->init() != ERR::Okay) built = false;
      }
      else built = false;
   }

   if (not built) {
      FreeResource(filter);
      Self->txEffects = nullptr;
      return log.warning(ERR::CreateObject);
   }

   extVectorFilter *effects[] = { (extVectorFilter *)filter };
   Self->FilterString.clear();
   assign_filters(Self, effects);
   update_text_effect_region(Self);
   mark_buffers_for_refresh(Self);
   return ERR::Okay;
}

//********************************************************************************************************************
// (Re)loads the font for a text object.  This is a resource intensive exercise that should be avoided until the object
// is ready to initialise.

static ERR reset_font(extVectorText *Vector, bool Force)
{
   if ((not Vector->initialised()) and (not Force)) return ERR::NotInitialised;

   kt::Log log;
   // Resolving through the alias, if any, applies its Style and metric options from fonts:options.cfg.

   auto &family = Vector->txAlias.empty() ? Vector->txFamily : Vector->txAlias;
   if (auto error = get_font(log, family, Vector->txFontStyle, Vector->txWeight, Vector->txFontSize,
         &Vector->txHandle); !error) {
      if (Vector->txHandle->type IS CF_BITMAP) {
         Vector->txBitmapFont = ((bmp_font *)Vector->txHandle)->font;
         // The em size is taken from the selected strike's point size.  Glyph metrics can't be used here because
         // different strikes can have the same metrics, and TEXT_SET_FontSize() would then ignore a change of strike.
         Vector->txFontSize = std::max(1.0, std::round(Vector->txBitmapFont->Point * (DISPLAY_DPI / 72.0)));
      }
      mark_dirty(Vector, RC::DIRTY);
      if (Vector->txEffectsPending) return update_text_effects(Vector);
      return ERR::Okay;
   }
   else return log.warning(error);
 }

//********************************************************************************************************************

static ERR cursor_timer(extVectorText *Self, int64_t Elapsed, int64_t CurrentTime)
{
   if (((Self->txFlags & VTXF::EDITABLE) != VTXF::NIL) and (Self->txCursor.vector)) {
      kt::Log log(__FUNCTION__);
      Self->txCursor.flash ^= 1;
      Self->txCursor.vector->setVisibility(Self->txCursor.flash ? VIS::VISIBLE : VIS::HIDDEN);
      acDraw(Self);
      return ERR::Okay;
   }
   else {
      Self->txCursor.timer = 0;
      return ERR::Terminate;
   }
}

//********************************************************************************************************************

static void activate_text_input(extVectorText *Self)
{
   if (not Self->needs_caret_geometry()) return;
   Self->txSelectionHidden = false;
   selection_changed(Self);

   if (not Self->txKeyEvent) {
      auto callback = C_FUNCTION(routed_text_key, Self);
      gfx::SubscribeKeyboard(Self->Scene->SurfaceID, Self->txFocusID, KBF::DEFAULT,
         &callback, &Self->txKeyEvent);
   }

   if (((Self->txFlags & VTXF::EDITABLE) != VTXF::NIL) and Self->txCursor.vector) {
      acMoveToFront(Self->txCursor.vector);
      if (Self->txCursor.timer) UpdateTimer(Self->txCursor.timer, 1.0);
      else SubscribeTimer(0.8, C_FUNCTION(cursor_timer), &Self->txCursor.timer);
      Self->txCursor.resetFlash();
      Self->txCursor.vector->setVisibility(VIS::VISIBLE);
   }
   acDraw(Self);
}

//********************************************************************************************************************

static ERR text_focus_event(class extVector *Vector, FM Event, OBJECTPTR EventObject, APTR Meta)
{
   auto Self = (extVectorText *)CurrentContext();

   if ((Event & FM::HAS_FOCUS) != FM::NIL) {
      Self->txHasFocus = true;
      activate_text_input(Self);
   }
   else if ((Event & (FM::LOST_FOCUS|FM::CHILD_HAS_FOCUS)) != FM::NIL) {
      Self->txHasFocus = false;
      if (Self->txCursor.vector) Self->txCursor.vector->setVisibility(VIS::HIDDEN);
      if (Self->txCursor.timer)  { UpdateTimer(Self->txCursor.timer, 0); Self->txCursor.timer = 0; }
      if (Self->txKeyEvent)      { gfx::UnsubscribeKeyboard(Self->txKeyEvent); Self->txKeyEvent = 0; }

      Self->txDragging = false;
      Self->txDragPending = false;
      Self->txMouseShift = false;
      Self->txClickCount = 0;
      if (Self->txDragTimer) { UpdateTimer(Self->txDragTimer, 0); Self->txDragTimer = nullptr; }
      Self->txSelectionHidden = true;
      selection_changed(Self);

      acDraw(Self);
   }

   return ERR::Okay;
}

//********************************************************************************************************************

struct TextPosition {
   int row, column;
};

static void select_mouse_word(extVectorText *, TextPosition);

// Carets use text coordinates; the pointer uses scene coordinates.  The complete transform includes alignment,
// scrolling, the text position and parent viewboxes.  Choose the visual line first for ordinary text, so clicks
// beyond a short line cannot jump to a longer neighbour.  Distance to a segment handles rotated caret edges.

static TextPosition hit_test(extVectorText *Self, double X, double Y, bool Character = false, int Row = -1)
{
   gen_vector_tree(Self);

   const bool line_priority = not Self->GuidePath and not Self->Transition and not Self->positioned_text() and
      (std::abs(Self->Transform.determinant()) > 1e-14);

   double text_x = X, text_y = Y;

   if (line_priority) Self->Transform.inverse_transform(&text_x, &text_y);

   double shortest_line_dist = std::numeric_limits<double>::max();
   double shortest_dist = std::numeric_limits<double>::max();
   TextPosition nearest { std::max(0, Row), 0 };

   for (int row=0; row < std::ssize(Self->txLines); row++) {
      if ((Row >= 0) and (row != Row)) continue;

      const auto &chars = Self->txLines[row].chars;
      for (int col=0; col + (Character ? 1 : 0) < std::ssize(chars); col++) {
         const auto line_distance = line_priority ?
            std::abs(text_y - chars[col].lineTop - chars[col].lineHeight * 0.5) : 0.0;

         if (line_distance > shortest_line_dist) continue;

         double x1 = chars[col].x1, y1 = chars[col].y1;
         double x2 = chars[col].x2, y2 = chars[col].y2;

         if (Character) {
            // Measure along the glyph's centre line: its right half still belongs to this character even
            // when the nearest insertion caret is at the beginning of the next word or whitespace run.
            x1 = (chars[col].x1 + chars[col].x2) * 0.5;
            y1 = (chars[col].y1 + chars[col].y2) * 0.5;
            const auto &advances = Self->txLines[row].advances;
            if (size_t(col) < advances.size()) {
               x2 = x1 + advances[col].x;
               y2 = y1 + advances[col].y;
            }
            else {
               x2 = (chars[col + 1].x1 + chars[col + 1].x2) * 0.5;
               y2 = (chars[col + 1].y1 + chars[col + 1].y2) * 0.5;
            }
         }

         Self->Transform.transform(&x1, &y1);
         Self->Transform.transform(&x2, &y2);
         const auto dx = x2 - x1, dy = y2 - y1;
         const auto length = dx * dx + dy * dy;
         const auto t = length > 0 ? std::clamp(((X - x1) * dx + (Y - y1) * dy) / length, 0.0, 1.0) : 0.0;
         const auto distance = std::hypot(X - x1 - t * dx, Y - y1 - t * dy);

         if ((line_distance < shortest_line_dist) or (distance < shortest_dist)) {
            shortest_line_dist = line_distance;
            shortest_dist = distance;
            nearest = { row, col };
         }
      }
   }
   return nearest;
}

//********************************************************************************************************************

static void extend_mouse_selection(extVectorText *Self)
{
   Self->txDragPending = false;
   const auto position = hit_test(Self, Self->txDragX, Self->txDragY);
   if ((position.row != Self->txCursor.row()) or (position.column != Self->txCursor.column())) {
      Self->txCursor.extend(Self, position.row, position.column);
      Self->txCursor.resetFlash();
   }
}

//********************************************************************************************************************
// Coalesce pointer movement into one selection update per frame.  Release flushes a pending endpoint immediately.

static ERR text_drag_timer(extVectorText *Self, int64_t Elapsed, int64_t CurrentTime)
{
   Self->txDragTimer = nullptr;
   if (Self->txDragging and Self->txDragPending) extend_mouse_selection(Self);
   return ERR::Terminate;
}

//********************************************************************************************************************

static ERR text_input_events(class extVector *Vector, const InputEvent *Events)
{
   auto Self = (extVectorText *)CurrentContext();
   if (not Self->needs_caret_geometry()) return ERR::Okay;
   for (; Events; Events = Events->Next) {
      CursorUpdate update(Self);
      if ((Events->Type IS JET::LMB) and ((Events->Flags & JTYPE::REPEATED) IS JTYPE::NIL)) {
         if (Events->Value <= 0) {
            if (Self->txDragging and Self->txDragPending) extend_mouse_selection(Self);
            Self->txDragging = false;
            if (Self->txDragTimer) { UpdateTimer(Self->txDragTimer, 0); Self->txDragTimer = nullptr; }
            continue;
         }

         const auto position = hit_test(Self, Events->AbsX, Events->AbsY);
         double interval = 0.3;
         int slop = 4;
         OBJECTID pointer_id;
         if (FindObject("SystemPointer", CLASSID::POINTER, &pointer_id) IS ERR::Okay) {
            if (kt::ScopedObjectLock<objPointer> pointer(pointer_id); pointer.granted()) {
               interval = pointer->DoubleClick;
               slop = pointer->ClickSlop;
            }
         }

         Self->txClickSlop = slop;
         const auto elapsed = Events->Timestamp - Self->txClickTime;
         const bool consecutive = (Self->txClickCount > 0) and (elapsed >= 0) and
            (elapsed <= interval * 1000000.0) and
            (std::hypot(Events->AbsX - Self->txClickX, Events->AbsY - Self->txClickY) <= slop);

         Self->txClickCount = consecutive ? Self->txClickCount % 3 + 1 : 1;
         Self->txClickTime = Events->Timestamp;
         Self->txClickX = Events->AbsX;
         Self->txClickY = Events->AbsY;

         if (Self->txMouseShift) {
            Self->txCursor.extend(Self, position.row, position.column);
            Self->txClickCount = 1;
         }
         else if ((Self->txClickCount IS 3) and not Self->txLines.empty()) {
            Self->txCursor.move(Self, position.row, 0);
            if (position.row + 1 < std::ssize(Self->txLines)) Self->txCursor.extend(Self, position.row + 1, 0);
            else Self->txCursor.extend(Self, position.row, Self->txLines[position.row].utf8Length());
         }
         else if (Self->txClickCount IS 2) {
            select_mouse_word(Self, hit_test(Self, Events->AbsX, Events->AbsY, true, position.row));
         }
         else Self->txCursor.move(Self, position.row, position.column);

         Self->txCursor.resetFlash();
         Self->txDragging = true;
         Self->txDragPending = false;
      }
      else if (Self->txDragging and ((Events->Flags & JTYPE::MOVEMENT) != JTYPE::NIL)) {
         Self->txDragX = Events->AbsX;
         Self->txDragY = Events->AbsY;
         Self->txDragPending = true;

         // Moving beyond click slop breaks the multi-click sequence.

         if (std::hypot(Events->AbsX - Self->txClickX, Events->AbsY - Self->txClickY) > Self->txClickSlop) {
            Self->txClickCount = 0;
         }

         if (not Self->txDragTimer) SubscribeTimer(1.0 / 60.0, C_FUNCTION(text_drag_timer), &Self->txDragTimer);
      }
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static bool text_in_ranges(uint32_t Unicode, std::span<const TextUnicodeRange> Ranges)
{
   const auto match = std::lower_bound(Ranges.begin(), Ranges.end(), Unicode,
      [](const TextUnicodeRange &Range, uint32_t Value) { return Range.last < Value; });
   return (match != Ranges.end()) and (match->first <= Unicode);
}

static TextCharClass text_character_class(uint32_t Unicode)
{
   if ((Unicode IS '_') or text_in_ranges(Unicode, glTextWordRanges)) return TextCharClass::WORD;
   if (text_in_ranges(Unicode, glTextWhitespaceRanges)) return TextCharClass::SPACE;
   return TextCharClass::SEPARATOR;
}

//********************************************************************************************************************
// Shared Unicode classification for keyboard boundaries and mouse word/separator/whitespace runs.

static const std::vector<TextCharClass> & text_character_classes(TextLine &Line)
{
   if (Line.classesValid) return Line.characterClasses;

   auto &classes = Line.characterClasses;
   classes.clear();
   auto remaining = std::string_view(Line);

   while (not remaining.empty()) {
      int length;
      const auto unicode = UTF8ReadValue(remaining, &length);
      classes.push_back(text_character_class(unicode));
      remaining.remove_prefix(std::max(1, length));
   }

   Line.classesValid = true;
   return classes;
}

//********************************************************************************************************************

static void select_mouse_word(extVectorText *Self, TextPosition Position)
{
   if (Self->txLines.empty()) return;
   const auto &classes = text_character_classes(Self->txLines[Position.row]);

   if (classes.empty()) {
      Self->txCursor.move(Self, Position.row, 0);
      return;
   }

   int first = std::min(Position.column, int(classes.size()) - 1), last = first + 1;
   const auto type = classes[first];
   while ((first > 0) and (classes[first - 1] IS type)) first--;
   while ((last < std::ssize(classes)) and (classes[last] IS type)) last++;
   Self->txCursor.move(Self, Position.row, first);
   Self->txCursor.extend(Self, Position.row, last);
}

//********************************************************************************************************************
// Classification survives navigation and is invalidated only when a line's text changes.
// A logical line break is whitespace, so word movement can cross empty lines.

static TextPosition word_boundary(extVectorText *Self, TextPosition Position, bool Forward)
{
   auto character = [&](TextPosition At) -> std::optional<TextCharClass> {
      const auto &classes = text_character_classes(Self->txLines[At.row]);
      if (At.column < std::ssize(classes)) return classes[At.column];
      if (At.row + 1 < std::ssize(Self->txLines)) return TextCharClass::SPACE;
      return std::nullopt;
   };

   auto advance = [&]() {
      const auto &classes = text_character_classes(Self->txLines[Position.row]);
      if (Position.column < std::ssize(classes)) Position.column++;
      else { Position.row++; Position.column = 0; }
   };

   auto previous = [&]() -> std::optional<TextPosition> {
      if (Position.column > 0) return TextPosition { Position.row, Position.column - 1 };
      if (Position.row IS 0) return std::nullopt;
      const auto &classes = text_character_classes(Self->txLines[Position.row - 1]);
      return TextPosition { Position.row - 1, int(classes.size()) };
   };

   if (Forward) {
      auto type = character(Position);
      if (type and *type != TextCharClass::SPACE) {
         do { advance(); } while (character(Position) IS type);
      }
      while (character(Position) IS TextCharClass::SPACE) advance();
   }
   else {
      auto before = previous();
      while (before and (character(*before) IS TextCharClass::SPACE)) {
         Position = *before;
         before = previous();
      }

      if (before) {
         const auto type = character(*before);

         do {
            Position = *before;
            before = previous();
         } while (before and (character(*before) IS type));
      }
   }
   return Position;
}

//********************************************************************************************************************
// Locate the adjacent visual line using the generated caret positions, then choose its nearest horizontal position.
// Logical rows and columns remain unchanged by wrapping, including at UTF-8 and explicit newline boundaries.

static TextPosition visual_vertical_position(extVectorText *Self, TextPosition Position, bool Forward, double X)
{
   const auto &chars = Self->txLines[Position.row].chars;
   if (chars.empty()) return Position;

   const auto column = std::min(Position.column, int(chars.size()) - 1);
   const auto top = chars[column].lineTop;
   auto target_row = Position.row;
   auto target_column = column;
   const auto step = Forward ? 1 : -1;

   while ((target_column >= 0) and (target_column < std::ssize(chars)) and
          (std::abs(chars[target_column].lineTop - top) < 0.01)) target_column += step;

   if ((target_column < 0) or (target_column >= std::ssize(chars))) {
      target_row += step;
      if ((target_row < 0) or (target_row >= std::ssize(Self->txLines))) return Position;
      const auto &next_chars = Self->txLines[target_row].chars;
      if (next_chars.empty()) return Position;
      target_column = Forward ? 0 : int(next_chars.size()) - 1;
   }

   const auto &target = Self->txLines[target_row].chars;
   const auto target_top = target[target_column].lineTop;
   while ((target_column > 0) and
          (std::abs(target[target_column - 1].lineTop - target_top) < 0.01)) target_column--;

   auto best_column = target_column;
   auto distance = std::abs(target[target_column].x1 - X);
   for (auto i = target_column + 1; i < std::ssize(target); i++) {
      if (std::abs(target[i].lineTop - target_top) >= 0.01) break;
      const auto next_distance = std::abs(target[i].x1 - X);
      if (next_distance < distance) {
         distance = next_distance;
         best_column = i;
      }
   }

   return TextPosition { target_row, best_column };
}

//********************************************************************************************************************

static bool navigate_text(extVectorText *Self, const evKey *Event)
{
   const bool shift = (Event->Qualifiers & KQ::SHIFT) != KQ::NIL;
   const bool ctrl = (Event->Qualifiers & KQ::CTRL) != KQ::NIL;
   const bool system_keys = (Self->txFlags & VTXF::NO_SYS_KEYS) IS VTXF::NIL;

   if (ctrl and (Event->Code IS KEY::A)) {
      if (system_keys and not Self->txLines.empty()) {
         Self->txCursor.move(Self, 0, 0);
         Self->txCursor.extend(Self, int(Self->txLines.size()) - 1, Self->txLines.back().utf8Length());
      }
      return system_keys;
   }

   switch (Event->Code) {
      case KEY::LEFT: case KEY::RIGHT: case KEY::UP: case KEY::DOWN: case KEY::HOME: case KEY::END: break;
      default: return false;
   }

   Self->txCursor.validate_position(Self);
   auto &cursor = Self->txCursor;
   TextPosition position { cursor.row(), cursor.column() };

   if (not shift and ((Event->Code IS KEY::LEFT) or (Event->Code IS KEY::RIGHT)) and
       ((Self->txFlags & VTXF::AREA_SELECTED) != VTXF::NIL)) {
      int row, column, end_row, end_column;
      cursor.selectedArea(Self, &row, &column, &end_row, &end_column);
      if (Event->Code IS KEY::LEFT) cursor.move(Self, row, column);
      else cursor.move(Self, end_row, end_column);
      return true;
   }

   int preferred_column = -1;
   std::optional<double> preferred_x;
   switch (Event->Code) {
      case KEY::HOME: position.column = 0; break;
      case KEY::END: position.column = Self->txLines[position.row].utf8Length(); break;
      case KEY::LEFT:
         if (ctrl and system_keys) position = word_boundary(Self, position, false);
         else if (position.column > 0) position.column--;
         else if (position.row > 0) {
            position.row--;
            position.column = Self->txLines[position.row].utf8Length();
         }
         break;
      case KEY::RIGHT:
         if (ctrl and system_keys) position = word_boundary(Self, position, true);
         else if (position.column < Self->txLines[position.row].utf8Length()) position.column++;
         else if (position.row + 1 < std::ssize(Self->txLines)) { position.row++; position.column = 0; }
         break;
      case KEY::UP: case KEY::DOWN:
         if (Self->txInlineSize and not Self->GuidePath and not Self->Transition) {
            gen_vector_tree(Self); // Edits and width changes can leave the caret layout dirty before this key.
            const auto &chars = Self->txLines[position.row].chars;
            if (not chars.empty()) {
               preferred_x = cursor.preferredX.value_or(chars[std::min(position.column, int(chars.size()) - 1)].x1);
               position = visual_vertical_position(Self, position, Event->Code IS KEY::DOWN, *preferred_x);
               break;
            }
         }
         preferred_column = cursor.preferredColumn >= 0 ? cursor.preferredColumn : position.column;
         position.row = std::clamp(position.row + (Event->Code IS KEY::UP ? -1 : 1),
            0, int(Self->txLines.size()) - 1);
         position.column = std::min(preferred_column, Self->txLines[position.row].utf8Length());
         break;
      default: break;
   }

   if (shift) cursor.extend(Self, position.row, position.column);
   else cursor.move(Self, position.row, position.column, true);
   cursor.preferredColumn = preferred_column;
   cursor.preferredX = preferred_x;
   return true;
}

//********************************************************************************************************************

static ERR routed_text_key(const evKey *Event, APTR Meta)
{
   // Ordinary handlers at the text's focus scope, such as the input widget's keypress feedback, run before this
   // default handler.  A key that the text acts upon is consumed so that it does not also reach the ancestors, e.g. a
   // list view whose row contains the text.

   auto event = *Event;
   if (key_event(&event, sizeof(event), (extVectorText *)Meta)) return ERR(int(KRES::HANDLED));
   return ERR::Okay;
}

//********************************************************************************************************************

// Returns true if the text acted upon the key.  Unused keys, such as Tab, Escape and function keys, are left to the
// ancestors of the focused vector.

static bool key_event(evKey *Event, int Size, extVectorText *Self)
{
   CursorUpdate update(Self);

   if (not Self->needs_caret_geometry()) return false;

   Self->txMouseShift = (Event->Qualifiers & KQ::SHIFT) != KQ::NIL;
   if ((Event->Qualifiers & KQ::PRESSED) IS KQ::NIL) return false;

   kt::Log log(__FUNCTION__);

   log.trace("$%.8x, Value: %d", int(Event->Qualifiers), int(Event->Code));

   if (((Self->txFlags & VTXF::EDITABLE) != VTXF::NIL) and Self->txCursor.vector) {
      Self->txCursor.resetFlash(); // Reset the flashing cursor to make it visible
      Self->txCursor.vector->setVisibility(VIS::VISIBLE);
   }

   if (((Self->txFlags & VTXF::NO_SYS_KEYS) IS VTXF::NIL) and ((Event->Qualifiers & KQ::CTRL) != KQ::NIL)) {
      switch(Event->Code) {
         case KEY::C: // Copy
            acClipboard(Self, CLIPMODE::COPY);
            return true;

         case KEY::X: // Cut
            if ((Self->txFlags & VTXF::EDITABLE) IS VTXF::NIL) return false;
            acClipboard(Self, CLIPMODE::CUT);
            return true;

         case KEY::V: // Paste
            if ((Self->txFlags & VTXF::EDITABLE) IS VTXF::NIL) return false;
            acClipboard(Self, CLIPMODE::PASTE);
            return true;

         case KEY::K: { // Delete line
            if ((Self->txFlags & VTXF::EDITABLE) IS VTXF::NIL) return false;
            const bool changed = (Self->txLines.size() > 1) or
               ((not Self->txLines.empty()) and (not Self->txLines.front().empty()));
            if ((((objVectorText *)Self)->deleteLine(Self->txCursor.row()) IS ERR::Okay) and changed) {
               report_change(Self);
            }
            return true;
         }

         case KEY::Z: // Undo is not implemented, so the key remains available to the client
         case KEY::Y: // Redo
            return false;

         default:
            break;
      }
   }

   if (navigate_text(Self, Event)) return true;

   if ((Self->txFlags & VTXF::EDITABLE) IS VTXF::NIL) return false;

   if (((Event->Qualifiers & KQ::NOT_PRINTABLE) IS KQ::NIL) and
       (((Event->Qualifiers & KQ::CTRL) IS KQ::NIL) or ((Event->Qualifiers & KQ::ALT) != KQ::NIL))) {
      // Printable character handling

      insert_char(Self, Event->Unicode);
      return true;
   }

   switch(Event->Code) {
   case KEY::BACKSPACE:
      if ((Self->txFlags & VTXF::AREA_SELECTED) IS VTXF::NIL) {
         Self->txCursor.validate_position(Self);
         const auto row = Self->txCursor.row(), column = Self->txCursor.column();
         if (column > 0) Self->txCursor.extend(Self, row, column - 1);
         else if (row > 0) Self->txCursor.extend(Self, row - 1, Self->txLines[row - 1].utf8Length());
      }
      if (replace_selection(Self, "")) report_change(Self);
      return true;

   case KEY::CLEAR:
      if ((Self->txFlags & VTXF::AREA_SELECTED) != VTXF::NIL) {
         if (replace_selection(Self, "")) report_change(Self);
      }
      else {
         Self->txCursor.move(Self, Self->txCursor.row(), 0);
         ((objVectorText *)Self)->deleteLine(Self->txCursor.row());
         report_change(Self);
      }
      return true;

   case KEY::DELETE:
      if ((Self->txFlags & VTXF::AREA_SELECTED) IS VTXF::NIL) {
         Self->txCursor.validate_position(Self);
         const auto row = Self->txCursor.row(), column = Self->txCursor.column();
         if (column < Self->txLines[row].utf8Length()) Self->txCursor.extend(Self, row, column + 1);
         else if (row + 1 < std::ssize(Self->txLines)) Self->txCursor.extend(Self, row + 1, 0);
      }
      if (replace_selection(Self, "")) report_change(Self);
      return true;

   case KEY::ENTER:
   case KEY::NP_ENTER:
      // Ctrl+Enter is left to the client, e.g. to submit a form from a multi-line field.  A single-line text does not
      // take a new line, so Enter is also left to the client.
      if ((Event->Qualifiers & KQ::CTRL) != KQ::NIL) return false;
      if (Self->txLineLimit IS 1) return false;
      if (replace_selection(Self, "\n")) report_change(Self);
      return true;

   case KEY::INSERT:
      if ((Self->txFlags & VTXF::OVERWRITE) != VTXF::NIL) Self->txFlags &= ~VTXF::OVERWRITE;
      else Self->txFlags |= VTXF::OVERWRITE;
      return true;

   default:
      return false;
   }
}

//********************************************************************************************************************

struct SelectionRange {
   int row, column, end_row, end_column;
};

//********************************************************************************************************************

static std::optional<SelectionRange> selection_range(extVectorText *Self)
{
   if (((Self->txFlags & VTXF::AREA_SELECTED) IS VTXF::NIL) or Self->txLines.empty()) return std::nullopt;
   SelectionRange range;
   Self->txCursor.selectedArea(Self, &range.row, &range.column, &range.end_row, &range.end_column);
   return range;
}

//********************************************************************************************************************

static std::string selected_text(extVectorText *Self)
{
   if ((Self->txFlags & VTXF::SECRET) != VTXF::NIL) return {};
   const auto range = selection_range(Self);
   if (not range) return {};

   std::string result;
   for (int row=range->row; row <= range->end_row; row++) {
      const auto &line = Self->txLines[row];
      const auto start = row IS range->row ? line.utf8CharOffset(range->column) : 0;
      const auto end = row IS range->end_row ? line.utf8CharOffset(range->end_column) : int(line.size());
      if (row != range->row) result += '\n';
      result.append(line, start, end - start);
   }
   return result;
}

//********************************************************************************************************************
// Builds closed quads in text coordinates.  Ordinary glyphs with matching caret heights form a single run;
// transitions and guide paths retain individual quads so their transformed caret edges are preserved.

static void rebuild_selection(extVectorText *Self)
{
   auto selection = Self->txSelection;
   if (not selection) return;
   auto &commands = selection->Commands;
   commands.clear();
   const auto range = selection_range(Self);

   auto quad = [&](const CharPos &Start, const CharPos &End) {
      commands.push_back(PathCommand { .Type=PE::Move, .X=Start.x1, .Y=Start.y1 });
      commands.push_back(PathCommand { .Type=PE::Line, .X=End.x1, .Y=End.y1 });
      commands.push_back(PathCommand { .Type=PE::Line, .X=End.x2, .Y=End.y2 });
      commands.push_back(PathCommand { .Type=PE::Line, .X=Start.x2, .Y=Start.y2 });
      commands.push_back(PathCommand { .Type=PE::ClosePath });
   };
   auto same_height = [](const CharPos &Left, const CharPos &Right) {
      return (std::abs(Left.x1 - Left.x2) < 0.001) and (std::abs(Right.x1 - Right.x2) < 0.001) and
         (std::abs(Left.y1 - Right.y1) < 0.001) and (std::abs(Left.y2 - Right.y2) < 0.001);
   };

   if (range) {
      const bool plain = not Self->Transition and not Self->GuidePath and not Self->positioned_text();
      for (int row=range->row; row <= range->end_row; row++) {
         auto &line = Self->txLines[row];
         if (line.chars.empty()) continue;
         const auto last = int(line.chars.size()) - 1;
         const auto start = std::min(row IS range->row ? range->column : 0, last);
         const auto end = std::min(row IS range->end_row ? range->end_column : line.utf8Length(), last);
         auto run_start = line.chars[start];
         auto run_end = run_start;
         bool have_run = false;
         int byte_offset = 0, byte_column = 0;

         for (int col=start; col < end; col++) {
            const auto &left = line.chars[col];
            auto right = line.chars[col + 1];

            if (size_t(col) < line.advances.size()) {
               right = left;
               right.x1 += line.advances[col].x;
               right.x2 += line.advances[col].x;
               right.y1 += line.advances[col].y;
               right.y2 += line.advances[col].y;
            }
            else if (plain and not same_height(left, right)) {
               // A wrapped word starts on another visual line.  Finish this glyph on its own line instead
               // of joining its highlight diagonally to the next line's first caret.

               // Advance from the previous wrap boundary, never rescan the line prefix.

               byte_offset += UTF8CharOffset(line.c_str() + byte_offset, col - byte_column);
               byte_column = col;
               double width;
               if (Self->txBitmapFont) {
                  const auto unicode = UTF8ReadValue(std::string_view(line).substr(byte_offset), nullptr);
                  width = fnt::CharWidth(Self->txBitmapFont, unicode);
               }
               else width = codepoint_width(Self, line, uint32_t(byte_offset));
               right = left;
               right.x1 += width;
               right.x2 += width;
            }

            if (have_run and plain and same_height(run_end, left) and same_height(left, right)) {
               run_end = right;
            }
            else {
               if (have_run) quad(run_start, run_end);
               run_start = left;
               run_end = right;
               have_run = true;
            }
         }

         if (have_run) quad(run_start, run_end);

         if (row < range->end_row) {
            auto left = line.chars[end];
            auto right = left;
            const auto gap = std::max(1.0, Self->txFontSize * 0.33);
            const auto height = std::hypot(left.x2 - left.x1, left.y2 - left.y1);

            // Extend along the caret's perpendicular, preserving its orientation on a guide path.

            const auto dx = height > 0 ? (left.y2 - left.y1) / height * gap : gap;
            const auto dy = height > 0 ? -(left.x2 - left.x1) / height * gap : 0.0;
            right.x1 += dx;
            right.x2 += dx;
            right.y1 += dy;
            right.y2 += dy;
            quad(left, right);
         }
      }
   }

   selection->CommandsChanged = true;
   reset_path(selection);
   mark_dirty(selection, RC::TRANSFORM);
   selection->setVisibility(range and not Self->txSelectionHidden ? VIS::VISIBLE : VIS::HIDDEN);
}

//********************************************************************************************************************
// The generic guide-path morph runs after generate_text().  Map pointer cells and editing geometry along the guide.

double text_morph_y_offset(extVectorText *Self, VMF Flags)
{
   const bool decorate = (Self->txFlags & glTextDecorationFlags) != VTXF::NIL;
   const auto bounds = decorate and not Self->txBitmapFont ? Self->txMorphGlyphBounds : get_bounds(Self->BasePath);
   return (Flags & VMF::Y_MID) != VMF::NIL ? -bounds.top - bounds.height() * 0.5 : -bounds.top;
}

//********************************************************************************************************************
// A cell can cross several guide segments.  Clip it in input coordinates so each piece is mapped by one affine
// transform.  Transform both sides of each split independently because the guide's normal changes at the joint.

static std::span<const agg::point_d> clip_text_cell(std::span<const agg::point_d> Cell, double Edge, bool KeepRight,
   std::array<agg::point_d, 6> &Output)
{
   size_t count = 0;
   auto previous = Cell.back();
   for (const auto &point : Cell) {
      if (((previous.x < Edge) and (point.x > Edge)) or ((previous.x > Edge) and (point.x < Edge))) {
         const double fraction = (Edge - previous.x) / (point.x - previous.x);
         Output[count++] = { Edge, std::lerp(previous.y, point.y, fraction) };
      }
      if (KeepRight ? point.x >= Edge : point.x <= Edge) Output[count++] = point;
      previous = point;
   }
   return { Output.data(), count };
}

static void morph_text_cells(extVectorText *Self, const agg::trans_single_path &Transform, double YOffset)
{
   if (Self->txPointerCells.empty()) return;

   const double infinity = std::numeric_limits<double>::infinity();
   const unsigned count = Transform.segment_count();
   unsigned cached_index = ~0u;
   agg::trans_single_path::segment cached_segment { -infinity, infinity, {} };
   auto get_segment = [&](unsigned Index) -> const agg::trans_single_path::segment & {
      if (Index != cached_index) {
         cached_segment = count ? Transform.preserved_segment(Index) :
            agg::trans_single_path::segment { -infinity, infinity, {} };
         cached_index = Index;
      }
      return cached_segment;
   };

   decltype(Self->txPointerCells) morphed;
   morphed.reserve(Self->txPointerCells.size());
   for (const auto &cell : Self->txPointerCells) {
      const auto [left, right] = std::ranges::minmax_element(cell, {}, &agg::point_d::x);
      unsigned index = 0;
      if (count) {
         if ((cached_index < count) and (left->x >= cached_segment.start) and (left->x < cached_segment.end)) {
            index = cached_index;
         }
         else index = Transform.preserved_segment_index(left->x);
      }

      for (; ; ++index) {
         const auto &segment = get_segment(index);
         std::array<agg::point_d, 6> after_start, before_end, transformed;
         std::span<const agg::point_d> piece(cell);
         if (segment.start > left->x) piece = clip_text_cell(piece, segment.start, true, after_start);
         if (segment.end < right->x) piece = clip_text_cell(piece, segment.end, false, before_end);

         for (size_t i=0; i < piece.size(); i++) {
            transformed[i] = { piece[i].x, piece[i].y + YOffset };
            segment.affine.transform(&transformed[i].x, &transformed[i].y);
         }

         // Clipping can leave up to six vertices.  Store a fan of quads, repeating the last vertex for a triangle.
         for (size_t i=1; i + 1 < piece.size(); i+=2) {
            morphed.push_back({ transformed[0], transformed[i], transformed[i + 1],
               transformed[std::min(i + 2, piece.size() - 1)] });
         }
         if ((segment.end >= right->x) or (index + 1 >= count)) break;
      }
   }
   Self->txPointerCells.swap(morphed);
   update_text_cell_bounds(Self);
}

//********************************************************************************************************************

void morph_text_geometry(extVectorText *Self, const agg::trans_single_path &Transform, double YOffset)
{
   if (((Self->txFlags & glTextDecorationFlags) != VTXF::NIL) and Self->BasePath.total_vertices()) {
      Self->Bounds.expanding(get_bounds(Self->BasePath));
   }

   for (auto &line : Self->txLines) {
      for (auto &caret : line.chars) {
         caret.y1 += YOffset;
         caret.y2 += YOffset;
         Transform.transform(&caret.x1, &caret.y1);
         Transform.transform(&caret.x2, &caret.y2);
      }
   }

   morph_text_cells(Self, Transform, YOffset);

   Self->txCursor.reset_vector(Self);
   rebuild_selection(Self);
}

//********************************************************************************************************************

static void selection_changed(extVectorText *Self)
{
   // Path regeneration also rebuilds the highlight, using the new glyph positions.  Text without a highlight
   // stays lazy, so that properties set after the string (e.g. GuidePath) still apply to the first generation.

   if (Self->txSelection and Self->initialised() and Self->dirty()) gen_vector_tree(Self);
   rebuild_selection(Self);

   // Selection changes do not report text edits.  An unattached scene has no surface to redraw.

   if (Self->Scene and Self->Scene->SurfaceID) acDraw(Self);
   report_cursor_move(Self);
}

//********************************************************************************************************************

static void report_cursor_move(extVectorText *Self)
{
   if (Self->txCursorUpdateDepth or Self->txReportingCursor) return;

   const bool selected = (Self->txFlags & VTXF::AREA_SELECTED) != VTXF::NIL;

   const bool changed = Self->txCursorChanged or (Self->txReportedRow != Self->txCursor.row()) or
      (Self->txReportedColumn != Self->txCursor.column()) or (Self->txReportedSelection != selected) or
      (selected and ((Self->txReportedSelectRow != Self->txCursor.selectRow) or
       (Self->txReportedSelectColumn != Self->txCursor.selectColumn)));

   auto remember_position = [&]() {
      Self->txReportedRow = Self->txCursor.row();
      Self->txReportedColumn = Self->txCursor.column();
      Self->txReportedSelectRow = Self->txCursor.selectRow;
      Self->txReportedSelectColumn = Self->txCursor.selectColumn;
      Self->txReportedSelection = (Self->txFlags & VTXF::AREA_SELECTED) != VTXF::NIL;
      Self->txCursorChanged = false;
   };

   remember_position();
   if (not changed or not Self->initialised() or not Self->needs_caret_geometry()) return;

   gen_vector_tree(Self);
   Self->txReportingCursor = true;

   if (Self->txOnCursorMove.stale()) release_callback(Self->txOnCursorMove);
   else if (Self->txOnCursorMove.isC()) {
      auto routine = (void (*)(extVectorText *))Self->txOnCursorMove.Routine;
      kt::SwitchContext context(Self->txOnCursorMove.Context);
      routine(Self);
   }
   else if (Self->txOnCursorMove.isScript()) {
      sc::Call(Self->txOnCursorMove, std::to_array<ScriptArg>({
         { "VectorText", Self, FD_OBJECTPTR }
      }));
   }

   Self->txReportingCursor = false;
   remember_position();
}

//********************************************************************************************************************

static void clear_selection(extVectorText *Self)
{
   if ((Self->txFlags & VTXF::AREA_SELECTED) != VTXF::NIL) {
      Self->txFlags &= ~VTXF::AREA_SELECTED;
      selection_changed(Self);
   }
}

//********************************************************************************************************************

static bool replace_selection(extVectorText *Self, std::string_view Value)
{
   auto range = selection_range(Self);
   if (not range and Value.empty()) return false;
   if (Self->txLines.empty()) Self->txLines.resize(1);
   if (not range) {
      Self->txCursor.validate_position(Self);
      range = SelectionRange { Self->txCursor.row(), Self->txCursor.column(),
         Self->txCursor.row(), Self->txCursor.column() };
   }

   // Most keystrokes only change one line.  Preserve its buffers and leave subsequent rows in place.

   if ((range->row IS range->end_row) and (Value.find('\n') IS std::string_view::npos)) {
      auto &line = Self->txLines[range->row];
      const auto start = line.utf8CharOffset(range->column);
      const auto end = line.utf8CharOffset(range->end_column);
      int inserted_columns = 0;

      for (auto remaining = Value; not remaining.empty();) {
         int length;
         UTF8ReadValue(remaining, &length);
         remaining.remove_prefix(std::max(1, length));
         inserted_columns++;
      }

      const auto total_columns = line.utf8Length() - (range->end_column - range->column) + inserted_columns;

      // Limit truncation uses the general path, which compares the final result before reporting a change.

      if (Value.empty() or (total_columns <= Self->txCharLimit)) {
         const bool changed = std::string_view(line).substr(start, end - start) != Value;
         if (changed) {
            line.replace(start, end - start, Value);
            line.invalidate_text();
            mark_dirty(Self, RC::BASE_PATH);
         }

         Self->txCursor.move(Self, range->row, range->column + inserted_columns, true);
         return changed;
      }
   }

   std::vector<TextLine> replacement;
   auto prefix = Self->txLines[range->row].substr(0, Self->txLines[range->row].utf8CharOffset(range->column));
   replacement.emplace_back(prefix);
   for (size_t start=0; start < Value.size();) {
      const auto end = Value.find('\n', start);
      if (end IS std::string_view::npos) {
         replacement.back().append(Value.substr(start));
         break;
      }

      replacement.back().append(Value.substr(start, end - start));
      replacement.emplace_back();
      start = end + 1;
   }

   const auto total_rows = Self->txLines.size() - (range->end_row - range->row + 1) + replacement.size();

   if ((Self->txLineLimit > 0) and (replacement.size() > 1) and
       (total_rows > size_t(Self->txLineLimit))) return false;

   const auto cursor_row = range->row + int(replacement.size()) - 1;
   auto cursor_column = replacement.back().utf8Length();
   replacement.back().append(Self->txLines[range->end_row],
      Self->txLines[range->end_row].utf8CharOffset(range->end_column), std::string::npos);

   for (auto &line : replacement) {
      if (not Value.empty() and line.utf8Length() > Self->txCharLimit) {
         line.resize(line.utf8CharOffset(Self->txCharLimit));
      }
   }

   cursor_column = std::min(cursor_column, replacement.back().utf8Length());

   bool changed = replacement.size() != size_t(range->end_row - range->row + 1);
   for (size_t i=0; not changed and i < replacement.size(); i++) {
      if (replacement[i].compare(Self->txLines[range->row + i]) != 0) changed = true;
   }

   if (not changed) {
      Self->txCursor.move(Self, cursor_row, cursor_column, true);
      return false;
   }

   // Reuse overlapping rows; shift the remaining rows only when the line count changes.

   const auto old_rows = range->end_row - range->row + 1;
   const auto common_rows = std::min(old_rows, int(replacement.size()));
   for (int i=0; i < common_rows; i++) {
      auto &line = Self->txLines[range->row + i];
      line.assign(replacement[i]);
      line.invalidate_text();
   }

   if (int(replacement.size()) < old_rows) {
      Self->txLines.erase(Self->txLines.begin() + range->row + common_rows,
         Self->txLines.begin() + range->end_row + 1);
   }
   else if (int(replacement.size()) > old_rows) {
      Self->txLines.insert(Self->txLines.begin() + range->end_row + 1,
         std::make_move_iterator(replacement.begin() + common_rows), std::make_move_iterator(replacement.end()));
   }

   mark_dirty(Self, RC::BASE_PATH);
   Self->txCursor.move(Self, cursor_row, cursor_column, true);
   return true;
}

//********************************************************************************************************************
// Note: This function validates boundaries except for the column going beyond the string length.

void TextCursor::position(extVectorText *Vector, int Row, int Column, bool ValidateWidth)
{
   if (Vector->txLines.empty()) Vector->txLines.resize(1);

   Row = std::clamp(Row, 0, int(Vector->txLines.size()) - 1);
   Column = std::max(0, Column);
   if (ValidateWidth) {
      const auto max_col = Vector->txLines[Row].utf8Length();
      Column = std::min(Column, max_col);
   }

   mRow = Row;
   mColumn = Column;
   preferredColumn = -1;
   preferredX.reset();
   reset_vector(Vector);
}

//********************************************************************************************************************

void TextCursor::move(extVectorText *Vector, int Row, int Column, bool ValidateWidth)
{
   Vector->txFlags &= ~VTXF::AREA_SELECTED;
   position(Vector, Row, Column, ValidateWidth);
   selectRow = mRow;
   selectColumn = mColumn;
   selection_changed(Vector);
}

//********************************************************************************************************************

void TextCursor::extend(extVectorText *Vector, int Row, int Column)
{
   if ((Vector->txFlags & VTXF::AREA_SELECTED) IS VTXF::NIL) {
      selectRow = mRow;
      selectColumn = mColumn;
   }

   position(Vector, Row, Column, true);

   if ((selectRow != mRow) or (selectColumn != mColumn)) Vector->txFlags |= VTXF::AREA_SELECTED;
   else Vector->txFlags &= ~VTXF::AREA_SELECTED;

   selection_changed(Vector);
}

//********************************************************************************************************************

void TextCursor::reset_vector(extVectorText *Vector) const
{
   if (Vector->needs_caret_geometry() and not Vector->txLines.empty()) {
      auto &line = Vector->txLines[mRow];

      if (not line.chars.empty()) {
         auto col = mColumn;

         if ((size_t)col >= line.chars.size()) col = line.chars.size() - 1;

         if (Vector->txCursor.vector) {
            Vector->txCursor.vector->Points[0].X = line.chars[col].x1 + 0.5;
            Vector->txCursor.vector->Points[0].Y = line.chars[col].y1;
            Vector->txCursor.vector->Points[1].X = line.chars[col].x2 + 0.5;
            Vector->txCursor.vector->Points[1].Y = line.chars[col].y2;
            reset_path(Vector->txCursor.vector);
            mark_dirty(Vector->txCursor.vector, RC::TRANSFORM);
         }

         Unit x = Vector->txX, y = Vector->txY;

         if (x.scaled()) x = Unit(x * get_parent_width(Vector));
         if (y.scaled()) y = Unit(y * get_parent_height(Vector));

         // If the cursor X,Y lies outside of the parent viewport, offset the text so that it remains visible to
         // the user.  The text is positioned in the parent's coordinate space, which is its view box if it has one,
         // so a scaled viewport is measured in view box units rather than its displayed size.

         if ((not Vector->GuidePath) and Vector->ParentView and
             ((Vector->txFlags & VTXF::NO_AUTO_OFFSET) IS VTXF::NIL)) {
            auto p_width = viewport_coordinate_width(Vector->ParentView);
            double xo = 0;
            const double CURSOR_MARGIN = Vector->txFontSize * 0.5;
            if (p_width > 8) {
               if (x + line.chars[col].x1 <= 0) xo = x + line.chars[col].x1;
               else if (x + line.chars[col].x1 + CURSOR_MARGIN > p_width) xo = -(x + line.chars[col].x1 + CURSOR_MARGIN - p_width);
            }

            auto p_height = viewport_coordinate_height(Vector->ParentView);
            double yo = 0;

            if ((line.chars[col].y1 > 0) and (p_height > Vector->txFontSize)) {
               if (y + line.chars[col].y1 <= 0) yo = -(y + line.chars[col].y1);
               else if (y + line.chars[col].y2 > p_height) {
                  yo = -(y + line.chars[col].y2 - p_height + CURSOR_MARGIN);
               }
            }

            if ((xo != Vector->txXOffset) or (yo != Vector->txYOffset)) {
               Vector->txXOffset = xo;
               Vector->txYOffset = yo;

               reset_path(Vector);
            }
         }
      }
   }
}

//********************************************************************************************************************
// Move the cursor if it's outside the line boundary.

void TextCursor::validate_position(extVectorText *Self) const
{
   auto row = mRow;
   auto col = mColumn;

   if (Self->txLines.empty()) Self->txLines.resize(1);
   if ((size_t)row >= Self->txLines.size()) row = Self->txLines.size() - 1;

   if (Self->txLines[row].empty()) {
      if (col != 0) col = 0;
   }
   else {
      auto max_col = Self->txLines[row].utf8Length();
      if (col > max_col) col = max_col;
   }

   if ((row != mRow) or (col != mColumn)) Self->txCursor.move(Self, row, col);
}

//********************************************************************************************************************

static void insert_char(extVectorText *Self, int Unicode)
{
   if ((not Self) or (not Unicode)) return;
   Self->txCursor.validate_position(Self);
   const auto column = Self->txCursor.column();

   char buffer[6];
   const auto length = UTF8WriteValue(Unicode, std::span<int8_t>((int8_t *)buffer, 6));
   if (length <= 0) return;

   if (((Self->txFlags & (VTXF::OVERWRITE|VTXF::AREA_SELECTED)) IS VTXF::OVERWRITE) and
       (column < Self->txLines[Self->txCursor.row()].utf8Length())) {
      Self->txCursor.extend(Self, Self->txCursor.row(), column + 1);
   }
   if (replace_selection(Self, std::string_view(buffer, length))) report_change(Self);
}

//********************************************************************************************************************

#include "text_path.cpp"
#include "text_bitmap.cpp"
#include "text_def.cpp"

static const FieldDef clTextAlign[] = {
   { "Left",       ALIGN::LEFT },
   { "Horizontal", ALIGN::HORIZONTAL },
   { "Right",      ALIGN::RIGHT },
   // SVG synonyms
   { "Start",      ALIGN::LEFT },
   { "Middle",     ALIGN::HORIZONTAL },
   { "End",        ALIGN::RIGHT },
   { nullptr, 0 }
};

static const FieldArray clTextFields[] = {
   { "X",             FDF_VIRTUAL|FDF_UNIT|FDF_RW|FDF_PURE, TEXT_GET_X, TEXT_SET_X },
   { "Y",             FDF_VIRTUAL|FDF_UNIT|FDF_RW|FDF_PURE, TEXT_GET_Y, TEXT_SET_Y },
   { "Weight",        FDF_VIRTUAL|FDF_INT|FDF_RW|FDF_PURE, TEXT_GET_Weight, TEXT_SET_Weight },
   { "String",        FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_RW|FDF_PURE, TEXT_GET_String, TEXT_SET_String },
   { "Align",         FDF_VIRTUAL|FDF_INTFLAGS|FDF_RW|FDF_PURE, TEXT_GET_Align, TEXT_SET_Align, &clTextAlign },
   { "StrokeWidth",   FDF_VIRTUAL|FDF_SYSTEM|FDF_UNIT|FDF_RW|FDF_PURE, VECTOR_GET_StrokeWidth, TEXT_SET_StrokeWidth },
   { "Fill",          FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW|FDF_PURE, TEXT_GET_Fill, TEXT_SET_Fill }, // Override
   { "Face",          FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW|FDF_PURE, TEXT_GET_Face, TEXT_SET_Face },
   { "FontSize",      FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, TEXT_GET_FontSize, TEXT_SET_FontSize },
   { "FontStyle",     FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, TEXT_GET_FontStyle, TEXT_SET_FontStyle },
   { "MergeStyle",    FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, TEXT_GET_MergeStyle, TEXT_SET_MergeStyle },
   { "CaretFill",     FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, TEXT_GET_CaretFill, TEXT_SET_CaretFill },
   { "Descent",       FDF_VIRTUAL|FDF_INT|FDF_R, TEXT_GET_Descent },
   { "DisplayHeight", FDF_VIRTUAL|FDF_INT|FDF_R, TEXT_GET_DisplayHeight },
   { "DisplaySize",   FDF_VIRTUAL|FDF_INT|FDF_R, TEXT_GET_DisplaySize },
   { "CharX",         FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, TEXT_GET_CharX, TEXT_SET_CharX },
   { "CharY",         FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, TEXT_GET_CharY, TEXT_SET_CharY },
   { "DX",            FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, TEXT_GET_DX, TEXT_SET_DX },
   { "DY",            FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, TEXT_GET_DY, TEXT_SET_DY },
   { "InlineSize",    FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, TEXT_GET_InlineSize, TEXT_SET_InlineSize },
   { "WrapMode",      FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, TEXT_GET_WrapMode, TEXT_SET_WrapMode, &clVectorTextVTW },
   { "LetterSpacing", FDF_VIRTUAL|FDF_UNIT|FDF_RW|FDF_PURE, TEXT_GET_LetterSpacing, TEXT_SET_LetterSpacing },
   { "LineWeight",    FDF_VIRTUAL|FDF_UNIT|FDF_RW|FDF_PURE, TEXT_GET_LineWeight, TEXT_SET_LineWeight },
   { "WordSpacing",   FDF_VIRTUAL|FDF_UNIT|FDF_RW|FDF_PURE, TEXT_GET_WordSpacing, TEXT_SET_WordSpacing },
   { "LineHeight",    FDF_VIRTUAL|FDF_UNIT|FDF_RW|FDF_PURE, TEXT_GET_LineHeight, TEXT_SET_LineHeight },
   { "ParagraphSpacing", FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, TEXT_GET_ParagraphSpacing, TEXT_SET_ParagraphSpacing },
   { "Point",         FDF_VIRTUAL|FDF_INT|FDF_R|FDF_PURE, TEXT_GET_Point },
   { "LineSpacing",   FDF_VIRTUAL|FDF_INT|FDF_R, TEXT_GET_LineSpacing },
   { "Rotate",        FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, TEXT_GET_Rotate, TEXT_SET_Rotate },
   { "ShapeInside",   FDF_VIRTUAL|FDF_OBJECTID|FDF_RW|FDF_PURE, TEXT_GET_ShapeInside, TEXT_SET_ShapeInside, CLASSID::VECTOR },
   { "ShapeSubtract", FDF_VIRTUAL|FDF_OBJECTID|FDF_RW|FDF_PURE, TEXT_GET_ShapeSubtract, TEXT_SET_ShapeSubtract, CLASSID::VECTOR },
   { "TextLength",    FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, TEXT_GET_TextLength, TEXT_SET_TextLength },
   { "TextFlags",     FDF_VIRTUAL|FDF_INTFLAGS|FDF_RW|FDF_PURE, TEXT_GET_Flags, TEXT_SET_Flags, &clVectorTextVTXF },
   { "TextWidth",     FDF_VIRTUAL|FDF_DOUBLE|FDF_R, TEXT_GET_TextWidth },
   { "StartOffset",   FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, TEXT_GET_StartOffset, TEXT_SET_StartOffset },
   { "Spacing",       FDF_VIRTUAL|FDF_DOUBLE|FDF_RW|FDF_PURE, TEXT_GET_Spacing, TEXT_SET_Spacing },
   { "Font",          FDF_VIRTUAL|FDF_OBJECT|FDF_I, nullptr, TEXT_SET_Font },
   // Non-SVG fields related to real-time text editing
   { "OnChange",      FDF_VIRTUAL|FDF_FUNCTION|FDF_RW|FDF_PURE, TEXT_GET_OnChange, TEXT_SET_OnChange },
   { "OnCursorMove",  FDF_VIRTUAL|FDF_FUNCTION|FDF_RW|FDF_PURE, TEXT_GET_OnCursorMove, TEXT_SET_OnCursorMove },
   { "Focus",         FDF_VIRTUAL|FDF_OBJECTID|FDF_RI|FDF_PURE, TEXT_GET_Focus, TEXT_SET_Focus },
   { "CursorColumn",  FDF_VIRTUAL|FDF_INT|FDF_RW, TEXT_GET_CursorColumn, TEXT_SET_CursorColumn },
   { "CursorRow",     FDF_VIRTUAL|FDF_INT|FDF_RW, TEXT_GET_CursorRow, TEXT_SET_CursorRow },
   { "TotalLines",    FDF_VIRTUAL|FDF_INT|FDF_R|FDF_PURE, TEXT_GET_TotalLines },
   { "WrappedLines",  FDF_VIRTUAL|FDF_INT|FDF_R, TEXT_GET_WrappedLines },
   { "SelectRow",     FDF_VIRTUAL|FDF_INT|FDF_R|FDF_PURE, TEXT_GET_SelectRow },
   { "SelectColumn",  FDF_VIRTUAL|FDF_INT|FDF_R|FDF_PURE, TEXT_GET_SelectColumn },
   { "LineLimit",     FDF_VIRTUAL|FDF_INT|FDF_RW|FDF_PURE, TEXT_GET_LineLimit, TEXT_SET_LineLimit },
   { "CharLimit",     FDF_VIRTUAL|FDF_INT|FDF_RW|FDF_PURE, TEXT_GET_CharLimit, TEXT_SET_CharLimit },
   { "SelectedText",  FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R, TEXT_GET_SelectedText },
   { "SelectFill",    FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, TEXT_GET_SelectFill, TEXT_SET_SelectFill },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_text(void)
{
   OBJECTID id;
   if (!FindObject("cfgSystemFonts", CLASSID::CONFIG, &id)) {
      glFontConfig = (objConfig *)GetObjectPtr(id);
   }

   clVectorText = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::VECTOR),
      fl::ClassID(CLASSID::VECTORTEXT),
      fl::Name("VectorText"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clVectorTextActions),
      fl::Methods(clVectorTextMethods),
      fl::Fields(clTextFields),
      fl::Size(sizeof(extVectorText)),
      fl::Path(MOD_PATH));

   return clVectorText ? ERR::Okay : ERR::AddClass;
}
