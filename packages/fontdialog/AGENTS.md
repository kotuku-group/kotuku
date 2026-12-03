# Font picker package

## Source layout

Each file other than `fontdialog.tiri` declares its own namespace (shown in brackets); the prefixes are not uniform, so
check the `namespace` line before calling into a file.

| File | Responsibility |
| --- | --- |
| `fontdialog.tiri` | Dialog entry point.  Owns the picker state, the window and three-column layout and its vertical reflow, the right column's scrolling stack, the footer, the dialog keys and Select/Cancel/Reset.  Panels change the state through `update(Patch, Source)`; `refresh(Source)` then calls every panel's `update(Source)`, so a panel can skip the control that made the change.  `planLayout()` turns the `features` option into the columns of the layout; panels that weren't requested are left as `nil`, so code outside `planLayout()` that uses a panel must allow for its absence. |
| `catalogue.tiri` (`fd_db`) | The installed families, read from `gui.fontList`, including aliases that are not hidden (listed with the metadata of the family that they refer to, and a width axis that defaults to the alias's declared width), with the font database's classification (serif, sans, mono, script, display, symbol), axis ranges, features and coverage, plus technology (scalable, bitmap) and list meta.  The only file that calls the Font module (`SelectFont()` for the Glyph report's format). |
| `lib.tiri` (`fd_lib`) | Shared builders and helpers: the picker theme (`apply()`, `tokens()`, `channelSlider()`; the colour picker's design tokens adapted to the window theme), text, key hints, slider rows (a drag's changes are coalesced to one per message cycle; double-clicking the value edits it, read back through the row's `parse` option), the `inlineEdit()` text editor shared by slider values and preset names (`Picker.inlineEditor` while open, which suspends the dialog's keys), segmented button groups (radio or multi, optionally wrapping), check rows, colour buttons (which open `gui.dialog.colour` through `fd_lib.pickColour()`, importing the colour picker on first use), labels and dividers.  Also persistence: `load()` and `save()` read and write the user's pins and saved presets in `user:config/fontdialog.json` (`fd_lib.FILE`), following the conventions of the colour picker's private `storage.tiri`.  The file is replaced atomically and is not overwritten if it changed after it was read; a file that can't be read or understood is marked `damaged`, which turns off saving for that dialog. |
| `fontlist.tiri` (`fontdialog_list`) | Left column: search, classification and technology filters, the `gui.listView` of families with custom rows (name drawn in its own face, star, meta) and section heading rows, and pins. |
| `presets.tiri` (`fd_presets`) | Presets panel, below the font list in the left column, or first in the right column's stack if there is no font list: a `gui.listView` of the built-in and saved presets with Save and Delete buttons in the panel header.  A row stays selected until the settings no longer match its preset, so a repeat click restores them.  Double-clicking a saved preset edits its name in place (Enter or a focus loss commits, Escape cancels) through the picker's `renamePreset()`; the editor is drawn in the panel body over the row, so the list's navigation keys don't see the typing.  The panel is `presetPanel` on the picker, because `presets` holds the preset data. |
| `preview.tiri` (`fd_preview`) | Centre column: the scrolling Preview panel at the top of the column, with the Paragraph / Waterfall and Compare / Edit text groups in a footer styled as the panel header.  Compare freezes a copy of the settings; clicking the frozen pane swaps it with the live settings.  Edit text makes the live paragraph an editable VectorText (shown without the letter case applied) and shows the sample text buttons in the footer; Waterfall turns editing off. |
| `sizing.tiri` (`fontdialog_sizing`) | Sizing panel: size (snapped to a bitmap family's strikes), line height, tracking, word spacing, kerning, and the px / pt switch in the header. |
| `style.tiri` (`fd_style`) | Style panel: axis sliders (ranges from the font database) and the italic switch for variable families, style buttons for static and bitmap families, and switches for the common OpenType features that VectorText can apply to the selected face, according to the Vector module's `GetFontFeatures()` (cached per family and style by `supportedFeatures(State)`).  `liga`, `calt` and `kern` start switched on, matching VectorText's defaults.  Rebuilt when the family or its available features change.  Also composes the VectorText `fontStyle` for the state. |
| `glyphs.tiri` (`fd_glyphs`) | Glyph report panel: family, file format, character count and the coverage bars of the font database's character sets.  Its height follows the number of sets shown and asks the picker to restack the column. |
| `fill.tiri` (`fd_paint`) | Fill and Stroke controls for the right column: `newFill()` (colour and opacity) and `newStroke()` (colour, opacity, width in em and join).  When both the `fill` and `stroke` features are enabled, the stroke controls are added to the Fill panel, which is retitled Paint, and `stroke` is not stacked separately.  The opacity and stroke controls are disabled for bitmap families, which have no outlines. |
| `effects.tiri` (`fontdialog_effects`) | Effects panel: drop shadow, outer glow and blend mode.  Enabling an effect reveals its sliders, grows the panel and asks the picker to restack the column.  Disabled for bitmap families. |
| `alignment.tiri` (`fontdialog_alignment`) | Alignment & layout panel: paragraph alignment, letter case and paragraph spacing.  Justify is disabled for bitmap families, which are drawn a line at a time. |

## Status

Known limitations:

- The classification, axis ranges and character set coverage come from the font database (see `RefreshFonts()`),
  through `gui.fontList`.  The database's OpenType feature list includes every script and lookup type, so the Style
  panel's switches use `GetFontFeatures()` instead.  Script, display, symbol and unclassified families are listed under the
  Other filter.  The weight axis defaults to 400 where the range
  allows, rather than the font's default instance, matching the Regular default of static families.
- The preview's letter case uses `string.upper()` and `string.lower()` with their Unicode option, which convert
  Latin-1, Latin Extended-A, Greek, Cyrillic and Latin Extended Additional letters; title case applies the same upper
  case conversion to the first letter of each word in `fd_preview.applyCase()`.  Letters in other scripts are
  unchanged.
- Presets are held as font definition strings, which `fd_style.applyDef()` loads through `ReadTextStyle()`.
- The font database only records Greek, Cyrillic, CJK and emoji among the non-Latin scripts, so under All scripts the
  other scripts' families keep the Latin sample and draw it with missing glyphs.
