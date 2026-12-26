// This code generates VectorText paths by concatenating Freetype glyphs.  It works by converting every unicode
// character in the source string to its freetype path.  The path is converted to its AGG equivalent, and will
// be cached for future cycles.
//
// * To produce the best quality output, Freetype can produce paths for the same font with hinted adjustments at
//   different point sizes.  Although it is possible to generate a single set of glyphs for a common point size and
//   scale that as necessary, this produces demonstrably worse results for the user.
//
// * The fastest possible drawing process is to render the glyphs as cached textures.  This can be done in most
//   situations if the VectorText transform is limited to scaling and we treat the glyphs as masks, which would allow
//   gradient and pattern fills to work as expected.

//********************************************************************************************************************
// Converts a Freetype glyph outline to an AGG path.  The size of the font must be preset in the FT_Outline object,
// with a call to FT_Set_Char_Size()
//
// REQUIREMENT: The caller must have acquired a lock on glFontMutex.

freetype_font::glyph & freetype_font::ft_point::get_glyph_by_index(uint32_t Glyph)
{
   double x1, y1, x2, y2, x3, y3;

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

   // WARNING: FT_Load_Glyph leaks memory if you call it repeatedly for the same glyph (hence the importance of caching).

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

   int first = 0; // index of first point in contour
   for (int n=0; n < outline.n_contours; n++) {
      int last = outline.contours[n];  // index of last point in contour
      FT_Vector *limit = outline.points + last;

      FT_Vector v_start = outline.points[first];
      FT_Vector v_last  = outline.points[last];
      FT_Vector v_control = v_start;
      FT_Vector *point = outline.points + first;
      auto tags = outline.tags + first;
      char tag   = FT_CURVE_TAG(tags[0]);

      if (tag IS FT_CURVE_TAG_CUBIC) return path; // A contour cannot start with a cubic control point!

      // check first point to determine origin
      if (tag IS FT_CURVE_TAG_CONIC) { // first point is conic control.  Yes, this happens.
         if (FT_CURVE_TAG(outline.tags[last]) IS FT_CURVE_TAG_ON) { // start at last point if it is on the curve
            v_start = v_last;
            limit--;
         }
         else { // if both first and last points are conic, start at their middle and record its position for closure
            v_start.x = (v_start.x + v_last.x) / 2;
            v_start.y = (v_start.y + v_last.y) / 2;
            v_last = v_start;
         }
         point--;
         tags--;
      }

      x1 = int26p6_to_dbl(v_start.x);
      y1 = -int26p6_to_dbl(v_start.y);
      path.path.move_to(x1, y1);

      while (point < limit) {
         point++;
         tags++;

         tag = FT_CURVE_TAG(tags[0]);
         switch(tag) {
            case FT_CURVE_TAG_ON: {  // emit a single line_to
               x1 = int26p6_to_dbl(point->x);
               y1 = -int26p6_to_dbl(point->y);
               path.path.line_to(x1, y1);
               continue;
            }

            case FT_CURVE_TAG_CONIC: { // consume conic arcs
               v_control.x = point->x;
               v_control.y = point->y;

               Do_Conic:
                  if (point < limit) {
                      FT_Vector vec, v_middle;

                      point++;
                      tags++;
                      tag = FT_CURVE_TAG(tags[0]);

                      vec.x = point->x;
                      vec.y = point->y;

                      if (tag IS FT_CURVE_TAG_ON) {
                          x1 = int26p6_to_dbl(v_control.x);
                          y1 = -int26p6_to_dbl(v_control.y);
                          x2 = int26p6_to_dbl(vec.x);
                          y2 = -int26p6_to_dbl(vec.y);
                          path.path.curve3(x1, y1, x2, y2);
                          continue;
                      }

                      if (tag != FT_CURVE_TAG_CONIC) return path;

                      v_middle.x = (v_control.x + vec.x) / 2;
                      v_middle.y = (v_control.y + vec.y) / 2;

                      x1 = int26p6_to_dbl(v_control.x);
                      y1 = -int26p6_to_dbl(v_control.y);
                      x2 = int26p6_to_dbl(v_middle.x);
                      y2 = -int26p6_to_dbl(v_middle.y);
                      path.path.curve3(x1, y1, x2, y2);
                      v_control = vec;
                      goto Do_Conic;
                  }

                  x1 = int26p6_to_dbl(v_control.x);
                  y1 = -int26p6_to_dbl(v_control.y);
                  x2 = int26p6_to_dbl(v_start.x);
                  y2 = -int26p6_to_dbl(v_start.y);
                  path.path.curve3(x1, y1, x2, y2);
                  goto _close;
            }

            default: { // FT_CURVE_TAG_CUBIC
               FT_Vector vec1, vec2;

               if (point + 1 > limit || FT_CURVE_TAG(tags[1]) != FT_CURVE_TAG_CUBIC) return path;

               vec1.x = point[0].x;
               vec1.y = point[0].y;
               vec2.x = point[1].x;
               vec2.y = point[1].y;

               point += 2;
               tags  += 2;

               if (point <= limit) {
                  FT_Vector vec;
                  vec.x = point->x;
                  vec.y = point->y;
                  x1 = int26p6_to_dbl(vec1.x);
                  y1 = -int26p6_to_dbl(vec1.y);
                  x2 = int26p6_to_dbl(vec2.x);
                  y2 = -int26p6_to_dbl(vec2.y);
                  x3 = int26p6_to_dbl(vec.x);
                  y3 = -int26p6_to_dbl(vec.y);
                  path.path.curve4(x1, y1, x2, y2, x3, y3);
                  continue;
               }

               x1 = int26p6_to_dbl(vec1.x);
               y1 = -int26p6_to_dbl(vec1.y);
               x2 = int26p6_to_dbl(vec2.x);
               y2 = -int26p6_to_dbl(vec2.y);
               x3 = int26p6_to_dbl(v_start.x);
               y3 = -int26p6_to_dbl(v_start.y);
               path.path.curve4(x1, y1, x2, y2, x3, y3);
               goto _close;
            }
         } // switch
      } // while

_close:
      path.path.close_polygon();
      first = last + 1;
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
// Scalable text is a single path containing the glyph outlines and any supported decoration contours.

static void generate_text(extVectorText *Vector, agg::path_storage &Path)
{
   kt::Log log(__FUNCTION__);

   Vector->txPointerCells.clear();
   Vector->txPointerBounds = TCR_EXPANDING;
   if (!Vector->txHandle) {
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

   auto guide = Vector->GuidePath;
   bool positioned_marks = false;
   const bool decorate = (Vector->txFlags & glTextDecorationFlags) != VTXF::NIL;
   bool decorated = false;
   TClipRectangle<double> decoration_bounds = { 0, 0, 0, 0 };
   int wrapped_lines = 0; // Extra lines created by InlineSize word-wrapping
   double start_x, start_y, end_vx, end_vy;
   double advance_scale = 1.0;
   if (guide) {
      if ((Vector->GuideFlags & VMF::STRETCH) != VMF::NIL) {
         // In stretch mode, the standard morphing algorithm is used (see gen_vector_path())
         guide = nullptr;
      }
      else {
         if (guide->dirty()) gen_vector_path(guide); // Regenerate the target path if necessary

         if (!guide->BasePath.total_vertices()) guide = nullptr;
         else {
            guide->BasePath.rewind(0);
            guide->BasePath.vertex(0, &start_x, &start_y);
            end_vx = start_x;
            end_vy = start_y;
            if (guide->PathLength > 0) {
               const double measured_length = agg::path_length(guide->BasePath);
               if (measured_length > 0) advance_scale = measured_length / guide->PathLength;
               guide->BasePath.rewind(0);
            }
         }
      }
   }

   const std::lock_guard lock(glFontMutex);

   auto &pt = *(freetype_font::ft_point *)Vector->txHandle;

   // Both layout paths, measurement and transition counting consume the cached shaped hard lines.

   int total_chars = 0;
   size_t total_glyphs = 0;
   for (auto &line : lines) {
      const auto &shaped = Vector->shaped_line(line);
      total_glyphs += shaped.size();
      if (Vector->Transition) {
         for (const auto &glyph : shaped) {
            if (glyph.unicode > 0x20) total_chars += glyph.codepoints;
         }
      }
   }
   const bool pointer_cells = Vector->needs_pointer_cells();
   const bool track_cell_bounds = positioned and not pointer_cells;
   if (pointer_cells) Vector->txPointerCells.reserve(total_glyphs);
   TClipRectangle<double> positioned_bounds = TCR_EXPANDING;

   // Freetype seems to be happier when the DPI is maintained at its native 72, and we get font results
   // that match Chrome's output.  It also means that 1:1 metrics don't need to be converted to 96 DPI
   // point sizes.

   const bool kern = Vector->use_kerning();
   const double letter_spacing = Vector->letter_spacing();
   const double word_spacing = Vector->word_spacing();
   const double line_pitch = Vector->line_pitch(pt.line_spacing);
   const bool align_rows = not positioned and needs_row_alignment(Vector);
   const bool character_lines = decorate and (guide or Vector->Transition or positioned);
   const double decoration_step = Vector->GuidePath and ((Vector->GuideFlags & VMF::STRETCH) != VMF::NIL) ?
      std::max(1.0, Vector->txFontSize * 0.25) : 0;
   struct CharacterLine {
      agg::trans_affine transform;
      double width;
      unsigned vertex;
      size_t row;
      double layout_x;
   };
   std::vector<CharacterLine> character_decorations;
   std::vector<TextRow> rows;

   FT_Activate_Size(pt.ft_size);
   if (pt.font->face->size->metrics.height != dbl_to_int26p6(Vector->txFontSize)) {
      FT_Set_Char_Size(pt.font->face, 0, dbl_to_int26p6(Vector->txFontSize), 72, 72);
   }

   if (guide) {
      int char_index = 0;
      int cmd = -1;
      int prev_glyph_index = 0;
      double dist = 0; // Distance to next vertex
      double angle = 0;
      for (auto &line : lines) {
         const auto &shaped = Vector->shaped_line(line);
         size_t visible_decorations = character_decorations.size();
         const bool attached_marks = std::ranges::any_of(shaped, [](const auto &Glyph) {
            return Glyph.attachment != shaped_glyph::INVISIBLE;
         });
         positioned_marks = positioned_marks or attached_marks;
         std::vector<agg::trans_affine> origins(attached_marks ? shaped.size() : 0);
         line.chars.clear();
         line.advances.clear();
         line.wrapOffsets.clear(); // Guide paths do not wrap
         prev_glyph_index = 0; // Kerning does not apply across lines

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

            if (Vector->Transition) { // Apply any special transitions to transform early.
               apply_transition(Vector->Transition, total_chars ? double(char_index) / total_chars : 0, transform);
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

            // Compute end_vx,end_vy (the last vertex to use for angle computation) and store the distance from start_x,start_y to end_vx,end_vy in dist.
            if ((char_width > dist) or (dist <= 0)) {
               while (cmd != agg::path_cmd_stop) {
                  double current_x, current_y;
                  cmd = guide->BasePath.vertex(&current_x, &current_y);
                  if (agg::is_vertex(cmd)) {
                     const double x = (current_x - end_vx), y = (current_y - end_vy);
                     const double vertex_dist = sqrt((x * x) + (y * y));
                     dist += vertex_dist;

                     //log.trace("%c char_width: %.2f, VXY: %.2f %.2f, next: %.2f %.2f, dist: %.2f", current_char, char_width, start_x, start_y, end_vx, end_vy, dist);

                     end_vx = current_x;
                     end_vy = current_y;

                     // Even a zero advance needs a non-zero segment to establish the guide direction.
                     if ((char_width <= dist) and (dist > 0)) break;
                  }
               }
            }

            // At this stage we can say that start_x,start_y is the bottom left corner of the character and end_vx,end_vy is
            // the bottom right corner.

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

            //log.trace("Char '%c' is at (%.2f %.2f) to (%.2f %.2f), angle: %.2f, remaining dist: %.2f", unicode, tx, ty, start_x, start_y, angle / DEG2RAD, dist);

            transform.rotate(angle); // Rotate the character in accordance with its position on the path angle.
            transform.translate(tx + placement * advance_scale * cos(angle),
               ty + placement * advance_scale * sin(angle));
            add_text_cell(Vector, transform, glyph.adv_x + adjustment.second_advance + word_gap,
               -pt.ascent, pt.descent);
            if (attached_marks) origins[i] = transform;
            if (unicode > 0x20) {
               auto drawing = transform;
               if (current.attachment < i) {
                  drawing = origins[current.attachment];
                  const double x = current.mark_x * pt.em_scale, y = -current.mark_y * pt.em_scale;
                  drawing.tx += x * drawing.sx + y * drawing.shx;
                  drawing.ty += x * drawing.shy + y * drawing.sy;
               }
               if (attached_marks) origins[i] = drawing;
               agg::conv_transform<agg::path_storage, agg::trans_affine> trans_char(glyph.path, drawing);
               Path.concat_path(trans_char);
            }

            if (character_lines) {
               if (decoration_width > 0) character_decorations.push_back({ transform, decoration_width, 0, 0, 0 });
               if ((unicode > 0x20) and glyph.path.total_vertices()) {
                  visible_decorations = character_decorations.size();
               }
            }

            if (Vector->needs_caret_geometry()) {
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
      Vector->txWidth = start_x;
   }
   else {
      double dx = 0, dy = 0; // Text coordinate tracking from (0,0), not transformed
      size_t codepoint = 0;
      const double origin_x = Vector->txX.scaled() ? Vector->txX * get_parent_width(Vector) : double(Vector->txX);
      const double origin_y = Vector->txY.scaled() ? Vector->txY * get_parent_height(Vector) : double(Vector->txY);
      double longest_line_width = 0;
      int prev_glyph_index = 0;
      int char_index = 0;
      const auto wrap_mode = Vector->effective_wrap_mode();
      const bool justify = needs_justification(Vector);
      const double paragraph_spacing = Vector->paragraph_spacing();
      agg::trans_affine rotation;
      double rotation_angle = 0;

      for (auto &line : lines) {
         const auto &shaped = Vector->shaped_line(line);
         const bool attached_marks = std::ranges::any_of(shaped, [](const auto &Glyph) {
            return Glyph.attachment != shaped_glyph::INVISIBLE;
         });
         positioned_marks = positioned_marks or attached_marks;
         std::vector<agg::trans_affine> origins(attached_marks ? shaped.size() : 0);
         size_t previous_index = 0;
         line.chars.clear();
         line.advances.clear();
         line.wrapOffsets.clear();
         bool in_word = false;
         bool char_break = false; // ANYWHERE mode: break between characters until segment_end is reached
         bool line_started = false; // True once the visual line has a glyph that later characters are spaced from
         prev_glyph_index = 0; // Kerning does not apply across lines
         const char *segment_end = nullptr; // End of the current wrapping segment
         unsigned previous_start = Path.total_vertices(), previous_end = previous_start;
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
         size_t row_first_cell = Vector->txPointerCells.size(), previous_cell = row_first_cell;
         unsigned row_first_vertex = previous_start;
         std::vector<TextGap> row_gaps;
         size_t visible_decorations = character_decorations.size();
         size_t previous_decoration = character_decorations.size();

         auto finish_row = [&](double Width, bool SoftWrapped) {
            if (character_lines) character_decorations.resize(visible_decorations);
            if (positioned and (chunk.left <= chunk.right)) {
               const double shift = chunk.shift(Vector->txAlignFlags);
               if (shift != 0) {
                  shift_text_range(&Path, row_first_vertex, Path.total_vertices(), line, row_first_char,
                     line.chars.size(), shift);
                  shift_text_cells(Vector, row_first_cell, Vector->txPointerCells.size(), shift);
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
               const double measure_shift = measured.shift(Vector->txAlignFlags);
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
                  Path.total_vertices(), Width, SoftWrapped, std::move(row_gaps), dy, ink_dx,
                  row_first_cell, Vector->txPointerCells.size() });
               row_gaps.clear();
            }
            row_first_char = line.chars.size();
            row_first_cell = Vector->txPointerCells.size();
            row_first_vertex = Path.total_vertices();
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
         if ((line.empty()) and (Vector->needs_caret_geometry())) {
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
                  const auto &xs = Vector->txCharX, &ys = Vector->txCharY;
                  const bool set_x = (codepoint < xs.size()) and std::isfinite(xs[codepoint]);
                  const bool set_y = (codepoint < ys.size()) and std::isfinite(ys[codepoint]);
                  if (set_x or set_y) {
                     if (i) finish_row(dx, false);
                     if (set_x) measure_x = dx = xs[codepoint] - origin_x;
                     if (set_y) dy = ys[codepoint] - origin_y;
                     prev_glyph_index = 0;
                     line_started = false;
                  }

                  const double delta = text_displacement(Vector->txDX, codepoint, cluster_codepoints, pending_x);
                  measure_x += delta;
                  dx += delta;
                  dy += text_displacement(Vector->txDY, codepoint, cluster_codepoints, pending_y);
                  if (not Vector->txRotate.empty()) {
                     const double angle = Vector->txRotate[std::min(codepoint, Vector->txRotate.size() - 1)];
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

            if (Vector->Transition) { // Apply any special transitions to the transform.
               apply_transition(Vector->Transition, total_chars ? double(char_index) / total_chars : 0, transform);
            }

            // Determine if this is a new segment that would wrap if drawn.
            // TODO: Wrapping information should be cached for speeding up subsequent redraws.

            if (cluster_start and Vector->txInlineSize) {
               const double scale = std::abs(transform.sx);
               if (segment_start) {
                  auto extent = segment_extent(str, wrap_mode, word_start);
                  segment_end = str + extent.bytes;
                  size_t segment_last = i;
                  while ((segment_last < shaped.size()) and
                         (shaped[segment_last].cluster < current.cluster + extent.bytes)) segment_last++;
                  auto segment_width = string_width(Vector,
                     std::span<const shaped_glyph>(shaped).subspan(i, segment_last - i));
                  if (line_started) segment_width += letter_spacing; // The gap before the segment's first character

                  // A segment that is too wide for an empty line stays on that line instead of leaving it blank.
                  if ((dx > 0) and ((dx + segment_width) * scale >= Vector->txInlineSize)) wrap_line(str);

                  // In ANYWHERE mode, a segment that still doesn't fit is broken between characters.
                  char_break = (wrap_mode IS VTW::ANYWHERE) and
                     ((dx + segment_width) * scale > Vector->txInlineSize);
               }
            }

            // Anywhere wrapping measures the complete cluster, including internal kerning, before taking a
            // glyph reference: measurement can insert into the dense glyph cache.

            double cluster_width = 0;
            if (cluster_start and Vector->txInlineSize and char_break) {
               cluster_width = string_width(Vector,
                  std::span<const shaped_glyph>(shaped).subspan(i, cluster_end - i));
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
            if (cluster_start and Vector->txInlineSize and not segment_start and char_break and (dx > 0) and
                ((dx + kx + adjustment.second_advance + letter_gap + cluster_width) * std::abs(transform.sx) >
                   Vector->txInlineSize)) {
               wrap_line(str);
               kx = 0; // Kerning does not apply across a line break
               letter_gap = 0;
               adjustment = {};
            }

            // A word that follows visible text on its row can be moved by justification.

            if (justify and word_start and (visible_dx > 0)) {
               row_gaps.push_back({ Path.total_vertices(), line.chars.size(), Vector->txPointerCells.size() });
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
               if (previous_cell < Vector->txPointerCells.size()) {
                  for (auto &point : Vector->txPointerCells[previous_cell]) {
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
                  if (agg::is_vertex(Path.vertex(vertex, &x, &y))) {
                     Path.modify_vertex(vertex, x + adjustment.first_placement * previous_sx,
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
               previous_cell = Vector->txPointerCells.size();
               if (pointer_cells) add_text_cell(Vector, transform, cell_width, -pt.ascent, pt.descent);
               else if (track_cell_bounds) {
                  flush_pending_cell();
                  if (cell_width > 0) {
                     pending_cell = make_text_cell(transform, cell_width, -pt.ascent, pt.descent);
                     has_pending_cell = true;
                  }
               }
               previous_start = Path.total_vertices();
               previous_sx = transform.sx;
               previous_shy = transform.shy;
               previous_index = i;
               auto drawing = transform;
               if (current.attachment < i) {
                  drawing = origins[current.attachment];
                  const double x = current.mark_x * pt.em_scale, y = -current.mark_y * pt.em_scale;
                  drawing.tx += x * drawing.sx + y * drawing.shx;
                  drawing.ty += x * drawing.shy + y * drawing.sy;
               }
               if (attached_marks) origins[i] = drawing;
               agg::conv_transform<agg::path_storage, agg::trans_affine> trans_char(glyph.path, drawing);
               Path.concat_path(trans_char);
               previous_end = Path.total_vertices();
            }

            if (character_lines) {
               previous_decoration = character_decorations.size();
               if (char_width > 0) {
                  // A space shares the next glyph's vertex index.  Keep it with the preceding word when justifying;
                  // the distance to the next character will stretch its contour across the enlarged gap.
                  const auto vertex = glyph.path.total_vertices() ? previous_start :
                     (Path.total_vertices() ? Path.total_vertices() - 1 : 0);
                  character_decorations.push_back({ transform, cell_width, vertex, rows.size(), dx });
               }
               if ((unicode > 0x20) and glyph.path.total_vertices()) {
                  visible_decorations = character_decorations.size();
               }
            }

            if (Vector->needs_caret_geometry()) {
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
         if (&line != &Vector->txLines.back()) dy += paragraph_spacing;
      }

      // Apply the same row and word shifts to the saved character transforms before the row widths are updated.
      if (not positioned) for (auto &decoration : character_decorations) {
         const auto &row = rows[decoration.row];
         const double spare = Vector->txInlineSize - row.width;
         const bool expand = justify and row.soft_wrapped and not row.gaps.empty() and (spare > 0);
         double shift = 0;
         if (expand) {
            const auto gaps = std::ranges::upper_bound(row.gaps, decoration.vertex, {}, &TextGap::vertex) -
               row.gaps.begin();
            shift = spare * double(gaps) / row.gaps.size();
         }
         if (align_rows) {
            shift += row_alignment_shift(Vector,
               justify and wrapped_lines ? std::max(longest_line_width, Vector->txInlineSize) : longest_line_width,
               expand ? Vector->txInlineSize : row.width);
         }
         decoration.transform.tx += shift;
         decoration.layout_x += shift;
      }
      if (not positioned) for (size_t i=0; i + 1 < character_decorations.size(); i++) {
         auto &current = character_decorations[i];
         const auto &next = character_decorations[i + 1];
         if (current.row IS next.row) {
            current.width = std::max(0.0, (next.layout_x - current.layout_x) / std::abs(current.transform.sx));
         }
      }

      if (justify and wrapped_lines) { // Text that doesn't wrap has nothing to justify and keeps its natural width
         justify_text_rows(Vector, rows, Path);
         longest_line_width = std::max(longest_line_width, Vector->txInlineSize);
      }

      if (align_rows) align_text_rows(Vector, rows, longest_line_width, &Path);
      Vector->txWidth = longest_line_width;
   }

   // Stretch alignment uses glyph ink, so adding a thick line cannot move the glyphs or the caret overlay.
   if (decorate and (decoration_step > 0)) Vector->txMorphGlyphBounds = get_bounds(Path);

   if (decorate) {
      const double underline_weight = std::max(1.0, pt.underline_thickness);
      const double strikeout_weight = std::max(1.0, pt.strikeout_thickness);
      const auto &weight = Vector->txDefinition.line_weight;
      const double underline_height = weight ? weight->pixels(Vector->txFontSize) : underline_weight;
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
            Path.concat_path(transformed);
            if (not decorated) {
               decoration_bounds = bounds;
               decorated = true;
            }
            else decoration_bounds.expanding(bounds);
         };
         if ((Vector->txFlags & VTXF::UNDERLINE) != VTXF::NIL) line(underline_top, underline_height);
         if ((Vector->txFlags & VTXF::OVERLINE) != VTXF::NIL) line(overline_top, underline_height);
         if ((Vector->txFlags & VTXF::LINE_THROUGH) != VTXF::NIL) line(strikeout_top, strikeout_height);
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
            transform.translate(align_rows ? row_alignment_shift(Vector, Vector->txWidth, row.width) : 0, row.baseline);
            append(transform, row.visible_width);
         }
      }
   }

   if (Vector->needs_caret_geometry()) Vector->txCursor.reset_vector(Vector);
   rebuild_selection(Vector);
   merge_text_cells(Vector);
   update_text_cell_bounds(Vector);

   // Text paths are always oriented around (0,0) and are transformed later

   Vector->txWrappedLines = wrapped_lines;
   Vector->Bounds = { 0.0, double(-pt.ascent), Vector->txWidth, 1.0 };
   auto total_lines = std::ssize(Vector->txLines) + wrapped_lines;
   if (total_lines > 1) Vector->Bounds.bottom += (total_lines - 1) * line_pitch;
   if (not guide) Vector->Bounds.bottom += (std::ssize(Vector->txLines) - 1) * Vector->paragraph_spacing();
   Vector->txDescent = pt.descent;
   if (positioned) {
      const auto &cell_bounds = pointer_cells ? Vector->txPointerBounds : positioned_bounds;
      if (cell_bounds.valid()) {
         Vector->Bounds = cell_bounds;
         Vector->txDescent = 0; // The transformed cells already include the descent.
      }
   }

   if (decorated) {
      Vector->Bounds.left = std::min(Vector->Bounds.left, decoration_bounds.left);
      Vector->Bounds.top = std::min(Vector->Bounds.top, decoration_bounds.top);
      Vector->Bounds.right = std::max(Vector->Bounds.right, decoration_bounds.right);
      Vector->Bounds.bottom = std::max(Vector->Bounds.bottom, decoration_bounds.bottom);
   }

   if ((positioned or positioned_marks) and Path.total_vertices()) {
      const auto ink = get_bounds(Path);
      Vector->Bounds.left = std::min(Vector->Bounds.left, ink.left);
      Vector->Bounds.top = std::min(Vector->Bounds.top, ink.top);
      Vector->Bounds.right = std::max(Vector->Bounds.right, ink.right);
      Vector->Bounds.bottom = std::max(Vector->Bounds.bottom, ink.bottom);
   }

   // If debugging the above boundary calculation, use this for verification of the true values (bear in
   // mind it will provide tighter numbers, which is normal).
   //bounding_rect_single(Path, 0, &Vector->BX1, &Vector->BY1, &Vector->BX2, &Vector->BY2);
}
