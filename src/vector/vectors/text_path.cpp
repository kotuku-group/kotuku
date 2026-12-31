// Layout of shaped FreeType glyphs, carets, hit-test cells and decoration contours.

//********************************************************************************************************************
// Match the outer glyph contours in FreeType coordinates, then apply the same Y inversion as get_glyph().  Opposite
// winding cancels the line where it overlaps a glyph under the default non-zero fill rule.

static void append_decoration_rectangle(agg::path_storage &Path, FT_Orientation Orientation,
   double Left, double Top, double Right, double Bottom, double Step = 0)
{
   const int segments = Step > 0 ? std::max(1, int(std::ceil((Right - Left) / Step))) : 1;
   auto edge = [&](double Start, double End, double Y) {
      for (int i=1; i <= segments; i++) Path.line_to(Start + (End - Start) * i / segments, Y);
   };
   Path.move_to(Left, Top);
   if (Orientation IS FT_ORIENTATION_POSTSCRIPT) {
      Path.line_to(Left, Bottom);
      edge(Left, Right, Bottom);
      Path.line_to(Right, Top);
      edge(Right, Left, Top);
   }
   else {
      edge(Left, Right, Top);
      Path.line_to(Right, Bottom);
      edge(Right, Left, Bottom);
   }
   Path.close_polygon();
}

//********************************************************************************************************************
// Shaping merges substituted glyphs and attached marks.  Even when a font has no mark positioning, a combining
// mark still belongs to its base for SVG displacement and rotation.

static size_t text_cluster_end(std::span<const shaped_glyph> Glyphs, size_t Start, bool Positioned)
{
   size_t end = Start + 1;
   while (end < Glyphs.size()) {
      const auto &next = Glyphs[end];
      if ((next.cluster != Glyphs[end - 1].cluster) and
          (not Positioned or (next.unicode < 0x300) or not text_in_ranges(next.unicode, glTextMarkRanges))) break;
      end++;
   }
   return end;
}

//********************************************************************************************************************
// A displacement inside a ligature or combining sequence applies before the next cluster.

static double text_displacement(std::span<const double> Values, size_t Index, uint32_t Count, double &Pending)
{
   double delta = Pending;
   Pending = 0;
   if (Index >= Values.size()) return delta;
   delta += Values[Index];
   const auto end = std::min(Values.size(), Index + Count);
   for (auto i=Index + 1; i < end; i++) Pending += Values[i];
   return delta;
}

//********************************************************************************************************************
// Anchor at the first pen position, including when subsequent advances move backwards.  A transition can change
// the drawn advances, so measure TextWidth with the same anchoring rules in untransformed coordinates.

struct TextChunk {
   double origin = 0, left = DBL_MAX, right = -DBL_MAX;

   void include(double X, double Width) {
      if (left > right) origin = X;
      left = std::min({ left, X, X + Width });
      right = std::max({ right, X, X + Width });
   }

   double shift(ALIGN Align) const {
      if ((Align & ALIGN::RIGHT) != ALIGN::NIL) return origin - right;
      if ((Align & ALIGN::HORIZONTAL) != ALIGN::NIL) return origin - (left + right) * 0.5;
      return origin - left;
   }
};

//********************************************************************************************************************
// Per-generation state, shared by both layout paths while glFontMutex protects the face and glyph cache.

struct TextLayout {
   extVectorText *text;
   agg::path_storage &path;
   freetype_font::ft_point &pt;
   extVector *guide;
   const bool positioned;
   const bool decorate = (text->txFlags & glTextDecorationFlags) != VTXF::NIL;
   const bool pointer_cells = text->needs_pointer_cells();
   const bool kern = text->use_kerning();
   const double letter_spacing = text->letter_spacing();
   const double word_spacing = text->word_spacing();
   const double line_pitch = text->line_pitch(pt.line_spacing);
   const bool align_rows = not positioned and needs_row_alignment(text);
   const bool character_lines = decorate and (guide or text->Transition or positioned);

   int total_chars = 0;
   int wrapped_lines = 0;
   bool positioned_marks = false;
   TClipRectangle<double> positioned_bounds = TCR_EXPANDING;
   TClipRectangle<double> decoration_bounds = TCR_EXPANDING;
   std::vector<agg::trans_affine> origins;

   struct CharacterLine {
      agg::trans_affine transform;
      double width;
      unsigned vertex;
      size_t row;
      double layout_x;
   };
   std::vector<CharacterLine> character_decorations;
   std::vector<TextRow> rows;

   TextLayout(extVectorText *Text, agg::path_storage &Path, extVector *Guide, bool Positioned)
      : text(Text), path(Path), pt(*(freetype_font::ft_point *)Text->txHandle), guide(Guide), positioned(Positioned) { }

   void prepare();
   std::span<const shaped_glyph> prepare_line(TextLine &Line);
   void append_shaped_glyph(const shaped_glyph &Current, size_t Index, freetype_font::glyph &Glyph,
      agg::trans_affine Transform);
   void layout_guide_text();
   void layout_straight_text();
   void align_decorations(double Width, bool Justify);
   void append_text_decorations();
   void finish();
};

//********************************************************************************************************************

void TextLayout::prepare()
{
   // Both layout paths, measurement and transition counting consume the cached shaped hard lines.

   size_t total_glyphs = 0;
   for (auto &line : text->txLines) {
      const auto &shaped = text->shaped_line(line);
      total_glyphs += shaped.size();
      if (text->Transition) {
         for (const auto &glyph : shaped) {
            if (glyph.unicode > 0x20) total_chars += glyph.codepoints;
         }
      }
   }
   if (pointer_cells) text->txPointerCells.reserve(total_glyphs);

   FT_Activate_Size(pt.ft_size);
   if (pt.font->face->size->metrics.height != dbl_to_int26p6(text->txFontSize)) {
      FT_Set_Char_Size(pt.font->face, 0, dbl_to_int26p6(text->txFontSize), 72, 72);
   }
}

//********************************************************************************************************************

std::span<const shaped_glyph> TextLayout::prepare_line(TextLine &Line)
{
   Line.clear_layout();
   const auto &shaped = text->shaped_line(Line);
   origins.clear();
   if (std::ranges::any_of(shaped, [](const auto &Glyph) { return Glyph.attachment != shaped_glyph::INVISIBLE; })) {
      positioned_marks = true;
      origins.resize(shaped.size());
   }
   return shaped;
}

//********************************************************************************************************************
// Marks use the drawing origin of their base, including its pair placement and rotation.

void TextLayout::append_shaped_glyph(const shaped_glyph &Current, size_t Index, freetype_font::glyph &Glyph,
   agg::trans_affine Transform)
{
   if (Current.attachment < Index) {
      Transform = origins[Current.attachment];
      const double x = Current.mark_x * pt.em_scale, y = -Current.mark_y * pt.em_scale;
      Transform.tx += x * Transform.sx + y * Transform.shx;
      Transform.ty += x * Transform.shy + y * Transform.sy;
   }
   if (not origins.empty()) origins[Index] = Transform;
   agg::conv_transform<agg::path_storage> outline(Glyph.path, Transform);
   path.concat_path(outline);
}

//********************************************************************************************************************

void TextLayout::layout_guide_text()
{
   double start_x, start_y;
   guide->BasePath.rewind(0);
   guide->BasePath.vertex(0, &start_x, &start_y);
   double end_vx = start_x, end_vy = start_y;
   double advance_scale = 1.0;
   if (guide->PathLength > 0) {
      const double measured_length = agg::path_length(guide->BasePath);
      if (measured_length > 0) advance_scale = measured_length / guide->PathLength;
      guide->BasePath.rewind(0);
   }

   int char_index = 0;
   int cmd = -1;
   double dist = 0; // Distance to next vertex
   double angle = 0;
   for (auto &line : text->txLines) {
      const auto shaped = prepare_line(line);
      int prev_glyph_index = 0;
      size_t visible_decorations = character_decorations.size();

      size_t cluster_end = 0;
      uint32_t cluster_codepoints = 0;
      agg::trans_affine cluster_transform;
      double cluster_x = 0, cluster_y = 0;
      for (size_t i=0; i < shaped.size(); i++) {
         const auto &current = shaped[i];
         const auto unicode = current.unicode;
         const auto next_glyph = (i + 1 < shaped.size()) ? &shaped[i + 1] : nullptr;

         const bool cluster_start = (i IS cluster_end);
         if (cluster_start) {
            cluster_codepoints = 0;
            do { cluster_codepoints += shaped[cluster_end++].codepoints; }
            while ((cluster_end < shaped.size()) and (shaped[cluster_end].cluster IS current.cluster));
            if (unicode > 0x20) char_index += cluster_codepoints;
         }

         agg::trans_affine transform;

         if (text->Transition) { // Apply any special transitions to transform early.
            apply_transition(text->Transition, total_chars ? double(char_index) / total_chars : 0, transform);
         }

         // Spacing separates this character from the next one, unless the next is a zero-advance glyph that has
         // to stay attached.  The look-ahead precedes the glyph reference because it can modify the glyph cache.

         const bool cluster_last = (i + 1 IS cluster_end);
         const double word_gap = (cluster_last and is_word_gap(unicode)) ? word_spacing : 0;
         double spacing = word_gap;
         if (cluster_last and (letter_spacing != 0) and next_glyph) {
            for (size_t next=i + 1; (next < shaped.size()) and
                 (shaped[next].cluster IS next_glyph->cluster); next++) {
               if (pt.get_glyph_by_index(shaped[next].glyph).adv_x != 0) {
                  spacing += letter_spacing;
                  break;
               }
            }
         }

         auto &glyph = pt.get_glyph_by_index(current.glyph);

         auto adjustment = (kern and (current.glyph != shaped_glyph::INVISIBLE)) ?
            pt.positioning(prev_glyph_index, glyph.glyph_index) :
            gpos_kerning::adjustment{};
         start_x += adjustment.first_advance * advance_scale;
         const double placement = kern ? adjustment.second_placement +
            pt.first_placement(glyph.glyph_index,
               (next_glyph and (next_glyph->unicode != '\n')) ? next_glyph->glyph : 0) : 0;

         // The walk along the guide path can only move forwards, so negative spacing is limited by the advance.

         double char_width = std::max(0.0,
            (glyph.adv_x + adjustment.second_advance + spacing) * std::abs(transform.sx) * advance_scale);
         const double decoration_width = std::abs(transform.sx) > 0 ? char_width / std::abs(transform.sx) : 0;

         // Walk far enough along the guide to establish the advance and direction of this glyph.
         if ((char_width > dist) or (dist <= 0)) {
            while (cmd != agg::path_cmd_stop) {
               double current_x, current_y;
               cmd = guide->BasePath.vertex(&current_x, &current_y);
               if (agg::is_vertex(cmd)) {
                  const double x = (current_x - end_vx), y = (current_y - end_vy);
                  const double vertex_dist = sqrt((x * x) + (y * y));
                  dist += vertex_dist;

                  end_vx = current_x;
                  end_vy = current_y;

                  // Even a zero advance needs a non-zero segment to establish the guide direction.
                  if ((char_width <= dist) and (dist > 0)) break;
               }
            }
         }

         double tx = start_x, ty = start_y;

         if (cmd != agg::path_cmd_stop) { // Advance (start_x,start_y) to the next point on the guide path.
            angle = std::atan2(end_vy - start_y, end_vx - start_x);

            double x = end_vx - start_x, y = end_vy - start_y;
            double d = std::sqrt(x * x + y * y);
            start_x += x / d * char_width;
            start_y += y / d * char_width;

            dist -= char_width; // The distance to the next vertex is reduced by the width of the char.
         }
         else { // No more path to use - advance start_x,start_y by the last known angle.
            start_x += char_width * cos(angle);
            start_y += char_width * sin(angle);
         }

         transform.rotate(angle); // Rotate the character in accordance with its position on the path angle.
         transform.translate(tx + placement * advance_scale * cos(angle),
            ty + placement * advance_scale * sin(angle));
         add_text_cell(text, transform, glyph.adv_x + adjustment.second_advance + word_gap,
            -pt.ascent, pt.descent);
         if (unicode > 0x20) append_shaped_glyph(current, i, glyph, transform);
         else if (not origins.empty()) origins[i] = transform;

         if (character_lines) {
            if (decoration_width > 0) character_decorations.push_back({ transform, decoration_width, 0, 0, 0 });
            if ((unicode > 0x20) and glyph.path.total_vertices()) {
               visible_decorations = character_decorations.size();
            }
         }

         if (text->needs_caret_geometry()) {
            transform.tx -= placement * advance_scale * cos(angle);
            transform.ty -= placement * advance_scale * sin(angle);
            if (cluster_start) {
               cluster_transform = transform;
               cluster_x = tx; // Guide coordinates exclude the transition's translation.
               cluster_y = ty;
            }
            if (cluster_last) {
               for (uint32_t c=0; c < cluster_codepoints; c++) {
                  auto caret = cluster_transform;
                  caret.tx += (start_x - cluster_x) * double(c) / cluster_codepoints;
                  caret.ty += (start_y - cluster_y) * double(c) / cluster_codepoints;
                  calc_caret_position(line, caret, pt.ascent, pt.descent);
               }
            }
            if (not next_glyph) {
               transform.tx += start_x - tx;
               transform.ty += start_y - ty;
               calc_caret_position(line, transform, pt.ascent, pt.descent);
            }
         }

         if (current.glyph != shaped_glyph::INVISIBLE) prev_glyph_index = glyph.glyph_index;
      }
      character_decorations.resize(visible_decorations);
   }
   text->txWidth = start_x;
}

//********************************************************************************************************************

void TextLayout::layout_straight_text()
{
   const bool track_cell_bounds = positioned and not pointer_cells;
   double dx = 0, dy = 0; // Text coordinate tracking from (0,0), not transformed
   size_t codepoint = 0;
   const double origin_x = text->resolved_x();
   const double origin_y = text->resolved_y();
   double longest_line_width = 0;
   int char_index = 0;
   const auto wrap_mode = text->effective_wrap_mode();
   const bool justify = needs_justification(text);
   const double paragraph_spacing = text->paragraph_spacing();
   agg::trans_affine rotation;
   double rotation_angle = 0;

   for (auto &line : text->txLines) {
      const auto shaped = prepare_line(line);
      const bool attached_marks = not origins.empty();
      int prev_glyph_index = 0;
      size_t previous_index = 0;
      bool in_word = false;
      bool char_break = false; // ANYWHERE mode: break between characters until segment_end is reached
      bool line_started = false; // True once the visual line has a glyph that later characters are spaced from
      const char *segment_end = nullptr; // End of the current wrapping segment
      unsigned previous_start = path.total_vertices(), previous_end = previous_start;
      double previous_sx = 1, previous_shy = 0;
      TextChunk chunk, measured;
      TClipRectangle<double> chunk_bounds = TCR_EXPANDING;
      std::array<agg::point_d, 4> pending_cell;
      bool has_pending_cell = false;
      auto flush_pending_cell = [&]() {
         if (not has_pending_cell) return;
         for (const auto &point : pending_cell) {
            chunk_bounds.expanding({ point.x, point.y, point.x, point.y });
         }
         has_pending_cell = false;
      };
      double measure_x = 0;
      double line_min = DBL_MAX, line_max = -DBL_MAX;
      size_t first_decoration = character_decorations.size();
      double visible_dx = 0; // Position after the last non-whitespace character of the visual line
      double ink_dx = 0; // Decorations stop at the last character that actually has an outline
      size_t row_first_char = 0;
      size_t row_first_cell = text->txPointerCells.size(), previous_cell = row_first_cell;
      unsigned row_first_vertex = previous_start;
      std::vector<TextGap> row_gaps;
      size_t visible_decorations = character_decorations.size();
      size_t previous_decoration = character_decorations.size();

      auto finish_row = [&](double Width, bool SoftWrapped) {
         if (character_lines) character_decorations.resize(visible_decorations);
         if (positioned and (chunk.left <= chunk.right)) {
            const double shift = chunk.shift(text->txAlignFlags);
            if (shift != 0) {
               shift_text_range(&path, row_first_vertex, path.total_vertices(), line, row_first_char,
                  line.chars.size(), shift);
               shift_text_cells(text, row_first_cell, text->txPointerCells.size(), shift);
               for (auto j=first_decoration; j < character_decorations.size(); j++) {
                  character_decorations[j].transform.tx += shift;
               }
            }
            if (track_cell_bounds) {
               flush_pending_cell();
               if (chunk_bounds.valid()) {
                  chunk_bounds.left += shift;
                  chunk_bounds.right += shift;
                  positioned_bounds.expanding(chunk_bounds);
                  chunk_bounds = TCR_EXPANDING;
               }
            }
            const double measure_shift = measured.shift(text->txAlignFlags);
            line_min = std::min(line_min, measured.left + measure_shift);
            line_max = std::max(line_max, measured.right + measure_shift);
            Width = line_max - line_min;
            chunk = {};
            measured = {};
            first_decoration = character_decorations.size();
         }
         if (Width > longest_line_width) longest_line_width = Width;
         if (align_rows or (decorate and not positioned)) {
            rows.push_back({ &line, row_first_char, line.chars.size(), row_first_vertex,
               path.total_vertices(), Width, SoftWrapped, std::move(row_gaps), dy, ink_dx,
               row_first_cell, text->txPointerCells.size() });
            row_gaps.clear();
         }
         row_first_char = line.chars.size();
         row_first_cell = text->txPointerCells.size();
         row_first_vertex = path.total_vertices();
      };

      auto wrap_line = [&](const char *Position) {
         finish_row(visible_dx, true); // Whitespace at a soft wrap hangs past the edge of the block
         dx = 0;
         visible_dx = 0;
         ink_dx = 0;
         dy += line_pitch;
         wrapped_lines++;
         line_started = false;
         prev_glyph_index = 0; // Kerning does not apply across a line break
         line.wrapOffsets.push_back(int(Position - line.c_str()));
      };

      size_t cluster_end = 0;
      uint32_t cluster_codepoints = 0;
      agg::trans_affine cluster_transform;
      double cluster_x = 0, cluster_offset = 0;
      double pending_x = 0, pending_y = 0;
      bool cluster_has_advance = false;
      if ((line.empty()) and (text->needs_caret_geometry())) {
         agg::trans_affine transform;
         transform.translate(dx, dy);
         calc_caret_position(line, transform, pt.ascent, pt.descent);
      }
      else for (size_t i=0; i < shaped.size(); i++) {
         const auto &current = shaped[i];
         const auto unicode = current.unicode;
         const auto str = line.c_str() + current.cluster;
         const bool cluster_start = (i IS cluster_end);
         if (cluster_start) {
            cluster_end = text_cluster_end(shaped, i, positioned);
            cluster_codepoints = 0;
            for (auto j=i; j < cluster_end; j++) cluster_codepoints += shaped[j].codepoints;

            if (positioned) {
               const auto &xs = text->txCharX, &ys = text->txCharY;
               const bool set_x = (codepoint < xs.size()) and std::isfinite(xs[codepoint]);
               const bool set_y = (codepoint < ys.size()) and std::isfinite(ys[codepoint]);
               if (set_x or set_y) {
                  if (i) finish_row(dx, false);
                  if (set_x) measure_x = dx = xs[codepoint] - origin_x;
                  if (set_y) dy = ys[codepoint] - origin_y;
                  prev_glyph_index = 0;
                  line_started = false;
               }

               const double delta = text_displacement(text->txDX, codepoint, cluster_codepoints, pending_x);
               measure_x += delta;
               dx += delta;
               dy += text_displacement(text->txDY, codepoint, cluster_codepoints, pending_y);
               if (not text->txRotate.empty()) {
                  const double angle = text->txRotate[std::min(codepoint, text->txRotate.size() - 1)];
                  if (angle != rotation_angle) {
                     rotation_angle = angle;
                     rotation = (angle != 0) ? agg::trans_affine_rotation(angle * DEG2RAD) : agg::trans_affine();
                  }
               }
            }
            codepoint += cluster_codepoints;
         }
         const bool cluster_last = (i + 1 IS cluster_end);

         // A segment starts at the first character of a word, and at each break point within a word that
         // segment_extent() reports.  In VTW::WORD mode the segments are whole words.

         bool segment_start = false, word_start = false;
         if (cluster_start) {
            if (unicode <= 0x20) { in_word = false; char_break = false; }
            else if (not in_word) { in_word = true; segment_start = true; word_start = true; }
            else if ((segment_end) and (str >= segment_end)) segment_start = true;

            if (unicode > 0x20) char_index += cluster_codepoints;
         }

         agg::trans_affine transform;

         if (text->Transition) { // Apply any special transitions to the transform.
            apply_transition(text->Transition, total_chars ? double(char_index) / total_chars : 0, transform);
         }

         // Determine if this is a new segment that would wrap if drawn.
         // TODO: Wrapping information should be cached for speeding up subsequent redraws.

         if (cluster_start and text->txInlineSize) {
            const double scale = std::abs(transform.sx);
            if (segment_start) {
               auto extent = segment_extent(str, wrap_mode, word_start);
               segment_end = str + extent.bytes;
               size_t segment_last = i;
               while ((segment_last < shaped.size()) and
                      (shaped[segment_last].cluster < current.cluster + extent.bytes)) segment_last++;
               auto segment_width = string_width(text, shaped.subspan(i, segment_last - i));
               if (line_started) segment_width += letter_spacing; // The gap before the segment's first character

               // A segment that is too wide for an empty line stays on that line instead of leaving it blank.
               if ((dx > 0) and ((dx + segment_width) * scale >= text->txInlineSize)) wrap_line(str);

               // In ANYWHERE mode, a segment that still doesn't fit is broken between characters.
               char_break = (wrap_mode IS VTW::ANYWHERE) and
                  ((dx + segment_width) * scale > text->txInlineSize);
            }
         }

         // Anywhere wrapping measures the complete cluster, including internal kerning, before taking a
         // glyph reference: measurement can insert into the dense glyph cache.

         double cluster_width = 0;
         if (cluster_start and text->txInlineSize and char_break) {
            cluster_width = string_width(text, shaped.subspan(i, cluster_end - i));
         }
         if (cluster_start and (letter_spacing != 0)) {
            cluster_has_advance = false;
            for (size_t next=i; next < cluster_end; next++) {
               if (pt.get_glyph_by_index(shaped[next].glyph).adv_x != 0) {
                  cluster_has_advance = true;
                  break;
               }
            }
         }

         // The glyph reference is retrieved after string_width(), which can modify the glyph cache.

         auto &glyph = pt.get_glyph_by_index(current.glyph);

         auto adjustment = (kern and (current.glyph != shaped_glyph::INVISIBLE)) ?
            pt.positioning(prev_glyph_index, glyph.glyph_index) :
            gpos_kerning::adjustment{};
         double kx = adjustment.first_advance;
         double letter_gap = (cluster_has_advance and line_started and cluster_start) ? letter_spacing : 0;
         if (cluster_start and text->txInlineSize and not segment_start and char_break and (dx > 0) and
             ((dx + kx + adjustment.second_advance + letter_gap + cluster_width) * std::abs(transform.sx) >
                text->txInlineSize)) {
            wrap_line(str);
            kx = 0; // Kerning does not apply across a line break
            letter_gap = 0;
            adjustment = {};
         }

         // A word that follows visible text on its row can be moved by justification.

         if (justify and word_start and (visible_dx > 0)) {
            row_gaps.push_back({ path.total_vertices(), line.chars.size(), text->txPointerCells.size() });
         }

         dx += kx;
         dx += letter_gap * std::abs(transform.sx);
         if (glyph.adv_x != 0) line_started = true;

         const double word_gap = (cluster_start and is_word_gap(unicode)) ? word_spacing : 0;
         const double cell_width = glyph.adv_x + adjustment.second_advance + word_gap;
         const double char_width = cell_width * std::abs(transform.sx);

         // Apply first-glyph placement only after wrapping has decided whether this pair stays together.
         // Attachment is applied after pair positioning, so later pair placement cannot move an attached mark
         // away from its base.  Base placement still moves both the outline and its saved attachment origin.
         if (adjustment.first_placement and ((not attached_marks) or
             (shaped[previous_index].attachment IS shaped_glyph::INVISIBLE))) {
            if (character_lines and (previous_decoration < character_decorations.size())) {
               character_decorations[previous_decoration].transform.tx +=
                  adjustment.first_placement * previous_sx;
               character_decorations[previous_decoration].transform.ty +=
                  adjustment.first_placement * previous_shy;
            }
            if (attached_marks) {
               origins[previous_index].tx += adjustment.first_placement * previous_sx;
               origins[previous_index].ty += adjustment.first_placement * previous_shy;
            }
            if (previous_cell < text->txPointerCells.size()) {
               for (auto &point : text->txPointerCells[previous_cell]) {
                  point.x += adjustment.first_placement * previous_sx;
                  point.y += adjustment.first_placement * previous_shy;
               }
            }
            else if (has_pending_cell) {
               for (auto &point : pending_cell) {
                  point.x += adjustment.first_placement * previous_sx;
                  point.y += adjustment.first_placement * previous_shy;
               }
            }
            for (auto vertex=previous_start; vertex < previous_end; vertex++) {
               double x, y;
               if (agg::is_vertex(path.vertex(vertex, &x, &y))) {
                  path.modify_vertex(vertex, x + adjustment.first_placement * previous_sx,
                     y + adjustment.first_placement * previous_shy);
               }
            }
         }
         const double placement = adjustment.second_placement;
         if (positioned) {
            chunk.include(dx, char_width);
            measure_x += kx + letter_gap;
            measured.include(measure_x, cell_width);
            measure_x += cell_width;

            // Include natural spacing in the previous decoration, without spanning explicit displacements.
            if (character_lines and cluster_start and (character_decorations.size() > first_decoration)) {
               auto &previous = character_decorations.back();
               previous.width = std::max(0.0, previous.width + letter_gap + kx);
            }
         }

         // Rotate the cluster in its own coordinate system before the transition.  Keep the pen and
         // advance independent of rotation, including at a quarter turn.
         if (cluster_start) {
            cluster_x = dx;
            cluster_offset = 0;
         }
         if (positioned) {
            if (rotation_angle != 0) transform.premultiply(rotation);
            if (not cluster_start) cluster_offset += kx;
            const double offset = cluster_offset + placement;
            transform.translate(cluster_x + offset * transform.sx, dy + offset * transform.shy);
            cluster_offset += cell_width;
         }
         else transform.translate(dx + placement, dy);
         if (current.glyph != shaped_glyph::INVISIBLE) {
            previous_cell = text->txPointerCells.size();
            if (pointer_cells) add_text_cell(text, transform, cell_width, -pt.ascent, pt.descent);
            else if (track_cell_bounds) {
               flush_pending_cell();
               if (cell_width > 0) {
                  pending_cell = make_text_cell(transform, cell_width, -pt.ascent, pt.descent);
                  has_pending_cell = true;
               }
            }
            previous_start = path.total_vertices();
            previous_sx = transform.sx;
            previous_shy = transform.shy;
            previous_index = i;
            append_shaped_glyph(current, i, glyph, transform);
            previous_end = path.total_vertices();
         }

         if (character_lines) {
            previous_decoration = character_decorations.size();
            if (char_width > 0) {
               // A space shares the next glyph's vertex index.  Keep it with the preceding word when justifying;
               // the distance to the next character will stretch its contour across the enlarged gap.
               const auto vertex = glyph.path.total_vertices() ? previous_start :
                  (path.total_vertices() ? path.total_vertices() - 1 : 0);
               character_decorations.push_back({ transform, cell_width, vertex, rows.size(), dx });
            }
            if ((unicode > 0x20) and glyph.path.total_vertices()) {
               visible_decorations = character_decorations.size();
            }
         }

         if (text->needs_caret_geometry()) {
            transform.tx -= positioned ? placement * transform.sx : placement;
            if (positioned) transform.ty -= placement * transform.shy;
            if (cluster_start) cluster_transform = transform;
            if (cluster_last) {
               const double step = (positioned ? cluster_offset : dx + char_width - cluster_x) / cluster_codepoints;
               const agg::point_d advance(positioned ? step * cluster_transform.sx : step,
                  positioned ? step * cluster_transform.shy : 0);
               for (uint32_t c=0; c < cluster_codepoints; c++) {
                  auto caret = cluster_transform;
                  caret.translate(advance.x * c, advance.y * c);
                  calc_caret_position(line, caret, pt.ascent, pt.descent);
                  if (positioned) line.advances.push_back(advance);
               }
            }

            if (i + 1 IS shaped.size()) { // Add a final cursor entry past the last character.
               if (positioned) transform.translate(cell_width * transform.sx, cell_width * transform.shy);
               else transform.translate(char_width, 0);
               calc_caret_position(line, transform, pt.ascent, pt.descent);
            }
         }

         dx += char_width;
         dy += glyph.adv_y;
         if (unicode > 0x20) visible_dx = dx;
         if ((unicode > 0x20) and glyph.path.total_vertices()) ink_dx = dx;

         if (current.glyph != shaped_glyph::INVISIBLE) prev_glyph_index = glyph.glyph_index;
      }

      codepoint++; // Hard lines are separated by one newline in String.
      // Retain trailing whitespace at a hard break for the editing caret.
      finish_row(dx, false);
      dx = 0;
      dy += line_pitch;
      if (&line != &text->txLines.back()) dy += paragraph_spacing;
   }

   if (not positioned) align_decorations(longest_line_width, justify);

   if (justify and wrapped_lines) { // Text that doesn't wrap has nothing to justify and keeps its natural width
      justify_text_rows(text, rows, path);
      longest_line_width = std::max(longest_line_width, text->txInlineSize);
   }

   if (align_rows) align_text_rows(text, rows, longest_line_width, &path);
   text->txWidth = longest_line_width;
}

//********************************************************************************************************************
// Apply row and word shifts to saved character transforms before justification changes the row widths.

void TextLayout::align_decorations(double Width, bool Justify)
{
   for (auto &decoration : character_decorations) {
      const auto &row = rows[decoration.row];
      const double spare = text->txInlineSize - row.width;
      const bool expand = Justify and row.soft_wrapped and not row.gaps.empty() and (spare > 0);
      double shift = 0;
      if (expand) {
         const auto gaps = std::ranges::upper_bound(row.gaps, decoration.vertex, {}, &TextGap::vertex) -
            row.gaps.begin();
         shift = spare * double(gaps) / row.gaps.size();
      }
      if (align_rows) {
         shift += row_alignment_shift(text,
            Justify and wrapped_lines ? std::max(Width, text->txInlineSize) : Width,
            expand ? text->txInlineSize : row.width);
      }
      decoration.transform.tx += shift;
      decoration.layout_x += shift;
   }
   for (size_t i=0; i + 1 < character_decorations.size(); i++) {
      auto &current = character_decorations[i];
      const auto &next = character_decorations[i + 1];
      if (current.row IS next.row) {
         current.width = std::max(0.0, (next.layout_x - current.layout_x) / std::abs(current.transform.sx));
      }
   }
}

//********************************************************************************************************************

void TextLayout::append_text_decorations()
{
   const double decoration_step = text->GuidePath and ((text->GuideFlags & VMF::STRETCH) != VMF::NIL) ?
      std::max(1.0, text->txFontSize * 0.25) : 0;

   // Stretch alignment uses glyph ink, so adding a thick line cannot move the glyphs or the caret overlay.
   if (decoration_step > 0) text->txMorphGlyphBounds = get_bounds(path);

   const double underline_weight = std::max(1.0, pt.underline_thickness);
   const double strikeout_weight = std::max(1.0, pt.strikeout_thickness);
   const auto &weight = text->txDefinition.line_weight;
   const double underline_height = weight ? weight->pixels(text->txFontSize) : underline_weight;
   const double strikeout_height = weight ? underline_height : strikeout_weight;
   // Snap the natural top edges once.  Explicit weights retain the same underline top, strikeout centre and
   // overline bottom, including when the natural thickness is fractional.
   const double underline_top = std::round(pt.underline_position - underline_weight * 0.5);
   const double strikeout_top = std::round(pt.strikeout_position) +
      (strikeout_weight - strikeout_height) * 0.5;
   const double overline_top = std::round(-pt.ascent - underline_weight) +
      underline_weight - underline_height;

   auto append = [&](const agg::trans_affine &Transform, double Width) {
      auto line = [&](double Top, double Height) {
         agg::path_storage rectangle;
         append_decoration_rectangle(rectangle, pt.outline_orientation, 0, Top, Width, Top + Height,
            decoration_step);
         agg::conv_transform<agg::path_storage> transformed(rectangle, Transform);
         const auto bounds = get_bounds(transformed);
         path.concat_path(transformed);
         decoration_bounds.expanding(bounds);
      };
      if ((text->txFlags & VTXF::UNDERLINE) != VTXF::NIL) line(underline_top, underline_height);
      if ((text->txFlags & VTXF::OVERLINE) != VTXF::NIL) line(overline_top, underline_height);
      if ((text->txFlags & VTXF::LINE_THROUGH) != VTXF::NIL) line(strikeout_top, strikeout_height);
   };
   if (character_lines) {
      for (const auto &decoration : character_decorations) {
         if (decoration.width > 0) append(decoration.transform, decoration.width);
      }
   }
   else {
      // Row geometry is emitted after alignment and justification, so its advance is final.
      for (const auto &row : rows) {
         if (row.visible_width <= 0) continue;
         agg::trans_affine transform;
         transform.translate(align_rows ? row_alignment_shift(text, text->txWidth, row.width) : 0, row.baseline);
         append(transform, row.visible_width);
      }
   }
}

//********************************************************************************************************************

void TextLayout::finish()
{
   if (text->needs_caret_geometry()) text->txCursor.reset_vector(text);
   rebuild_selection(text);
   merge_text_cells(text);
   update_text_cell_bounds(text);

   // Text paths are always oriented around (0,0) and are transformed later

   text->txWrappedLines = wrapped_lines;
   text->Bounds = { 0.0, double(-pt.ascent), text->txWidth, 1.0 };
   auto total_lines = std::ssize(text->txLines) + wrapped_lines;
   if (total_lines > 1) text->Bounds.bottom += (total_lines - 1) * line_pitch;
   if (not guide) text->Bounds.bottom += (std::ssize(text->txLines) - 1) * text->paragraph_spacing();
   text->txDescent = pt.descent;
   if (positioned) {
      const auto &cell_bounds = pointer_cells ? text->txPointerBounds : positioned_bounds;
      if (cell_bounds.valid()) {
         text->Bounds = cell_bounds;
         text->txDescent = 0; // The transformed cells already include the descent.
      }
   }

   if (decorate) text->Bounds.expanding(decoration_bounds);
   if ((positioned or positioned_marks) and path.total_vertices()) text->Bounds.expanding(get_bounds(path));
}

//********************************************************************************************************************
// Scalable text is a single path containing the glyph outlines and any supported decoration contours.

static void generate_text(extVectorText *Vector, agg::path_storage &Path)
{
   kt::Log log(__FUNCTION__);

   Vector->txPointerCells.clear();
   Vector->txPointerBounds = TCR_EXPANDING;
   if (not Vector->txHandle) {
      if (reset_font(Vector) != ERR::Okay) return;
   }

   Vector->txWrappedLines = 0;
   Vector->txDescent = 0;

   if (not Vector->txRelativeDX.empty()) {
      const double parent_width = get_parent_width(Vector);
      for (auto [index, fraction] : Vector->txRelativeDX) Vector->txDX[index] = fraction * parent_width;
   }
   if (not Vector->txRelativeDY.empty()) {
      const double parent_height = get_parent_height(Vector);
      for (auto [index, fraction] : Vector->txRelativeDY) Vector->txDY[index] = fraction * parent_height;
   }

   auto &lines = Vector->txLines;
   if (lines.empty()) {
      Vector->txWidth = 0;
      return;
   }

   const bool positioned = Vector->positioned_text();
   const bool excluded = Vector->has_positions() and not positioned;
   if (excluded and not Vector->txPositionWarning) {
      log.warning("Ignoring character positions on %s text.",
         Vector->txBitmapFont ? "bitmap" : Vector->GuidePath ? "guide path" : "wrapped");
   }

   Vector->txPositionWarning = excluded;

   if (Vector->txBitmapFont) {
      raster_text_to_bitmap(Vector);
      return;
   }

   // Stretch uses the standard path morph after straight layout.
   auto guide = Vector->GuidePath;
   if (guide and ((Vector->GuideFlags & VMF::STRETCH) != VMF::NIL)) guide = nullptr;
   if (guide) {
      if (guide->dirty()) gen_vector_path(guide);
      if (not guide->BasePath.total_vertices()) guide = nullptr;
   }

   const std::lock_guard lock(glFontMutex);
   TextLayout layout(Vector, Path, guide, positioned);
   layout.prepare();
   if (guide) layout.layout_guide_text();
   else layout.layout_straight_text();
   if (layout.decorate) layout.append_text_decorations();
   layout.finish();
}
