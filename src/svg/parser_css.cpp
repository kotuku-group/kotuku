//********************************************************************************************************************
// Parses the CSS paint-order grammar, `normal | [ fill || stroke || markers ]`.  Keywords are case-insensitive and
// any that are omitted follow in their default order.  Returns no value if the declaration is invalid.

static std::optional<VPO> parse_paint_order(std::string_view Value)
{
   enum { FILL, STROKE, MARKERS };

   // Indexed by the first and second painting stages; the third stage is implied.

   static constexpr VPO orders[3][3] = {
      { VPO::END, VPO::NORMAL, VPO::FILL_MARKERS_STROKE },
      { VPO::STROKE_FILL_MARKERS, VPO::END, VPO::STROKE_MARKERS_FILL },
      { VPO::MARKERS_FILL_STROKE, VPO::MARKERS_STROKE_FILL, VPO::END }
   };

   std::array<int, 3> order;
   int count = 0;
   bool normal = false;

   while (true) {
      Value.remove_prefix(std::min(Value.find_first_not_of(" \t\r\n\f"), Value.size()));
      if (Value.empty()) break;

      auto word = Value.substr(0, std::min(Value.find_first_of(" \t\r\n\f"), Value.size()));
      Value.remove_prefix(word.size());

      if (iequals(word, "normal")) {
         if ((normal) or (count > 0)) return std::nullopt;
         normal = true;
         continue;
      }

      int stage;
      if (iequals(word, "fill")) stage = FILL;
      else if (iequals(word, "stroke")) stage = STROKE;
      else if (iequals(word, "markers")) stage = MARKERS;
      else return std::nullopt;

      if (normal) return std::nullopt;
      if (std::find(order.begin(), order.begin() + count, stage) != order.begin() + count) return std::nullopt;
      order[count++] = stage;
   }

   if (normal) return VPO::NORMAL;
   if (count IS 0) return std::nullopt;

   for (int stage : { FILL, STROKE, MARKERS }) {
      if (count >= 2) break;
      if (std::find(order.begin(), order.begin() + count, stage) IS order.begin() + count) order[count++] = stage;
   }

   return orders[order[0]][order[1]];
}

//********************************************************************************************************************

static RQ shape_rendering_to_render_quality(const std::string_view Value)
{
   if (iequals(Value, "auto")) return RQ::AUTO;
   else if (iequals(Value, "optimize-speed")) return RQ::FAST;
   else if (iequals(Value, "optimizeSpeed")) return RQ::FAST;
   else if (iequals(Value, "crisp-edges")) return RQ::CRISP;
   else if (iequals(Value, "crispEdges")) return RQ::CRISP;
   else if (iequals(Value, "geometric-precision")) return RQ::PRECISE;
   else if (iequals(Value, "geometricPrecision")) return RQ::PRECISE;
   else if (iequals(Value, "best")) return RQ::BEST;
   else {
      kt::Log log;
      log.warning("Unknown shape-rendering value '%s'", std::string(Value).c_str());
   }

   return RQ::AUTO;
}

//********************************************************************************************************************
// The supported inherited CSS subset.  Layout attributes (x/y and positioning lists) are deliberately excluded.

static const char * text_property_initial(uint32_t Hash)
{
   switch (Hash) {
      case SVF_inline_size: return "auto";
      case SVF_text_align: return "start";
      case SVF_white_space:
      case SVF_overflow_wrap:
      case SVF_word_break:
      case SVF_letter_spacing:
      case SVF_word_spacing:
      case SVF_line_height:
      case SVF_font_variant: return "normal";
      case SVF_font_family: return "Noto Sans";
      case SVF_font_size: return "12pt";
      case SVF_font_weight: return "400";
      case SVF_font_style:
      case SVF_font_stretch:
      case SVF_font_width:
      case SVF_font_variation_settings:
      case SVF_font_feature_settings: return "normal";
      case SVF_font_optical_sizing:
      case SVF_font_kerning:
      case SVF_kerning: return "auto";
      case SVF_text_anchor: return "start";
      case SVF_text_decoration: return "none";
      default: return nullptr;
   }
}

// Read complete CSS numeric tokens, including exponents, before converting only the supported units.
// ex uses the CSS half-em fallback: VectorText exposes no unrounded x-height metric.  Other metric units
// (ch, cap, ic) and viewport units are rejected rather than assigned an unrelated reference.

static bool text_length(std::string_view Value, double FontSize, double RootSize, bool Percentage, double &Pixels)
{
   Value = kt::font_traits::trim(Value);
   auto number_text = Value;
   if (number_text.starts_with('+')) number_text.remove_prefix(1);
   double number;
   auto [end, error] = std::from_chars(number_text.data(), number_text.data() + number_text.size(), number);
   if ((error != std::errc()) or not std::isfinite(number)) return false;
   auto unit = number_text.substr(end - number_text.data());
   if (unit IS "%") {
      if (not Percentage) return false;
      Pixels = number * FontSize * 0.01;
   }
   else if (unit.empty() or iequals(unit, "px")) Pixels = number;
   else if (iequals(unit, "rem")) Pixels = number * RootSize;
   else if (iequals(unit, "em")) Pixels = number * FontSize;
   else if (iequals(unit, "ex")) Pixels = number * FontSize * 0.5;
   else if (iequals(unit, "in")) Pixels = number * 96;
   else if (iequals(unit, "cm")) Pixels = number * (96 / 2.54);
   else if (iequals(unit, "mm")) Pixels = number * (96 / 25.4);
   else if (iequals(unit, "q")) Pixels = number * (96 / 101.6);
   else if (iequals(unit, "pt")) Pixels = number * (96.0 / 72);
   else if (iequals(unit, "pc")) Pixels = number * 16;
   else return false;
   return std::isfinite(Pixels);
}

static std::string text_number(double Number)
{
   char buffer[64];
   auto end = std::to_chars(buffer, buffer + sizeof(buffer), Number).ptr;
   return std::string(buffer, end);
}

// Face consumes CSV rather than CSS strings.  Reject names that cannot be represented without changing the list.

static bool text_family(std::string_view Value, std::string &Result)
{
   Result.clear();
   while (not Value.empty()) {
      Value = kt::font_traits::trim(Value);
      if (Value.empty()) return false;
      std::string name;
      if ((Value.front() IS '\'') or (Value.front() IS '"')) {
         const char quote = Value.front();
         Value.remove_prefix(1);
         auto end = Value.find(quote);
         if (end IS std::string_view::npos) return false;
         name = Value.substr(0, end);
         Value = kt::font_traits::trim(Value.substr(end + 1));
         if (not Value.empty() and Value.front() != ',') return false;
      }
      else {
         auto end = Value.find(',');
         auto family = kt::font_traits::trim(Value.substr(0, end));
         bool space = false;
         for (auto c : family) {
            if ((c IS ' ') or (c IS '\t') or (c IS '\r') or (c IS '\n')) space = true;
            else {
               if (not ((c >= 'a' and c <= 'z') or (c >= 'A' and c <= 'Z') or
                   (c >= '0' and c <= '9') or c IS '-' or c IS '_' or (unsigned char)c >= 128)) return false;
               if (space and not name.empty()) name.push_back(' ');
               name.push_back(c);
               space = false;
            }
         }
         Value = end IS std::string_view::npos ? std::string_view() : Value.substr(end);
      }
      if (name.empty() or name.find_first_of(",\\\"'") != std::string::npos) return false;
      if (not Result.empty()) Result.push_back(',');
      Result.append(name);
      if (Value.empty()) return true;
      Value.remove_prefix(1);
      if (kt::font_traits::trim(Value).empty()) return false;
   }
   return false;
}

// Expand the supported ordinary font grammar atomically, retaining its declaration position in the cascade.

static bool expand_text_font(std::string_view Value, std::vector<XMLAttrib> &Result)
{
   using kt::font_traits::trim;
   Value = kt::font_traits::trim(Value);
   const char *names[] = { "font-style", "font-variant", "font-weight", "font-stretch", "font-size",
      "line-height", "font-family", "font-kerning", "font-variation-settings", "font-optical-sizing",
      "font-feature-settings" };
   std::string values[] = { "normal", "normal", "normal", "normal", "", "normal", "", "auto", "normal", "auto",
      "normal" };
   if (iequals(Value, "inherit") or iequals(Value, "initial") or iequals(Value, "unset")) {
      for (auto name : names) Result.push_back(XMLAttrib { name, std::string(Value) });
      return true;
   }
   auto token = [&Value]() {
      Value = trim(Value);
      auto end = Value.find_first_of(" \t\r\n/");
      auto word = Value.substr(0, end);
      Value.remove_prefix(word.size());
      return word;
   };
   bool assigned[4] = {};
   int normals = 0;
   while (not Value.empty()) {
      auto word = token();
      if (word.empty()) return false;
      double size;
      const bool size_keyword = iequals(word, "xx-small") or iequals(word, "x-small") or
         iequals(word, "small") or iequals(word, "medium") or iequals(word, "large") or iequals(word, "x-large") or
         iequals(word, "xx-large") or iequals(word, "xxx-large") or iequals(word, "larger") or iequals(word, "smaller");
      // Percentages in this position are font sizes, never font-stretch.
      if (size_keyword or (not kt::font_traits::parse_number(word) and
          text_length(word, 16, 16, true, size))) {
         values[4] = word;
         break;
      }
      int component;
      if (iequals(word, "normal")) { if (++normals > 4) return false; continue; }
      if (iequals(word, "italic") or iequals(word, "oblique")) component = 0;
      else if (iequals(word, "bold") or iequals(word, "bolder") or iequals(word, "lighter") or
               kt::font_traits::parse_number(word)) component = 2;
      else if (kt::font_traits::parse_width(word)) component = 3;
      else return false; // Includes unrenderable small-caps and system-font forms.
      if (assigned[component]) return false;
      assigned[component] = true;
      values[component] = word;
      if ((component IS 0) and iequals(word, "oblique")) {
         auto remaining = Value;
         auto angle = token();
         if (angle.ends_with("deg")) values[0].append(" ").append(angle);
         else Value = remaining;
      }
   }
   if (values[4].empty()) return false;
   int components = normals;
   for (auto assigned_component : assigned) if (assigned_component) ++components;
   if (components > 4) return false;
   Value = kt::font_traits::trim(Value);
   if (Value.starts_with('/')) {
      Value.remove_prefix(1);
      values[5] = token();
      if (values[5].empty()) return false;
   }
   std::string family;
   if (not text_family(trim(Value), family)) return false;
   values[6] = trim(Value);
   for (size_t i = 0; i < std::size(names); ++i) Result.push_back(XMLAttrib { names[i], values[i] });
   return true;
}

static constexpr auto glDecorationMask = VTXF::UNDERLINE | VTXF::OVERLINE | VTXF::LINE_THROUGH | VTXF::BLINK;

static bool decoration_flags(std::string_view Value, VTXF &Flags)
{
   Flags = VTXF::NIL;
   Value = kt::font_traits::trim(Value);
   if (iequals(Value, "none")) return true;
   if (Value.empty()) return false;
   while (not Value.empty()) {
      auto end = Value.find_first_of(" \t\r\n");
      auto word = Value.substr(0, end);
      VTXF flag;
      if (iequals(word, "underline")) flag = VTXF::UNDERLINE;
      else if (iequals(word, "overline")) flag = VTXF::OVERLINE;
      else if (iequals(word, "line-through")) flag = VTXF::LINE_THROUGH;
      else if (iequals(word, "blink")) flag = VTXF::BLINK;
      else return false;
      if ((Flags & flag) != VTXF::NIL) return false;
      Flags |= flag;
      if (end IS std::string_view::npos) break;
      Value = kt::font_traits::trim(Value.substr(end));
   }
   return true;
}

//********************************************************************************************************************
// Converts a CSS font property to VectorText FontStyle descriptors, e.g. 'font-stretch: condensed' to 'width=75'.
// Returns false if the property is unsupported or the value is 'inherit', in which case the style is unchanged.  An
// empty Result is valid and resets the property, e.g. 'font-style: normal'.

static bool font_descriptors(uint32_t Hash, std::string_view Value, std::string &Result)
{
   namespace ft = kt::font_traits;
   Value = ft::trim(Value);
   Result.clear();
   if (iequals("inherit", Value)) return false;

   auto format_number = [](double Number) {
      char buffer[32];
      auto end = std::to_chars(buffer, buffer + sizeof(buffer), Number).ptr;
      return std::string(buffer, end);
   };

   switch (Hash) {
      case SVF_font_stretch:
      case SVF_font_width: // CSS: <percentage> | normal | ultra-condensed ... ultra-expanded
         if (auto width = ft::parse_width(Value)) {
            if (*width <= 0) return false;
            if (*width != 100) Result = "width=" + format_number(*width);
            return true;
         }
         break;

      case SVF_font_style: { // CSS: normal | italic | oblique <angle>?
         auto keyword = Value.substr(0, Value.find_first_of(" \t\r\n"));
         if (iequals("normal", Value)) return true;
         else if (iequals("italic", Value)) { Result = "italic=yes"; return true; }
         else if (iequals("oblique", keyword)) {
            auto angle = ft::trim(Value.substr(keyword.size()));
            if (angle.empty()) { Result = "slant=14"; return true; } // CSS default oblique angle
            const bool degrees = angle.ends_with("deg");
            if (degrees) angle.remove_suffix(3);
            if (auto number = ft::parse_number(angle)) {
               if ((not degrees and (*number != 0)) or (*number < -90) or (*number > 90)) return false;
               if (*number != 0) Result = "slant=" + format_number(*number);
               return true;
            }
         }
         break;
      }

      case SVF_font_variation_settings: { // CSS: normal | [ <string> <number> ]#
         if (iequals("normal", Value)) return true;
         std::string_view list(Value);
         while (not list.empty()) {
            auto end = list.find(',');
            auto setting = ft::trim(list.substr(0, end));
            list = (end IS std::string_view::npos) ? std::string_view() : list.substr(end + 1);
            if (setting.size() < 7) return false; // Minimum of "abcd" 0

            const char quote = setting.front();
            if (((quote != '"') and (quote != '\'')) or (setting[5] != quote)) {
               return false;
            }

            if ((setting[6] != ' ') and (setting[6] != '\t') and (setting[6] != '\r') and
                (setting[6] != '\n')) return false;
            for (auto c : setting.substr(1, 4)) {
               if ((c < 0x20) or (c > 0x7e) or (c IS ';') or (c IS '=')) return false;
            }
            if (auto number = ft::parse_number(setting.substr(6))) {
               if (not Result.empty()) Result.push_back(';');
               Result.append(setting.substr(1, 4)).append("=").append(format_number(*number));
            }
            else return false;
            if ((end != std::string_view::npos) and ft::trim(list).empty()) return false;
         }
         return true;
      }

      case SVF_font_optical_sizing: // CSS: auto | none
         if (iequals("auto", Value)) return true;
         else if (iequals("none", Value)) { Result = "opsz=none"; return true; }
         break;

      default:
         return false;
   }

   return false;
}

//********************************************************************************************************************
// Converts CSS font-feature-settings to the value of a font definition's `features` key, e.g. `"liga" 0, "tnum"` to
// `liga 0, tnum 1`.  Returns false if the value is malformed, in which case the declaration is ignored.  `normal`
// produces an empty Result.  Tags that a font definition cannot express, such as those containing spaces, quotes or
// brackets, are valid CSS but no font defines them, so they are skipped.  Duplicate tags are resolved by the font
// definition, where the last one wins as it does in CSS.
//
// CSS: normal | [ <string> [ <integer [0,∞]> | on | off ]? ]#

static bool feature_settings(std::string_view Value, std::string &Result)
{
   namespace ft = kt::font_traits;
   Result.clear();
   Value = ft::trim(Value);
   if (iequals("normal", Value)) return true;

   while (true) {
      // The quoted tag is read first, as it can contain a comma.

      Value = ft::trim(Value);
      if (Value.size() < 6) return false; // Minimum of "abcd"
      const char quote = Value.front();
      if (((quote != '"') and (quote != '\'')) or (Value[5] != quote)) return false;
      auto tag = Value.substr(1, 4);
      if (std::ranges::any_of(tag, [](char C) { return (C < 0x20) or (C > 0x7e); })) return false;
      Value.remove_prefix(6);

      const auto end = Value.find(',');
      auto option = ft::trim(Value.substr(0, end));
      uint32_t number = 1;
      if (iequals(option, "on")) number = 1;
      else if (iequals(option, "off")) number = 0;
      else if (not option.empty()) {
         if (option.starts_with('+')) option.remove_prefix(1);
         auto [ ptr, error ] = std::from_chars(option.data(), option.data() + option.size(), number);
         if ((error != std::errc()) or (ptr != option.data() + option.size())) return false;
      }

      if (tag.find_first_of(" ,;=()'\"") IS std::string_view::npos) { // Characters with meaning in a definition
         if (not Result.empty()) Result.append(", ");
         Result.append(tag).append(" ").append(std::to_string(number));
      }

      if (end IS std::string_view::npos) return true;
      Value.remove_prefix(end + 1);
   }
}

//********************************************************************************************************************
// Replaces the descriptors that are owned by the CSS font property Hash in Style with Descriptors.  This allows the
// properties to be combined and inherited independently, so that a child's font-stretch does not discard a parent's
// font-style.

static void merge_font_style(std::string &Style, uint32_t Hash, std::string_view Descriptors)
{
   namespace ft = kt::font_traits;

   auto owned = [Hash](std::string_view Key, std::string_view Value) {
      auto key = ft::normalise(Key);
      // Numeric opsz values belong to variation-settings; auto/none belong to optical-sizing.
      const bool optical_coordinate = (Key IS "opsz") and ft::parse_number(Value).has_value();
      switch (Hash) {
         case SVF_font_stretch:
         case SVF_font_width:              return key IS "width";
         case SVF_font_style:              return (key IS "italic") or (key IS "slant");
         case SVF_font_optical_sizing:     return (Key IS "opsz") and (not optical_coordinate);
         case SVF_font_variation_settings: return (Key.size() IS 4) and
                                             ((Key != "opsz") or optical_coordinate);
         default:                          return false;
      }
   };

   std::string result;
   std::string optical_coordinate;
   auto append = [&result](std::string_view Segment) {
      if (not result.empty()) result.push_back(';');
      result.append(Segment);
   };

   auto retain = [&](std::string_view Key, std::string_view Value, bool HasValue) {
      if (not HasValue) append(Value);
      else if ((Key IS "opsz") and ft::parse_number(Value)) optical_coordinate.assign(Value);
      else append(std::string(Key) + "=" + std::string(Value));
   };

   ft::for_each_descriptor(Style, [&](std::string_view Key, std::string_view Value, bool HasValue) {
      if ((not HasValue) or (not owned(Key, Value))) retain(Key, Value, HasValue);
   });

   ft::for_each_descriptor(Descriptors, retain);

   // Explicit variation coordinates override optical-sizing irrespective of property declaration order.  Keep
   // the mode as well, so clearing variation-settings restores the inherited auto/none behaviour.

   if (not optical_coordinate.empty()) append("opsz=" + optical_coordinate);
   Style = result;
}

//********************************************************************************************************************

static std::optional<int> text_weight(std::string_view Value, int ParentWeight)
{
   int weight;
   if (iequals(Value, "normal")) weight = 400;
   else if (iequals(Value, "bold")) weight = 700;
   else if (iequals(Value, "bolder")) {
      weight = ParentWeight < 350 ? 400 : (ParentWeight < 550 ? 700 : std::max(900, ParentWeight));
   }
   else if (iequals(Value, "lighter")) {
      weight = ParentWeight < 550 ? std::min(100, ParentWeight) : (ParentWeight < 750 ? 400 : 700);
   }
   else {
      auto number = kt::font_traits::parse_number(Value);
      if ((not number) or (*number < 1) or (*number > 1000)) return std::nullopt;
      weight = int(std::round(*number));
   }

   return weight;
}

//********************************************************************************************************************
// Resolve declarations in cascade order, always using the unchanged parent for CSS-wide and relative values.
// Invalid declarations leave both the computed value and its descriptor ownership unchanged.

ERR svgState::resolve_text_property(uint32_t Hash, std::string_view Value, const svgState &Parent) noexcept
{
   namespace ft = kt::font_traits;

   if (Hash IS SVF_font_width) Hash = SVF_font_stretch;

   const char *initial = text_property_initial(Hash);

   if (not initial) return ERR::NoSupport;

   Value = ft::trim(Value);
   const bool inherited = (Hash != SVF_text_decoration) and (Hash != SVF_inline_size);
   const bool inherit_value = iequals(Value, "inherit") or (inherited and iequals(Value, "unset"));

   if (inherit_value) {
      auto it = Parent.m_text_properties.find(Hash);
      Value = (it != Parent.m_text_properties.end()) ? std::string_view(it->second) : std::string_view(initial);
   }
   else if (iequals(Value, "initial") or iequals(Value, "unset")) Value = initial;

   if (Value.empty()) return ERR::InvalidValue;

   std::string computed(Value);
   switch (Hash) {
      case SVF_white_space:
         if ((not iequals(Value, "normal")) and (not iequals(Value, "pre")) and
             (not iequals(Value, "pre-wrap")) and (not iequals(Value, "pre-line"))) return ERR::NoSupport;
         break;
      case SVF_inline_size: {
         if (iequals(Value, "auto")) break;

         double length;
         if (Value.ends_with('%')) {
            auto number = ft::parse_number(Value.substr(0, Value.size() - 1));
            if ((not number) or (*number < 0)) return ERR::InvalidValue;
            length = *number * (m_viewport_width > 0 ? m_viewport_width : Scene->PageWidth) * 0.01;
            if (not std::isfinite(length)) return ERR::InvalidValue;
         }
         else if ((not text_length(Value, m_font_size_px, m_root_font_size, false, length)) or (length < 0)) {
            return ERR::InvalidValue;
         }

         computed = text_number(length) + "px";
         break;
      }
      case SVF_text_align:
         // Start and justification are verified with start anchoring; other row/block combinations need layout work.
         if ((not iequals(Value, "start")) and (not iequals(Value, "justify"))) return ERR::NoSupport;
         break;
      case SVF_overflow_wrap:
      case SVF_word_break:
         // VTW::ANYWHERE also introduces punctuation breaks; it is not CSS emergency wrapping.
         if (not iequals(Value, "normal")) return ERR::NoSupport;
         break;
      case SVF_font_weight: {
         auto weight = text_weight(Value, Parent.m_font_weight ? Parent.m_font_weight : 400);
         if (not weight) return ERR::InvalidValue;
         m_font_weight = *weight;
         computed = std::to_string(*weight);
         break;
      }
      case SVF_font_style:
      case SVF_font_stretch:
      case SVF_font_variation_settings:
      case SVF_font_optical_sizing: {
         std::string descriptors;
         if (not font_descriptors(Hash, Value, descriptors)) return ERR::InvalidValue;
         merge_font_style(m_font_style, Hash, descriptors);
         break;
      }
      case SVF_font_kerning:
         if (not iequals(Value, "auto") and not iequals(Value, "normal") and not iequals(Value, "none")) {
            return ERR::InvalidValue;
         }
         m_font_kerning = iequals(Value, "none") ? 0 : 1;
         break;
      case SVF_kerning: {
         if (iequals(Value, "auto")) m_font_kerning = 1;
         else {
            auto end = Value.find_first_not_of("+-.0123456789");
            if (not ft::parse_number(Value.substr(0, end))) return ERR::InvalidValue;
            auto unit = (end IS std::string_view::npos) ? std::string_view() : Value.substr(end);
            if (not unit.empty() and unit != "px" and unit != "pt" and unit != "pc" and unit != "in" and
                unit != "cm" and unit != "mm" and unit != "em" and unit != "ex") return ERR::InvalidValue;
            m_font_kerning = 0; // Legacy compatibility: disable automatic kerning without applying a fixed distance.
         }
         break;
      }
      case SVF_text_anchor:
         if (not iequals(Value, "start") and not iequals(Value, "middle") and not iequals(Value, "end")) {
            return ERR::InvalidValue;
         }
         break;
      case SVF_text_decoration: {
         VTXF flags;
         if (not decoration_flags(Value, flags)) return ERR::InvalidValue;
         break;
      }
      case SVF_font_variant:
         if (not iequals(Value, "normal")) return ERR::NoSupport;
         break;
      case SVF_font_feature_settings:
         // Inherited settings are already in font definition syntax, rather than quoted CSS syntax.
         if ((not inherit_value) and (not feature_settings(Value, computed))) return ERR::InvalidValue;
         if (computed.empty()) computed = "normal";
         break;
      case SVF_font_family:
         if (not text_family(Value, computed)) return ERR::InvalidValue;
         m_font_family = computed;
         break;
      case SVF_font_size: {
         double size;
         const std::string_view keywords[] = { "xx-small", "x-small", "small", "medium", "large",
            "x-large", "xx-large", "xxx-large" };
         const double sizes[] = { 9, 10, 13, 16, 18, 24, 32, 48 };
         bool keyword = false;
         for (size_t i = 0; i < std::size(keywords); ++i) {
            if (iequals(Value, keywords[i])) { size = sizes[i]; keyword = true; break; }
         }
         if (iequals(Value, "larger")) { size = Parent.m_font_size_px * 1.2; keyword = true; }
         else if (iequals(Value, "smaller")) { size = Parent.m_font_size_px / 1.2; keyword = true; }
         if (not keyword and not text_length(Value, Parent.m_font_size_px, m_root_font_size, true, size)) {
            return ERR::InvalidValue;
         }
         if (std::round(size) < 1) return ERR::NoSupport;
         m_font_size_px = size;
         m_font_size = computed = text_number(size) + "px";
         break;
      }
      case SVF_letter_spacing:
      case SVF_word_spacing:
      case SVF_line_height: {
         if (iequals(Value, "normal")) { computed = "normal"; break; }
         double length;
         if (Hash IS SVF_line_height) {
            if (auto multiple = ft::parse_number(Value)) {
               if (*multiple <= 0) return ERR::NoSupport; // Zero is the backend's natural-pitch sentinel.
               computed = text_number(*multiple); // Inherit the multiplier, not this element's computed distance.
               break;
            }
         }
         if (not text_length(Value, m_font_size_px, m_root_font_size, Hash IS SVF_line_height, length)) {
            return ERR::InvalidValue;
         }
         if ((Hash IS SVF_line_height) and (length <= 0)) return ERR::NoSupport;
         computed = text_number(length) + "px";
         break;
      }
   }
   m_text_properties[Hash] = std::move(computed);
   if ((Hash IS SVF_kerning) and not iequals(Value, "auto")) return ERR::NoSupport;
   return ERR::Okay;
}

//********************************************************************************************************************
// Serialise Katana values without its fixed-size buffers or loss of CSS string quotes.

static std::string css_values(const KatanaArray *Values)
{
   std::string result;
   if (not Values) return result;
   for (unsigned i=0; i < Values->length; i++) {
      auto value = (KatanaValue *)Values->data[i];
      const bool comma = (value->unit IS KATANA_VALUE_PARSER_OPERATOR) and (value->iValue IS ',');
      // The font-family backend expects CSV names without surrounding whitespace.
      if (not result.empty() and not comma and (result.back() != ',')) result.push_back(' ');
      switch (value->unit) {
         case KATANA_VALUE_STRING:
            result.push_back('"');
            for (const char *c = value->string; *c; c++) {
               if ((*c IS '"') or (*c IS '\\')) result.push_back('\\');
               result.push_back(*c);
            }
            result.push_back('"');
            break;
         case KATANA_VALUE_DIMENSION:
         case KATANA_VALUE_UNICODE_RANGE:
         case KATANA_VALUE_IDENT: result.append(value->string); break;
         case KATANA_VALUE_PARSER_OPERATOR: result.push_back(char(value->iValue)); break;
         case KATANA_VALUE_PARSER_FUNCTION:
            result.append(value->function->name).append(css_values(value->function->args)).push_back(')');
            break;
         case KATANA_VALUE_PARSER_LIST: result.append(css_values(value->list)); break;
         case KATANA_VALUE_PARSER_HEXCOLOR: result.append("#").append(value->string); break;
         case KATANA_VALUE_URI: result.append("url(").append(value->string).push_back(')'); break;
         case KATANA_VALUE_NUMBER:
         case KATANA_VALUE_PERCENTAGE:
         case KATANA_VALUE_EMS:
         case KATANA_VALUE_EXS:
         case KATANA_VALUE_REMS:
         case KATANA_VALUE_CHS:
         case KATANA_VALUE_PX:
         case KATANA_VALUE_CM:
         case KATANA_VALUE_MM:
         case KATANA_VALUE_IN:
         case KATANA_VALUE_PT:
         case KATANA_VALUE_PC:
         case KATANA_VALUE_DEG:
         case KATANA_VALUE_RAD:
         case KATANA_VALUE_GRAD:
         case KATANA_VALUE_MS:
         case KATANA_VALUE_S:
         case KATANA_VALUE_HZ:
         case KATANA_VALUE_KHZ:
         case KATANA_VALUE_TURN:
         case KATANA_VALUE_DPPX:
         case KATANA_VALUE_DPI:
         case KATANA_VALUE_DPCM:
         case KATANA_VALUE_VW:
         case KATANA_VALUE_VH:
         case KATANA_VALUE_VMIN:
         case KATANA_VALUE_VMAX:
         case KATANA_VALUE_FR:
            result.append(value->raw);
            break;
         default: return "!unsupported";
      }
   }
   return result;
}

//********************************************************************************************************************
// Katana predates CSS custom properties and rejects '--name' as a syntax error.  This lexical pre-pass rewrites each
// '--name' to the vendor-prefixed '-kt-cp-name', which Katana accepts as an ordinary identifier, so custom property
// declarations and var(--name)/env(--name) references survive parsing.  Note that an author property literally named
// '-kt-cp-...' will consequently be treated as a custom property.
//
// Comments, quoted strings and unquoted url() contents are copied verbatim.  A '--' is rewritten only when it starts a
// name: the preceding character must not be a name character (so '.btn--primary' and '1--2' are untouched) and the
// following character must be one (so '-->' is untouched).  CDO '<!--' is also left intact.  Selector names such as
// '.--x' are rewritten too, and css_name_matches() maps them back for matching.  The source is returned as-is,
// without allocation, when it contains no '--'.

static constexpr char glCSSCustomPrefix[] = "-kt-cp-";

static bool css_name_char(char C) noexcept
{
   return ((C >= 'a') and (C <= 'z')) or ((C >= 'A') and (C <= 'Z')) or ((C >= '0') and (C <= '9')) or
      (C IS '_') or (C IS '-') or (C IS '\\') or ((unsigned char)C >= 0x80);
}

static std::string_view css_rewrite_custom_names(std::string_view Source, std::string &Buffer)
{
   if (Source.find("--") IS std::string_view::npos) return Source;

   Buffer.clear();
   Buffer.reserve(Source.size() + 32);

   size_t i = 0;
   const size_t end = Source.size();
   while (i < end) {
      const char c = Source[i];

      if ((c IS '/') and (i + 1 < end) and (Source[i+1] IS '*')) { // Comment
         auto close = Source.find("*/", i + 2);
         close = (close IS std::string_view::npos) ? end : close + 2;
         Buffer.append(Source.substr(i, close - i));
         i = close;
      }
      else if ((c IS '"') or (c IS '\'')) { // Quoted string, honouring backslash escapes
         size_t j = i + 1;
         while (j < end) {
            if (Source[j] IS '\\') j += 2;
            else if (Source[j] IS c) { j++; break; }
            else if (Source[j] IS '\n') break; // Unterminated string; CSS ends it at the newline
            else j++;
         }
         if (j > end) j = end;
         Buffer.append(Source.substr(i, j - i));
         i = j;
      }
      else if (c IS '\\') { // Escape outside a string; copy the escaped character verbatim
         const size_t n = std::min<size_t>(2, end - i);
         Buffer.append(Source.substr(i, n));
         i += n;
      }
      else if (((c IS 'u') or (c IS 'U')) and (i + 4 <= end) and iequals(Source.substr(i, 4), "url(") and
            ((i IS 0) or not css_name_char(Source[i-1]))) {
         // Unquoted url() content is a single token and may legitimately contain '--'.
         size_t j = i + 4;
         while ((j < end) and (std::string_view(" \t\r\n").find(Source[j]) != std::string_view::npos)) j++;
         if ((j < end) and (Source[j] != '"') and (Source[j] != '\'')) {
            auto close = Source.find(')', j);
            close = (close IS std::string_view::npos) ? end : close + 1;
            Buffer.append(Source.substr(i, close - i));
            i = close;
         }
         else {
            Buffer.append(Source.substr(i, j - i));
            i = j;
         }
      }
      else if ((c IS '-') and (i + 2 < end) and (Source[i+1] IS '-') and css_name_char(Source[i+2]) and
            ((i IS 0) or ((not css_name_char(Source[i-1])) and (Source[i-1] != '!')))) {
         Buffer.append(glCSSCustomPrefix);
         i += 2;
      }
      else {
         Buffer.push_back(c);
         i++;
      }
   }

   return Buffer;
}

static bool is_css_custom_property(std::string_view Name) noexcept
{
   return Name.starts_with(glCSSCustomPrefix);
}

// Compares a document name with a selector identifier, reversing the pre-pass so that '.-kt-cp-x' matches '--x'.

static bool css_name_matches(std::string_view Name, std::string_view Selector) noexcept
{
   if (is_css_custom_property(Selector)) {
      return Name.starts_with("--") and (Name.substr(2) IS Selector.substr(sizeof(glCSSCustomPrefix) - 1));
   }
   return Name IS Selector;
}

//********************************************************************************************************************
// Match compounds right to left through child and descendant combinators. Root is the outermost SVG element.

struct CSSSelectorTarget {
   const XTag &tag;
   std::string_view classes;
};

static bool css_matches(const KatanaSelector *Selector, const CSSSelectorTarget &Target, const XTag *Root,
   size_t &Specificity, std::span<const CSSSelectorTarget> Ancestors)
{
   const auto &tag = Target.tag;
   Specificity = 0;
   for (auto sel = Selector; sel; sel = sel->tagHistory) {
      switch (sel->match) {
         case KatanaSelectorMatchTag:
            if (not sel->tag or sel->tag->prefix) return false; // Namespaced selectors are outside this subset.
            if (std::string_view(sel->tag->local) != "*") {
               if (std::string_view(sel->tag->local) != svg_local_name(tag)) return false;
               Specificity++;
            }
            break;
         case KatanaSelectorMatchId: {
            const auto id = tag.attrib("id");
            if (not id or not sel->data or not css_name_matches(*id, sel->data->value)) return false;
            Specificity += 0x10000;
            break;
         }
         case KatanaSelectorMatchClass: {
            if (Target.classes.empty() or not sel->data) return false;
            bool found = false;
            auto list = Target.classes;
            while (not list.empty()) {
               list = kt::font_traits::trim(list);
               auto end = list.find_first_of(" \t\r\n");
               if (css_name_matches(list.substr(0, end), sel->data->value)) found = true;
               if (end IS std::string_view::npos) break;
               list.remove_prefix(end + 1);
            }
            if (not found) return false;
            Specificity += 0x100;
            break;
         }
         case KatanaSelectorMatchPseudoClass:
            // Katana resolves the pseudo type lazily; compare the name directly rather than relying on that state.
            if (not sel->data or not sel->data->value or not iequals(std::string_view(sel->data->value), "root")) {
               return false;
            }
            if (&tag != Root) return false;
            Specificity += 0x100;
            break;
         default: return false;
      }
      if (sel->tagHistory and (sel->relation != KatanaSelectorRelationSubSelector)) {
         const bool child = sel->relation IS KatanaSelectorRelationChild;
         if ((not child) and (sel->relation != KatanaSelectorRelationDescendant)) return false;
         while (not Ancestors.empty()) {
            auto parent = Ancestors.back();
            Ancestors = Ancestors.first(Ancestors.size()-1);
            size_t score;
            if (css_matches(sel->tagHistory, parent, Root, score, Ancestors)) {
               Specificity += score;
               return true;
            }
            if (child) break;
         }
         return false;
      }
   }
   return true;
}

struct CSSDeclaration {
   std::string name;
   std::string value;
   size_t specificity;
   bool important;
};

//********************************************************************************************************************
// CSS custom properties.  Computed values are held as serialised text, keyed by their pre-pass name ('-kt-cp-x').  A
// property that is absent from the map is undefined.
//
// A reference to a property declared on the same tag is substituted directly.  A reference to an inherited or
// undefined property becomes a deferred reference (CP_REF_OPEN) carrying the declaring tag and the document value.
// Outside <use> instances these resolve to the document value, matching static substitution.  Inside an instance, a
// property declared outside the referenced content takes the instance's value instead, because the content inherits
// from the <use> element as a shadow tree does.  Values therefore keep their dependencies as deferred references.

struct CSSCustomValue {
   std::string value; // May contain deferred references
   int decl_id;       // XTag.ID of the declaring tag
   bool valid;        // False for the guaranteed-invalid value, e.g. a reference cycle or 'initial'
};

using CSSCustomProps = std::map<std::string, CSSCustomValue, std::less<>>;

// Called for each var() with the property name, the unsubstituted fallback (nullptr if none) and the output buffer.
// Returns false if the reference makes the value invalid at computed-value time.

using CSSVarRef = std::function<bool(std::string_view, const std::string_view *, std::string &)>;

static constexpr size_t glCSSMaxSubstitution = 65536; // Caps exponential growth, e.g. '--b: var(--a) var(--a)' chains

// Trims CSS white-space only.  The C0 characters of deferred references must survive.

static std::string_view css_trim(std::string_view Value) noexcept
{
   constexpr std::string_view ws(" \t\n\r\f");
   const auto start = Value.find_first_not_of(ws);
   if (start IS std::string_view::npos) return {};
   return Value.substr(start, Value.find_last_not_of(ws) - start + 1);
}

// Function is a three-letter name with its parenthesis, i.e. "var(" or "env(".

static bool css_is_call(std::string_view Text, size_t Pos, std::string_view Function) noexcept
{
   return (Pos + 4 <= Text.size()) and iequals(Text.substr(Pos, 4), Function) and
      ((Pos IS 0) or not css_name_char(Text[Pos-1]));
}

static bool css_is_var_call(std::string_view Text, size_t Pos) noexcept { return css_is_call(Text, Pos, "var("); }

// True if the value contains var() or env(), which make a declaration valid at parse time.

static bool css_has_substitution(std::string_view Text) noexcept
{
   for (auto pos = Text.find('('); pos != std::string_view::npos; pos = Text.find('(', pos + 1)) {
      if ((pos >= 3) and (css_is_call(Text, pos - 3, "var(") or css_is_call(Text, pos - 3, "env("))) return true;
   }
   return false;
}

static bool has_deferred_ref(std::string_view Value) noexcept
{
   return Value.find_first_of(std::string_view("\x01\x04", 2)) != std::string_view::npos;
}

// Returns the index just past a quoted string that starts at Pos.

static size_t css_skip_string(std::string_view Text, size_t Pos) noexcept
{
   const char quote = Text[Pos++];
   while (Pos < Text.size()) {
      if (Text[Pos] IS '\\') Pos += 2;
      else if (Text[Pos++] IS quote) return Pos;
   }
   return Text.size();
}

// Locates the arguments of the function call whose name starts at Pos.  Returns the index of the closing parenthesis,
// or npos if unbalanced; Comma receives the first top-level comma, or npos.

static size_t css_call_args(std::string_view Text, size_t Pos, size_t &Comma) noexcept
{
   size_t j = Pos + 4;
   int depth = 1;
   Comma = std::string_view::npos;
   while (j < Text.size()) {
      const char c = Text[j];
      if ((c IS '"') or (c IS '\'')) { j = css_skip_string(Text, j); continue; }
      if (c IS '(') depth++;
      else if (c IS ')') { if (--depth IS 0) return j; }
      else if ((c IS ',') and (depth IS 1) and (Comma IS std::string_view::npos)) Comma = j;
      j++;
   }
   return std::string_view::npos;
}

// Substitutes every var() in Text through Ref, appending the result to Output.  A fallback is only evaluated when it
// is used.  Returns false if the value is invalid at computed-value time.

static bool css_substitute_vars(std::string_view Text, const CSSVarRef &Ref, std::string &Output)
{
   size_t i = 0;
   while (i < Text.size()) {
      if ((Text[i] IS '"') or (Text[i] IS '\'')) {
         const auto end = css_skip_string(Text, i);
         Output.append(Text.substr(i, end - i));
         i = end;
      }
      else if (css_is_var_call(Text, i)) {
         size_t comma;
         const auto j = css_call_args(Text, i, comma);
         if (j IS std::string_view::npos) return false; // Unbalanced

         auto name = css_trim(Text.substr(i + 4, std::min(comma, j) - (i + 4)));
         if (not is_css_custom_property(name)) return false;

         std::string_view fallback;
         if (comma != std::string_view::npos) fallback = css_trim(Text.substr(comma + 1, j - comma - 1));
         if (not Ref(name, (comma != std::string_view::npos) ? &fallback : nullptr, Output)) return false;

         if (Output.size() > glCSSMaxSubstitution) return false;
         i = j + 1;
      }
      else Output.push_back(Text[i++]);
   }
   return true;
}

// Appends a deferred custom property reference.  An unusable fallback is omitted, which has the same effect as none.

static void css_append_cp_ref(std::string_view Name, int DeclID, const std::string *Value,
   const std::string_view *Fallback, const CSSVarRef &Ref, std::string &Output)
{
   Output.push_back(CP_REF_OPEN);
   Output.append(Name);
   Output.push_back(CP_REF_ID);
   Output.append(std::to_string(DeclID));
   if (Value) {
      Output.push_back(CP_REF_VALUE);
      Output.append(*Value);
   }
   if (Fallback) {
      std::string fallback;
      if (css_substitute_vars(*Fallback, Ref, fallback)) {
         Output.push_back(CP_REF_FALLBACK);
         Output.append(fallback);
      }
   }
   Output.push_back(CP_REF_CLOSE);
}

// A reference to a property declared on the current tag; Value is nullptr if it is guaranteed-invalid.  A value with
// deferred references may still fail to resolve, so it is wrapped in a reference that carries the fallback.

static bool css_ref_local(std::string_view Name, int TagID, const std::string *Value, const std::string_view *Fallback,
   const CSSVarRef &Ref, std::string &Output)
{
   if (Value) {
      if (Fallback and has_deferred_ref(*Value)) css_append_cp_ref(Name, TagID, Value, Fallback, Ref, Output);
      else Output.append(*Value);
      return true;
   }
   if (Fallback) return css_substitute_vars(*Fallback, Ref, Output);
   return false;
}

// A reference to an inherited or undefined property; Entry is nullptr if undefined.  Always deferred, because a <use>
// instance may supply a different value.

static bool css_ref_inherited(std::string_view Name, const CSSCustomValue *Entry, const std::string_view *Fallback,
   const CSSVarRef &Ref, std::string &Output)
{
   css_append_cp_ref(Name, Entry ? Entry->decl_id : 0, (Entry and Entry->valid) ? &Entry->value : nullptr, Fallback,
      Ref, Output);
   return true;
}

// Converts each env() in Text to a deferred parameter reference (PARAM_REF_OPEN), which the parameter pass resolves
// against <use> scopes, SetKey() and the query string.  env(--name) reads the parameter 'name'.  Any other env()
// name is an unknown environment variable, so its fallback is used.  Returns false if the value is invalid at
// computed-value time because a function call is malformed.  Unknown variables remain deferred until resolution.

static bool css_defer_env(std::string_view Text, std::string &Output)
{
   size_t i = 0;
   while (i < Text.size()) {
      if ((Text[i] IS '"') or (Text[i] IS '\'')) {
         const auto end = css_skip_string(Text, i);
         Output.append(Text.substr(i, end - i));
         i = end;
      }
      else if (css_is_call(Text, i, "env(")) {
         size_t comma;
         const auto close = css_call_args(Text, i, comma);
         if (close IS std::string_view::npos) return false;

         auto name = css_trim(Text.substr(i + 4, std::min(comma, close) - (i + 4)));
         std::string_view fallback;
         if (comma != std::string_view::npos) fallback = css_trim(Text.substr(comma + 1, close - comma - 1));

         // An empty name represents an unknown environment variable.  Keep it deferred so an unusable nested
         // fallback only invalidates the value when that fallback is selected.
         Output.push_back(PARAM_REF_OPEN);
         if (is_css_custom_property(name)) Output.append(name.substr(sizeof(glCSSCustomPrefix) - 1));
         if (comma != std::string_view::npos) {
            Output.push_back(PARAM_REF_FALLBACK);
            if (not css_defer_env(fallback, Output)) return false;
         }
         Output.push_back(PARAM_REF_CLOSE);

         i = close + 1;
      }
      else Output.push_back(Text[i++]);
   }
   return true;
}

// Computes the custom properties declared on a tag over the inherited values in Computed, following CSS Custom
// Properties Level 1: declarations are applied in cascade order, var() references resolve against the tag's own
// computed values, and every property in a reference cycle becomes guaranteed-invalid.  An invalid property does not
// inherit its parent value.  env() is deferred here so that a value that cannot be resolved can take a fallback.

static void css_compute_custom_props(const std::vector<CSSDeclaration> &Declarations, int TagID,
   CSSCustomProps &Computed)
{
   enum class STATE : uint8_t { PENDING, DONE, INVALID };
   struct Declared {
      std::string_view raw;
      STATE state;
      std::vector<std::string_view> dependencies;
      int index = -1, low_link = -1;
      bool on_stack = false;
   };
   std::map<std::string_view, Declared, std::less<>> declared;

   for (const auto &decl : Declarations) { // Sorted by priority; the last applicable declaration wins.
      if (not is_css_custom_property(decl.name)) continue;
      std::string_view value(decl.value);
      if (iequals(value, "inherit") or iequals(value, "unset")) declared.erase(decl.name);
      else if (iequals(value, "initial") or (value IS "!unsupported")) declared[decl.name] = { value, STATE::INVALID };
      else declared[decl.name] = { value, STATE::PENDING };
   }

   // Collect every dependency, including references in unused fallbacks, before substituting any values.
   for (auto &[name, entry] : declared) {
      CSSVarRef collect;
      collect = [&](std::string_view Name, const std::string_view *Fallback, std::string &Output) -> bool {
         if (declared.contains(Name)) entry.dependencies.push_back(Name);
         if (Fallback) css_substitute_vars(*Fallback, collect, Output);
         return true;
      };
      std::string ignored;
      css_substitute_vars(entry.raw, collect, ignored);
   }

   // Tarjan's algorithm marks every member of a strongly connected component as invalid.  Merely marking the
   // active recursion stack can miss members reached later through another fallback branch.
   int next_index = 0;
   std::vector<std::string_view> stack;
   std::function<void(std::string_view)> find_cycles = [&](std::string_view Name) {
      auto &entry = declared.find(Name)->second;
      entry.index = entry.low_link = next_index++;
      entry.on_stack = true;
      stack.push_back(Name);
      for (auto dependency : entry.dependencies) {
         auto &other = declared.find(dependency)->second;
         if (other.index IS -1) {
            find_cycles(dependency);
            entry.low_link = std::min(entry.low_link, other.low_link);
         }
         else if (other.on_stack) entry.low_link = std::min(entry.low_link, other.index);
      }

      if (entry.low_link != entry.index) return;
      std::vector<std::string_view> component;
      do {
         component.push_back(stack.back());
         declared.find(stack.back())->second.on_stack = false;
         stack.pop_back();
      } while (component.back() != Name);

      if ((component.size() > 1) or (std::ranges::find(entry.dependencies, Name) != entry.dependencies.end())) {
         for (auto member : component) declared.find(member)->second.state = STATE::INVALID;
      }
   };
   for (auto &[name, entry] : declared) {
      if (entry.index IS -1) find_cycles(name);
   }

   CSSVarRef ref;
   std::function<const std::string *(std::string_view)> resolve = [&](std::string_view Name) -> const std::string * {
      auto &entry = declared.find(Name)->second;
      auto &slot = Computed[std::string(Name)];
      if (entry.state IS STATE::DONE) return &slot.value;

      if (entry.state IS STATE::PENDING) {
         std::string result, deferred;
         if (css_substitute_vars(entry.raw, ref, result) and css_defer_env(result, deferred)) {
            entry.state = STATE::DONE;
            slot = { std::move(deferred), TagID, true };
            return &slot.value;
         }
      }

      entry.state = STATE::INVALID;
      slot = { std::string(), TagID, false };
      return nullptr;
   };

   ref = [&](std::string_view Name, const std::string_view *Fallback, std::string &Output) -> bool {
      if (declared.contains(Name)) return css_ref_local(Name, TagID, resolve(Name), Fallback, ref, Output);
      auto it = Computed.find(Name); // Inherited, so already computed
      return css_ref_inherited(Name, (it IS Computed.end()) ? nullptr : &it->second, Fallback, ref, Output);
   };

   for (auto &[name, entry] : declared) resolve(name);
}

//********************************************************************************************************************

struct CSSStyleSheet {
   KatanaOutput *output;
   bool generated;
};

static void collect_styles(extSVG *Self, objXML::TAGS &Tags, std::vector<CSSStyleSheet> &Sheets)
{
   for (auto &tag : Tags) {
      if (svg_tag_is(tag, SVF_style)) {
         const auto type = tag.attrib("type");
         if (not type or iequals(*type, "text/css")) {
            auto content = tag.getContent();
            std::string buffer;
            auto css = css_rewrite_custom_names(content, buffer);
            if (auto sheet = katana_parse(css.data(), css.size(), KatanaParserModeStylesheet)) {
               Sheets.push_back({sheet, Self and Self->GeneratedTags.contains(tag.ID)});
            }
         }
      }
      collect_styles(Self, tag.Children, Sheets);
   }
}

//********************************************************************************************************************

static void cascade_styles(extSVG *Self, objXML::TAGS &Tags, const std::vector<CSSStyleSheet> &Sheets,
   const XTag *Root, const CSSCustomProps &Inherited, std::vector<CSSSelectorTarget> &Ancestors)
{
   for (auto &tag : Tags) {
      if (not tag.isTag()) continue;

      // Match the document-scope class while retaining the authored template for parameter binding.
      std::string classes;
      if (not Sheets.empty()) {
         auto attribs = tag.Attribs | std::views::drop(1);
         auto attrib = std::ranges::find(attribs, "class", &XMLAttrib::Name);
         if (attrib != attribs.end()) {
            if (Self and is_xvg_avt(Self, tag, *attrib, size_t(attrib - tag.Attribs.begin()))) {
               if (auto value = eval_xvg_avt(Self, nullptr, *attrib, tag.LineNo)) classes = std::move(*value);
            }
            else classes = attrib->Value;
         }
      }
      CSSSelectorTarget target{tag, classes};
      std::vector<CSSDeclaration> declarations;
      auto append = [&](KatanaArray *Properties, size_t Specificity, bool Generated) {
         for (unsigned i=0; i < Properties->length; i++) {
            auto prop = (KatanaDeclaration *)Properties->data[i];
            auto value = css_values(prop->values);
            if (Generated and (css_has_substitution(value) or has_deferred_ref(value) or
                (value.find("param(") != std::string::npos))) continue;
            declarations.push_back({prop->property, std::move(value), Specificity, prop->important});
         }
      };

      for (const auto &[sheet, generated] : Sheets) {
         for (unsigned i=0; i < sheet->stylesheet->rules.length; i++) {
            auto rule = (KatanaRule *)sheet->stylesheet->rules.data[i];
            if (rule->type != KatanaRuleStyle) continue;
            auto style = (KatanaStyleRule *)rule;
            bool matched = false;
            size_t specificity = 0;
            for (unsigned j=0; j < style->selectors->length; j++) {
               size_t score;
               if (css_matches((KatanaSelector *)style->selectors->data[j], target, Root, score, Ancestors)) {
                  matched = true;
                  specificity = std::max(specificity, score);
               }
            }
            if (matched) append(style->declarations, specificity, generated);
         }
      }

      const bool generated = Self and Self->GeneratedTags.contains(tag.ID);
      std::string buffer;
      for (size_t i=1; i < tag.Attribs.size(); ) {
         if (not iequals(tag.Attribs[i].Name, "style")) { i++; continue; }
         auto value = std::move(tag.Attribs[i].Value);
         tag.Attribs.erase(tag.Attribs.begin() + i);
         auto source = css_rewrite_custom_names(value, buffer);
         if (auto css = katana_parse(source.data(), source.size(), KatanaParserModeDeclarationList)) {
            // Inline author specificity exceeds every supported selector.
            append(css->declarations, 0x1000000, generated);
            katana_destroy_output(css);
         }
      }

      std::stable_sort(declarations.begin(), declarations.end(), [](const auto &Left, const auto &Right) {
         if (Left.important != Right.important) return not Left.important;
         return Left.specificity < Right.specificity;
      });

      // The map is only copied when the tag declares custom properties.

      const CSSCustomProps *props = &Inherited;
      CSSCustomProps computed;
      if (std::ranges::any_of(declarations, [](const auto &D) { return is_css_custom_property(D.name); })) {
         computed = Inherited;
         css_compute_custom_props(declarations, tag.ID, computed);
         props = &computed;
         if (Self) Self->HasCustomProps = true;
      }

      if (Self and (not props->empty()) and svg_tag_is(tag, SVF_use)) { // Seeds the custom properties of its instances
         auto &use_props = Self->UseCustomProps[tag.ID];
         for (auto &[name, entry] : *props) use_props.push_back({ name, entry.value, entry.decl_id, entry.valid });
      }

      // Keep lower-priority declarations: a syntactically invalid later value must leave the earlier applicable value
      // intact.  Presentation attributes precede all author declarations, independent of their XML attribute order.
      //
      // A declaration containing var() or env() is valid at parse time, so it overrides every lower-priority value,
      // including the presentation attribute.  If its substitution fails it is invalid at computed-value time and the
      // property is unset, so the attribute is left absent.  env() becomes a deferred reference, and a reference
      // without a value or fallback likewise erases the attribute in the parameter pass.  Custom properties are never
      // emitted as attributes.

      size_t css_start = tag.Attribs.size();
      for (auto &declaration : declarations) {
         if (is_css_custom_property(declaration.name)) continue;
         if (css_has_substitution(declaration.value)) {
            for (size_t i=1; i < tag.Attribs.size(); ) { // Attribs[0] is the tag name
               if (tag.Attribs[i].Name IS declaration.name) {
                  if (i < css_start) --css_start;
                  tag.Attribs.erase(tag.Attribs.begin() + i);
               }
               else i++;
            }

            CSSVarRef ref = [&](std::string_view Name, const std::string_view *Fallback, std::string &Output) -> bool {
               auto it = props->find(Name);
               if ((it != props->end()) and (it->second.decl_id IS tag.ID)) {
                  return css_ref_local(Name, tag.ID, it->second.valid ? &it->second.value : nullptr, Fallback, ref,
                     Output);
               }
               return css_ref_inherited(Name, (it IS props->end()) ? nullptr : &it->second, Fallback, ref, Output);
            };

            std::string resolved, deferred;
            if (css_substitute_vars(declaration.value, ref, resolved) and css_defer_env(resolved, deferred)) {
               tag.Attribs.emplace_back(declaration.name, std::move(deferred));
            }
         }
         else tag.Attribs.emplace_back(declaration.name, std::move(declaration.value));
      }
      if (Self and Self->HasXvgNamespace) {
         if (generated) Self->XvgCssStart[tag.ID] = css_start;
         for (size_t a=css_start; not generated and (a < tag.Attribs.size()); ++a) {
            if (tag.Attribs[a].Value.find_first_of("{}") != std::string::npos) {
               Self->XvgCssStart[tag.ID] = css_start;
               break;
            }
         }
      }
      Ancestors.push_back(target);
      cascade_styles(Self, tag.Children, Sheets, Root, *props, Ancestors);
      Ancestors.pop_back();
   }
}

//********************************************************************************************************************

static void prepare_styles(extSVG *Self, objXML::TAGS &Tags)
{
   auto scan = [&](auto &Scan, const objXML::TAGS &Nodes) -> void {
      for (const auto &tag : Nodes) {
         if (auto name = tag.attrib("attributeName")) {
            const auto property = strhash(*name);
            if (paint_property(property) or (property IS SVF_class)) Self->TrackStyles = true;
            if ((property IS SVF_class) and Self->StyleSource.empty()) Self->StyleSource = Tags;
         }
         Scan(Scan, tag.Children);
      }
   };
   scan(scan, Tags);
   auto index = [&](auto &Index, objXML::TAGS &Nodes, int Parent) -> void {
      for (auto &tag : Nodes) {
         if (not tag.isTag()) continue;
         tag.ParentID = Parent;
         Self->StyleSources[tag.ID] = &tag;
         Index(Index, tag.Children, tag.ID);
      }
   };
   index(index, Self->StyleSource, 0);
   std::vector<CSSStyleSheet> sheets;
   collect_styles(Self, Tags, sheets);

   const XTag *root = nullptr;
   for (auto &tag : Tags) {
      if (tag.isTag() and svg_tag_is(tag, SVF_svg)) { root = &tag; break; }
   }
   std::vector<CSSSelectorTarget> ancestors;
   cascade_styles(Self, Tags, sheets, root, {}, ancestors);
   for (const auto &sheet : sheets) katana_destroy_output(sheet.output);
}

//********************************************************************************************************************

ERR svgState::proc_style(XTag &Tag)
{
   // Stylesheets have already been collected before any scene objects are created.
   return ERR::Okay;
}
