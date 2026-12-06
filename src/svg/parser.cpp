//********************************************************************************************************************

void svgState::proc_paint_server(const XTag &Tag) noexcept
{
   switch(svg_tag_hash(Tag)) {
      case SVF_contourGradient:   proc_contourgradient(Tag); break;
      case SVF_distalGradient:    proc_distalgradient(Tag); break;
      case SVF_radialGradient:    proc_radialgradient(Tag); break;
      case SVF_diamondGradient:   proc_diamondgradient(Tag); break;
      case SVF_conicGradient:     proc_conicgradient(Tag); break;
      case SVF_linearGradient:    proc_lineargradient(Tag); break;
      case SVF_meshgradient:      proc_meshgradient(Tag); break;
      case SVF_diffusionGradient: proc_diffusiongradient(Tag); break;
   }
}

//********************************************************************************************************************

static bool is_gradient_tag(const XTag &Tag)
{
   switch (svg_tag_hash(Tag)) {
      case SVF_contourGradient: case SVF_distalGradient: case SVF_radialGradient: case SVF_diamondGradient:
      case SVF_conicGradient: case SVF_linearGradient: case SVF_meshgradient: case SVF_diffusionGradient:
         return true;
      default: return false;
   }
}

static bool contains_gradient(const XTag &Group)
{
   for (const auto &child : Group.Children) {
      if (is_gradient_tag(child) or (svg_tag_is(child, SVF_g) and contains_gradient(child))) return true;
   }
   return false;
}

//********************************************************************************************************************
// Within a <use> parameter scope, a paint server whose subtree or href chain references parameters must be instantiated
// separately for each distinct set of values.  Returns the ID of the scoped instance, or an empty string if the
// document-scope definition can be used as-is.  Instances with equal values share one definition.

std::string svgState::scoped_paint_id(const XTag &Tag, const std::string &ID) noexcept
{
   // Other definitions, including patterns, retain their document values.

   if (not is_gradient_tag(Tag)) return {};

   auto deps = Self->ParamDeps.find(ID);
   if (deps IS Self->ParamDeps.end()) {
      kt::vector<std::string> names;
      std::vector<const XTag *> referenced = { &Tag };
      for (size_t i=0; i < referenced.size(); i++) {
         auto &tag = *referenced[i];
         collect_param_names(Self, tag, names);
         for (int a=1; a < std::ssize(tag.Attribs); a++) {
            auto hash = strhash(tag.Attribs[a].Name);
            if ((hash != SVF_href) and (hash != SVF_xlink_href)) continue;
            if (auto other = find_href_tag(Self, tag.Attribs[a].Value)) {
               if (std::ranges::find(referenced, other) IS referenced.end()) referenced.push_back(other);
            }
         }
      }
      std::sort(names.begin(), names.end());
      names.erase(std::unique(names.begin(), names.end()), names.end());
      deps = Self->ParamDeps.emplace(ID, std::move(names)).first;
   }

   if (deps->second.empty()) return std::string();

   std::string key;
   bool differs = false;
   for (auto &name : deps->second) {
      auto scoped = find_param(Self, m_param_scope, name);
      auto original = Self->ParsedParams.find(name);
      auto document = (original != Self->ParsedParams.end()) ? &original->second : nullptr;
      if ((scoped != document) and ((not scoped) or (not document) or (*scoped != *document))) differs = true;

      key.append(name).push_back('\x1f');
      if (scoped) key.append(*scoped);
      else key.push_back('\x1e');
      key.push_back('\x1d');
   }

   if (not differs) return std::string();
   return std::format("{}~p{:x}", ID, uint64_t(ankerl::unordered_dense::hash<std::string>{}(key)));
}

//********************************************************************************************************************
// If the value is a url() then the referenced paint server will be initialised if it has not been already.  Returns
// the effective paint value, which differs from the input if a parameter-scoped instance of the paint server is used.

std::string svgState::resolve_paint_server(const std::string &Value) noexcept
{
   if (not Value.starts_with("url(#")) return Value;

   auto end = Value.find(')', 5);
   if (end IS std::string::npos) return Value;

   std::string lookup(Value, 5, end - 5);
   auto tag = Self->IDs.find(lookup);
   if (tag IS Self->IDs.end()) return Value;

   if ((m_param_scope) and (not Self->ParamAttribs.empty())) {
      if (auto scoped_id = scoped_paint_id(*tag->second, lookup); not scoped_id.empty()) {
         if (Self->Scene->findDef(scoped_id, nullptr) != ERR::Okay) {
            XTag clone = *tag->second;
            auto paint_scope = param_values_only(*m_param_scope);
            rescope_params(Self, clone, &paint_scope);
            for (int a=1; a < std::ssize(clone.Attribs); a++) {
               if (clone.Attribs[a].Name IS "id") { clone.Attribs[a].Value = scoped_id; break; }
            }
            proc_paint_server(clone);
         }

         return "url(#" + scoped_id + Value.substr(end);
      }
   }

   if (Self->Scene->findDef(lookup, nullptr) != ERR::Okay) proc_paint_server(*tag->second);
   return Value;
}

//********************************************************************************************************************
// This function was created to manage inheritance for paint servers in the <defs> section.
//
// Use of 'inherit' is replaced with the actual state value at the time of the call.
// Use of 'currentColor' is also replaced to a deeper level, because it plays by different rules to inherit.

void svgState::process_inherit_refs(XTag &Tag) noexcept
{
   if (Self->TrackStyles and not svg_tag_is(Tag, SVF_meshgradient)) {
      Self->GradientParents[Tag.ID] = m_style_parent;
      return;
   }

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      if (iequals("inherit", Tag.Attribs[a].Value)) {
         switch (strhash(Tag.Attribs[a].Name)) {
            case SVF_stop_colour:
            case SVF_stop_color:
               Tag.Attribs[a].Value = m_stop_colour;
               break;
            case SVF_stop_opacity: Tag.Attribs[a].Value = std::to_string(m_stop_opacity); break;
         }
      }
      else if ((iequals("currentColor", Tag.Attribs[a].Value)) or (iequals("currentColour", Tag.Attribs[a].Value))) {
         Tag.Attribs[a].Value = m_colour;
      }
   }

   // Replace all use of currentColor in child tags

   std::function<void(kt::vector<XTag> &, const std::string &)> process_colour;

   process_colour = [&process_colour](kt::vector<XTag> &Tags, const std::string &Colour) {
      for (auto &scan : Tags) {
         if (!scan.isTag()) continue;
         for (int a=1; a < std::ssize(scan.Attribs); a++) {
            auto &value = scan.Attribs[a].Value;
            if ((iequals("currentColor", value)) or (iequals("currentColour", value))) {
               value = Colour;
            }
         }

         if (!scan.Children.empty()) process_colour(scan.Children, Colour);
      }
   };

   if (!Tag.Children.empty()) {
      process_colour(Tag.Children, m_colour);
   }
}

//********************************************************************************************************************
// Aspect ratios are case insensitive

static ARF parse_aspect_ratio(std::string_view Value)
{
   Value.remove_prefix(std::min(Value.find_first_not_of(" \t\r\n"), Value.size()));

   if (startswith("defer", Value)) {
      Value.remove_prefix(5);
      Value.remove_prefix(std::min(Value.find_first_not_of(" \t\r\n"), Value.size()));
   }

   if (iequals("none", Value)) return ARF::NONE;

   ARF flags = ARF::NIL;
   if (startswith("xMin", Value)) { flags |= ARF::X_MIN; Value.remove_prefix(4); }
   else if (startswith("xMid", Value)) { flags |= ARF::X_MID; Value.remove_prefix(4); }
   else if (startswith("xMax", Value)) { flags |= ARF::X_MAX; Value.remove_prefix(4); }

   if (startswith("yMin", Value)) { flags |= ARF::Y_MIN; Value.remove_prefix(4); }
   else if (startswith("yMid", Value)) { flags |= ARF::Y_MID; Value.remove_prefix(4); }
   else if (startswith("yMax", Value)) { flags |= ARF::Y_MAX; Value.remove_prefix(4); }

   Value.remove_prefix(std::min(Value.find_first_not_of(" \t\r\n"), Value.size()));

   if (startswith("meet", Value)) { flags |= ARF::MEET; }
   else if (startswith("slice", Value)) { flags |= ARF::SLICE; }

   if (flags IS ARF::NIL) return ARF::X_MID|ARF::Y_MID|ARF::MEET;
   if ((flags & (ARF::MEET|ARF::SLICE)) IS ARF::NIL) flags |= ARF::MEET; // Alignment without a fit mode implies 'meet'
   return flags;
}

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
// Collect supported text containers without letting metadata or animation children contribute characters.
// This is deliberately a content model, not a styled-run layout implementation.

ERR svgState::collect_text(XTag &Tag, objVectorText *Text) noexcept
{
   kt::Log log(__FUNCTION__);
   svgTextContent content;
   bool trailing_collapsible = false;
   bool tab_warning = false;
   XTag *single_path = nullptr;

   auto discard_tail = [&]() {
      if (trailing_collapsible and (not content.Text.empty())) {
         const auto offset = content.Text.size() - 1;
         content.Text.pop_back();

         for (auto it = content.Sources.rbegin(); it != content.Sources.rend(); ++it) {
            if ((it->Output != std::string::npos) and (it->Output < offset)) break;
            if (it->Output IS offset) it->Output = std::string::npos;
         }

         for (auto it = content.Paths.rbegin(); it != content.Paths.rend(); ++it) {
            if (it->End < offset) break;
            it->Begin = std::min(it->Begin, offset);
            it->End   = std::min(it->End, offset);
         }
      }
      trailing_collapsible = false;
   };

   auto visit = [&](auto &Visit, XTag &Element, const svgState &State) -> void {
      const auto css        = State.m_text_properties.find(SVF_white_space);
      const bool legacy     = css IS State.m_text_properties.end();
      const bool preserve   = legacy ? iequals(State.m_xml_space, "preserve") :
         (iequals(css->second, "pre") or iequals(css->second, "pre-wrap"));
      const bool hard_lines = (not legacy) and (preserve or iequals(css->second, "pre-line"));

      kt::vector<XTag> replacement_nodes;
      auto *children = &Element.Children;
      if (auto replacement = Element.attrib("content-value")) {
         XTag node(Element.ID, Element.LineNo);
         node.Attribs.emplace_back("", *replacement);
         replacement_nodes.push_back(std::move(node));
         children = &replacement_nodes;
      }

      for (auto &child : *children) {
         if ((child.Flags & XTF::COMMENT) != XTF::NIL) continue;

         if (not child.isTag()) {
            const auto &value = child.Attribs[0].Value;
            for (size_t i = 0; i < value.size();) {
               const auto start = i++;
               while ((i < value.size()) and ((uint8_t(value[i]) & 0xc0) IS 0x80)) ++i;

               const char c = value[start];
               const bool newline    = (c IS '\n') or (c IS '\r');
               const bool whitespace = newline or (c IS '\t') or (c IS ' ');

               // SVG 1.1 removes segment breaks.  XML normally normalises CRLF; if a CR survives, it must not
               // manufacture a second hard break.

               const bool discard = (newline and legacy and (not preserve)) or
                  ((c IS '\r') and (i < value.size()) and (value[i] IS '\n'));

               size_t output = std::string::npos;
               if (discard) {
                  // The character has no output offset
               }
               else if (newline and hard_lines) {
                  if (not preserve) discard_tail();
                  output = content.Text.size();
                  content.Text += '\n';
                  trailing_collapsible = false;
               }
               else if (whitespace and (not preserve)) {
                  if ((not content.Text.empty()) and (content.Text.back() != '\n') and (not trailing_collapsible)) {
                     output = content.Text.size();
                     content.Text += ' ';
                     trailing_collapsible = true;
                  }
                  else if (trailing_collapsible) output = content.Text.size() - 1;
               }
               else {
                  output = content.Text.size();
                  if (whitespace) {
                     content.Text += ' ';
                     if ((c IS '\t') and (not legacy) and (not tab_warning)) {
                        log.warning("Preserved CSS tab stops are unsupported; using one space.");
                        tab_warning = true;
                     }
                  }
                  else content.Text.append(value, start, i - start);
                  trailing_collapsible = false;
               }

               content.Sources.push_back({ Element.ID, child.ID, start, output });
            }
         }
         else {
            const auto hash = svg_tag_hash(child);
            if ((hash != SVF_textPath) and (hash != SVF_tspan) and (hash != SVF_a)) continue;
            if (not State.element_conditions_pass(child, hash)) continue;

            auto state = State;
            state.applyTag(child);
            const auto begin = content.Text.size();
            Visit(Visit, child, state);

            if (hash IS SVF_textPath) {
               content.Paths.push_back({ child.ID, begin, content.Text.size() });
               single_path = &child;
            }

            // Styles and positioning are retained in the XML but need a shared run layout interface.

            for (size_t a = 1; a < child.Attribs.size(); ++a) {
               auto name = std::string_view(child.Attribs[a].Name);
               if ((name IS "id") or (name IS "class") or (name IS "xml:space") or
                   (name IS "white-space") or (name IS "content-value") or
                   is_conditional_attrib(name)) continue;
               if ((hash IS SVF_textPath) and ((name IS "href") or (name IS "xlink:href") or
                   (name IS "method") or (name IS "spacing") or (name IS "startOffset") or
                   (name IS "transition") or (name IS "align") or (name IS "path"))) continue;
               log.warning("Text child '%s' requires styled-run layout; collecting content only.", child.name());
               break;
            }
         }
      }
   };

   if (auto replacement = Tag.attrib("content-value")) content.Text = *replacement;
   else {
      visit(visit, Tag, *this);
      discard_tail();
   }

   // The string attribute supplies a prefix independently of the element's collected content.

   std::string prefix;
   if (auto error = Text->getString(prefix); error != ERR::Okay) return error;

   if (not prefix.empty()) {
      for (auto &source : content.Sources) {
         if (source.Output != std::string::npos) source.Output += prefix.size();
      }

      for (auto &path : content.Paths) {
         path.Begin += prefix.size();
         path.End   += prefix.size();
      }

      content.Text.insert(0, prefix);
   }

   if (auto error = Text->setString(content.Text); error != ERR::Okay) return error;

   if ((content.Paths.size() IS 1) and (content.Paths.front().Begin IS 0) and
       (content.Paths.front().End IS content.Text.size())) {
      proc_guide_path(*single_path, Text);
   }
   else if (not content.Paths.empty()) {
      log.warning("Mixed text-path ranges require shared run layout; retaining ordered text and path ranges.");
   }

   Self->TextContent[Text->UID] = std::move(content);
   return ERR::Okay;
}

//********************************************************************************************************************

ERR svgState::apply_text_properties(objVectorText *Text) const noexcept
{
   if (auto error = Text->setFace(m_font_family); error != ERR::Okay) return error;
   if (auto error = Text->setFontSize(m_font_size); error != ERR::Okay) return error;
   if (auto error = Text->setWeight(m_font_weight ? m_font_weight : 400); error != ERR::Okay) return error;
   if (auto error = Text->setFontStyle(m_font_style.empty() ? "Regular" : m_font_style); error != ERR::Okay) {
      return error;
   }

   for (auto hash : { SVF_letter_spacing, SVF_word_spacing, SVF_line_height }) {
      Unit length(0);
      auto it = m_text_properties.find(hash);
      if ((it != m_text_properties.end()) and (it->second != "normal")) {
         auto multiple = kt::font_traits::parse_number(it->second);
         if ((hash IS SVF_line_height) and multiple) length = Unit(*multiple, FD_SCALED);
         else length = Unit(it->second);
      }
      auto error = hash IS SVF_line_height ? Text->setLineHeight(length) :
         (hash IS SVF_letter_spacing ? Text->setLetterSpacing(length) : Text->setWordSpacing(length));
      if (error != ERR::Okay) return error;
   }

   // Feature settings are applied through the font definition.  `normal` leaves VectorText's default features.

   if (auto features = m_text_properties.find(SVF_font_feature_settings);
       (features != m_text_properties.end()) and (features->second != "normal")) {
      if (auto error = Text->setMergeStyle("features=" + features->second); error != ERR::Okay) return error;
   }

   auto anchor = m_text_properties.find(SVF_text_anchor);
   const auto align = anchor IS m_text_properties.end() ? ALIGN::LEFT :
      (iequals(anchor->second, "middle") ? ALIGN::HORIZONTAL :
      (iequals(anchor->second, "end") ? ALIGN::RIGHT : ALIGN::LEFT));
   if (auto error = Text->setAlign(align); error != ERR::Okay) return error;

   VTXF flags;
   if (auto error = Text->getTextFlags(flags); error != ERR::Okay) return error;
   flags &= ~glDecorationMask;
   auto decoration = m_text_properties.find(SVF_text_decoration);
   if (decoration != m_text_properties.end()) {
      VTXF lines;
      if (not decoration_flags(decoration->second, lines)) return ERR::InvalidValue;
      flags |= lines;
   }

   if (m_font_kerning IS 0) flags |= VTXF::NO_KERNING;
   else flags &= ~VTXF::NO_KERNING;

   double inline_size   = 0;
   auto width           = m_text_properties.find(SVF_inline_size);
   auto whitespace      = m_text_properties.find(SVF_white_space);
   const bool no_wrap   = (whitespace != m_text_properties.end()) and iequals(whitespace->second, "pre");
   if ((not no_wrap) and (width != m_text_properties.end()) and (not iequals(width->second, "auto"))) {
      if (not text_length(width->second, m_font_size_px, m_root_font_size, false, inline_size)) {
         return ERR::InvalidValue;
      }
   }

   if (auto alignment = m_text_properties.find(SVF_text_align); alignment != m_text_properties.end()) {
      if ((inline_size > 0) and (align != ALIGN::LEFT)) {
         kt::Log log(__FUNCTION__);
         log.warning("Independent rectangular text-align with middle/end text-anchor requires row layout support.");
      }
      else if (iequals(alignment->second, "justify")) flags |= VTXF::JUSTIFY;
   }

   if (auto error = Text->setInlineSize(inline_size); error != ERR::Okay) return error;
   if (auto error = Text->setWrapMode(int(VTW::WORD)); error != ERR::Okay) return error;
   return Text->setTextFlags(flags);
}

//********************************************************************************************************************
// Apply current state values to a new vector as its defaults.  Used for applying state to child vectors.
// If you're adding more to this, matching code is needed in svgState::applyTag()

void svgState::applyStateToVector(objVector *Vector) const noexcept
{
   kt::Log log(__FUNCTION__);

   log.traceBranch("%s: Fill: %s, Stroke: %s, Font: %s %s",
      Vector->Class->ClassName.c_str(), m_fill.c_str(), m_stroke.c_str(), m_font_family.c_str(), m_font_size.c_str());

   if (!m_fill.empty())   Vector->setFill(m_fill);
   if (!m_stroke.empty()) Vector->setStroke(m_stroke);
   if (m_stroke_width)    Vector->setStrokeWidth(m_stroke_width);
   if (m_line_join != VLJ::NIL)  Vector->setLineJoin(m_line_join);
   if (m_inner_join != VIJ::NIL) Vector->setInnerJoin(m_inner_join);
   if (m_line_cap != VLC::NIL)   Vector->setLineCap(m_line_cap);
   if (m_paint_order != VPO::END) Vector->setPaintOrder(m_paint_order);
   else if (Vector->classID() IS CLASSID::VECTORTEXT) {
      // VectorText defaults to painting the stroke first; SVG's initial paint-order is normal.
      Vector->setPaintOrder(VPO::NORMAL);
   }

   if (!m_visibility.empty()) {
      if (iequals("visible", m_visibility))       Vector->setVisibility(VIS::VISIBLE);
      else if (iequals("hidden", m_visibility))   Vector->setVisibility(VIS::HIDDEN);
      else if (iequals("collapse", m_visibility)) Vector->setVisibility(VIS::COLLAPSE); // Same effect as hidden, kept for SVG compatibility
      else if (iequals("inherit", m_visibility))  Vector->setVisibility(VIS::INHERIT);
   }

   // NB: 'opacity' is not an inherited property.  It is applied only to the element that declares it, and the
   // renderer accounts for the opacity of any parent group.

   if (m_fill_opacity >= 0.0) Vector->setFillOpacity(m_fill_opacity);

   if (Vector->classID() != CLASSID::VECTORTEXT) {
      if (m_path_quality != RQ::AUTO) Vector->setPathQuality(m_path_quality);
   }
}

//********************************************************************************************************************

static unsigned animated_text_property(uint32_t Hash) noexcept
{
   switch (Hash) {
      case SVF_font_family: return 1;
      case SVF_font_size:   return 2;
      case SVF_font_style:  return 4;
      case SVF_font_weight: return 8;
      case SVF_text_anchor: return 16;
      default:              return 0;
   }
}

//********************************************************************************************************************
// Copy a tag's attributes to the current state.
// If you're adding more to this, matching code is needed in svgState::applyStateToVector()

void svgState::applyTag(const XTag &Tag, OBJECTID Target) noexcept
{
   kt::Log log(__FUNCTION__);

   log.traceBranch("Total Attributes: %d", int(std::ssize(Tag.Attribs)));

   const auto parent = *this;
   m_text_properties.erase(SVF_text_decoration); // Decoration propagation needs a future styled-run model.
   m_text_properties.erase(SVF_inline_size); // Not inherited

   if (auto space = Tag.attrib("xml:space")) {
      if (iequals(*space, "preserve") or iequals(*space, "default")) m_xml_space = *space;
      else log.warning("Unsupported xml:space value: %s", space->c_str());
   }

   std::vector<XMLAttrib> declarations;
   for (size_t a = 1; a < Tag.Attribs.size(); ++a) {
      const auto &attr = Tag.Attribs[a];
      const auto hash = strhash(attr.Name);
      if (hash IS SVF_paint_order) {
         if (iequals(attr.Value, "inherit")) m_paint_order = parent.m_paint_order;
         else if (auto order = parse_paint_order(attr.Value)) m_paint_order = *order;
         else if (!attr.Value.empty()) {
            log.warning("Invalid paint-order value '%s' at line %d", attr.Value.c_str(), Tag.LineNo);
         }
      }
      else if (hash IS SVF_font) {
         std::vector<XMLAttrib> expanded;
         bool valid = expand_text_font(attr.Value, expanded);
         auto candidate = *this;
         for (const auto &item : expanded) {
            if (candidate.resolve_text_property(strhash(item.Name), item.Value, parent) != ERR::Okay) valid = false;
         }
         if (valid) declarations.insert(declarations.end(), expanded.begin(), expanded.end());
         else log.warning("Invalid or unsupported font shorthand: %s", attr.Value.c_str());
      }
      else if (text_property_initial(hash)) declarations.push_back(attr);
   }
   unsigned overrides = 0;
   // Compute font-size first: spacing lengths use this element's final computed size regardless of source order.
   for (bool sizes : { true, false }) {
      for (const auto &attr : declarations) {
         auto hash = strhash(attr.Name);
         if ((hash IS SVF_font_size) != sizes) continue;
         if (auto error = resolve_text_property(hash, attr.Value, parent); error != ERR::Okay) {
            log.warning("Invalid or unsupported text property '%s': %s", attr.Name.c_str(), attr.Value.c_str());
         }
         else if (Target) {
            const auto value = kt::font_traits::trim(attr.Value);
            const auto property = animated_text_property(hash);
            if (iequals(value, "inherit") or iequals(value, "unset")) overrides &= ~property;
            else overrides |= property;
         }
      }
      if (sizes and not m_has_root_font_size and iequals(Tag.name(), "svg")) {
         m_root_font_size = m_font_size_px;
         m_has_root_font_size = true;
      }
   }

   if (Target) {
      const int parent_weight = parent.m_font_weight ? parent.m_font_weight : 400;
      if (overrides or (parent_weight != 400)) Self->TextCascade[Target] = { parent_weight, overrides };
      else Self->TextCascade.erase(Target);
   }

   if (Tag.Children.empty() and (not svg_tag_is(Tag, SVF_use))) {
      // If the tag has no children then few tags are worth saving to the state. E.g.
      // 'colour' is only required for the 'currentColour' value.
      for (int a=1; a < std::ssize(Tag.Attribs); a++) {
         auto &val = Tag.Attribs[a].Value;
         if (val.empty()) continue;

         switch (strhash(Tag.Attribs[a].Name)) {
            case SVF_colour:
            case SVF_color:
               if ("inherit" IS val) break;
               m_colour = val;
               break;
         }
      }
      return;
   }

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_colour:
         case SVF_color: // Affects 'currentColour'
            if ("inherit" IS val) break;
            m_colour = val;
            break;

         // Within a parameter scope, inherited paint server references must point to the scoped instance.

         case SVF_fill:
            if ("inherit" IS val);
            else if ("currentColour" IS val) m_fill = m_colour;
            else if ("currentColor" IS val) m_fill = m_colour;
            else if (m_param_scope) m_fill = resolve_paint_server(val);
            else m_fill = val;
            break;

         case SVF_stroke:
            if ("inherit" IS val);
            else if ("currentColour" IS val) m_stroke = m_colour;
            else if ("currentColor" IS val) m_stroke = m_colour;
            else if (m_param_scope) m_stroke = resolve_paint_server(val);
            else m_stroke = val;
            if (!m_stroke_width) m_stroke_width = 1;
            break;

         case SVF_stop_colour:
         case SVF_stop_color:
            m_stop_colour = val IS "inherit" ? parent.m_stop_colour : val;
            break;
         case SVF_visibility: m_visibility = val; break;

         case SVF_stroke_linejoin:
            switch(strhash(val)) {
               case SVF_miter:       m_line_join = VLJ::MITER; break;
               case SVF_round:       m_line_join = VLJ::ROUND; break;
               case SVF_bevel:       m_line_join = VLJ::BEVEL; break;
               case SVF_inherit:     m_line_join = VLJ::INHERIT; break;
               case SVF_miter_clip:  m_line_join = VLJ::MITER_SMART; break; // Special AGG only join type
               case SVF_miter_round: m_line_join = VLJ::MITER_ROUND; break; // Special AGG only join type
            }
            break;

         case SVF_stroke_innerjoin: // AGG ONLY
            switch(strhash(val)) {
               case SVF_miter:   m_inner_join = VIJ::MITER; break;
               case SVF_round:   m_inner_join = VIJ::ROUND; break;
               case SVF_bevel:   m_inner_join = VIJ::BEVEL; break;
               case SVF_inherit: m_inner_join = VIJ::INHERIT; break;
               case SVF_jag:     m_inner_join = VIJ::JAG; break;
            }
            break;

         case SVF_stroke_linecap:
            switch(strhash(val)) {
               case SVF_butt:    m_line_cap = VLC::BUTT; break;
               case SVF_square:  m_line_cap = VLC::SQUARE; break;
               case SVF_round:   m_line_cap = VLC::ROUND; break;
               case SVF_inherit: m_line_cap = VLC::INHERIT; break;
            }
            break;

         case SVF_stroke_width: svtonum(val, m_stroke_width); break;
         case SVF_fill_opacity: m_fill_opacity = std::clamp(svtonum<double>(val), 0.0, 1.0); break;
         case SVF_stop_opacity:
            m_stop_opacity = val IS "inherit" ? parent.m_stop_opacity : std::clamp(svtonum<double>(val), 0.0, 1.0);
            break;
         case SVF_shape_rendering: m_path_quality = shape_rendering_to_render_quality(val); break;
      }
   }
}

//********************************************************************************************************************
// Process all child elements that belong to the target Tag.

void svgState::process_children(XTag &Tag, OBJECTPTR Vector) noexcept
{
   objVector *sibling = nullptr;
   for (auto &child : Tag.Children) {
      if (child.isTag()) {
         process_tag(child, Tag, Vector, sibling);
      }
   }
}

//********************************************************************************************************************
// Process a restricted set of children for shape objects.

void svgState::process_shape_children(XTag &Tag, OBJECTPTR Vector) noexcept
{
   kt::Log log;

   for (auto &child : Tag.Children) {
      if (!child.isTag()) continue;

      const auto hash = svg_tag_hash(child);
      if (not element_conditions_pass(child, hash)) continue;

      switch(hash) {
         case SVF_animate:          proc_animate(child, Tag, Vector); break;
         case SVF_animateColour:
         case SVF_animateColor:     proc_animate_colour(child, Tag, Vector); break;
         case SVF_animateTransform: proc_animate_transform(child, Vector); break;
         case SVF_animateMotion:    proc_animate_motion(child, Vector); break;
         case SVF_set:              proc_set(child, Tag, Vector); break;
         case SVF_kotuku_guidePath: proc_guide_path(child, Vector); break;
         case SVF_param:            break; // Consumed by proc_image()
         case SVF_title:
         case SVF_desc:             break; // Metadata is not rendered text.

         case SVF_textPath:
         case SVF_tspan:
         case SVF_a:
            // Text is collected once, in document order, before initialisation.
            if (Vector->classID() IS CLASSID::VECTORTEXT) break;
            [[fallthrough]];

         default:
            log.warning("Failed to interpret vector child element <%s/> @ line %d", child.name(), child.LineNo);
            break;
      }
   }
}

//********************************************************************************************************************

void svgState::proc_pathtransition(XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);

   log.traceBranch("Tag: %d", Tag.ID);

   objVectorTransition *trans;
   if (!NewObject(CLASSID::VECTORTRANSITION, &trans)) {
      trans->setOwner(Self->Scene->UID); // All clips belong to the root page to prevent hierarchy issues.
      trans->setName("SVGTransition");

      std::string id;
      for (int a=1; a < std::ssize(Tag.Attribs); a++) {
         if (Tag.Attribs[a].Value.empty()) continue;

         switch(strhash(Tag.Attribs[a].Name)) {
            case SVF_id: id = Tag.Attribs[a].Value; break;
         }
      }

      if (!id.empty()) {
         auto stops = process_transition_stops(Self, Tag.Children);
         if (stops.size() >= 2) {
            trans->setStops(stops);

            if (!InitObject(trans)) {
               if (!Self->Cloning) Self->Scene->addDef(id, trans);
               track_object(Self, trans);
               return;
            }
         }
         else log.warning("At least two stops are required for <pathTransition> at line %d.", Tag.LineNo);
      }
      else log.warning("No id attribute specified in <pathTransition> at line %d.", Tag.LineNo);

      FreeResource(trans);
   }
}

//********************************************************************************************************************

void svgState::parse_definition_animation(const XTag &Tag, OBJECTPTR Target, uint32_t Attribute) noexcept
{
   const auto kind = svg_tag_hash(Tag);
   if ((kind != SVF_animate) and (kind != SVF_set)) return;
   const auto name = Tag.attrib("attributeName");
   if ((not name) or (strhash(*name) != Attribute) or (not element_conditions_pass(Tag, kind))) return;
   if (Tag.attrib("href") or Tag.attrib("xlink:href")) return;

   anim_definition anim(Self, Target->UID);
   for (auto &attr : Tag.Attribs | std::views::drop(1)) {
      if (not attr.Value.empty()) set_anim_property(anim, Tag, strhash(attr.Name), attr.Value);
   }

   if (Attribute IS SVF_spreadMethod) anim.base = ((objGradient *)Target)->SpreadMethod;
   else if (Attribute IS SVF_clipPathUnits) anim.base = ((objVectorClip *)Target)->Units;
   else {
      auto effect = (objFilterEffect *)Target;
      if ((effect->SourceType IS VSF::REFERENCE) and effect->Input) anim.base = effect->Input->UID;
      else anim.base = effect->SourceType;
   }

   if ((kind IS SVF_set) or anim.values.empty()) {
      if (anim.to.empty()) return;
      if (kind IS SVF_set) anim.values = { anim.to };
      else anim.values = { anim.from, anim.to };
   }

   anim.samples.reserve(anim.values.size());
   for (const auto &value : anim.values) {
      auto &sample = anim.samples.emplace_back();
      if (Attribute IS SVF_spreadMethod) {
         if (auto spread = gradient_spread(value)) sample.emplace<VSPREAD>(*spread);
      }
      else if (Attribute IS SVF_clipPathUnits) {
         if (iequals(value, "userSpaceOnUse")) sample.emplace<VUNIT>(VUNIT::USERSPACE);
         else if (iequals(value, "objectBoundingBox")) sample.emplace<VUNIT>(VUNIT::BOUNDING_BOX);
      }
      else {
         const auto type = standard_filter_input(value);
         if (type != VSF::REFERENCE) sample.emplace<VSF>(type);
         else if (auto it = Self->Effects.find(value); it != Self->Effects.end()) {
            sample.emplace<OBJECTID>(it->second->UID);
         }
      }

      if (std::holds_alternative<std::monostate>(sample) and (not value.empty())) return;
   }
   Self->Animations.emplace_back(std::move(anim));
}

//********************************************************************************************************************

void svgState::proc_clippath(XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);

   log.traceBranch("Tag: %d", Tag.ID);

   std::string id, transform, units;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &value = Tag.Attribs[a].Value;
      if (value.empty()) continue;

      if (is_conditional_attrib(Tag.Attribs[a].Name)) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_id:            id        = value; break;
         case SVF_transform:     transform = value; break;
         case SVF_clipPathUnits: units     = value; break;
         case SVF_externalResourcesRequired: break; // Deprecated SVG attribute
         default:
            log.warning("<clipPath> attribute '%s' unrecognised @ line %d", Tag.Attribs[a].Name.c_str(), Tag.LineNo);
            break;
      }
   }

   if (id.empty()) {
      // Declaring a clipPath without an id is poor form, but it is valid SVG and likely that at least
      // one child object will specify an id in this case.
      static int clip_id = 1;
      id = "auto_clippath_" + std::to_string(clip_id++);
   }

   // A clip-path with an ID can only be added once (important when a clip-path is repeatedly referenced)

   if (Self->Scene->findDef(id, nullptr) != ERR::Okay) {
      objVectorClip *clip;
      if (!NewObject(CLASSID::VECTORCLIP, &clip)) {
         clip->setOwner(Self->Scene->UID);
         clip->setName("SVGClip");
         clip->setFlags(VCLF::VIEWPORT_RELATIVE);
         clip->setSID(id);

         if (not transform.empty()) parse_transform((objVector *)clip, transform, MTAG_SVG_TRANSFORM);

         if (not units.empty()) {
            if (iequals("userSpaceOnUse", units)) clip->setUnits(VUNIT::USERSPACE);
            else if (iequals("objectBoundingBox", units)) clip->setUnits(VUNIT::BOUNDING_BOX);
         }

         if (!InitObject(clip)) {
            svgState state(Self);
            state.m_processing_definition = true;

            // Valid child elements for clip-path are:
            // Shapes:   circle, ellipse, line, path, polygon, polyline, rect, text, ...
            // Commands: use, animate

            objVectorViewport *vp;
            clip->getViewport(vp);
            objVector *sibling = nullptr;
            for (auto &child : Tag.Children) {
               if (not child.isTag()) continue;
               const auto attribute = child.attrib("attributeName");
               if (attribute and (*attribute IS "clipPathUnits") and
                   (svg_tag_is(child, SVF_animate) or svg_tag_is(child, SVF_set))) {
                  state.parse_definition_animation(child, clip, SVF_clipPathUnits);
               }
               else state.process_tag(child, Tag, vp, sibling);
            }

            Self->Scene->addDef(id, clip);
            track_object(Self, clip);
         }
         else FreeResource(clip);
      }
   }
}

//********************************************************************************************************************
// NB: This implementation of mask support uses VectorClip.  An alternative would be to use VectorFilter.
//
// SVG masks are luminance masks by default (as opposed to masking on a per-channel RGBA basis).
//
// The formula used to get the luminance out of a given RGB value is: .2126R + .7152G + .0722B

void svgState::proc_mask(XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);

   log.traceBranch("Tag: %d", Tag.ID);

   std::string id, transform;
   auto units = VUNIT::USERSPACE;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &value = Tag.Attribs[a].Value;
      if (value.empty()) continue;

      if (is_conditional_attrib(Tag.Attribs[a].Name)) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_id:        id = value; break;
         case SVF_transform: transform = value; break;
         case SVF_maskUnits:
            if (iequals("userSpaceOnUse", value)) units = VUNIT::USERSPACE;
            else if (iequals("objectBoundingBox", value)) units = VUNIT::BOUNDING_BOX;
            break;
         case SVF_maskContentUnits: // TODO
            break;
         case SVF_externalResourcesRequired: // Deprecated SVG attribute
            break;
         case SVF_color_interpolation:
            break;
         case SVF_filter:
            break;
         case SVF_x:
         case SVF_y:
         case SVF_width:
         case SVF_height:
            break;
         default:
            log.warning("<mask> attribute '%s' unrecognised @ line %d", Tag.Attribs[a].Name.c_str(), Tag.LineNo);
            break;
      }
   }

   if (id.empty()) {
      static int clip_id = 1;
      id = "auto_mask_" + std::to_string(clip_id++);
   }

   // A clip-path with an ID can only be added once (important when a clip-path is repeatedly referenced)

   if (!Self->Scene->findDef(id, nullptr)) return;

   objVectorClip *clip;
   if (!NewObject(CLASSID::VECTORCLIP, &clip)) {
      clip->setOwner(Self->Scene->UID);
      clip->setName("SVGMask");
      clip->setFlags(VCLF::APPLY_FILLS|VCLF::APPLY_STROKES|VCLF::VIEWPORT_RELATIVE);
      clip->setUnits(units);
      clip->setSID(id);

      if (!transform.empty()) parse_transform((objVector *)clip, transform, MTAG_SVG_TRANSFORM);

      if (!InitObject(clip)) {
         svgState state(Self);
         state.m_processing_definition = true;
         objVectorViewport *vp;
         clip->getViewport(vp);
         state.process_children(Tag, vp);

         Self->Scene->addDef(id, clip);
         track_object(Self, clip);
      }
      else FreeResource(clip);
   }
}

//********************************************************************************************************************
// Applies color-interpolation-filters on a filter primitive, which overrides the filter's value for that primitive.
// The property's initial value, auto, is linearRGB.  An absent or inherited value uses the filter's.

static void apply_primitive_colour_space(objFilterEffect *Effect, const XTag &Tag) noexcept
{
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      if (not iequals(Tag.Attribs[a].Name, "color-interpolation-filters")) continue;
      const auto value = kt::font_traits::trim(std::string_view(Tag.Attribs[a].Value));
      if (iequals(value, "sRGB")) Effect->setColourSpace(VCS::SRGB);
      else if ((iequals(value, "linearRGB")) or (iequals(value, "auto"))) Effect->setColourSpace(VCS::LINEAR_RGB);
      else if (iequals(value, "inherit")) Effect->setColourSpace(VCS::INHERIT);
   }
}

static void parse_filter_resampling(extSVG *Self, const XTag &Tag, auto *Effect)
{
   if (const auto value = find_kotuku_attrib(Self, Tag, "resampleMethod")) {
      int method = 0;
      if (read_integer_value(*value, method) and (method >= int(VSM::AUTO)) and (method <= int(VSM::BLACKMAN))) {
         Effect->setResampleMethod(VSM(method));
      }
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_blur(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objBlurFX *fx;

   if (NewObject(CLASSID::BLURFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   std::string result_name;
   auto edge_mode = FEM::TRANSPARENT;
   bool mirror_edge = false;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      const auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      const std::string_view name(Tag.Attribs[a].Name);
      switch (strhash(name)) {
         case SVF_stdDeviation: { // Y is optional, if not set then it is equivalent to X.
            double x = -1, y = -1;
            read_numseq(val, { &x, &y });
            if ((x) and (y IS -1)) y = x;
            if (x > 0) fx->setSX(x);
            if (y > 0) fx->setSY(y);
            break;
         }

         case SVF_edgeMode:
            if (iequals("duplicate", val)) edge_mode = FEM::CLAMP;
            else if (iequals("wrap", val)) edge_mode = FEM::REPEAT;
            else if (iequals("none", val)) edge_mode = FEM::TRANSPARENT;
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;

         default: {
            const auto local = kotuku_attrib(Self, Tag, name);
            if ((local IS "edgeMode") and iequals("mirror", val)) mirror_edge = true;
            else if (local IS "outputMode") {
               if (iequals("height", val)) fx->setOutputMode(FOM::HEIGHT);
               else if (iequals("native", val)) fx->setOutputMode(FOM::NATIVE);
            }
            break;
         }
      }
   }

   fx->setEdgeMode(mirror_edge ? FEM::MIRROR : edge_mode);
   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_offset(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objOffsetFX *fx;

   if (NewObject(CLASSID::OFFSETFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_dx:     fx->setXOffset(svtonum<double>(val)); break;
         case SVF_dy:     fx->setYOffset(svtonum<double>(val)); break;
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
      }
   }

   parse_filter_resampling(Self, Tag, fx);
   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// feTile repeats the primitive subregion of its input across its own subregion, which defaults to the filter region.
// Kōtuku extension attributes select an explicit tile rectangle, lattice origin, mirrored repetition and resampling.

ERR svgState::parse_fe_tile(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objTileFX *fx;

   if (NewObject(CLASSID::TILEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto report = [&](std::string_view Name, const std::string &Value, ERR Error) {
      if (Error != ERR::Okay) log.warning("Invalid feTile %.*s value '%s'.", int(Name.size()), Name.data(),
         Value.c_str());
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;

         default: {
            const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            if (local IS "tileX") report(local, val, fx->setTileX(SVGUnit(val)));
            else if (local IS "tileY") report(local, val, fx->setTileY(SVGUnit(val)));
            else if (local IS "tileWidth") report(local, val, fx->setTileWidth(SVGUnit(val)));
            else if (local IS "tileHeight") report(local, val, fx->setTileHeight(SVGUnit(val)));
            else if (local IS "originX") report(local, val, fx->setOriginX(SVGUnit(val)));
            else if (local IS "originY") report(local, val, fx->setOriginY(SVGUnit(val)));
            else if (local IS "repeatMode") {
               if (iequals("mirror", val)) fx->setRepeatMode(FEM::MIRROR);
               else if (iequals("repeat", val)) fx->setRepeatMode(FEM::REPEAT);
               else log.warning("Unsupported feTile repeatMode '%s'.", val.c_str());
            }
            break;
         }
      }
   }

   parse_filter_resampling(Self, Tag, fx);
   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_merge(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objMergeFX *fx;

   if (NewObject(CLASSID::MERGEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }
   }

   std::vector<MergeLayer> layers;
   for (auto &child : Tag.Children) {
      if (svg_tag_hash(child) != SVF_feMergeNode) {
         log.warning("Unrecognised feMerge child node '%s'", child.name());
         continue;
      }

      MergeLayer layer { VSF::GRAPHIC, 0, 1.0, 1 };
      if (const auto opacity = find_kotuku_attrib(Self, child, "opacity")) {
         const auto number = kt::font_traits::parse_number(*opacity);
         if ((not number) or (*number < 0) or (*number > 1)) {
            FreeResource(fx);
            return log.warning(ERR::InvalidValue);
         }

         layer.Opacity = *number;
      }

      if (const auto enabled = find_kotuku_attrib(Self, child, "enabled")) {
         if (*enabled IS "false") layer.Enabled = 0;
         else if (*enabled != "true") {
            FreeResource(fx);
            return log.warning(ERR::InvalidValue);
         }
      }

      if (const auto source = find_kotuku_attrib(Self, child, "source"); source and (*source IS "none")) {
         layer.SourceType = VSF::NONE;
      }
      else if (not child.attrib("in")) {
         if (fx->Prev) {
            layer.SourceType = VSF::REFERENCE;
            layer.EffectID = fx->Prev->UID;
         }
      }
      else for (int a = 1; a < std::ssize(child.Attribs); a++) {
         const auto &attr = child.Attribs[a];
         if (not iequals("in", attr.Name)) continue;

         switch (strhash(attr.Value)) {
            case SVF_SourceGraphic:   layer.SourceType = VSF::GRAPHIC; break;
            case SVF_SourceAlpha:     layer.SourceType = VSF::ALPHA; break;
            case SVF_BackgroundImage: layer.SourceType = VSF::BKGD; break;
            case SVF_BackgroundAlpha: layer.SourceType = VSF::BKGD_ALPHA; break;
            case SVF_FillPaint:       layer.SourceType = VSF::FILL; break;
            case SVF_StrokePaint:     layer.SourceType = VSF::STROKE; break;
            default: {
               auto ref = attr.Value.c_str();
               while ((*ref) and (*ref <= 0x20)) ref++;
               layer.SourceType = VSF::REFERENCE;
               if (auto effect = Self->Effects.find(ref); effect != Self->Effects.end()) {
                  layer.EffectID = effect->second->UID;
               }
               else log.warning("Invalid 'in' reference '%s'", ref);
               break;
            }
         }

         break;
      }
      layers.push_back(layer);
   }

   auto error = fx->setLayers(layers);
   if (error IS ERR::DoesNotExist) {
      // Keep unresolved SVG inputs in the graph so the planner rejects the filter before running any effects.
      std::vector<MergeSource> sources;
      sources.reserve(layers.size());
      for (const auto &layer : layers) {
         if ((not layer.Enabled) or (layer.Opacity IS 0)) sources.emplace_back(VSF::NONE);
         else sources.emplace_back(layer.SourceType,
            layer.EffectID ? (objFilterEffect *)GetObjectPtr(layer.EffectID) : nullptr);
      }
      error = fx->setSourceList(sources);
   }

   if (error != ERR::Okay) {
      FreeResource(fx);
      return log.warning(error);
   }

   apply_primitive_colour_space(fx, Tag);

   if (!fx->init()) {
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return log.warning(ERR::Init);
   }
}

//********************************************************************************************************************

#define CM_SIZE 20

static const std::array<double,20> glProtanopia = { 0.567,0.433,0,0,0, 0.558,0.442,0,0,0, 0,0.242,0.758,0,0, 0,0,0,1,0 };
static const std::array<double,20> glProtanomaly = { 0.817,0.183,0,0,0, 0.333,0.667,0,0,0, 0,0.125,0.875,0,0, 0,0,0,1,0 };
static const std::array<double,20> glDeuteranopia = { 0.625,0.375,0,0,0, 0.7,0.3,0,0,0, 0,0.3,0.7,0,0, 0,0,0,1,0 };
static const std::array<double,20> glDeuteranomaly = { 0.8,0.2,0,0,0, 0.258,0.742,0,0,0, 0,0.142,0.858,0,0, 0,0,0,1,0 };
static const std::array<double,20> glTritanopia = { 0.95,0.05,0,0,0, 0,0.433,0.567,0,0, 0,0.475,0.525,0,0, 0,0,0,1,0 };
static const std::array<double,20> glTritanomaly = { 0.967,0.033,0,0,0, 0,0.733,0.267,0,0, 0,0.183,0.817,0,0, 0,0,0,1,0 };
static const std::array<double,20> glAchromatopsia = { 0.299,0.587,0.114,0,0, 0.299,0.587,0.114,0,0, 0.299,0.587,0.114,0,0, 0,0,0,1,0 };
static const std::array<double,20> glAchromatomaly = { 0.618,0.320,0.062,0,0, 0.163,0.775,0.062,0,0, 0.163,0.320,0.516,0,0, 0,0,0,1,0 };

ERR svgState::parse_fe_colour_matrix(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objColourFX *fx;

   if (NewObject(CLASSID::COLOURFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);
   fx->setMode(CM::MATRIX); // SVG's default type.  Without values the matrix is the identity.

   const auto extension_type = find_kotuku_attrib(Self, Tag, "type");
   const auto extension_values = find_kotuku_attrib(Self, Tag, "values");
   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      const auto &name = Tag.Attribs[a].Name;
      const auto local = kotuku_attrib(Self, Tag, name);
      if (val.empty() and (local != "values")) continue;
      if (extension_type and (name IS "type")) continue;
      if (extension_values and (name IS "values")) continue;

      const auto hash = ((local IS "type") or (local IS "values")) ? strhash(local) : strhash(name);
      switch (hash) {
         case SVF_type: {
            const std::array<double, 20> *m = nullptr;
            CM mode = CM::NIL;
            switch(strhash(val)) {
               case SVF_none:          mode = CM::NONE; break;
               case SVF_matrix:        mode = CM::MATRIX; break;
               case SVF_saturate:      mode = CM::SATURATE; break;
               case SVF_hueRotate:     mode = CM::HUE_ROTATE; break;
               case SVF_luminanceToAlpha: mode = CM::LUMINANCE_ALPHA; break;
               // These are special modes that are not included by SVG
               case SVF_contrast:      mode = CM::CONTRAST; break;
               case SVF_brightness:    mode = CM::BRIGHTNESS; break;
               case SVF_hue:           mode = CM::HUE; break;
               case SVF_colourise:     mode = CM::COLOURISE; break;
               case SVF_desaturate:    mode = CM::DESATURATE; break;
               // Colour blindness modes
               case SVF_protanopia:    mode = CM::MATRIX; m = &glProtanopia; break;
               case SVF_protanomaly:   mode = CM::MATRIX; m = &glProtanomaly; break;
               case SVF_deuteranopia:  mode = CM::MATRIX; m = &glDeuteranopia; break;
               case SVF_deuteranomaly: mode = CM::MATRIX; m = &glDeuteranomaly; break;
               case SVF_tritanopia:    mode = CM::MATRIX; m = &glTritanopia; break;
               case SVF_tritanomaly:   mode = CM::MATRIX; m = &glTritanomaly; break;
               case SVF_achromatopsia: mode = CM::MATRIX; m = &glAchromatopsia; break;
               case SVF_achromatomaly: mode = CM::MATRIX; m = &glAchromatomaly; break;

               default:
                  log.warning("Unrecognised colour matrix type '%s'", val.c_str());
                  FreeResource(fx);
                  return ERR::InvalidValue;
            }

            fx->setMode(mode);
            if ((mode IS CM::MATRIX) and (m)) fx->setValues(*m);
            break;
         }

         case SVF_values: {
            auto m = read_array<double>(val, CM_SIZE);
            fx->setValues(m);
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
      }
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_convolve_matrix(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objConvolveFX *fx;

   if (NewObject(CLASSID::CONVOLVEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto fail = [fx](ERR Error) {
      FreeResource(fx);
      return Error;
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_order: {
            int ox = 0, oy = 0;
            if (!read_positive_integer_pair(val, ox, oy)) return fail(ERR::InvalidValue);
            if (fx->setMatrixColumns(ox) != ERR::Okay) return fail(ERR::InvalidValue);
            if (fx->setMatrixRows(oy) != ERR::Okay) return fail(ERR::InvalidValue);
            break;
         }

         case SVF_kernelMatrix: {
            constexpr int max_matrix_dim = 9; // Matches ConvolveFX's internal matrix limit.
            auto matrix = read_array<double>(val, (max_matrix_dim * max_matrix_dim) + 1);
            if (fx->setMatrix(matrix) != ERR::Okay) return fail(ERR::InvalidValue);
            break;
         }

         case SVF_divisor: {
            double divisor = 0;
            read_numseq(val, { &divisor });
            if (fx->setDivisor(divisor) != ERR::Okay) return fail(ERR::InvalidValue);
            break;
         }

         case SVF_bias: {
            double bias = 0;
            read_numseq(val, { &bias });
            fx->setBias(bias);
            break;
         }

         case SVF_targetX: {
            int target_x = 0;
            if (!read_integer_value(val, target_x)) return fail(ERR::InvalidValue);
            if (fx->setTargetX(target_x) != ERR::Okay) return fail(ERR::InvalidValue);
            break;
         }

         case SVF_targetY: {
            int target_y = 0;
            if (!read_integer_value(val, target_y)) return fail(ERR::InvalidValue);
            if (fx->setTargetY(target_y) != ERR::Okay) return fail(ERR::InvalidValue);
            break;
         }

         case SVF_edgeMode:
            if (iequals("duplicate", val)) fx->setEdgeMode(EM::DUPLICATE);
            else if (iequals("wrap", val)) fx->setEdgeMode(EM::WRAP);
            else if (iequals("none", val)) fx->setEdgeMode(EM::NONE);
            break;

         case SVF_kernelUnitLength: {
            double kx = 1.0, ky = 1.0;
            if (!read_positive_number_pair(val, kx, ky)) return fail(ERR::InvalidValue);
            if (fx->setUnitX(kx) != ERR::Okay) return fail(ERR::InvalidValue);
            if (fx->setUnitY(ky) != ERR::Okay) return fail(ERR::InvalidValue);
            break;
         }

         // The modifications will apply to R,G,B only when preserveAlpha is true.
         case SVF_preserveAlpha:
            fx->setPreserveAlpha(iequals("true", val) or (std::string_view("1") IS val));
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
         default: {
            const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            if ((local IS "kernelUnitX") or (local IS "kernelUnitY")) {
               const auto unit = kt::font_traits::parse_number(val);
               if ((not unit) or (not std::isfinite(*unit))) return fail(ERR::InvalidValue);
               const auto error = (local IS "kernelUnitX") ? fx->setUnitX(*unit) : fx->setUnitY(*unit);
               if (error != ERR::Okay) return fail(error);
            }
            break;
         }
      }
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Reads a xvg:normalConvention value.  Auto is accepted only where the effect supports it (DisplacementFX).

static std::optional<NMC> read_normal_convention(std::string_view Value, bool AllowAuto) noexcept
{
   Value = kt::font_traits::trim(Value);
   if (iequals(Value, "y-down")) return NMC::Y_DOWN;
   else if (iequals(Value, "y-up")) return NMC::Y_UP;
   else if ((AllowAuto) and (iequals(Value, "auto"))) return NMC::AUTO;
   return std::nullopt;
}

//********************************************************************************************************************
// Reads the short or full channel names used by scalar maps.

static std::optional<MCH> read_map_channel(std::string_view Value) noexcept
{
   Value = kt::font_traits::trim(Value);
   if (iequals(Value, "R") or iequals(Value, "red")) return MCH::RED;
   else if (iequals(Value, "G") or iequals(Value, "green")) return MCH::GREEN;
   else if (iequals(Value, "B") or iequals(Value, "blue")) return MCH::BLUE;
   else if (iequals(Value, "A") or iequals(Value, "alpha")) return MCH::ALPHA;
   else if (iequals(Value, "luminance")) return MCH::LUMINANCE;
   return std::nullopt;
}

//********************************************************************************************************************
// Reads the space-separated feature names of a xvg:features attribute.  Unknown names are skipped with a warning.

static LFX read_lighting_features(std::string_view Value) noexcept
{
   kt::Log log(__FUNCTION__);

   static const std::pair<std::string_view, LFX> names[] = {
      { "all", LFX::ALL }, { "none", LFX::NIL }, { "dequantise", LFX::DEQUANTISE }, { "sharpen", LFX::SHARPEN },
      { "cavity", LFX::CAVITY }, { "detail", LFX::DETAIL }, { "shadows", LFX::SHADOWS },
      { "specular-aa", LFX::SPECULAR_AA }, { "dequantise-wide", LFX::DEQUANTISE_WIDE },
      { "local-shadows", LFX::LOCAL_SHADOWS }
   };

   auto result = LFX::NIL;
   size_t pos = 0;
   while (pos < Value.size()) {
      while ((pos < Value.size()) and (Value[pos] <= 0x20)) pos++;
      auto end = pos;
      while ((end < Value.size()) and (Value[end] > 0x20)) end++;
      if (end IS pos) break;

      const auto word = Value.substr(pos, end - pos);
      bool known = false;
      for (auto &[name, flags] : names) {
         if (iequals(name, word)) {
            result |= flags;
            known = true;
            break;
         }
      }
      if (not known) log.warning("Unknown lighting feature '%.*s'", int(word.size()), word.data());
      pos = end;
   }
   return result;
}

// Resolve existing native paths before checking containment so that symlinks are followed.

static ERR resolve_matcap_path(extSVG *Self, std::string_view Reference, std::string &Path)
{
   if (not safe_filter_path(Reference)) return ERR::InvalidPath;

   const auto document_folder = folder(Self);
   std::string base;
   if (auto error = ResolvePath(document_folder.empty() ? "./" : document_folder, RSF::NIL, &base);
       error != ERR::Okay) return error;
   if ((not base.ends_with('/')) and (not base.ends_with('\\'))) return ERR::InvalidPath;

   if (auto error = ResolvePath(base + std::string(Reference), RSF::NIL, &Path); error != ERR::Okay) return error;
   return Path.starts_with(base) ? ERR::Okay : ERR::InvalidPath;
}

// Parses the standard lighting elements and the Kōtuku combined lighting and normal map extensions.
// Extension attributes can omit their prefix on elements in the Kōtuku namespace.

ERR svgState::parse_fe_lighting(objVectorFilter *Filter, XTag &Tag, LT Type) noexcept
{
   kt::Log log(__FUNCTION__);
   objLightingFX *fx;

   if (NewObject(CLASSID::LIGHTINGFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   fx->setType(Type);
   const bool combined = Type IS LT::COMBINED;
   const bool normal_map = Type IS LT::NORMAL;

   // Reads a colour, which may be currentColor.  Returns false if the value is not a colour.

   auto read_light_colour = [this](std::string_view Value, FRGB &Colour) -> bool {
      if (iequals("currentColor", Value)) return current_colour(Self->Scene->Viewport, Colour);

      VectorPainter painter;
      if (vec::ReadPainter(nullptr, Value, &painter, nullptr) != ERR::Okay) return false;
      Colour = painter.Colour;
      return true;
   };

   auto set_light_number = [&](CSTRING Name, std::string_view Value, auto Setter) {
      auto number = kt::font_traits::parse_number(Value);
      if ((not number) or ((fx->*Setter)(*number) != ERR::Okay)) {
         log.warning("Invalid %s value for '%s': '%.*s'", Tag.name(), Name, int(Value.size()), Value.data());
      }
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_lighting_colour:
         case SVF_lighting_color: {
            FRGB rgb;
            if (read_light_colour(val, rgb)) fx->setColour(rgb);
            break;
         }

         case SVF_kernelUnitLength: { // An invalid value is ignored, leaving the kernel unit undefined
            double kx = 1, ky = 1;
            if (read_positive_number_pair(val, kx, ky)) {
               fx->setUnitX(kx);
               fx->setUnitY(ky);
            }
            break;
         }

         case SVF_specularConstant:
            if (combined) set_light_number("specularConstant", val, &objLightingFX::setSpecularConstant);
            else fx->setConstant(svtonum<double>(val));
            break;

         case SVF_diffuseConstant:  fx->setConstant(svtonum<double>(val)); break;
         case SVF_surfaceScale:     fx->setScale(svtonum<double>(val)); break;
         case SVF_specularExponent: fx->setExponent(svtonum<double>(val)); break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;

         default: { // Kōtuku extensions
            const std::string_view name = Tag.Attribs[a].Name;
            const bool bare = (combined or normal_map) and (name.find(':') IS std::string_view::npos);
            const auto local = bare ? name : kotuku_attrib(Self, Tag, name);

            if ((name IS "in2") and (combined)) parse_input_mix(Self, fx, val);
            else if (local IS "normalMap") {
               const auto input = Self->Effects.find(val);
               if ((input IS Self->Effects.end()) or (fx->setNormalMap(input->second) != ERR::Okay)) {
                  log.warning("Invalid normal map result '%s' on %s.", val.c_str(), Tag.name());
               }
            }
            else if (local IS "occlusionMap") {
               const auto input = Self->Effects.find(val);
               if ((input IS Self->Effects.end()) or (fx->setOcclusionMap(input->second) != ERR::Okay)) {
                  log.warning("Invalid occlusion map result '%s' on %s.", val.c_str(), Tag.name());
               }
            }
            else if (local IS "occlusionChannel") {
               if (auto channel = read_map_channel(val)) fx->setOcclusionChannel(*channel);
               else log.warning("Invalid occlusionChannel '%s' on %s.", val.c_str(), Tag.name());
            }
            else if (local IS "occlusionStrength") {
               set_light_number("occlusionStrength", val, &objLightingFX::setOcclusionStrength);
            }
            else if (local IS "roughnessMap") {
               const auto input = Self->Effects.find(val);
               if ((input IS Self->Effects.end()) or (fx->setRoughnessMap(input->second) != ERR::Okay)) {
                  log.warning("Invalid roughness map result '%s' on %s.", val.c_str(), Tag.name());
               }
            }
            else if (local IS "roughnessChannel") {
               if (auto channel = read_map_channel(val)) fx->setRoughnessChannel(*channel);
               else log.warning("Invalid roughnessChannel '%s' on %s.", val.c_str(), Tag.name());
            }
            else if (local IS "kernelUnitX") {
               set_light_number("kernelUnitX", val, &objLightingFX::setUnitX);
            }
            else if (local IS "kernelUnitY") {
               set_light_number("kernelUnitY", val, &objLightingFX::setUnitY);
            }
            else if (local IS "features") fx->setFeatures(read_lighting_features(val));
            else if (local IS "cavity") set_light_number("cavity", val, &objLightingFX::setCavity);
            else if (local IS "detail") set_light_number("detail", val, &objLightingFX::setDetail);
            else if (local IS "penumbra") set_light_number("penumbra", val, &objLightingFX::setPenumbra);
            else if (local IS "normalConvention") {
               if (auto convention = read_normal_convention(val, false)) fx->setNormalConvention(*convention);
               else log.warning("Invalid normalConvention '%s' on %s.", val.c_str(), Tag.name());
            }
            else if (local IS "normalStrength") {
               set_light_number("normalStrength", val, &objLightingFX::setNormalStrength);
            }
            else if (local IS "constant") set_light_number("constant", val, &objLightingFX::setConstant);
            else if (local IS "combinedSpecularConstant") {
               set_light_number("combinedSpecularConstant", val, &objLightingFX::setSpecularConstant);
            }
            else if (local IS "exponent") set_light_number("exponent", val, &objLightingFX::setExponent);
            else if ((combined and (local IS "metalness")) or (local IS "combinedMetalness")) {
               set_light_number("metalness", val, &objLightingFX::setMetalness);
            }
            else if ((combined and (local IS "fresnel")) or (local IS "combinedFresnel")) {
               set_light_number("fresnel", val, &objLightingFX::setFresnel);
            }
            else if ((combined and (local IS "wrap")) or (local IS "combinedWrap")) {
               set_light_number("wrap", val, &objLightingFX::setWrap);
            }
            else if ((combined and (local IS "anisotropy")) or (local IS "combinedAnisotropy")) {
               set_light_number("anisotropy", val, &objLightingFX::setAnisotropy);
            }
            else if ((combined and (local IS "anisotropyAngle")) or (local IS "combinedAnisotropyAngle")) {
               set_light_number("anisotropyAngle", val, &objLightingFX::setAnisotropyAngle);
            }
            else if ((combined and (local IS "matcapMode")) or (local IS "combinedMatcapMode")) {
               const auto mode = kt::font_traits::trim(std::string_view(val));
               if (iequals(mode, "reflect")) fx->setMatcapMode(MTC::REFLECT);
               else if (iequals(mode, "light")) fx->setMatcapMode(MTC::LIGHT);
               else log.warning("Invalid matcapMode '%s' on %s.", val.c_str(), Tag.name());
            }
            else if (local IS "albedo") parse_input_mix(Self, fx, val);
            else if ((combined and (local IS "matcap")) or (local IS "combinedMatcap")) {
               // '#name' refers to the result of an earlier primitive; any other value is a path.
               if (val.starts_with('#')) {
                  const auto input = Self->Effects.find(val.substr(1));
                  if ((input IS Self->Effects.end()) or (fx->setMatcapEffect(input->second) != ERR::Okay)) {
                     log.warning("Invalid matcap result '%s' on %s.", val.c_str(), Tag.name());
                  }
               }
               else {
                  std::string path;
                  auto error = resolve_matcap_path(Self, val, path);
                  if (error IS ERR::Okay) error = fx->setMatcapPath(path);
                  if (error IS ERR::Okay) {
                     const auto field = FindField(fx, kt::fieldhash("MatcapRef"), nullptr);
                     error = field ? fx->set(field, val) : ERR::UnsupportedField;
                  }

                  if (error != ERR::Okay) {
                     log.warning("Failed to load matcap '%s': %s", val.c_str(), GetErrorMsg(error));
                  }
               }
            }
            else if (local IS "ambient") {
               FRGB rgb;
               if (iequals("none", val)) fx->setAmbient(FRGB { 0, 0, 0, 0 });
               else if (read_light_colour(val, rgb)) fx->setAmbient(rgb);
               else log.warning("Invalid ambient colour '%s'", val.c_str());
            }
            else log.warning("Unknown %s attribute %s", Tag.name(), Tag.Attribs[a].Name.c_str());
         }
      }
   }

   // Configures a light from a light source element.  Append is true for xvg:feLighting, which renders every
   // light child in document order.  Extension attributes in the Kōtuku namespace set the light's options; a malformed
   // value is reported and the option keeps its default.

   int light_index = 0;
   auto parse_light = [&](XTag &Child, bool Append) -> ERR {
      ERR error;
      if (svg_tag_is(Child, SVF_feDistantLight)) {
         double azimuth = 0, elevation = 0;

         for (int a=1; a < std::ssize(Child.Attribs); a++) {
            switch(strhash(Child.Attribs[a].Name)) {
               case SVF_azimuth:   svtonum(Child.Attribs[a].Value, azimuth); break;
               case SVF_elevation: svtonum(Child.Attribs[a].Value, elevation); break;
            }
         }

         error = Append ? fx->addDistantLight(azimuth, elevation) : fx->setDistantLight(azimuth, elevation);
      }
      else if (svg_tag_is(Child, SVF_fePointLight)) {
         double x = 0, y = 0, z = 0;

         for (int a=1; a < std::ssize(Child.Attribs); a++) {
            switch(strhash(Child.Attribs[a].Name)) {
               case SVF_x: svtonum(Child.Attribs[a].Value, x); break;
               case SVF_y: svtonum(Child.Attribs[a].Value, y); break;
               case SVF_z: svtonum(Child.Attribs[a].Value, z); break;
            }
         }

         error = Append ? fx->addPointLight(x, y, z) : fx->setPointLight(x, y, z);
      }
      else if (svg_tag_is(Child, SVF_feSpotLight)) {
         double x = 0, y = 0, z = 0, px = 0, py = 0, pz = 0;
         double exponent = 1, cone_angle = 0;

         for (int a=1; a < std::ssize(Child.Attribs); a++) {
            auto &val = Child.Attribs[a].Value;
            switch(strhash(Child.Attribs[a].Name)) {
               case SVF_x:                 svtonum(val, x); break;
               case SVF_y:                 svtonum(val, y); break;
               case SVF_z:                 svtonum(val, z); break;
               case SVF_pointsAtX:         svtonum(val, px); break;
               case SVF_pointsAtY:         svtonum(val, py); break;
               case SVF_pointsAtZ:         svtonum(val, pz); break;
               case SVF_specularExponent:  svtonum(val, exponent); break;
               case SVF_limitingConeAngle: svtonum(val, cone_angle); break;
            }
         }

         error = Append ? fx->addSpotLight(x, y, z, px, py, pz, exponent, cone_angle) :
            fx->setSpotLight(x, y, z, px, py, pz, exponent, cone_angle);
      }
      else {
         log.warning("Unrecognised %s child node '%s'", Tag.name(), Child.name());
         return ERR::NoSupport;
      }

      if (error != ERR::Okay) return error;

      LightOptions options = { .Colour = { 1, 1, 1, 1 }, .Intensity = 1.0, .Range = 0, .Flags = LOF::NIL };
      bool extended = false;
      const bool distant = svg_tag_is(Child, SVF_feDistantLight);

      for (int a=1; a < std::ssize(Child.Attribs); a++) {
         const auto local = kotuku_attrib(Self, Child, Child.Attribs[a].Name);
         if (local.empty()) continue;

         const auto &val = Child.Attribs[a].Value;
         auto invalid = [&]() {
            log.warning("Invalid %s value for 'xvg:%.*s': '%s'", Child.name(), int(local.size()), local.data(),
               val.c_str());
         };

         if (local IS "colour") {
            FRGB rgb;
            if (read_light_colour(val, rgb)) {
               options.Colour = rgb;
               options.Flags |= LOF::COLOUR;
               extended = true;
            }
            else invalid();
         }
         else if (local IS "intensity") {
            auto number = kt::font_traits::parse_number(val);
            if ((number) and (std::isfinite(*number)) and (*number >= 0)) {
               options.Intensity = *number;
               extended = true;
            }
            else invalid();
         }
         else if (local IS "range") {
            auto number = iequals("none", val) ? std::optional<double>(0.0) : kt::font_traits::parse_number(val);
            if ((not number) or (not std::isfinite(*number)) or (*number < 0)) invalid();
            else if ((distant) and (*number > 0)) {
               log.warning("A distant light cannot have a range; 'xvg:range' is ignored.");
            }
            else {
               options.Range = *number;
               extended = true;
            }
         }
         else if (local IS "shadows") {
            if (iequals("false", val)) {
               options.Flags |= LOF::NO_SHADOWS;
               extended = true;
            }
            else if (not iequals("true", val)) invalid();
         }
         else log.warning("Unknown %s attribute %s", Child.name(), Child.Attribs[a].Name.c_str());
      }

      if (extended) {
         if (auto error = fx->setLightOptions(light_index, &options); error != ERR::Okay) {
            log.warning("Failed to set the options of light %d: %s", light_index, GetErrorMsg(error));
         }
      }

      parse_light_animations(fx, light_index, Child);
      light_index++;
      return ERR::Okay;
   };

   // The standard elements take their light source from their first child.  xvg:feLighting renders every light
   // child in document order, skipping descriptive elements.  Without a light child the default light is used.

   ERR light_error = ERR::Okay;
   if (combined) {
      for (auto &child : Tag.Children) {
         if (not child.isTag()) continue;
         if (((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) and
             (svg_tag_hash(child) IS SVF_kotuku_param)) continue;
         if (svg_tag_is(child, SVF_desc) or svg_tag_is(child, SVF_title) or iequals("metadata", child.name())) {
            continue;
         }
         if (svg_tag_is(child, SVF_feDistantLight) or svg_tag_is(child, SVF_fePointLight) or
             svg_tag_is(child, SVF_feSpotLight)) {
            if (light_error = parse_light(child, true); light_error != ERR::Okay) break;
         }
         else log.warning("Unrecognised %s child node '%s'", Tag.name(), child.name());
      }
   }
   else if (not Tag.Children.empty()) {
      auto &child = Tag.Children.front();
      if ((not normal_map) or svg_tag_is(child, SVF_fePointLight) or svg_tag_is(child, SVF_feSpotLight) or
          svg_tag_is(child, SVF_feDistantLight)) light_error = parse_light(child, false);
   }

   if (light_error != ERR::Okay) {
      FreeResource(fx);
      return light_error;
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      if (combined) parse_fe_param_maps(Filter, fx, Tag);
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// <animate> and <set> children of a light source element animate the light's attributes, such as feSpotLight's
// pointsAtX.  The animations target the light at Index of the LightingFX, starting from its parsed geometry.

void svgState::parse_light_animations(objLightingFX *Effect, int Index, XTag &Light) noexcept
{
   kt::Log log(__FUNCTION__);

   LightGeometry base;
   bool have_base = false;

   for (auto &child : Light.Children) {
      if (not child.isTag()) continue;
      const bool set = svg_tag_is(child, SVF_set);
      if ((not set) and (not svg_tag_is(child, SVF_animate))) {
         if ((not svg_tag_is(child, SVF_desc)) and (not svg_tag_is(child, SVF_title))) {
            log.warning("Unsupported %s child node '%s'", Light.name(), child.name());
         }
         continue;
      }

      if ((not have_base) and (Effect->getLight(Index, &base) != ERR::Okay)) return;
      have_base = true;

      auto &new_anim = Self->Animations.emplace_back(anim_light { Self, Effect->UID, Index, base });
      auto &anim = std::get<anim_light>(new_anim);

      for (int a=1; a < std::ssize(child.Attribs); a++) {
         auto &value = child.Attribs[a].Value;
         if (value.empty()) continue;
         const auto hash = strhash(child.Attribs[a].Name);
         if ((hash IS SVF_href) or (hash IS SVF_xlink_href)) {
            log.warning("The href of an animation in %s is not supported; the light is animated.", Light.name());
         }
         else set_anim_property(anim, child, hash, value);
      }

      if (set) {
         anim.calc_mode = CMODE::DISCRETE;
         anim.non_interpolating = true;
      }

      if (auto member = light_member(anim.base, strhash(anim.target_attrib))) {
         if (not anim.prepare(*member)) {
            log.warning("Invalid animation values for %s.%s.", Light.name(), anim.target_attrib.c_str());
            Self->Animations.pop_back();
         }
      }
      else {
         log.warning("%s cannot animate the '%s' attribute.", Light.name(), anim.target_attrib.c_str());
         Self->Animations.pop_back();
      }
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_displacement_map(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objDisplacementFX *fx;

   if (NewObject(CLASSID::DISPLACEMENTFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_xChannelSelector:
            switch(val[0]) {
               case 'r': case 'R': fx->setXChannel(CMP::RED); break;
               case 'g': case 'G': fx->setXChannel(CMP::GREEN); break;
               case 'b': case 'B': fx->setXChannel(CMP::BLUE); break;
               case 'a': case 'A': fx->setXChannel(CMP::ALPHA); break;
            }
            break;

         case SVF_yChannelSelector:
            switch(val[0]) {
               case 'r': case 'R': fx->setYChannel(CMP::RED); break;
               case 'g': case 'G': fx->setYChannel(CMP::GREEN); break;
               case 'b': case 'B': fx->setYChannel(CMP::BLUE); break;
               case 'a': case 'A': fx->setYChannel(CMP::ALPHA); break;
            }
            break;

         case SVF_scale:
            if (not set_number(val, &objDisplacementFX::setScale)) log.warning("Invalid displacement scale.");
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;

         case SVF_image_rendering: {
            if ("optimizeSpeed" IS val) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if ("optimizeQuality" IS val) fx->setResampleMethod(VSM::BILINEAR);
            else if ("auto" IS val); // Leave as internal default
            else if ("inherit" IS val);
            else log.warning("Unrecognised image-rendering option '%s'", val.c_str());
            break;
         }

         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_in2:    parse_input_mix(Self, fx, val); break;

         case SVF_result: result_name = val; break;

         default: {
            const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            bool valid = true;
            if (local IS "scaleX") valid = set_number(val, &objDisplacementFX::setScaleX);
            else if (local IS "scaleY") valid = set_number(val, &objDisplacementFX::setScaleY);
            else if (local IS "neutralX") valid = set_number(val, &objDisplacementFX::setNeutralX);
            else if (local IS "neutralY") valid = set_number(val, &objDisplacementFX::setNeutralY);
            else if (local IS "edgeMode") {
               if (iequals("transparent", val)) fx->setEdgeMode(FEM::TRANSPARENT);
               else if (iequals("clamp", val)) fx->setEdgeMode(FEM::CLAMP);
               else if (iequals("repeat", val)) fx->setEdgeMode(FEM::REPEAT);
               else if (iequals("mirror", val)) fx->setEdgeMode(FEM::MIRROR);
               else valid = false;
            }
            else if (local IS "normalConvention") {
               if (auto convention = read_normal_convention(val, true)) fx->setNormalConvention(*convention);
               else valid = false;
            }
            else if (local IS "vectorMap") {
               // A VECTOR_F32 result such as the output of xvg:feMath with outputMode="vector".
               auto input = Self->Effects.find(val);
               valid = (input != Self->Effects.end()) and (fx->setVectorMap(input->second) IS ERR::Okay);
            }

            if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
            break;
         }
      }
   }

   if (const auto value = find_kotuku_attrib(Self, Tag, "resampleMethod")) {
      int method;
      if ((not read_integer_value(*value, method)) or (fx->setResampleMethod(VSM(method)) != ERR::Okay)) {
         log.warning("Unsupported displacement resampleMethod.");
      }
   }

   apply_primitive_colour_space(fx, Tag);

   if (!fx->init()) {
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Checks the syntax of a length for a Kōtuku source effect before it is converted by SVGUnit(), which would otherwise
// accept trailing text.

static bool valid_effect_length(std::string_view Value) noexcept
{
   constexpr std::string_view suffixes[] = { "", "%", "px", "em", "ex", "in", "cm", "mm", "pt", "pc" };
   auto text = Value;
   if (text.starts_with('+')) text.remove_prefix(1);

   double number;
   const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
   if (error != std::errc()) return false;

   const auto suffix = text.substr(end - text.data());
   return std::ranges::find(suffixes, suffix) != std::end(suffixes);
}

//********************************************************************************************************************
// Reads a whole-cell repeat period for a Kōtuku source effect, in the range of the CellularFX and TurbulenceFX
// periods.

static bool read_effect_period(std::string_view Value, int &Period) noexcept
{
   constexpr int max_period = 1 << 20;
   const auto [end, error] = std::from_chars(Value.data(), Value.data() + Value.size(), Period);
   return (error IS std::errc()) and (end IS Value.data() + Value.size()) and (Period >= 0) and (Period <= max_period);
}

//********************************************************************************************************************
// Read all declarations before applying them so a duplicate target leaves the constant field in effect.

bool svgState::parse_fe_param_maps(objVectorFilter *Filter, objFilterEffect *Effect, const XTag &Tag) noexcept
{
   if (Self->Scene and (Self->Scene->Compliance != VSC::NONE)) return false;

   enum { TARGET, IN, MIN, MAX, CHANNEL, TRANSFER, EDGE, COUNT };
   constexpr std::array<std::string_view, COUNT> attributes {
      "target", "in", "min", "max", "channel", "transfer", "edge"
   };

   struct param_map {
      std::array<std::string_view, COUNT> Values = {};
      int Line;
      bool Valid = true;
   };

   ankerl::unordered_dense::map<std::string, param_map> maps;

   kt::Log log(__FUNCTION__);

   for (const auto &child : Tag.Children) {
      if (((child.NamespaceID != glKotukuNamespace) and (child.NamespaceID != glKotukuSVGNamespace)) or
          (svg_tag_hash(child) != SVF_kotuku_param)) continue;

      param_map map { .Line = child.LineNo };
      for (size_t i = 1; i < child.Attribs.size(); i++) {
         const auto &attribute = child.Attribs[i];

         if ((attribute.Name IS "xmlns") or attribute.Name.starts_with("xmlns:")) continue;

         const auto name = std::ranges::find(attributes, attribute.Name);
         if (name IS attributes.end()) {
            map.Valid = false;
            continue;
         }

         auto &value = map.Values[name - attributes.begin()];
         if (value.data()) map.Valid = false;
         value = kt::font_traits::trim(std::string_view(attribute.Value));
         if (value.empty() or (value.find_first_of(" \t\r\n\f\v=") != value.npos)) map.Valid = false;
      }

      const auto target = map.Values[TARGET];
      if (target.empty() or map.Values[IN].empty() or map.Values[MIN].empty() or map.Values[MAX].empty()) {
         map.Valid = false;
      }

      if (not map.Valid) log.warning("Invalid <%s> attributes at line %d.", child.name(), child.LineNo);

      if (target.empty()) continue;

      std::string key(target);
      for (auto &c : key) c = char(std::tolower(uint8_t(c)));
      auto [position, inserted] = maps.try_emplace(std::move(key), map);

      if (not inserted) {
         position->second.Valid = false;
         log.warning("Duplicate <%s> target '%.*s' at line %d.", child.name(), int(target.size()), target.data(),
            child.LineNo);
      }
   }

   std::vector<std::string_view> duplicates;
   for (const auto &[key, map] : maps) {
      if (not map.Valid) continue;

      std::string existing;
      if (acGetKey(Effect, map.Values[TARGET], existing) IS ERR::Okay) {
         log.warning("Duplicate <xvg:param> target '%.*s' at line %d.", int(map.Values[TARGET].size()),
            map.Values[TARGET].data(), map.Line);
         duplicates.push_back(map.Values[TARGET]);
         continue;
      }

      const auto source = map.Values[IN];
      std::string specification = "in=";

      if ((source IS "SourceGraphic") or (source IS "SourceAlpha") or (source IS "BackgroundImage") or
          (source IS "BackgroundAlpha")) specification += source;
      else {
         const auto producer = Self->Effects.find(std::string(source));
         if ((producer IS Self->Effects.end()) or (producer->second->Owner != Filter)) {
            log.warning("Unknown parameter map source '%.*s' at line %d.", int(source.size()), source.data(), map.Line);
            continue;
         }
         specification += '#';
         specification += std::to_string(producer->second->UID);
      }

      for (size_t i = MIN; i < COUNT; i++) {
         if (map.Values[i].empty()) continue;
         specification += ' ';
         specification += attributes[i];
         specification += '=';
         specification += map.Values[i];
      }

      if (auto error = acSetKey(Effect, map.Values[TARGET], specification); error != ERR::Okay) {
         log.warning("Invalid parameter map for '%s' at line %d: %s.", key.c_str(), map.Line, GetErrorMsg(error));
      }
   }

   for (const auto target : duplicates) acSetKey(Effect, target, "none");

   std::string bound;
   return (acGetKey(Effect, "", bound) IS ERR::Okay) and (not bound.empty());
}

//********************************************************************************************************************
// <xvg:feCellular> generates a cellular (Worley) texture.  Class attributes are unprefixed, and the shared outputMode
// attribute also accepts the Kōtuku namespace.  Invalid values are reported and leave the field's default in place.

ERR svgState::parse_fe_cellular(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objCellularFX *fx;

   if (NewObject(CLASSID::CELLULARFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_integer = [&](std::string_view Value, auto Setter) {
      int number;
      return read_integer_value(Value, number) and ((fx->*Setter)(number) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_units = [&](std::string_view Value, auto SetX, auto SetY, bool Positive) {
      std::string_view x, y;
      Unit length_x, length_y;
      if ((not read_value_pair(Value, x, y)) or (not read_length(x, length_x)) or (not read_length(y, length_y))) {
         return false;
      }
      if (Positive and ((length_x.Value <= 0) or (length_y.Value <= 0))) return false;
      return ((fx->*SetX)(length_x) IS ERR::Okay) and ((fx->*SetY)(length_y) IS ERR::Okay);
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_seed: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            int64_t seed;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), seed);
            valid = (error IS std::errc()) and (end IS text.data() + text.size()) and (fx->setSeed(seed) IS ERR::Okay);
            break;
         }

         case SVF_cellSize:
            valid = set_units(val, &objCellularFX::setCellWidth, &objCellularFX::setCellHeight, true);
            break;

         case SVF_origin:
            valid = set_units(val, &objCellularFX::setOriginX, &objCellularFX::setOriginY, false);
            break;

         case SVF_angle:       valid = set_number(val, &objCellularFX::setAngle); break;
         case SVF_jitter:      valid = set_number(val, &objCellularFX::setJitter); break;
         case SVF_heightMin:   valid = set_number(val, &objCellularFX::setHeightMin); break;
         case SVF_heightMax:   valid = set_number(val, &objCellularFX::setHeightMax); break;
         case SVF_numOctaves:  valid = set_integer(val, &objCellularFX::setOctaves); break;
         case SVF_persistence: valid = set_number(val, &objCellularFX::setPersistence); break;
         case SVF_lacunarity:  valid = set_number(val, &objCellularFX::setLacunarity); break;

         case SVF_period: {
            std::string_view x, y;
            int px, py;
            valid = read_value_pair(val, x, y) and read_effect_period(x, px) and read_effect_period(y, py) and
               (fx->setPeriodX(px) IS ERR::Okay) and (fx->setPeriodY(py) IS ERR::Okay);
            break;
         }

         case SVF_mode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("f1", text)) fx->setWorleyMode(WLF::F1);
            else if (iequals("f2", text)) fx->setWorleyMode(WLF::F2);
            else if (iequals("f2-f1", text)) fx->setWorleyMode(WLF::F2_F1);
            else if (iequals("weighted", text)) fx->setWorleyMode(WLF::WEIGHTED);
            else if (iequals("peaks", text)) fx->setWorleyMode(WLF::PEAKS);
            else if (iequals("cell", text)) fx->setWorleyMode(WLF::CELL);
            else if (iequals("cell-radius", text)) fx->setWorleyMode(WLF::CELL_RADIUS);
            else valid = false;
            break;
         }

         case SVF_metric: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("euclidean", text)) fx->setWorleyMetric(WLM::EUCLIDEAN);
            else if (iequals("manhattan", text)) fx->setWorleyMetric(WLM::MANHATTAN);
            else if (iequals("chebyshev", text)) fx->setWorleyMetric(WLM::CHEBYSHEV);
            else valid = false;
            break;
         }

         case SVF_colourmap:
         case SVF_colormap: valid = (fx->setColourMap(val) IS ERR::Okay); break;
         case SVF_x:        fx->setX(SVGUnit(val)); break;
         case SVF_y:        fx->setY(SVGUnit(val)); break;
         case SVF_width:    fx->setWidth(SVGUnit(val)); break;
         case SVF_height:   fx->setHeight(SVGUnit(val)); break;
         case SVF_result:   result_name = val; break;

         default: {
            const auto &name = Tag.Attribs[a].Name;
            if ((name IS "outputMode") or (kotuku_attrib(Self, Tag, name) IS "outputMode")) {
               if (iequals("height", val)) fx->setOutputMode(FOM::HEIGHT);
               else if (iequals("image", val)) fx->setOutputMode(FOM::IMAGE);
               else valid = false;
            }
            break;
         }
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      if (!result_name.empty()) parse_result(Self, fx, result_name);

      if (Tag.hasChildTags()) {
         auto stops = process_gradient_stops(Tag);
         if (stops.size() >= 2) fx->setStops(stops);
      }

      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// <xvg:fePaving> generates procedural brickwork, paving, tile and checker arrangements.  Class attributes are
// unprefixed, and the shared outputMode attribute also accepts the Kōtuku namespace.  Invalid values are reported
// and leave the field's default in place.

//********************************************************************************************************************
// Reads a GEZ easing name, as used by the xvg:fePaving profiles and xvg:feGradientMap.  Matching is case-insensitive.

static std::optional<GEZ> read_easing(std::string_view Value) noexcept
{
   const auto text = kt::font_traits::trim(Value);
   if (iequals("linear", text)) return GEZ::LINEAR;
   else if (iequals("in", text)) return GEZ::IN;
   else if (iequals("out", text)) return GEZ::OUT;
   else if (iequals("inOut", text)) return GEZ::IN_OUT;
   else if (iequals("cubicIn", text)) return GEZ::CUBIC_IN;
   else if (iequals("cubicOut", text)) return GEZ::CUBIC_OUT;
   else if (iequals("cubicInOut", text)) return GEZ::CUBIC_IN_OUT;
   else if (iequals("circleIn", text)) return GEZ::CIRCLE_IN;
   else if (iequals("circleOut", text)) return GEZ::CIRCLE_OUT;
   else if (iequals("circleInOut", text)) return GEZ::CIRCLE_IN_OUT;
   return std::nullopt;
}

//********************************************************************************************************************

ERR svgState::parse_fe_paving(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objPavingFX *fx;

   if (NewObject(CLASSID::PAVINGFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      Unit length;
      const auto text = kt::font_traits::trim(Value);
      return read_length(text, length) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   auto set_units = [&](std::string_view Value, auto SetX, auto SetY, bool Positive) {
      std::string_view x, y;
      Unit length_x, length_y;
      if ((not read_value_pair(Value, x, y)) or (not read_length(x, length_x)) or (not read_length(y, length_y))) {
         return false;
      }
      if (Positive and ((length_x.Value <= 0) or (length_y.Value <= 0))) return false;
      return ((fx->*SetX)(length_x) IS ERR::Okay) and ((fx->*SetY)(length_y) IS ERR::Okay);
   };

   auto read_colour = [this](std::string_view Value, FRGB &Colour) -> bool {
      const auto text = kt::font_traits::trim(Value);
      if (text.empty() or iequals("none", text)) return false;
      if ((iequals("currentColor", text)) or (iequals("currentColour", text))) {
         return current_colour(Self->Scene->Viewport, Colour);
      }

      VectorPainter painter;
      if (vec::ReadPainter(nullptr, text, &painter, nullptr) != ERR::Okay) return false;
      Colour = painter.Colour;
      return true;
   };

   auto set_colour = [&](std::string_view Value, auto Setter) {
      FRGB colour;
      return read_colour(Value, colour) and ((fx->*Setter)(colour) IS ERR::Okay);
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_layout: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("running", text)) fx->setLayout(LAY::RUNNING);
            else if (iequals("stack", text)) fx->setLayout(LAY::STACK);
            else if (iequals("basketWeave", text)) fx->setLayout(LAY::BASKET_WEAVE);
            else if (iequals("herringbone", text)) fx->setLayout(LAY::HERRINGBONE);
            else if (iequals("checker", text)) fx->setLayout(LAY::CHECKER);
            else if (iequals("flemish", text)) fx->setLayout(LAY::FLEMISH);
            else if (iequals("hexagon", text)) fx->setLayout(LAY::HEXAGON);
            else if (iequals("octagon", text)) fx->setLayout(LAY::OCTAGON);
            else if (iequals("ashlar", text)) fx->setLayout(LAY::ASHLAR);
            else valid = false;
            break;
         }

         case SVF_mode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("colour", text) or iequals("color", text)) fx->setMode(LMD::COLOUR);
            else if (iequals("height", text)) fx->setMode(LMD::HEIGHT);
            else if (iequals("mask", text)) fx->setMode(LMD::MASK);
            else if (iequals("id", text)) fx->setMode(LMD::ID);
            else valid = false;
            break;
         }

         case SVF_seed: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            int64_t seed;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), seed);
            valid = (error IS std::errc()) and (end IS text.data() + text.size()) and (fx->setSeed(seed) IS ERR::Okay);
            break;
         }

         case SVF_elementSize:
            valid = set_units(val, &objPavingFX::setElementWidth, &objPavingFX::setElementHeight, true);
            break;

         case SVF_origin:
            valid = set_units(val, &objPavingFX::setOriginX, &objPavingFX::setOriginY, false);
            break;

         case SVF_jointWidth:   valid = set_unit(val, &objPavingFX::setJointWidth); break;
         case SVF_bevelWidth:   valid = set_unit(val, &objPavingFX::setBevelWidth); break;
         case SVF_cornerRadius: valid = set_unit(val, &objPavingFX::setCornerRadius); break;
         case SVF_edgeSoftness: valid = set_unit(val, &objPavingFX::setEdgeSoftness); break;

         case SVF_bevelProfile:
            if (auto profile = read_easing(val)) fx->setBevelProfile(*profile);
            else valid = false;
            break;

         case SVF_edgeProfile:
            if (auto profile = read_easing(val)) fx->setEdgeProfile(*profile);
            else valid = false;
            break;

         case SVF_angle:           valid = set_number(val, &objPavingFX::setAngle); break;
         case SVF_rowOffset:       valid = set_number(val, &objPavingFX::setRowOffset); break;
         case SVF_elementHeight:   valid = set_number(val, &objPavingFX::setElementHeightValue); break;
         case SVF_jointHeight:     valid = set_number(val, &objPavingFX::setJointHeightValue); break;
         case SVF_hueJitter:       valid = set_number(val, &objPavingFX::setHueJitter); break;
         case SVF_chromaJitter:    valid = set_number(val, &objPavingFX::setChromaJitter); break;
         case SVF_lightJitter:     valid = set_number(val, &objPavingFX::setLightJitter); break;
         case SVF_heightJitter:    valid = set_number(val, &objPavingFX::setHeightJitter); break;

         case SVF_elementColour:
         case SVF_elementColor:    valid = set_colour(val, &objPavingFX::setElementColour); break;
         case strhash("jointColour"):
         case SVF_jointColor:      valid = set_colour(val, &objPavingFX::setJointColour); break;
         case SVF_alternateColour:
         case SVF_alternateColor:  valid = set_colour(val, &objPavingFX::setAlternateColour); break;

         case SVF_fillMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("local", text)) fx->setFillMode(LFM::LOCAL);
            else if (iequals("continuous", text)) fx->setFillMode(LFM::CONTINUOUS);
            else valid = false;
            break;
         }

         case SVF_resampleMethod: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("neighbour", text) or iequals("neighbor", text)) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if (iequals("bilinear", text)) fx->setResampleMethod(VSM::BILINEAR);
            else valid = false;
            break;
         }

         case SVF_period: {
            std::string_view x, y;
            int px, py;
            valid = read_value_pair(val, x, y) and read_effect_period(x, px) and read_effect_period(y, py) and
               (fx->setPeriodX(px) IS ERR::Okay) and (fx->setPeriodY(py) IS ERR::Okay);
            break;
         }

         case SVF_elementMap: {
            const auto input = Self->Effects.find(val);
            valid = (input != Self->Effects.end()) and (fx->setElementMap(input->second) IS ERR::Okay);
            break;
         }

         case SVF_jointMap: {
            const auto input = Self->Effects.find(val);
            valid = (input != Self->Effects.end()) and (fx->setJointMap(input->second) IS ERR::Okay);
            break;
         }

         case SVF_colourmap:
         case SVF_colormap: valid = (fx->setColourMap(val) IS ERR::Okay); break;
         case SVF_x:        fx->setX(SVGUnit(val)); break;
         case SVF_y:        fx->setY(SVGUnit(val)); break;
         case SVF_width:    fx->setWidth(SVGUnit(val)); break;
         case SVF_height:   fx->setHeight(SVGUnit(val)); break;
         case SVF_result:   result_name = val; break;

         default: {
            const auto &name = Tag.Attribs[a].Name;
            if ((name IS "outputMode") or (kotuku_attrib(Self, Tag, name) IS "outputMode")) {
               const auto text = kt::font_traits::trim(std::string_view(val));
               if (iequals("height", text)) fx->setOutputMode(FOM::HEIGHT);
               else if (iequals("image", text)) fx->setOutputMode(FOM::IMAGE);
               else valid = false;
            }
            break;
         }
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      if (!result_name.empty()) parse_result(Self, fx, result_name);

      if (Tag.hasChildTags()) {
         auto stops = process_gradient_stops(Tag);
         if (stops.size() >= 2) fx->setStops(stops);
      }

      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// <xvg:feHalftone> screens the primary image.  Its optional tone map refers to an earlier filter result.

ERR svgState::parse_fe_halftone(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objHalftoneFX *fx;
   if (auto error = NewObject(CLASSID::HALFTONEFX, &fx); error != ERR::Okay) return error;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_choice = [&]<class Choice>(std::string_view Value, ERR (objHalftoneFX::*Setter)(Choice) noexcept,
      std::initializer_list<std::string_view> Names) {
      const auto name = std::ranges::find_if(Names, [&](auto Name) { return iequals(Name, Value); });
      return (name != Names.end()) and ((fx->*Setter)(Choice(name - Names.begin())) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      Unit length;
      return read_length(Value, length) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   auto set_units = [&](std::string_view Value, auto SetX, auto SetY) {
      std::string_view x, y;
      Unit length_x, length_y;
      return read_value_pair(Value, x, y) and read_length(x, length_x) and read_length(y, length_y) and
         ((fx->*SetX)(length_x) IS ERR::Okay) and ((fx->*SetY)(length_y) IS ERR::Okay);
   };

   auto set_colour = [&](std::string_view Value, auto Setter) {
      FRGB colour;
      if (iequals("currentColor", Value) or iequals("currentColour", Value)) {
         if (not current_colour(Self->Scene->Viewport, colour)) return false;
      }
      else {
         VectorPainter painter;
         if (iequals("none", Value) or (vec::ReadPainter(nullptr, Value, &painter, nullptr) != ERR::Okay)) {
            return false;
         }
         colour = painter.Colour;
      }
      return (fx->*Setter)(colour) IS ERR::Okay;
   };

   std::string result_name;
   for (size_t i = 1; i < Tag.Attribs.size(); i++) {
      const auto &attrib = Tag.Attribs[i];
      const auto value = kt::font_traits::trim(std::string_view(attrib.Value));
      if (value.empty()) continue;

      bool valid = true;
      switch (strhash(attrib.Name)) {
         case strhash("lattice"):
            valid = set_choice(value, &objHalftoneFX::setLattice, { "square", "hexagonal", "triangular", "radial" });
            break;
         case SVF_spacing: valid = set_unit(value, &objHalftoneFX::setSpacing); break;
         case SVF_origin:  valid = set_units(value, &objHalftoneFX::setOriginX, &objHalftoneFX::setOriginY); break;
         case SVF_angle:   valid = set_number(value, &objHalftoneFX::setAngle); break;
         case strhash("swirl"):       valid = set_number(value, &objHalftoneFX::setSwirl); break;
         case strhash("swirlRadius"): valid = set_unit(value, &objHalftoneFX::setSwirlRadius); break;
         case SVF_channel:
            if (const auto channel = read_map_channel(value)) valid = fx->setChannel(*channel) IS ERR::Okay;
            else valid = false;
            break;
         case strhash("polarity"): valid = set_choice(value, &objHalftoneFX::setPolarity, { "dark", "light" }); break;
         case strhash("inputMin"): valid = set_number(value, &objHalftoneFX::setInputMin); break;
         case strhash("inputMax"): valid = set_number(value, &objHalftoneFX::setInputMax); break;
         case strhash("gamma"):    valid = set_number(value, &objHalftoneFX::setGamma); break;
         case strhash("threshold"): {
            std::string_view low, high;
            valid = false;
            if (read_value_pair(value, low, high)) {
               const auto min = kt::font_traits::parse_number(low);
               const auto max = kt::font_traits::parse_number(high);
               if (min and max and (*min >= 0.0) and (*max <= 1.0) and (*min <= *max)) {
                  valid = (fx->setThresholdMin(*min) IS ERR::Okay) and (fx->setThresholdMax(*max) IS ERR::Okay);
               }
            }
            break;
         }
         case strhash("sampleMode"):
            valid = set_choice(value, &objHalftoneFX::setSampleMode, { "area", "point" });
            break;
         case SVF_shape:
            valid = set_choice(value, &objHalftoneFX::setShape,
               { "circle", "square", "diamond", "triangle", "hexagon", "hexagram", "line", "cell" });
            break;
         case strhash("dotScale"):   valid = set_number(value, &objHalftoneFX::setDotScale); break;
         case strhash("dotAngle"):   valid = set_number(value, &objHalftoneFX::setDotAngle); break;
         case strhash("modulation"): valid = set_number(value, &objHalftoneFX::setModulation); break;
         case strhash("toneResponse"):
            valid = set_choice(value, &objHalftoneFX::setToneResponse, { "area", "radius" });
            break;
         case strhash("strokeWidth"): valid = set_unit(value, &objHalftoneFX::setStrokeWidth); break;
         case strhash("dotOffset"):
            valid = set_units(value, &objHalftoneFX::setDotOffsetX, &objHalftoneFX::setDotOffsetY);
            break;
         case strhash("inkColor"):
         case strhash("inkColour"):   valid = set_colour(value, &objHalftoneFX::setInkColour); break;
         case strhash("paperColor"):
         case strhash("paperColour"): valid = set_colour(value, &objHalftoneFX::setPaperColour); break;
         case strhash("colorSource"):
         case strhash("colourSource"):
            valid = set_choice(value, &objHalftoneFX::setColourSource, { "ink", "sample" });
            break;
         case strhash("shade"): valid = set_number(value, &objHalftoneFX::setShade); break;
         case SVF_opacity:      valid = set_number(value, &objHalftoneFX::setOpacity); break;
         case strhash("order"):
            valid = set_choice(value, &objHalftoneFX::setOrder, { "lattice", "largestFirst", "smallestFirst" });
            break;
         case strhash("toneMap"): {
            const auto input = Self->Effects.find(std::string(value));
            valid = (input != Self->Effects.end()) and (input->second->Owner IS Filter) and
               (fx->setToneMap(input->second) IS ERR::Okay);
            break;
         }
         case SVF_in:
            if (value IS "none") valid = fx->setSourceType(VSF::NONE) IS ERR::Okay;
            else parse_input_source(Self, fx, std::string(value));
            break;
         case SVF_x:      fx->setX(SVGUnit(value)); break;
         case SVF_y:      fx->setY(SVGUnit(value)); break;
         case SVF_width:  fx->setWidth(SVGUnit(value)); break;
         case SVF_height: fx->setHeight(SVGUnit(value)); break;
         case SVF_result: result_name = value; break;
         default:
            if ((attrib.Name IS "outputMode") or (kotuku_attrib(Self, Tag, attrib.Name) IS "outputMode")) {
               if (iequals("image", value)) valid = fx->setOutputMode(FOM::IMAGE) IS ERR::Okay;
               else if (iequals("height", value)) valid = fx->setOutputMode(FOM::HEIGHT) IS ERR::Okay;
               else valid = false;
            }
            break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", attrib.Name.c_str(), attrib.Value.c_str(), Tag.name());
   }

   apply_primitive_colour_space(fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }
   parse_fe_param_maps(Filter, fx, Tag);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feScatter> places copies of motifs across its subregion with ScatterFX.  Motifs are declared by
// <xvg:particle> children, each reading an input like feMergeNode (the previous result if 'in' is absent).  Invalid
// attribute values are reported and leave the field's default in place.  An unknown particle input leaves the
// effect without particles, so the filter fails to draw rather than silently dropping a motif.

ERR svgState::parse_fe_scatter(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objScatterFX *fx;

   if (NewObject(CLASSID::SCATTERFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(kt::font_traits::trim(Value));
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_integer = [&](std::string_view Value, auto Setter) {
      const auto text = kt::font_traits::trim(Value);
      int number;
      const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
      return (error IS std::errc()) and (end IS text.data() + text.size()) and ((fx->*Setter)(number) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   // Both values are checked before either is set, so that an invalid pair leaves both defaults in place.

   auto set_units = [&](std::string_view Value, auto SetX, auto SetY, bool Positive) {
      std::string_view x, y;
      Unit length_x, length_y;
      if ((not read_value_pair(Value, x, y)) or (not read_length(x, length_x)) or (not read_length(y, length_y))) {
         return false;
      }
      if (Positive and ((length_x.Value <= 0) or (length_y.Value <= 0))) return false;
      return ((fx->*SetX)(length_x) IS ERR::Okay) and ((fx->*SetY)(length_y) IS ERR::Okay);
   };

   auto set_colour = [&](std::string_view Value, auto Setter) {
      const auto text = kt::font_traits::trim(Value);
      FRGB colour;
      if (text.empty() or iequals("none", text)) return false;
      if (iequals("currentColor", text)) {
         if (not current_colour(Self->Scene->Viewport, colour)) return false;
      }
      else {
         VectorPainter painter;
         if (vec::ReadPainter(nullptr, text, &painter, nullptr) != ERR::Okay) return false;
         colour = painter.Colour;
      }
      return (fx->*Setter)(colour) IS ERR::Okay;
   };

   auto standard_source = [](std::string_view Value) -> std::optional<VSF> {
      switch (strhash(Value)) {
         case SVF_SourceGraphic:   return VSF::GRAPHIC;
         case SVF_SourceAlpha:     return VSF::ALPHA;
         case SVF_BackgroundImage: return VSF::BKGD;
         case SVF_BackgroundAlpha: return VSF::BKGD_ALPHA;
         default:                  return std::nullopt;
      }
   };

   // The output mode is applied first, because it decides whether the background can be a native height.

   auto output_mode = [&](const std::string &Name) {
      return (Name IS "outputMode") or (kotuku_attrib(Self, Tag, Name) IS "outputMode");
   };

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      if (not output_mode(Tag.Attribs[a].Name)) continue;
      const auto text = kt::font_traits::trim(std::string_view(Tag.Attribs[a].Value));
      if (iequals("height", text)) fx->setOutputMode(FOM::HEIGHT);
      else if (iequals("image", text)) fx->setOutputMode(FOM::IMAGE);
      else {
         log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), Tag.Attribs[a].Value.c_str(),
            Tag.name());
      }
   }

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch(strhash(Tag.Attribs[a].Name)) {
         case strhash("background"): {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (text IS "none") valid = fx->setBkgdType(VSF::NONE) IS ERR::Okay;
            else if (const auto source = standard_source(text)) valid = fx->setBkgdType(*source) IS ERR::Okay;
            else {
               const auto input = Self->Effects.find(std::string(text));
               valid = (input != Self->Effects.end()) and (fx->setBkgdFilter(input->second) IS ERR::Okay);
            }
            break;
         }

         case strhash("backgroundColour"):
         case strhash("backgroundColor"): valid = set_colour(val, &objScatterFX::setBkgdColour); break;
         case strhash("tint"):            valid = set_colour(val, &objScatterFX::setTint); break;

         case SVF_seed: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            int64_t seed;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), seed);
            valid = (error IS std::errc()) and (end IS text.data() + text.size()) and (fx->setSeed(seed) IS ERR::Okay);
            break;
         }

         case SVF_cellSize:
            valid = set_units(val, &objScatterFX::setCellWidth, &objScatterFX::setCellHeight, true);
            break;

         case SVF_origin:
            valid = set_units(val, &objScatterFX::setOriginX, &objScatterFX::setOriginY, false);
            break;

         case strhash("size"): {
            Unit length;
            valid = read_length(kt::font_traits::trim(std::string_view(val)), length) and
               (fx->setSize(length) IS ERR::Okay);
            break;
         }

         case strhash("density"):           valid = set_number(val, &objScatterFX::setDensity); break;
         case SVF_jitter:                   valid = set_number(val, &objScatterFX::setJitter); break;
         case strhash("sizeJitter"):        valid = set_number(val, &objScatterFX::setSizeJitter); break;
         case strhash("rotation"):          valid = set_number(val, &objScatterFX::setRotation); break;
         case strhash("rotationJitter"):    valid = set_number(val, &objScatterFX::setRotationJitter); break;
         case strhash("aspectJitter"):      valid = set_number(val, &objScatterFX::setAspectJitter); break;
         case strhash("flipX"):             valid = set_number(val, &objScatterFX::setFlipX); break;
         case strhash("flipY"):             valid = set_number(val, &objScatterFX::setFlipY); break;
         case SVF_opacity:                  valid = set_number(val, &objScatterFX::setOpacity); break;
         case strhash("tintAmount"):        valid = set_number(val, &objScatterFX::setTintAmount); break;
         case SVF_hueJitter:                valid = set_number(val, &objScatterFX::setHueJitter); break;
         case SVF_chromaJitter:             valid = set_number(val, &objScatterFX::setChromaJitter); break;
         case SVF_lightJitter:              valid = set_number(val, &objScatterFX::setLightJitter); break;
         case strhash("layerScale"):        valid = set_number(val, &objScatterFX::setLayerScale); break;
         case strhash("layerOpacity"):      valid = set_number(val, &objScatterFX::setLayerOpacity); break;
         case strhash("layers"):            valid = set_integer(val, &objScatterFX::setLayers); break;

         case strhash("blendMode"): {
            const auto text = kt::font_traits::trim(std::string_view(val));
            static constexpr std::pair<std::string_view, OP> modes[] = {
               { "normal", OP::OVER }, { "over", OP::OVER }, { "atop", OP::ATOP }, { "multiply", OP::MULTIPLY },
               { "screen", OP::SCREEN }, { "darken", OP::DARKEN }, { "lighten", OP::LIGHTEN },
               { "overlay", OP::OVERLAY }, { "hard-light", OP::HARD_LIGHT }, { "soft-light", OP::SOFT_LIGHT },
               { "colour-dodge", OP::DODGE }, { "colour-burn", OP::BURN },
               { "color-dodge", OP::DODGE }, { "color-burn", OP::BURN }, { "difference", OP::DIFFERENCE },
               { "exclusion", OP::EXCLUSION }, { "plus", OP::PLUS }, { "minus", OP::MINUS }
            };
            const auto mode = std::ranges::find(modes, text, &std::pair<std::string_view, OP>::first);
            valid = (mode != std::end(modes)) and (fx->setBlendMode(mode->second) IS ERR::Okay);
            break;
         }

         case SVF_resampleMethod: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("auto", text)) fx->setResampleMethod(VSM::AUTO);
            else if (iequals("neighbour", text) or iequals("neighbor", text)) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if (iequals("bilinear", text)) fx->setResampleMethod(VSM::BILINEAR);
            else valid = false;
            break;
         }

         case SVF_period: {
            std::string_view x, y;
            int px, py;
            valid = read_value_pair(val, x, y) and read_effect_period(x, px) and read_effect_period(y, py) and
               (fx->setPeriodX(px) IS ERR::Okay) and (fx->setPeriodY(py) IS ERR::Okay);
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   // Particle declarations.  Invalid weights and rectangles keep their defaults; an unknown input is fatal.

   std::vector<ScatterParticle> particles;
   bool resolved = true;
   for (auto &child : Tag.Children) {
      if (not child.isTag()) continue;
      const auto hash = svg_tag_hash(child);
      if (hash IS SVF_kotuku_param) continue;
      if ((hash != SVF_kotuku_particle) or ((child.NamespaceID != glKotukuNamespace) and
          (child.NamespaceID != glKotukuSVGNamespace))) {
         log.warning("Unrecognised %s child node '%s'", Tag.name(), child.name());
         continue;
      }

      ScatterParticle particle { VSF::GRAPHIC, 0, 0, 0, 0, 0, 1.0 };
      if (auto in = child.attrib("in")) {
         const auto text = kt::font_traits::trim(std::string_view(*in));
         if (text IS "none") particle.SourceType = VSF::NONE;
         else if (const auto source = standard_source(text)) particle.SourceType = *source;
         else {
            particle.SourceType = VSF::REFERENCE;
            if (const auto input = Self->Effects.find(std::string(text)); input != Self->Effects.end()) {
               particle.EffectID = input->second->UID;
            }
            else {
               log.warning("Invalid particle 'in' reference '%.*s' at line %d", int(text.size()), text.data(),
                  child.LineNo);
               resolved = false;
            }
         }
      }
      else if (fx->Prev) {
         particle.SourceType = VSF::REFERENCE;
         particle.EffectID = fx->Prev->UID;
      }

      if (auto weight = child.attrib("weight")) {
         const auto number = kt::font_traits::parse_number(kt::font_traits::trim(std::string_view(*weight)));
         if (number and std::isfinite(*number) and (*number >= 0)) particle.Weight = *number;
         else log.warning("Invalid particle weight '%s' at line %d", weight->c_str(), child.LineNo);
      }

      if (auto rect = child.attrib("rect")) {
         std::array<double, 4> values;
         size_t count = 0;
         auto text = kt::font_traits::trim(std::string_view(*rect));
         while ((not text.empty()) and (count <= values.size())) {
            const auto end = text.find_first_of(" \t\r\n,");
            const auto number = kt::font_traits::parse_number(text.substr(0, end));
            if ((not number) or (not std::isfinite(*number)) or (count IS values.size())) {
               count = 0;
               break;
            }
            values[count++] = *number;
            text = (end IS std::string_view::npos) ? std::string_view() :
               kt::font_traits::trim(text.substr(end + 1));
         }

         if ((count IS values.size()) and (values[2] > 0) and (values[3] > 0)) {
            particle.X = values[0];
            particle.Y = values[1];
            particle.Width = values[2];
            particle.Height = values[3];
         }
         else log.warning("Invalid particle rect '%s' at line %d", rect->c_str(), child.LineNo);
      }

      particles.push_back(particle);
   }

   if (resolved and (not particles.empty())) {
      if (auto error = fx->setParticles(particles); error != ERR::Okay) {
         log.warning("Invalid %s particles: %s", Tag.name(), GetErrorMsg(error));
      }
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Resolve the optional direction field shared by FlowFX and GaborFX.

void svgState::bind_direction_field(objFilterEffect *Effect, XTag &Tag, std::string_view Source) noexcept
{
   if (Source.empty()) return;
   ERR error = ERR::Okay;
   auto source = VSF::REFERENCE;
   switch (strhash(Source)) {
      case strhash("none"):     source = VSF::NONE; break;
      case SVF_SourceGraphic:   source = VSF::GRAPHIC; break;
      case SVF_SourceAlpha:     source = VSF::ALPHA; break;
      case SVF_BackgroundImage: source = VSF::BKGD; break;
      case SVF_BackgroundAlpha: source = VSF::BKGD_ALPHA; break;
   }

   if (source IS VSF::REFERENCE) {
      const auto input = Self->Effects.find(std::string(Source));
      const auto field = FindField(Effect, kt::fieldhash("FieldFilter"), nullptr);
      if (input IS Self->Effects.end()) error = ERR::Search;
      else if (not field) error = ERR::UnsupportedField;
      else error = Effect->set(field, (const void *)input->second);
   }
   else if (const auto field = FindField(Effect, kt::fieldhash("FieldType"), nullptr)) {
      error = Effect->set(field, int(source));
   }
   else error = ERR::UnsupportedField;

   if (error != ERR::Okay) {
      kt::Log(__FUNCTION__).warning("Invalid field '%.*s' on %s. %s", int(Source.size()), Source.data(), Tag.name(),
         GetErrorMsg(error));
   }
}

static bool set_effect_choice(objFilterEffect *Effect, std::string_view Name, std::string_view Value)
{
   if (const auto field = FindField(Effect, kt::fieldhash(Name), nullptr)) {
      for (auto choice = (const FieldDef *)field->Arg; choice and choice->Name; choice++) {
         if (iequals(Value, choice->Name)) return Effect->set(field, choice->Value) IS ERR::Okay;
      }
   }
   return false;
}

//********************************************************************************************************************
// <xvg:feFlow> generates fibres from a built-in direction field or an explicit 'field' input.

ERR svgState::parse_fe_flow(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objFlowFX *fx;

   if (NewObject(CLASSID::FLOWFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }
   fx->setFlags(FLF::SSAA);

   std::string_view field_source;
   std::string result_name;
   for (size_t i = 1; i < Tag.Attribs.size(); i++) {
      const auto &attribute = Tag.Attribs[i];
      auto name = std::string_view(attribute.Name);
      const auto value = kt::font_traits::trim(std::string_view(attribute.Value));
      if (kotuku_attrib(Self, Tag, name) IS "outputMode") name = "outputMode";

      auto find_field = [&]() { return FindField(fx, kt::fieldhash(name), nullptr); };
      auto set = [&](auto Value) {
         const auto field = find_field();
         return field and (fx->set(field, Value) IS ERR::Okay);
      };

      bool valid = true;
      switch (strhash(name)) {
         case strhash("field"):
            field_source = value;
            valid = not value.empty();
            break;

         case SVF_colormap:
         case SVF_colourmap:
            valid = fx->setColourMap(value) IS ERR::Okay;
            break;

         case SVF_result:
            result_name = attribute.Value;
            break;

         case SVF_mode:
         case strhash("fieldMode"):
         case strhash("fieldChannel"):
         case strhash("profile"):
         case strhash("combineMode"):
         case strhash("content"):
         case strhash("easing"):
         case strhash("stacking"):
         case strhash("outputMode"):
            valid = set_effect_choice(fx, name, value);
            break;

         case SVF_x:
         case SVF_y:
         case SVF_width:
         case SVF_height:
         case strhash("wavelengthX"):
         case strhash("wavelengthY"):
         case strhash("originX"):
         case strhash("originY"):
         case strhash("cellWidth"):
         case strhash("cellHeight"):
         case strhash("stepLength"):
         case strhash("strandWidth"):
         case strhash("minSeparation"):
         case strhash("foldLength"):
            valid = valid_effect_length(value);
            if (valid) {
               const auto length = SVGUnit(value);
               valid = std::isfinite(length.Value) and set(length);
            }
            break;

         case SVF_seed:
         case strhash("octaves"):
         case strhash("steps"):
         case strhash("layers"):
         case strhash("periodX"):
         case strhash("periodY"): {
            auto text = value;
            if (text.starts_with('+')) text.remove_prefix(1);
            int64_t number;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
            valid = (error IS std::errc()) and (end IS text.data() + text.size());
            if (valid) valid = (name IS "seed") ? set(number) : (std::in_range<int>(number) and set(int(number)));
            break;
         }

         case strhash("bidirectional"):
            if (iequals(value, "true") or (value IS "1")) valid = set(true);
            else if (iequals(value, "false") or (value IS "0")) valid = set(false);
            else valid = false;
            break;

         case SVF_angle:
         case SVF_jitter:
         case strhash("persistence"):
         case strhash("lacunarity"):
         case strhash("fieldStrength"):
         case strhash("density"):
         case strhash("stepsJitter"):
         case strhash("widthJitter"):
         case strhash("taper"):
         case strhash("layerScale"):
         case strhash("peakHeight"):
         case strhash("heightJitter"): {
            const auto number = kt::font_traits::parse_number(value);
            valid = number and set(*number);
            break;
         }
      }

      if (not valid) {
         log.warning("Invalid %s '%s' on %s.", attribute.Name.c_str(), attribute.Value.c_str(), Tag.name());
      }
   }

   bind_direction_field(fx, Tag, field_source);

   apply_primitive_colour_space(fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   if (not result_name.empty()) parse_result(Self, fx, result_name);

   if (Tag.hasChildTags()) {
      auto stops = process_gradient_stops(Tag);
      if (stops.size() >= 2) fx->setStops(stops);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feGabor> generates oriented grain or stripes in a procedural field.

ERR svgState::parse_fe_gabor(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objGaborFX *fx;

   if (NewObject(CLASSID::GABORFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   std::string_view field_source;
   std::string result_name;
   for (size_t i = 1; i < Tag.Attribs.size(); i++) {
      const auto &attribute = Tag.Attribs[i];
      auto name = std::string_view(attribute.Name);
      const auto value = kt::font_traits::trim(std::string_view(attribute.Value));
      if (kotuku_attrib(Self, Tag, name) IS "outputMode") name = "outputMode";

      auto find_field = [&]() { return FindField(fx, kt::fieldhash(name), nullptr); };
      auto set = [&](auto Value) {
         const auto field = find_field();
         return field and (fx->set(field, Value) IS ERR::Okay);
      };

      bool valid = true;
      switch (strhash(name)) {
         case strhash("field"):
            field_source = value;
            valid = not value.empty();
            break;

         case strhash("colorMap"):
         case strhash("colourMap"):
         case SVF_colormap:
         case SVF_colourmap:
            valid = fx->setColourMap(value) IS ERR::Okay;
            break;

         case SVF_result:
            result_name = attribute.Value;
            break;

         case SVF_mode:
         case strhash("fieldMode"):
         case strhash("fieldChannel"):
         case strhash("profile"):
         case strhash("outputMode"):
            valid = set_effect_choice(fx, name, value);
            break;

         case SVF_x:
         case SVF_y:
         case SVF_width:
         case SVF_height:
         case strhash("wavelength"):
            valid = valid_effect_length(value);
            if (valid) {
               const auto length = SVGUnit(value);
               valid = std::isfinite(length.Value) and set(length);
            }
            break;

         case SVF_origin:
         case SVF_period: {
            std::string_view x, y;
            valid = read_value_pair(value, x, y) and valid_effect_length(x) and valid_effect_length(y);
            if (valid) {
               const auto first = SVGUnit(x), second = SVGUnit(y);
               valid = std::isfinite(first.Value) and std::isfinite(second.Value);
               if (valid and (strhash(name) IS SVF_origin)) {
                  valid = (fx->setOriginX(first) IS ERR::Okay) and (fx->setOriginY(second) IS ERR::Okay);
               }
               else if (valid) {
                  valid = (first.Value >= 0) and (second.Value >= 0) and
                     (fx->setPeriodX(first) IS ERR::Okay) and (fx->setPeriodY(second) IS ERR::Okay);
               }
            }
            break;
         }

         case SVF_seed: {
            auto text = value;
            if (text.starts_with('+')) text.remove_prefix(1);
            int64_t number;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
            valid = (error IS std::errc()) and (end IS text.data() + text.size());
            if (valid) valid = set(number);
            break;
         }

         case SVF_angle:
         case strhash("kernelCycles"):
         case strhash("angleJitter"):
         case strhash("wavelengthJitter"):
         case strhash("phase"):
         case strhash("stripeWidth"):
         case strhash("fieldStrength"):
         case strhash("density"): {
            const auto number = kt::font_traits::parse_number(value);
            valid = number and set(*number);
            break;
         }
      }

      if (not valid) {
         log.warning("Invalid %s '%s' on %s.", attribute.Name.c_str(), attribute.Value.c_str(), Tag.name());
      }
   }

   bind_direction_field(fx, Tag, field_source);

   apply_primitive_colour_space(fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   if (not result_name.empty()) parse_result(Self, fx, result_name);

   if (Tag.hasChildTags()) {
      auto stops = process_gradient_stops(Tag);
      if (stops.size() >= 2) fx->setStops(stops);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feWeave> generates woven cloth with WeaveFX.  Attributes are named after the fields in lower camel-case and the
// output mode is a shared extension attribute in the Kōtuku namespace.  'warpMap' and 'weftMap' refer to earlier
// results.  Invalid values are reported and leave the field's default in place.

ERR svgState::parse_fe_weave(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objWeaveFX *fx;

   if (NewObject(CLASSID::WEAVEFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto read_colour = [this](std::string_view Value, FRGB &Colour) -> bool {
      if (Value.empty() or iequals("none", Value)) return false;
      if ((iequals("currentColor", Value)) or (iequals("currentColour", Value))) {
         return current_colour(Self->Scene->Viewport, Colour);
      }

      VectorPainter painter;
      if (vec::ReadPainter(nullptr, Value, &painter, nullptr) != ERR::Okay) return false;
      Colour = painter.Colour;
      return true;
   };

   std::string result_name;
   for (size_t i = 1; i < Tag.Attribs.size(); i++) {
      const auto &attribute = Tag.Attribs[i];
      auto name = std::string_view(attribute.Name);
      const auto value = kt::font_traits::trim(std::string_view(attribute.Value));
      if (kotuku_attrib(Self, Tag, name) IS "outputMode") name = "outputMode";

      auto find_field = [&](std::string_view Field) { return FindField(fx, kt::fieldhash(Field), nullptr); };
      auto set = [&](auto Value) {
         const auto field = find_field(name);
         return field and (fx->set(field, Value) IS ERR::Okay);
      };

      auto set_map = [&](std::string_view Field) {
         const auto input = Self->Effects.find(std::string(value));
         const auto field = find_field(Field);
         return (input != Self->Effects.end()) and field and (fx->set(field, (const void *)input->second) IS ERR::Okay);
      };

      bool valid = true;
      switch (strhash(name)) {
         case SVF_result:
            result_name = attribute.Value;
            break;

         case SVF_colormap:
         case SVF_colourmap:
            valid = fx->setColourMap(value) IS ERR::Okay;
            break;

         case strhash("draft"):
            valid = set(std::string(value).c_str());
            break;

         case strhash("warpMap"): valid = set_map("WarpMap"); break;
         case strhash("weftMap"): valid = set_map("WeftMap"); break;

         case strhash("warpColour"):
         case strhash("warpColor"): {
            FRGB colour;
            valid = read_colour(value, colour) and (fx->setWarpColour(colour) IS ERR::Okay);
            break;
         }

         case strhash("weftColour"):
         case strhash("weftColor"): {
            FRGB colour;
            valid = read_colour(value, colour) and (fx->setWeftColour(colour) IS ERR::Okay);
            break;
         }

         case strhash("gapColour"):
         case strhash("gapColor"): {
            FRGB colour;
            valid = read_colour(value, colour) and (fx->setGapColour(colour) IS ERR::Okay);
            break;
         }

         case strhash("content"):
            // The US spelling of the colour content is accepted as for the colour attributes.
            if (iequals(value, "color")) {
               valid = fx->setContent(WVK::COLOUR) IS ERR::Okay;
               break;
            }
            [[fallthrough]];
         case strhash("pattern"):
         case strhash("profile"):
         case SVF_fillMode:
         case SVF_resampleMethod:
         case strhash("outputMode"): {
            valid = false;
            if (const auto field = find_field(name)) {
               // Require a named choice.  The generic string setter also accepts numeric values.
               for (auto choice = (const FieldDef *)field->Arg; choice and choice->Name; choice++) {
                  if (iequals(value, choice->Name)) {
                     valid = fx->set(field, choice->Value) IS ERR::Okay;
                     break;
                  }
               }
               // Neighbor is the US spelling of neighbour.
               if ((not valid) and (name IS "resampleMethod") and iequals(value, "neighbor")) {
                  valid = fx->set(field, int(VSM::NEIGHBOUR)) IS ERR::Okay;
               }
            }
            break;
         }

         case SVF_x:
         case SVF_y:
         case SVF_width:
         case SVF_height:
         case strhash("warpSpacing"):
         case strhash("weftSpacing"):
         case strhash("warpWidth"):
         case strhash("weftWidth"):
         case strhash("originX"):
         case strhash("originY"):
         case strhash("wobbleScale"):
            valid = valid_effect_length(value);
            if (valid) {
               const auto length = SVGUnit(value);
               valid = std::isfinite(length.Value) and set(length);
            }
            break;

         case SVF_seed:
         case strhash("floatOver"):
         case strhash("floatUnder"):
         case strhash("twillStep"):
         case strhash("chevronWidth"):
         case strhash("twistPlies"):
         case strhash("periodX"):
         case strhash("periodY"): {
            auto text = value;
            if (text.starts_with('+')) text.remove_prefix(1);
            int64_t number;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
            valid = (error IS std::errc()) and (end IS text.data() + text.size());
            if (valid) valid = (name IS "seed") ? set(number) : (std::in_range<int>(number) and set(int(number)));
            break;
         }

         case SVF_angle:
         case strhash("crimp"):
         case strhash("twist"):
         case strhash("twistDepth"):
         case strhash("fibreDepth"):
         case strhash("fibreScale"):
         case strhash("slub"):
         case strhash("wobble"):
         case strhash("peakHeight"):
         case strhash("gapHeight"):
         case strhash("heightJitter"):
         case strhash("shading"):
         case strhash("hueJitter"):
         case strhash("chromaJitter"):
         case strhash("lightJitter"): {
            const auto number = kt::font_traits::parse_number(value);
            valid = number and set(*number);
            break;
         }
      }

      if (not valid) {
         log.warning("Invalid %s '%s' on %s.", attribute.Name.c_str(), attribute.Value.c_str(), Tag.name());
      }
   }

   apply_primitive_colour_space(fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   if (not result_name.empty()) parse_result(Self, fx, result_name);

   if (Tag.hasChildTags()) {
      auto stops = process_gradient_stops(Tag);
      if (stops.size() >= 2) fx->setStops(stops);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Resolves an SVG href / xlink:href on <xvg:feGradientMap> to a stop-based gradient declaration (or url(#cmap:...))
// and copies its resolved stops or colourmap into the effect at parse time.  Follows gradient href inheritance chains
// with cycle protection and active SVG parameter scopes.

bool svgState::resolve_gradient_map_href(const std::string &Value, objGradientMapFX *Effect, kt::Log &Log) noexcept
{
   if (Value.starts_with("url(#cmap:")) {
      const auto end = Value.find(')');
      if (end != std::string::npos) {
         const auto cmap = Value.substr(5, end - 5);
         if (Effect->setColourMap(cmap) IS ERR::Okay) return true;
      }
      Log.warning("Invalid colourmap reference '%s' on xvg:feGradientMap.", Value.c_str());
      return false;
   }

   auto other = find_href_tag(Self, Value);
   if (not other) {
      Log.warning("Gradient reference '%s' not found on xvg:feGradientMap.", Value.c_str());
      return false;
   }

   const auto tag = svg_tag_hash(*other);
   if ((tag != SVF_linearGradient) and (tag != SVF_radialGradient) and (tag != SVF_conicGradient) and
       (tag != SVF_diamondGradient) and (tag != SVF_contourGradient) and (tag != SVF_distalGradient)) {
      Log.warning("Gradient reference '%s' does not target a stop-based gradient element.", Value.c_str());
      return false;
   }

   if (std::ranges::find(m_gradient_refs, other) != m_gradient_refs.end()) {
      Log.warning("Cyclic gradient reference '%s' on xvg:feGradientMap.", Value.c_str());
      return false;
   }

   m_gradient_refs.push_back(other);
   auto restore_refs = deferred_call([this] { m_gradient_refs.pop_back(); });
   std::optional<ParamScope> paint_scope;
   if (m_param_scope) paint_scope = param_values_only(*m_param_scope);
   ParamGuard param_guard(Self, *other, paint_scope ? &*paint_scope : nullptr);

   if (other->hasChildTags()) {
      auto stops = process_gradient_stops(*other);
      if (stops.size() >= 2) {
         if (Effect->setStops(stops) IS ERR::Okay) return true;
         Log.warning("Invalid gradient stops in reference '%s' on xvg:feGradientMap.", Value.c_str());
         return false;
      }
   }

   std::string next_href;
   for (int a = 1; a < std::ssize(other->Attribs); a++) {
      const auto &val = other->Attribs[a].Value;
      if (val.empty()) continue;
      const auto hash = strhash(other->Attribs[a].Name);
      if (hash IS SVF_href) { next_href = val; break; }
      else if ((hash IS SVF_xlink_href) and next_href.empty()) next_href = val;
   }

   if (not next_href.empty()) return resolve_gradient_map_href(next_href, Effect, Log);

   Log.warning("Gradient reference '%s' defines no colour stops.", Value.c_str());
   return false;
}

//********************************************************************************************************************
// <xvg:feGradientMap> maps a scalar field or an RGBA8 image channel through a colour ramp.  Class attributes are
// unprefixed; invalid values are reported and leave the field's default in place.

ERR svgState::parse_fe_gradient_map(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objGradientMapFX *fx;

   if (NewObject(CLASSID::GRADIENTMAPFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   // SVG 2 href takes precedence over xlink:href when both are present.
   bool has_href = false;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      if ((not Tag.Attribs[a].Value.empty()) and (strhash(Tag.Attribs[a].Name) IS SVF_href)) {
         has_href = true;
         break;
      }
   }

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_channel:
            if (auto channel = read_map_channel(val)) fx->setChannel(*channel);
            else valid = false;
            break;

         case SVF_colourmap:
         case SVF_colormap: valid = (fx->setColourMap(val) IS ERR::Okay); break;

         case SVF_gradient: {
            const auto input = Self->Effects.find(val);
            valid = (input != Self->Effects.end()) and (fx->setGradient(input->second) IS ERR::Okay);
            break;
         }

         case SVF_href:
            resolve_gradient_map_href(val, fx, log);
            break;

         case SVF_xlink_href:
            if (not has_href) resolve_gradient_map_href(val, fx, log);
            break;

         case SVF_inputMin: valid = set_number(val, &objGradientMapFX::setInputMin); break;
         case SVF_inputMax: valid = set_number(val, &objGradientMapFX::setInputMax); break;
         case SVF_repeat:   valid = set_number(val, &objGradientMapFX::setRepeat); break;
         case SVF_offset:   valid = set_number(val, &objGradientMapFX::setOffset); break;

         case SVF_reverse: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("true", text)) fx->setReverse(true);
            else if (iequals("false", text)) fx->setReverse(false);
            else valid = false;
            break;
         }

         case SVF_spreadMethod: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("pad", text) or iequals("clamp", text)) fx->setSpreadMethod(VSPREAD::PAD);
            else if (iequals("repeat", text)) fx->setSpreadMethod(VSPREAD::REPEAT);
            else if (iequals("reflect", text) or iequals("mirror", text)) fx->setSpreadMethod(VSPREAD::REFLECT);
            else if (iequals("clip", text)) fx->setSpreadMethod(VSPREAD::CLIP);
            else valid = false;
            break;
         }

         case SVF_alphaMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("multiply", text)) fx->setAlphaMode(GMA::MULTIPLY);
            else if (iequals("input", text)) fx->setAlphaMode(GMA::INPUT);
            else if (iequals("ramp", text)) fx->setAlphaMode(GMA::RAMP);
            else valid = false;
            break;
         }

         case SVF_interpolation: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("default", text)) fx->setInterpolation(GCI::DEFAULT);
            else if (iequals("oklab", text)) fx->setInterpolation(GCI::OKLAB);
            else if (iequals("oklch", text)) fx->setInterpolation(GCI::OKLCH);
            else if (iequals("pigment", text)) fx->setInterpolation(GCI::PIGMENT);
            else valid = false;
            break;
         }

         case SVF_easing:
            if (auto easing = read_easing(val)) fx->setEasing(*easing);
            else valid = false;
            break;

         case SVF_gamma:      valid = set_number(val, &objGradientMapFX::setGamma); break;
         case SVF_resolution: valid = set_number(val, &objGradientMapFX::setResolution); break;

         case SVF_hueMethod: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("shorter", text)) fx->setHueMethod(GHM::SHORTER);
            else if (iequals("longer", text)) fx->setHueMethod(GHM::LONGER);
            else if (iequals("increasing", text)) fx->setHueMethod(GHM::INCREASING);
            else if (iequals("decreasing", text)) fx->setHueMethod(GHM::DECREASING);
            else valid = false;
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      if (!result_name.empty()) parse_result(Self, fx, result_name);

      if (Tag.hasChildTags()) {
         auto stops = process_gradient_stops(Tag);
         if (stops.size() >= 2) fx->setStops(stops);
      }

      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Reads 1 to 4 finite numbers separated by whitespace or commas, as used by xvg:feMath valueA, valueB and valueC.

static bool read_math_values(std::string_view Value, std::vector<double> &Values) noexcept
{
   Values.clear();
   size_t i = 0;
   while (i < Value.size()) {
      while ((i < Value.size()) and ((Value[i] IS ',') or std::isspace((unsigned char)Value[i]))) i++;
      if (i >= Value.size()) break;
      const auto start = i;
      while ((i < Value.size()) and (Value[i] != ',') and (not std::isspace((unsigned char)Value[i]))) i++;
      const auto number = kt::font_traits::parse_number(Value.substr(start, i - start));
      if ((not number) or (Values.size() >= 4)) return false;
      Values.push_back(*number);
   }
   return not Values.empty();
}

//********************************************************************************************************************
// Operator names for xvg:feMath, in MTH order.  Matching is case-insensitive.

static std::optional<MTH> read_math_operator(std::string_view Value) noexcept
{
   static constexpr std::string_view names[] = {
      "add", "subtract", "multiply", "divide", "modulo", "min", "max", "pow", "hypot", "sqrt", "exp", "log",
      "negate", "abs", "sign", "floor", "ceil", "round", "fract", "sin", "cos", "tan", "asin", "acos", "atan",
      "atan2", "less", "lessEqual", "greater", "greaterEqual", "equal", "notEqual", "lerp", "clamp", "smoothstep",
      "select", "pack", "vecX", "vecY", "length", "dot", "normalise", "position"
   };
   static_assert(std::size(names) IS size_t(MTH::POSITION) + 1);

   Value = kt::font_traits::trim(Value);
   if (iequals(Value, "normalize")) return MTH::NORMALISE;
   for (size_t i = 0; i < std::size(names); i++) {
      if (iequals(Value, names[i])) return MTH(i);
   }
   return std::nullopt;
}

//********************************************************************************************************************
// <xvg:feMath> evaluates pointwise arithmetic over scalar fields, vector fields and colour images with MathFX.
// Class attributes are unprefixed.  The shared outputMode attribute also accepts the Kōtuku namespace.
// Each of in, in2 and in3 accepts 'none' to use its operand's constant.

ERR svgState::parse_fe_math(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objMathFX *fx;

   if (NewObject(CLASSID::MATHFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_operand = [&](const std::string &Value, auto SetType, auto SetProducer) {
      auto set_type = [&](VSF Type) { return (fx->*SetType)(Type) IS ERR::Okay; };

      switch (strhash(Value)) {
         case SVF_none:            return set_type(VSF::NONE);
         case SVF_SourceGraphic:   return set_type(VSF::GRAPHIC);
         case SVF_SourceAlpha:     return set_type(VSF::ALPHA);
         case SVF_BackgroundImage: return set_type(VSF::BKGD);
         case SVF_BackgroundAlpha: return set_type(VSF::BKGD_ALPHA);
         case SVF_FillPaint:
         case SVF_StrokePaint:     return false;
         default:                  break;
      }

      if (auto input = Self->Effects.find(Value); input != Self->Effects.end()) {
         return (fx->*SetProducer)(input->second) IS ERR::Okay;
      }

      // Preserve the unresolved binding so the planner rejects it if the operator needs it.
      set_type(VSF::REFERENCE);
      return false;
   };

   auto set_values = [&](std::string_view Value, auto Setter) {
      std::vector<double> values;
      return read_math_values(Value, values) and ((fx->*Setter)(values) IS ERR::Okay);
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_in:
            valid = set_operand(val, &objMathFX::setSourceType, &objMathFX::setInput);
            break;

         case SVF_in2:
            valid = set_operand(val, &objMathFX::setMixType, &objMathFX::setMix);
            break;

         case SVF_in3:
            valid = set_operand(val, &objMathFX::setThirdType, &objMathFX::setThird);
            break;

         case SVF_operator:
            if (const auto op = read_math_operator(val)) fx->setOperator(*op);
            else valid = false;
            break;

         case SVF_valueA: valid = set_values(val, &objMathFX::setValueA); break;
         case SVF_valueB: valid = set_values(val, &objMathFX::setValueB); break;
         case SVF_valueC: valid = set_values(val, &objMathFX::setValueC); break;

         case SVF_channel:
            if (const auto channel = read_map_channel(val)) fx->setChannel(*channel);
            else valid = false;
            break;

         case SVF_alphaMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("preserve", text)) fx->setAlphaMode(MAM::PRESERVE);
            else if (iequals("component", text)) fx->setAlphaMode(MAM::COMPONENT);
            else if (iequals("opaque", text)) fx->setAlphaMode(MAM::OPAQUE);
            else valid = false;
            break;
         }

         case SVF_domainPolicy: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("zero", text)) fx->setDomainPolicy(MDP::ZERO);
            else if (iequals("error", text)) fx->setDomainPolicy(MDP::ERROR);
            else valid = false;
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;

         default: {
            const auto &name = Tag.Attribs[a].Name;
            if ((name IS "outputMode") or (kotuku_attrib(Self, Tag, name) IS "outputMode")) {
               const auto text = kt::font_traits::trim(std::string_view(val));
               if (iequals("scalar", text) or iequals("height", text)) fx->setOutputMode(FOM::SCALAR);
               else if (iequals("vector", text)) fx->setOutputMode(FOM::VECTOR);
               else if (iequals("image", text) or iequals("colour", text) or iequals("color", text)) {
                  fx->setOutputMode(FOM::IMAGE);
               }
               else valid = false;
            }
            break;
         }
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Reads an xvg:feChannel channel name for a colour model.  The ordinal names apply to every model, and each model
// adds the names of its own components.  In the LAB model 'a' is a* while 'alpha' is the alpha channel.

static std::optional<CHC> read_channel_component(CHM Model, std::string_view Value) noexcept
{
   Value = kt::font_traits::trim(Value);
   if (iequals(Value, "first")) return CHC::FIRST;
   else if (iequals(Value, "second")) return CHC::SECOND;
   else if (iequals(Value, "third")) return CHC::THIRD;
   else if (iequals(Value, "alpha")) return CHC::ALPHA;

   switch (Model) {
      case CHM::RGB:
         if (iequals(Value, "r") or iequals(Value, "red")) return CHC::FIRST;
         else if (iequals(Value, "g") or iequals(Value, "green")) return CHC::SECOND;
         else if (iequals(Value, "b") or iequals(Value, "blue")) return CHC::THIRD;
         break;

      case CHM::HSL:
      case CHM::HSV:
         if (iequals(Value, "h") or iequals(Value, "hue")) return CHC::FIRST;
         else if (iequals(Value, "s") or iequals(Value, "saturation")) return CHC::SECOND;
         else if ((Model IS CHM::HSL) and (iequals(Value, "l") or iequals(Value, "lightness"))) return CHC::THIRD;
         else if ((Model IS CHM::HSV) and (iequals(Value, "v") or iequals(Value, "value"))) return CHC::THIRD;
         break;

      case CHM::LAB:
         if (iequals(Value, "l") or iequals(Value, "l*") or iequals(Value, "lightness")) return CHC::FIRST;
         else if (iequals(Value, "a") or iequals(Value, "a*")) return CHC::SECOND;
         else if (iequals(Value, "b") or iequals(Value, "b*")) return CHC::THIRD;
         break;

      default: break;
   }
   return std::nullopt;
}

//********************************************************************************************************************
// <xvg:feChannel> extracts, assembles or replaces colour model channels with ChannelFX.  Class attributes are
// unprefixed.  The channel attribute is resolved after the other attributes so that model-specific names do not
// depend on attribute order.  Invalid values are reported and leave the field's default in place.

ERR svgState::parse_fe_channel(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objChannelFX *fx;

   if (NewObject(CLASSID::CHANNELFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_component = [&](const std::string &Value, auto SetType, auto SetProducer) {
      auto set_type = [&](VSF Type) { return (fx->*SetType)(Type) IS ERR::Okay; };

      switch (strhash(Value)) {
         case SVF_none:            return set_type(VSF::NONE);
         case SVF_SourceGraphic:   return set_type(VSF::GRAPHIC);
         case SVF_SourceAlpha:     return set_type(VSF::ALPHA);
         case SVF_BackgroundImage: return set_type(VSF::BKGD);
         case SVF_BackgroundAlpha: return set_type(VSF::BKGD_ALPHA);
         case SVF_FillPaint:
         case SVF_StrokePaint:     return false;
         default:                  break;
      }

      if (auto input = Self->Effects.find(Value); input != Self->Effects.end()) {
         return (fx->*SetProducer)(input->second) IS ERR::Okay;
      }

      // Preserve the unresolved binding so the planner rejects it if the operation reads it.
      set_type(VSF::REFERENCE);
      return false;
   };

   auto set_value = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_channel = [&](std::string_view Value, auto Setter) {
      const auto channel = read_map_channel(Value);
      return channel and ((fx->*Setter)(*channel) IS ERR::Okay);
   };

   CHM model = CHM::RGB;
   std::string result_name;
   const std::string *channel_name = nullptr;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_first:  valid = set_component(val, &objChannelFX::setFirstType, &objChannelFX::setFirst); break;
         case SVF_second: valid = set_component(val, &objChannelFX::setSecondType, &objChannelFX::setSecond); break;
         case SVF_third:  valid = set_component(val, &objChannelFX::setThirdType, &objChannelFX::setThird); break;
         case SVF_alpha:  valid = set_component(val, &objChannelFX::setAlphaType, &objChannelFX::setAlpha); break;

         case SVF_operation: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("extract", text)) fx->setOperation(CHO::EXTRACT);
            else if (iequals("assemble", text)) fx->setOperation(CHO::ASSEMBLE);
            else if (iequals("replace", text)) fx->setOperation(CHO::REPLACE);
            else valid = false;
            break;
         }

         case SVF_colourModel:
         case SVF_colorModel: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("rgb", text)) model = CHM::RGB;
            else if (iequals("hsl", text)) model = CHM::HSL;
            else if (iequals("hsv", text)) model = CHM::HSV;
            else if (iequals("lab", text)) model = CHM::LAB;
            else valid = false;
            if (valid) fx->setColourModel(model);
            break;
         }

         case SVF_channel: channel_name = &val; break;

         case SVF_gamutMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("clip", text)) fx->setGamutMode(CGM::CLIP);
            else if (iequals("error", text)) fx->setGamutMode(CGM::ERROR);
            else valid = false;
            break;
         }

         case SVF_firstValue:  valid = set_value(val, &objChannelFX::setFirstValue); break;
         case SVF_secondValue: valid = set_value(val, &objChannelFX::setSecondValue); break;
         case SVF_thirdValue:  valid = set_value(val, &objChannelFX::setThirdValue); break;
         case SVF_alphaValue:  valid = set_value(val, &objChannelFX::setAlphaValue); break;

         case SVF_firstChannel:  valid = set_channel(val, &objChannelFX::setFirstChannel); break;
         case SVF_secondChannel: valid = set_channel(val, &objChannelFX::setSecondChannel); break;
         case SVF_thirdChannel:  valid = set_channel(val, &objChannelFX::setThirdChannel); break;
         case SVF_alphaChannel:  valid = set_channel(val, &objChannelFX::setAlphaChannel); break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
         default: break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   if (channel_name) {
      if (auto channel = read_channel_component(model, *channel_name)) fx->setChannel(*channel);
      else log.warning("Invalid channel '%s' on %s.", channel_name->c_str(), Tag.name());
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// <xvg:feLookup> samples its input at coordinates supplied by earlier results, with LookupFX.  Class attributes are
// unprefixed.  Invalid values are reported and leave the field's default in place.  A coordinate map that conflicts
// with one bound earlier on the element is reported and dropped.

ERR svgState::parse_fe_lookup(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objLookupFX *fx;

   if (NewObject(CLASSID::LOOKUPFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_map = [&](const std::string &Value, auto Setter) {
      const auto input = Self->Effects.find(Value);
      return (input != Self->Effects.end()) and ((fx->*Setter)(input->second) IS ERR::Okay);
   };

   auto set_channel = [&](std::string_view Value, auto Setter) {
      const auto channel = read_map_channel(Value);
      return channel and ((fx->*Setter)(*channel) IS ERR::Okay);
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_xMap:        valid = set_map(val, &objLookupFX::setXMap); break;
         case SVF_yMap:        valid = set_map(val, &objLookupFX::setYMap); break;
         case SVF_coordinates: valid = set_map(val, &objLookupFX::setCoordinates); break;

         case SVF_xChannelSelector: valid = set_channel(val, &objLookupFX::setXChannel); break;
         case SVF_yChannelSelector: valid = set_channel(val, &objLookupFX::setYChannel); break;

         case SVF_coordinateMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("normalised", text) or iequals("normalized", text)) fx->setCoordinateMode(LCM::NORMALISED);
            else if (iequals("primitive", text)) fx->setCoordinateMode(LCM::PRIMITIVE);
            else valid = false;
            break;
         }

         case SVF_scaleX:  valid = set_number(val, &objLookupFX::setScaleX); break;
         case SVF_scaleY:  valid = set_number(val, &objLookupFX::setScaleY); break;
         case SVF_offsetX: valid = set_number(val, &objLookupFX::setOffsetX); break;
         case SVF_offsetY: valid = set_number(val, &objLookupFX::setOffsetY); break;

         // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

         case SVF_edgeMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else if (iequals("repeat", text) or iequals("wrap", text)) fx->setEdgeMode(FEM::REPEAT);
            else if (iequals("mirror", text)) fx->setEdgeMode(FEM::MIRROR);
            else valid = false;
            break;
         }

         case SVF_image_rendering: {
            if ("optimizeSpeed" IS val) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if ("optimizeQuality" IS val) fx->setResampleMethod(VSM::BILINEAR);
            else if (("auto" IS val) or ("inherit" IS val)); // Leave as internal default
            else valid = false;
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   if (const auto value = find_kotuku_attrib(Self, Tag, "resampleMethod")) {
      int method;
      if ((not read_integer_value(*value, method)) or (fx->setResampleMethod(VSM(method)) != ERR::Okay)) {
         log.warning("Unsupported resampleMethod '%s' on %s.", std::string(*value).c_str(), Tag.name());
      }
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// <xvg:feRefraction> refracts its input through a height field, with RefractionFX.  Class attributes are unprefixed.
// Invalid values are reported and leave the field's default in place.  'heightMap' accepts a standard source or an
// earlier result.  'kernelUnitLength' sets both sample spacings; 'unitX' and 'unitY' set one each.

ERR svgState::parse_fe_refraction(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objRefractionFX *fx;

   if (NewObject(CLASSID::REFRACTIONFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      Value = kt::font_traits::trim(Value);
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      Unit length;
      return read_length(Value, length) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

   auto set_edge = [&](std::string_view Value, auto Setter) {
      const auto text = kt::font_traits::trim(Value);
      std::optional<FEM> mode;
      if (iequals("transparent", text) or iequals("none", text)) mode = FEM::TRANSPARENT;
      else if (iequals("clamp", text) or iequals("duplicate", text)) mode = FEM::CLAMP;
      else if (iequals("repeat", text) or iequals("wrap", text)) mode = FEM::REPEAT;
      else if (iequals("mirror", text)) mode = FEM::MIRROR;
      return mode and ((fx->*Setter)(*mode) IS ERR::Okay);
   };

   auto set_height_map = [&](std::string_view Value) {
      const auto text = kt::font_traits::trim(Value);
      switch (strhash(text)) {
         case strhash("none"):     return fx->setHeightMapType(VSF::NONE) IS ERR::Okay;
         case SVF_SourceGraphic:   return fx->setHeightMapType(VSF::GRAPHIC) IS ERR::Okay;
         case SVF_SourceAlpha:     return fx->setHeightMapType(VSF::ALPHA) IS ERR::Okay;
         case SVF_BackgroundImage: return fx->setHeightMapType(VSF::BKGD) IS ERR::Okay;
         case SVF_BackgroundAlpha: return fx->setHeightMapType(VSF::BKGD_ALPHA) IS ERR::Okay;
      }
      const auto input = Self->Effects.find(std::string(text));
      return (input != Self->Effects.end()) and (fx->setHeightMap(input->second) IS ERR::Okay);
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case strhash("heightMap"): valid = set_height_map(val); break;

         case strhash("heightChannel"): {
            const auto channel = read_map_channel(val);
            valid = channel and (fx->setHeightChannel(*channel) IS ERR::Okay);
            break;
         }

         case strhash("heightEdgeMode"): valid = set_edge(val, &objRefractionFX::setHeightEdgeMode); break;
         case SVF_edgeMode:              valid = set_edge(val, &objRefractionFX::setEdgeMode); break;

         case strhash("heightScale"): valid = set_unit(val, &objRefractionFX::setHeightScale); break;
         case strhash("thickness"):   valid = set_unit(val, &objRefractionFX::setThickness); break;
         case strhash("unitX"):       valid = set_unit(val, &objRefractionFX::setUnitX); break;
         case strhash("unitY"):       valid = set_unit(val, &objRefractionFX::setUnitY); break;

         case SVF_kernelUnitLength: {
            std::string_view x, y;
            Unit unit_x, unit_y;
            valid = read_value_pair(val, x, y) and read_length(x, unit_x) and read_length(y, unit_y) and
               (unit_x.Value > 0) and (unit_y.Value > 0) and
               (fx->setUnitX(unit_x) IS ERR::Okay) and (fx->setUnitY(unit_y) IS ERR::Okay);
            break;
         }

         case strhash("outsideIOR"): valid = set_number(val, &objRefractionFX::setOutsideIOR); break;
         case strhash("insideIOR"):  valid = set_number(val, &objRefractionFX::setInsideIOR); break;

         case SVF_image_rendering: {
            if ("optimizeSpeed" IS val) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if ("optimizeQuality" IS val) fx->setResampleMethod(VSM::BILINEAR);
            else if (("auto" IS val) or ("inherit" IS val)); // Leave as internal default
            else valid = false;
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   if (const auto value = find_kotuku_attrib(Self, Tag, "resampleMethod")) {
      int method;
      if ((not read_integer_value(*value, method)) or (fx->setResampleMethod(VSM(method)) != ERR::Okay)) {
         log.warning("Unsupported resampleMethod '%s' on %s.", std::string(*value).c_str(), Tag.name());
      }
   }

   apply_primitive_colour_space(fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feSymmetry> folds its input into a kaleidoscope with SymmetryFX.  Class attributes are unprefixed.  Invalid
// values are reported and leave the field's default in place.  'resampleMethod' accepts the keywords auto, neighbour
// and bilinear, or a VSM value as written by EffectXML under the xvg: prefix.

ERR svgState::parse_fe_symmetry(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objSymmetryFX *fx;

   if (NewObject(CLASSID::SYMMETRYFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      Value = kt::font_traits::trim(Value);
      if (not valid_effect_length(Value)) return false;
      const auto length = SVGUnit(Value);
      return std::isfinite(length.Value) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   auto set_resample = [&](std::string_view Value) {
      const auto text = kt::font_traits::trim(Value);
      int method;
      if (iequals("auto", text)) return fx->setResampleMethod(VSM::AUTO) IS ERR::Okay;
      else if (iequals("neighbour", text) or iequals("neighbor", text)) {
         return fx->setResampleMethod(VSM::NEIGHBOUR) IS ERR::Okay;
      }
      else if (iequals("bilinear", text)) return fx->setResampleMethod(VSM::BILINEAR) IS ERR::Okay;
      else if (read_integer_value(text, method)) return fx->setResampleMethod(VSM(method)) IS ERR::Okay;
      else return false;
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_shape: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("triangle", text)) fx->setShape(SYM::TRIANGLE);
            else if (iequals("square", text)) fx->setShape(SYM::SQUARE);
            else if (iequals("rhombus", text)) fx->setShape(SYM::RHOMBUS);
            else if (iequals("hexagon", text)) fx->setShape(SYM::HEXAGON);
            else valid = false;
            break;
         }

         case strhash("cellWidth"):   valid = set_unit(val, &objSymmetryFX::setCellWidth); break;
         case strhash("cellHeight"):  valid = set_unit(val, &objSymmetryFX::setCellHeight); break;
         case strhash("originX"):     valid = set_unit(val, &objSymmetryFX::setOriginX); break;
         case strhash("originY"):     valid = set_unit(val, &objSymmetryFX::setOriginY); break;
         case strhash("sourceCX"):    valid = set_unit(val, &objSymmetryFX::setSourceCX); break;
         case strhash("sourceCY"):    valid = set_unit(val, &objSymmetryFX::setSourceCY); break;
         case strhash("sourceScale"): valid = set_number(val, &objSymmetryFX::setSourceScale); break;
         case SVF_angle:              valid = set_number(val, &objSymmetryFX::setAngle); break;

         // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

         case SVF_edgeMode: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else if (iequals("repeat", text) or iequals("wrap", text)) fx->setEdgeMode(FEM::REPEAT);
            else if (iequals("mirror", text)) fx->setEdgeMode(FEM::MIRROR);
            else valid = false;
            break;
         }

         case SVF_image_rendering: {
            if ("optimizeSpeed" IS val) fx->setResampleMethod(VSM::NEIGHBOUR);
            else if ("optimizeQuality" IS val) fx->setResampleMethod(VSM::BILINEAR);
            else if (("auto" IS val) or ("inherit" IS val)); // Leave as internal default
            else valid = false;
            break;
         }

         case SVF_resampleMethod: valid = set_resample(val); break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   if (const auto value = find_kotuku_attrib(Self, Tag, "resampleMethod")) {
      if (not set_resample(*value)) {
         log.warning("Unsupported resampleMethod '%s' on %s.", std::string(*value).c_str(), Tag.name());
      }
   }

   apply_primitive_colour_space(fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feEdge> measures the slope of a height field with EdgeFX.  Class attributes are unprefixed, and the shared
// outputMode attribute also accepts the Kōtuku namespace.  Invalid values are reported and leave the field's default
// in place.  'kernelUnitLength' sets both sample spacings; 'unitX' and 'unitY' set one each.

ERR svgState::parse_fe_edge(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objEdgeFX *fx;

   if (NewObject(CLASSID::EDGEFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      Value = kt::font_traits::trim(Value);
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      Unit length;
      return read_length(Value, length) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      auto name = std::string_view(Tag.Attribs[a].Name);
      if (kotuku_attrib(Self, Tag, name) IS "outputMode") name = "outputMode";

      const auto text = kt::font_traits::trim(std::string_view(val));
      bool valid = true;
      switch (strhash(name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_channel: {
            const auto channel = read_map_channel(val);
            valid = channel and (fx->setChannel(*channel) IS ERR::Okay);
            break;
         }

         case SVF_method:
            if (iequals("sobel", text)) fx->setMethod(FDM::SOBEL);
            else if (iequals("scharr", text)) fx->setMethod(FDM::SCHARR);
            else if (iequals("central", text)) fx->setMethod(FDM::CENTRAL);
            else valid = false;
            break;

         case strhash("outputMode"):
            if (iequals("magnitude", text)) fx->setOutputMode(EOM::MAGNITUDE);
            else if (iequals("directional", text)) fx->setOutputMode(EOM::DIRECTIONAL);
            else if (iequals("gradient", text)) fx->setOutputMode(EOM::GRADIENT);
            else if (iequals("normal", text)) fx->setOutputMode(EOM::NORMAL);
            else valid = false;
            break;

         // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

         case SVF_edgeMode:
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else if (iequals("repeat", text) or iequals("wrap", text)) fx->setEdgeMode(FEM::REPEAT);
            else if (iequals("mirror", text)) fx->setEdgeMode(FEM::MIRROR);
            else valid = false;
            break;

         case strhash("strength"):    valid = set_number(val, &objEdgeFX::setStrength); break;
         case SVF_angle:              valid = set_number(val, &objEdgeFX::setAngle); break;
         case strhash("heightScale"): valid = set_unit(val, &objEdgeFX::setHeightScale); break;
         case strhash("unitX"):       valid = set_unit(val, &objEdgeFX::setUnitX); break;
         case strhash("unitY"):       valid = set_unit(val, &objEdgeFX::setUnitY); break;

         case SVF_kernelUnitLength: {
            std::string_view x, y;
            Unit unit_x, unit_y;
            valid = read_value_pair(val, x, y) and read_length(x, unit_x) and read_length(y, unit_y) and
               (unit_x.Value > 0) and (unit_y.Value > 0) and
               (fx->setUnitX(unit_x) IS ERR::Okay) and (fx->setUnitY(unit_y) IS ERR::Okay);
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_colour_space(fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feMotionBlur> blurs its input along a direction with MotionBlurFX.  Class attributes are unprefixed.  Invalid
// values are reported and leave the field's default in place.

ERR svgState::parse_fe_motion_blur(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objMotionBlurFX *fx;

   if (NewObject(CLASSID::MOTIONBLURFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      const auto text = kt::font_traits::trim(std::string_view(val));
      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_length:
            valid = valid_effect_length(text) and (fx->setLength(SVGUnit(text)) IS ERR::Okay);
            break;

         case SVF_angle:          valid = set_number(text, &objMotionBlurFX::setAngle); break;
         case strhash("spread"): valid = set_number(text, &objMotionBlurFX::setSpread); break;

         case strhash("kernel"):
            if (iequals("gaussian", text)) fx->setKernel(MBK::GAUSSIAN);
            else if (iequals("box", text)) fx->setKernel(MBK::BOX);
            else valid = false;
            break;

         // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

         case SVF_edgeMode:
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else if (iequals("repeat", text) or iequals("wrap", text)) fx->setEdgeMode(FEM::REPEAT);
            else if (iequals("mirror", text)) fx->setEdgeMode(FEM::MIRROR);
            else valid = false;
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_colour_space(fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:feRadialBlur> blurs its input along rays from a centre or arcs around it with RadialBlurFX.  Class attributes
// are unprefixed.  Invalid values are reported and leave the field's default in place.

ERR svgState::parse_fe_radial_blur(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objRadialBlurFX *fx;

   if (NewObject(CLASSID::RADIALBLURFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_unit = [&](std::string_view Value, auto Setter) {
      if (not valid_effect_length(Value)) return false;
      const auto length = SVGUnit(Value);
      return std::isfinite(length.Value) and ((fx->*Setter)(length) IS ERR::Okay);
   };

   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      const auto text = kt::font_traits::trim(std::string_view(val));
      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_mode:
            if (iequals("zoom", text)) fx->setMode(RBM::ZOOM);
            else if (iequals("spin", text)) fx->setMode(RBM::SPIN);
            else valid = false;
            break;

         case SVF_cx:            valid = set_unit(text, &objRadialBlurFX::setCX); break;
         case SVF_cy:            valid = set_unit(text, &objRadialBlurFX::setCY); break;
         case strhash("zoom"):   valid = set_number(text, &objRadialBlurFX::setZoom); break;
         case SVF_angle:         valid = set_number(text, &objRadialBlurFX::setAngle); break;

         // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

         case SVF_edgeMode:
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else if (iequals("repeat", text) or iequals("wrap", text)) fx->setEdgeMode(FEM::REPEAT);
            else if (iequals("mirror", text)) fx->setEdgeMode(FEM::MIRROR);
            else valid = false;
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_colour_space(fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************
// <xvg:fePercentile> replaces each pixel with a percentile of its neighbourhood with PercentileFX.  Class attributes
// are unprefixed.  Invalid values are reported and leave the field's default in place.  'radius' sets both radii;
// 'radiusX' and 'radiusY' override their respective axes.

ERR svgState::parse_fe_percentile(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objPercentileFX *fx;

   if (NewObject(CLASSID::PERCENTILEFX, &fx) != ERR::Okay) return ERR::NewObject;
   if (auto error = SetOwner(fx, Filter); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   auto read_radius = [&](std::string_view Value, Unit &Length) {
      Value = kt::font_traits::trim(Value);
      if (not valid_effect_length(Value)) return false;
      const Unit length = SVGUnit(Value);
      if ((not std::isfinite(length.Value)) or (length.Value < 0)) return false;
      Length = length;
      return true;
   };

   Unit radius_x_override, radius_y_override;
   std::string result_name;
   for (int a = 1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      const auto text = kt::font_traits::trim(std::string_view(val));
      bool valid = true;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_in: parse_input_source(Self, fx, val); break;

         case SVF_radius: {
            std::string_view x, y;
            Unit radius_x, radius_y;
            valid = read_value_pair(val, x, y) and read_radius(x, radius_x) and read_radius(y, radius_y) and
               (fx->setRadiusX(radius_x) IS ERR::Okay) and (fx->setRadiusY(radius_y) IS ERR::Okay);
            break;
         }

         case strhash("radiusX"): valid = read_radius(val, radius_x_override); break;
         case strhash("radiusY"): valid = read_radius(val, radius_y_override); break;

         case strhash("percentile"): {
            const auto number = kt::font_traits::parse_number(text);
            valid = number and (fx->setPercentile(*number) IS ERR::Okay);
            break;
         }

         case strhash("kernelShape"):
            if (iequals("rectangle", text)) fx->setKernelShape(MKS::RECTANGLE);
            else if (iequals("ellipse", text)) fx->setKernelShape(MKS::ELLIPSE);
            else if (iequals("cross", text)) fx->setKernelShape(MKS::CROSS);
            else valid = false;
            break;

         case strhash("rankMode"):
            if (iequals("luminance", text)) fx->setRankMode(PRM::LUMINANCE);
            else if (iequals("alpha", text)) fx->setRankMode(PRM::ALPHA);
            else if (iequals("components", text)) fx->setRankMode(PRM::COMPONENTS);
            else valid = false;
            break;

         case strhash("alphaMode"):
            if (iequals("preserve", text)) fx->setAlphaMode(PAM::PRESERVE);
            else if (iequals("ranked", text)) fx->setAlphaMode(PAM::RANKED);
            else valid = false;
            break;

         // The feConvolveMatrix keywords none, duplicate and wrap are accepted as aliases.

         case SVF_edgeMode:
            if (iequals("transparent", text) or iequals("none", text)) fx->setEdgeMode(FEM::TRANSPARENT);
            else if (iequals("clamp", text) or iequals("duplicate", text)) fx->setEdgeMode(FEM::CLAMP);
            else if (iequals("repeat", text) or iequals("wrap", text)) fx->setEdgeMode(FEM::REPEAT);
            else if (iequals("mirror", text)) fx->setEdgeMode(FEM::MIRROR);
            else valid = false;
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_result: result_name = val; break;
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   if (radius_x_override.defined()) fx->setRadiusX(radius_x_override);
   if (radius_y_override.defined()) fx->setRadiusY(radius_y_override);

   apply_primitive_colour_space(fx, Tag);
   if (auto error = fx->init(); error != ERR::Okay) {
      FreeResource(fx);
      return error;
   }

   parse_fe_param_maps(Filter, fx, Tag);
   if (not result_name.empty()) parse_result(Self, fx, result_name);
   return ERR::Okay;
}

//********************************************************************************************************************

ERR svgState::parse_fe_component_xfer(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objRemapFX *fx;

   if (NewObject(CLASSID::REMAPFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
      }
   }

   for (auto &child : Tag.Children) {
      auto child_name = svg_local_name(child);
      if (wildcmp("feFunc?", std::string(child_name))) {
         auto cmp = CMP::NIL;
         switch(child_name[6]) {
            case 'R': cmp = CMP::RED; break;
            case 'G': cmp = CMP::GREEN; break;
            case 'B': cmp = CMP::BLUE; break;
            case 'A': cmp = CMP::ALPHA; break;
            default:
               log.warning("Invalid feComponentTransfer element %s", child.name());
               return ERR::InvalidData;
         }

         uint32_t type = 0;
         int mask = 0xff;
         double amp = 1.0, offset = 0, exp = 1.0, slope = 1.0, intercept = 0.0;
         kt::vector<double> values;
         for (int a=1; a < std::ssize(child.Attribs); a++) {
            switch(strhash(child.Attribs[a].Name)) {
               case SVF_type:        type = strhash(child.Attribs[a].Value); break;
               case SVF_amplitude:   read_numseq(child.Attribs[a].Value, { &amp }); break;
               case SVF_intercept:   read_numseq(child.Attribs[a].Value, { &intercept }); break;
               case SVF_slope:       read_numseq(child.Attribs[a].Value, { &slope }); break;
               case SVF_exponent:    read_numseq(child.Attribs[a].Value, { &exp }); break;
               case SVF_offset:      read_numseq(child.Attribs[a].Value, { &offset }); break;
               case SVF_mask:        svtonum(child.Attribs[a].Value, mask); break;
               case SVF_tableValues: {
                  values = read_array<double>(child.Attribs[a].Value);
                  break;
               }
               default: {
                  const auto local = kotuku_attrib(Self, child, child.Attribs[a].Name);
                  if (local IS "mask") svtonum(child.Attribs[a].Value, mask);
                  else if (local != "type") {
                     log.warning("Unknown %s attribute %s", child.name(), child.Attribs[a].Name.c_str());
                  }
                  break;
               }
            }
         }

         if (const auto extension = find_kotuku_attrib(Self, child, "type")) type = strhash(*extension);

         if (type) {
            // An empty tableValues list is equivalent to the identity function for table and discrete types.

            if (((type IS SVF_table) or (type IS SVF_discrete)) and (values.empty())) type = SVF_identity;

            ERR error;
            switch(type) {
               case SVF_table:    error = fx->selectTable(cmp, values); break;
               case SVF_linear:   error = fx->selectLinear(cmp, slope, intercept);  break;
               case SVF_gamma:    error = fx->selectGamma(cmp, amp, offset, exp);  break;
               case SVF_discrete: error = fx->selectDiscrete(cmp, values);  break;
               case SVF_identity: error = fx->selectIdentity(cmp); break;
               // The following additions are specific to Kotuku and not SVG compatible.
               case SVF_invert:   error = fx->selectInvert(cmp); break;
               case SVF_mask:     error = fx->selectMask(cmp, mask); break;
               default:
                  log.warning("feComponentTransfer type invalid.");
                  return ERR::InvalidValue;
            }

            if (error != ERR::Okay) {
               log.warning("Failed to apply the %s transfer function: %s", child.name(), GetErrorMsg(error));
            }
         }
         else {
            log.warning("feComponentTransfer requires a type.");
            return ERR::FieldNotSet;
         }
      }
      else log.warning("Unrecognised feComponentTransfer child node '%s'", child.name());
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_composite(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objCompositeFX *fx;

   if (NewObject(CLASSID::COMPOSITEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   const auto extension_mode = find_kotuku_attrib(Self, Tag, "mode");
   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      const auto &name = Tag.Attribs[a].Name;
      if (extension_mode and (name IS "mode")) continue;
      auto hash = strhash(name);
      if (const auto local = kotuku_attrib(Self, Tag, name); not local.empty()) {
         switch (strhash(local)) {
            case SVF_mode:
            case SVF_k1:
            case SVF_k2:
            case SVF_k3:
            case SVF_k4: hash = strhash(local); break;
         }
      }
      switch (hash) {
         case SVF_mode:
         case SVF_operator: {
            switch (strhash(val)) {
               // SVG Operator types
               case SVF_normal:
               case SVF_over:       fx->setOperator(OP::OVER); break;
               case SVF_in:         fx->setOperator(OP::IN); break;
               case SVF_out:        fx->setOperator(OP::OUT); break;
               case SVF_atop:       fx->setOperator(OP::ATOP); break;
               case SVF_xor:        fx->setOperator(OP::XOR); break;
               case SVF_arithmetic: fx->setOperator(OP::ARITHMETIC); break;
               // SVG Mode types
               case SVF_screen:   fx->setOperator(OP::SCREEN); break;
               case SVF_multiply: fx->setOperator(OP::MULTIPLY); break;
               case SVF_lighten:  fx->setOperator(OP::LIGHTEN); break;
               case SVF_darken:   fx->setOperator(OP::DARKEN); break;
               // Kotuku modes
               case SVF_invertRGB:  fx->setOperator(OP::INVERT_RGB); break;
               case SVF_invert:     fx->setOperator(OP::INVERT); break;
               case SVF_contrast:   fx->setOperator(OP::CONTRAST); break;
               case strhash("colour-dodge"):
               case strhash("color-dodge"):
               case SVF_dodge:      fx->setOperator(OP::DODGE); break;
               case strhash("colour-burn"):
               case strhash("color-burn"):
               case SVF_burn:       fx->setOperator(OP::BURN); break;
               case strhash("hard-light"):
               case SVF_hardLight:  fx->setOperator(OP::HARD_LIGHT); break;
               case strhash("soft-light"):
               case SVF_softLight:  fx->setOperator(OP::SOFT_LIGHT); break;
               case SVF_difference: fx->setOperator(OP::DIFFERENCE); break;
               case SVF_exclusion:  fx->setOperator(OP::EXCLUSION); break;
               case SVF_plus:       fx->setOperator(OP::PLUS); break;
               case SVF_minus:      fx->setOperator(OP::MINUS); break;
               case SVF_overlay:    fx->setOperator(OP::OVERLAY); break;
               default:
                  log.warning("Composite operator '%s' not recognised.", val.c_str());
                  FreeResource(fx);
                  return ERR::InvalidValue;
            }
            break;
         }

         case SVF_k1: {
            double k1;
            read_numseq(val, { &k1 });
            fx->setK1(k1);
            break;
         }

         case SVF_k2: {
            double k2;
            read_numseq(val, { &k2 });
            fx->setK2(k2);
            break;
         }

         case SVF_k3: {
            double k3;
            read_numseq(val, { &k3 });
            fx->setK3(k3);
            break;
         }

         case SVF_k4: {
            double k4;
            read_numseq(val, { &k4 });
            fx->setK4(k4);
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_in2:    parse_input_mix(Self, fx, val); break;
         case SVF_result: result_name = val; break;
      }
   }

   if (const auto amount = find_kotuku_attrib(Self, Tag, "amount")) {
      const auto number = kt::font_traits::parse_number(*amount);
      if ((not number) or (fx->setAmount(*number) != ERR::Okay)) {
         FreeResource(fx);
         return log.warning(ERR::InvalidValue);
      }
   }

   if (const auto output = find_kotuku_attrib(Self, Tag, "outputMode")) {
      if (iequals(*output, "height")) fx->setOutputMode(FOM::HEIGHT);
      else if (not iequals(*output, "image")) log.warning("Invalid composite outputMode '%s'.", output->c_str());
   }

   if (const auto mask = find_kotuku_attrib(Self, Tag, "amountMask")) {
      const auto input = Self->Effects.find(*mask);
      if ((input IS Self->Effects.end()) or (fx->setAmountMask(input->second) != ERR::Okay)) {
         log.warning("Invalid composite amount mask '%s'.", mask->c_str());
         FreeResource(fx);
         return ERR::InvalidValue;
      }
   }

   // SVG's second input has the same default as 'in': the previous result, or SourceGraphic.

   if (fx->MixType IS VSF::NIL) {
      if (fx->Prev) fx->setMix(fx->Prev);
      else fx->setMixType(VSF::GRAPHIC);
   }

   apply_primitive_colour_space(fx, Tag);

   if (!fx->init()) {
      for (const auto &child : Tag.Children) parse_definition_animation(child, fx, SVF_in);
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_flood(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objFloodFX *fx;

   if (NewObject(CLASSID::FLOODFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   ERR error = ERR::Okay;
   std::string result_name;
   for (int a=1; (a < std::ssize(Tag.Attribs)) and (!error); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_flood_color:
         case SVF_flood_colour: {
            VectorPainter painter;
            if (iequals("currentColor", val) or iequals("currentColour", val)) {
               if (current_colour(Self->Scene->Viewport, painter.Colour)) error = fx->setColour(painter.Colour);
            }
            else if (!vec::ReadPainter(nullptr, val, &painter, nullptr)) error = fx->setColour(painter.Colour);
            break;
         }

         case SVF_flood_opacity: {
            error = fx->setOpacity(std::clamp(svtonum<double>(val), 0.0, 1.0));
            break;
         }

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
      }
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return log.warning(error);
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_turbulence(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objTurbulenceFX *fx;

   if (NewObject(CLASSID::TURBULENCEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   // Preserve the standard kernel for ordinary feTurbulence.  A valid parameter map can opt in to extensions in
   // a scene that permits them.

   fx->setCompliance(((Self->Scene) and (Self->Scene->Compliance IS VSC::SVG1)) ? FXC::SVG1 : FXC::SVG2);

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_baseFrequency: {
            double bfx = -1, bfy = -1;
            read_numseq(val, { &bfx, &bfy });
            if (bfx < 0) bfx = 0;
            if (bfy < 0) bfy = bfx;
            fx->setFX(bfx);
            fx->setFY(bfy);
            break;
         }

         case SVF_numOctaves: fx->setOctaves(svtonum<int>(val)); break;
         case SVF_seed: fx->setSeed(svtonum<int>(val)); break;
         case SVF_stitchTiles: fx->setStitch(iequals("stitch", val)); break;

         case SVF_type:
            if (iequals("fractalNoise", val)) fx->setType(TB::NOISE);
            else fx->setType(TB::NIL);
            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
         default:
            if (iequals("height", val) and (kotuku_attrib(Self, Tag, Tag.Attribs[a].Name) IS "outputMode")) {
               fx->setOutputMode(FOM::HEIGHT);
            }
            break;
      }
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      if (parse_fe_param_maps(Filter, fx, Tag)) {
         if (auto error = fx->setCompliance(FXC::NONE); error != ERR::Okay) {
            FreeResource(fx);
            return log.warning(error);
         }
      }
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// <xvg:feFractalNoise> is the extended form of feTurbulence, giving access to the Kōtuku extensions of TurbulenceFX.
// Class attributes are unprefixed and their defaults are the class defaults.  As for xvg:feCellular, the shared
// outputMode attribute also accepts the Kōtuku namespace.  Invalid values are reported and leave the field's default
// in place.

ERR svgState::parse_fe_fractal_noise(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objTurbulenceFX *fx;

   if (NewObject(CLASSID::TURBULENCEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);
   fx->setCompliance(FXC::NONE);

   auto set_number = [&](std::string_view Value, auto Setter) {
      const auto number = kt::font_traits::parse_number(Value);
      return number and ((fx->*Setter)(*number) IS ERR::Okay);
   };

   auto set_integer = [&](std::string_view Value, auto Setter) {
      int number;
      return read_integer_value(Value, number) and ((fx->*Setter)(number) IS ERR::Okay);
   };

   auto read_length = [&](std::string_view Value, Unit &Length) {
      if (not valid_effect_length(Value)) return false;
      Length = SVGUnit(Value);
      return std::isfinite(Length.Value);
   };

   auto set_output_mode = [&](std::string_view Value) {
      const auto text = kt::font_traits::trim(Value);
      if (iequals("height", text)) fx->setOutputMode(FOM::HEIGHT);
      else if (iequals("image", text)) fx->setOutputMode(FOM::IMAGE);
      else return false;
      return true;
   };

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      bool valid = true;
      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_baseFrequency: {
            std::string_view x, y;
            valid = read_value_pair(val, x, y);
            if (valid) {
               const auto freq_x = kt::font_traits::parse_number(x);
               const auto freq_y = kt::font_traits::parse_number(y);
               valid = freq_x and freq_y and std::isfinite(*freq_x) and std::isfinite(*freq_y) and
                  (*freq_x >= 0) and (*freq_y >= 0) and
                  (fx->setFX(*freq_x) IS ERR::Okay) and (fx->setFY(*freq_y) IS ERR::Okay);
            }
            break;
         }

         case SVF_numOctaves: {
            int octaves;
            valid = read_integer_value(val, octaves) and (octaves >= 0) and (octaves <= 30) and
               (fx->setOctaves(octaves) IS ERR::Okay);
            break;
         }
         case SVF_seed:        valid = set_integer(val, &objTurbulenceFX::setSeed); break;

         case SVF_stitchTiles: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("stitch", text)) fx->setStitch(true);
            else if (iequals("noStitch", text)) fx->setStitch(false);
            else valid = false;
            break;
         }

         case SVF_type: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("fractalNoise", text)) fx->setType(TB::NOISE);
            else if (iequals("turbulence", text)) fx->setType(TB::TURBULENCE);
            else if (iequals("billow", text)) fx->setType(TB::BILLOW);
            else if (iequals("ridged", text)) fx->setType(TB::RIDGED);
            else valid = false;
            break;
         }

         case SVF_persistence: valid = set_number(val, &objTurbulenceFX::setPersistence); break;
         case SVF_lacunarity:  valid = set_number(val, &objTurbulenceFX::setLacunarity); break;
         case SVF_amplitude:   valid = set_number(val, &objTurbulenceFX::setAmplitude); break;
         case SVF_offset:      valid = set_number(val, &objTurbulenceFX::setOffset); break;
         case SVF_angle:       valid = set_number(val, &objTurbulenceFX::setAngle); break;

         case SVF_normalise: {
            const auto text = kt::font_traits::trim(std::string_view(val));
            if (iequals("true", text)) fx->setNormalise(true);
            else if (iequals("false", text)) fx->setNormalise(false);
            else valid = false;
            break;
         }

         case SVF_origin: {
            std::string_view x, y;
            Unit origin_x, origin_y;
            valid = read_value_pair(val, x, y) and read_length(x, origin_x) and read_length(y, origin_y) and
               (fx->setOriginX(origin_x) IS ERR::Okay) and (fx->setOriginY(origin_y) IS ERR::Okay);
            break;
         }

         case SVF_period: {
            std::string_view x, y;
            int px, py;
            valid = read_value_pair(val, x, y) and read_effect_period(x, px) and read_effect_period(y, py) and
               (fx->setPeriodX(px) IS ERR::Okay) and (fx->setPeriodY(py) IS ERR::Okay);
            break;
         }

         case SVF_phase:       valid = set_number(val, &objTurbulenceFX::setPhase); break;
         case SVF_phasePeriod: valid = set_integer(val, &objTurbulenceFX::setPhasePeriod); break;

         case SVF_colourmap:
         case SVF_colormap: valid = (fx->setColourMap(val) IS ERR::Okay); break;
         case SVF_x:        fx->setX(SVGUnit(val)); break;
         case SVF_y:        fx->setY(SVGUnit(val)); break;
         case SVF_width:    fx->setWidth(SVGUnit(val)); break;
         case SVF_height:   fx->setHeight(SVGUnit(val)); break;
         case SVF_in:       parse_input_source(Self, fx, val); break;
         case SVF_result:   result_name = val; break;

         default: {
            const auto &name = Tag.Attribs[a].Name;
            if ((name IS "outputMode") or (kotuku_attrib(Self, Tag, name) IS "outputMode")) {
               valid = set_output_mode(val);
            }
            break;
         }
      }

      if (not valid) log.warning("Invalid %s '%s' on %s.", Tag.Attribs[a].Name.c_str(), val.c_str(), Tag.name());
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      parse_fe_param_maps(Filter, fx, Tag);
      if (!result_name.empty()) parse_result(Self, fx, result_name);

      if (Tag.hasChildTags()) {
         auto stops = process_gradient_stops(Tag);
         if (stops.size() >= 2) fx->setStops(stops);
      }

      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************

ERR svgState::parse_fe_morphology(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objMorphologyFX *fx;

   if (NewObject(CLASSID::MORPHOLOGYFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   std::string result_name;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_radius: {
            // A single value applies to both axes.  Negative values are in error and leave the default of zero,
            // which disables the effect.

            double x = -1, y = std::numeric_limits<double>::quiet_NaN();
            read_numseq(val, { &x, &y });
            if (std::isnan(y)) y = x;
            if (x > 0) fx->setRadiusX(x);
            if (y > 0) fx->setRadiusY(y);
            break;
         }

         case SVF_operator:
            switch(strhash(val)) {
               case SVF_erode:  fx->setOperator(MOP::ERODE); break;
               case SVF_dilate: fx->setOperator(MOP::DILATE); break;
               default: log.warning("Invalid morphology operator '%s'", val.c_str()); break;
            }

            break;

         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_in:     parse_input_source(Self, fx, val); break;
         case SVF_result: result_name = val; break;
         default: {
            const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            if (local IS "kernelShape") {
               if (iequals("ellipse", val)) fx->setKernelShape(MKS::ELLIPSE);
               else if (iequals("cross", val)) fx->setKernelShape(MKS::CROSS);
               else if (iequals("rectangle", val)) fx->setKernelShape(MKS::RECTANGLE);
               else log.warning("Invalid morphology kernel shape '%s'.", val.c_str());
            }
            else if (local IS "channelMode") {
               if (iequals("alpha", val)) fx->setChannelMode(MCM::ALPHA);
               else if (iequals("components", val)) fx->setChannelMode(MCM::COMPONENTS);
               else log.warning("Invalid morphology channel mode '%s'.", val.c_str());
            }
            break;
         }
      }
   }

   apply_primitive_colour_space(fx, Tag);
   if (!fx->init()) {
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
   else {
      FreeResource(fx);
      return ERR::Init;
   }
}

//********************************************************************************************************************
// Reads the xvg:viewBox="x y width height" extension of feImage.  Values may be separated by whitespace or
// commas.

template<class Effect>
static ERR parse_filter_view_box(extSVG *Self, const XTag &Tag, Effect *FX)
{
   const auto attr = find_kotuku_attrib(Self, Tag, "viewBox");
   if (not attr) return ERR::Okay;

   std::string_view value(*attr);
   double fields[4] = { 0, 0, 0, 0 };
   for (auto &field : fields) {
      value = next_value(value);
      if (value.empty()) return ERR::InvalidValue;
      auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), field);
      if (error != std::errc()) return ERR::InvalidValue;
      value.remove_prefix(end - value.data());
      if ((not value.empty()) and (value.front() > 0x20) and (value.front() != ',')) return ERR::InvalidValue;
   }
   if (not next_value(value).empty()) return ERR::InvalidValue;

   return FX->setViewBox(std::span<const double>(fields));
}

//********************************************************************************************************************
// This code replaces feImage elements where the href refers to a resource name.

ERR svgState::parse_fe_source(objVectorFilter *Filter, XTag &Tag, std::string_view Reference) noexcept
{
   kt::Log log(__FUNCTION__);
   objSourceFX *fx;

   if (NewObject(CLASSID::SOURCEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   bool required = false;
   std::string result_name;

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;
         case SVF_preserveAspectRatio: fx->setAspectRatio(parse_aspect_ratio(val)); break;
         case SVF_externalResourcesRequired: required = iequals("true", val); break;
         case SVF_result: result_name = val; break;
         default: {
            if ((not Self->Scene) or (Self->Scene->Compliance IS VSC::NONE)) {
               const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
               if (local IS "outputMode") {
                  if (iequals("height", val)) fx->setOutputMode(FOM::HEIGHT);
                  else if (iequals("image", val)) fx->setOutputMode(FOM::IMAGE);
                  else log.warning("Invalid outputMode '%s' on %s.", val.c_str(), Tag.name());
               }
            }
            break;
         }
      }
   }

   auto error = parse_filter_view_box(Self, Tag, fx);
   objVector *vector = nullptr;
   OBJECTPTR def = nullptr;
   if (error != ERR::Okay) {
      FreeResource(fx);
      return required ? log.warning(error) : ERR::Okay;
   }
   if (!Reference.empty()) {
      if (Self->Scene->findDef(Reference, &def) IS ERR::Okay) vector = (objVector *)def;
      else {
         // The reference is not an existing vector but should be a pre-registered declaration that would allow
         // us to create it.  Note that creation only occurs once.  Subsequent use of the ID will result in the
         // live reference being found.

         if (auto tagref = find_href_tag(Self, Reference)) {
            auto state = *this;
            state.m_processing_definition = true;
            state.process_tag(*tagref, Tag, Self->Scene, vector);
         }
         else log.warning("Element id '%.*s' not found.", int(Reference.size()), Reference.data());
      }

      if (vector) {
         error = fx->setSourceName(Reference);
         if (error IS ERR::Okay) {
            apply_primitive_colour_space(fx, Tag);
            error = fx->init();
         }
         if (error IS ERR::Okay) {
            if (!result_name.empty()) parse_result(Self, fx, result_name);
            return ERR::Okay;
         }
      }
      else error = ERR::Search;
   }
   else error = ERR::FieldNotSet;

   FreeResource(fx);
   if (required) return log.warning(error);
   return ERR::Okay; // Default behaviour is not to force a failure despite the error.
}

//********************************************************************************************************************

ERR svgState::parse_fe_image(objVectorFilter *Filter, XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);

   // SVG 2's href takes precedence over xlink:href.  A fragment reference uses SourceFX.
   std::string_view reference;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      if (iequals("href", Tag.Attribs[a].Name)) {
         reference = Tag.Attribs[a].Value;
         break;
      }
      if (iequals("xlink:href", Tag.Attribs[a].Name)) reference = Tag.Attribs[a].Value;
   }
   if (reference.starts_with('#')) return parse_fe_source(Filter, Tag, reference);

   objImageFX *fx;
   if (NewObject(CLASSID::IMAGEFX, &fx) != ERR::Okay) return ERR::NewObject;
   SetOwner(fx, Filter);

   bool image_required = false;
   std::string result_name;

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_x:      fx->setX(SVGUnit(val)); break;
         case SVF_y:      fx->setY(SVGUnit(val)); break;
         case SVF_width:  fx->setWidth(SVGUnit(val)); break;
         case SVF_height: fx->setHeight(SVGUnit(val)); break;

         case SVF_image_rendering: {
            if ("optimizeSpeed" IS val) fx->setResampleMethod(VSM::BILINEAR);
            else if ("optimizeQuality" IS val) fx->setResampleMethod(VSM::LANCZOS);
            else if ("auto" IS val);
            else if ("inherit" IS val);
            else log.warning("Unrecognised image-rendering option '%s'", val.c_str());
            break;
         }

         case SVF_preserveAspectRatio:
            fx->setAspectRatio(parse_aspect_ratio(val));
            break;

         case SVF_externalResourcesRequired: // If true and the image cannot be loaded, return a fatal error code.
            if (iequals("true", val)) image_required = true;
            break;

         case SVF_result: result_name = val; break;
         default: {
            const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            if ((local IS "outputMode") and iequals("height", val)) fx->setOutputMode(FOM::HEIGHT);
            else if (local IS "heightChannel") {
               if (const auto channel = read_map_channel(val); channel) fx->setHeightChannel(*channel);
               else log.warning("Invalid heightChannel '%s' on %s.", val.c_str(), Tag.name());
            }
            break;
         }
      }
   }

   auto error = parse_filter_view_box(Self, Tag, fx);
   if ((error IS ERR::Okay) and (not reference.empty())) {
      if (not safe_filter_path(reference)) {
         FreeResource(fx);
         return log.warning(ERR::InvalidValue);
      }

      std::string path(folder(Self));
      path += reference;
      error = fx->setPath(path);
      if (error IS ERR::Okay) {
         const auto field = FindField(fx, kt::fieldhash("ImageHref"), nullptr);
         error = field ? fx->set(field, reference) : ERR::UnsupportedField;
      }
   }

   parse_filter_resampling(Self, Tag, fx);
   if (error IS ERR::Okay) apply_primitive_colour_space(fx, Tag);
   if (error IS ERR::Okay) error = fx->init();
   if (error != ERR::Okay) {
      FreeResource(fx);
      if (image_required) return error;
      else return ERR::Okay;
   }
   else {
      if (!result_name.empty()) parse_result(Self, fx, result_name);
      return ERR::Okay;
   }
}

//********************************************************************************************************************

void svgState::proc_filter(XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);

   objVectorFilter *filter;
   std::string id;

   if (!NewObject(CLASSID::VECTORFILTER, &filter)) {
      filter->setOwner(Self->Scene->UID);
      filter->setName("SVGFilter");
      filter->setUnits(VUNIT::BOUNDING_BOX);
      filter->setColourSpace(VCS::LINEAR_RGB);

      for (int a=1; a < std::ssize(Tag.Attribs); a++) {
         auto &val = Tag.Attribs[a].Value;
         if (val.empty()) continue;

         int j;
         for (j=0; Tag.Attribs[a].Name[j] and (Tag.Attribs[a].Name[j] != ':'); j++);
         if (Tag.Attribs[a].Name[j] IS ':') {
            const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
            if (local IS "opacity") filter->setOpacity(svtonum<double>(val));
            else if ((local IS "aspectRatio") and (val IS "none")) filter->setAspectRatio(VFA::NONE);
            continue;
         }

         switch(strhash(Tag.Attribs[a].Name)) {
            case SVF_filterUnits:
               if (iequals("userSpaceOnUse", val)) filter->Units = VUNIT::USERSPACE;
               else if (iequals("objectBoundingBox", val)) filter->Units = VUNIT::BOUNDING_BOX;
               break;

            case SVF_id:     id = val; break;

            case SVF_x:       filter->setX(SVGUnit(val)); break;
            case SVF_y:       filter->setY(SVGUnit(val)); break;
            case SVF_width:   filter->setWidth(SVGUnit(val)); break;
            case SVF_height:  filter->setHeight(SVGUnit(val)); break;
            case SVF_opacity: filter->setOpacity(std::clamp(svtonum<double>(val), 0.0, 1.0)); break;

            case SVF_filterRes: {
               double x = 0, y = 0;
               read_numseq(val, { &x, &y });
               filter->setResX(int(x));
               filter->setResY(int(y));
               break;
            }

            case SVF_colour_interpolation_filters:
            case SVF_color_interpolation_filters: // The default is linearRGB
               if ("auto" IS val) filter->setColourSpace(VCS::LINEAR_RGB);
               else if ("sRGB" IS val) filter->setColourSpace(VCS::SRGB);
               else if ("linearRGB" IS val) filter->setColourSpace(VCS::LINEAR_RGB);
               else if ("inherit" IS val) filter->setColourSpace(VCS::INHERIT);
               break;

            case SVF_primitiveUnits:
               if ("userSpaceOnUse" IS val) filter->PrimitiveUnits = VUNIT::USERSPACE; // Default
               else if ("objectBoundingBox" IS val) filter->PrimitiveUnits = VUNIT::BOUNDING_BOX;
               break;

/*
            case SVF_viewBox: {
               double x=0, y=0, width=0, height=0;
               read_numseq(val, { &x, &y, &width, &height });
               filter->Viewport->setViewX(x);
               filter->Viewport->setViewY(y);
               filter->Viewport->setViewWidth(width);
               filter->Viewport->setViewHeight(height);
               break;
            }
*/
            default:
               log.warning("<%s> attribute '%s' unrecognised @ line %d", Tag.name(), Tag.Attribs[a].Name.c_str(), Tag.LineNo);
               break;
         }
      }

      if ((!id.empty()) and (!filter->init())) {
         SetName(filter, id);

         for (auto child : Tag.Children) {
            log.trace("Parsing filter element '%s'", child.name());

            switch(svg_tag_hash(child)) {
               case SVF_feBlur:              parse_fe_blur(filter, child); break;
               case SVF_feGaussianBlur:      parse_fe_blur(filter, child); break;
               case SVF_feOffset:            parse_fe_offset(filter, child); break;
               case SVF_feMerge:             parse_fe_merge(filter, child); break;
               case SVF_feColorMatrix:       // American spelling
               case SVF_feColourMatrix:      parse_fe_colour_matrix(filter, child); break;
               case SVF_feConvolveMatrix:    parse_fe_convolve_matrix(filter, child); break;
               case SVF_feDropShadow:        log.warning("Support for feDropShadow not yet implemented."); break;
               case SVF_feBlend:             // Blend and composite share the same code.
               case SVF_feComposite:         parse_fe_composite(filter, child); break;
               case SVF_feFlood:             parse_fe_flood(filter, child); break;
               case SVF_feTurbulence:        parse_fe_turbulence(filter, child); break;
               case SVF_feMorphology:        parse_fe_morphology(filter, child); break;
               case SVF_feImage:             parse_fe_image(filter, child); break;
               case SVF_feComponentTransfer: parse_fe_component_xfer(filter, child); break;
               case SVF_feDiffuseLighting:   parse_fe_lighting(filter, child, LT::DIFFUSE); break;
               case SVF_feSpecularLighting:  parse_fe_lighting(filter, child, LT::SPECULAR); break;
               case SVF_kotuku_feLighting:   parse_fe_lighting(filter, child, LT::COMBINED); break;
               case SVF_kotuku_feNormalMap:  parse_fe_lighting(filter, child, LT::NORMAL); break;
               case SVF_feDisplacementMap:   parse_fe_displacement_map(filter, child); break;
               case SVF_feTile:              parse_fe_tile(filter, child); break;

               case SVF_kotuku_feCellular:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_cellular(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_fePaving:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_paving(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feHalftone:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_halftone(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feScatter:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_scatter(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feFlow:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_flow(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feGabor:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_gabor(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feWeave:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_weave(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feGradientMap:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_gradient_map(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feChannel:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_channel(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feMath:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_math(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feLookup:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_lookup(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feRefraction:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_refraction(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feSymmetry:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_symmetry(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feEdge:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_edge(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feMotionBlur:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_motion_blur(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_fePercentile:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_percentile(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feRadialBlur:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_radial_blur(filter, child);
                     break;
                  }
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;

               case SVF_kotuku_feFractalNoise:
                  if ((child.NamespaceID IS glKotukuNamespace) or (child.NamespaceID IS glKotukuSVGNamespace)) {
                     parse_fe_fractal_noise(filter, child);
                     break;
                  }
                  [[fallthrough]];
               default:
                  log.warning("Filter element '%s' not recognised.", child.name());
                  break;
            }
         }

         Self->Effects.clear();

         if (!Self->Cloning) Self->Scene->addDef(id, filter);

         track_object(Self, filter);
      }
      else FreeResource(filter);
   }
}

//********************************************************************************************************************
// Pattern attributes are resolved through the href chain before they are applied.  The nearest explicit definition of
// each attribute wins, regardless of its position relative to the href attribute, and defaults apply once the chain
// has been exhausted.  Content is taken from the nearest pattern in the chain that has child elements.
//
// The viewBox and preserveAspectRatio attributes are resolved independently.  A viewBox makes patternContentUnits
// ineffective; the vector renderer enforces that precedence, so no synthetic viewbox is required for bounding-box
// content.

void svgState::proc_pattern(XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objVectorPattern *pattern;

   if (NewObject(CLASSID::VECTORPATTERN, &pattern) != ERR::Okay) return;

   SetOwner(pattern, Self->Scene);

   pattern->setName("SVGPattern");
   pattern->setSpreadMethod(VSPREAD::REPEAT);
   pattern->Scene->setHostScene(Self->Scene);

   objVectorViewport *viewport;
   pattern->getViewport(viewport);

   std::string id;
   std::optional<VUNIT> units, content_units;
   std::optional<VOF> overflow;
   std::optional<ARF> aspect_ratio;
   std::optional<std::array<double, 4>> view_box;
   std::optional<double> opacity;
   std::optional<std::string> transform;
   Unit x, y, width, height;
   XTag *content = nullptr;
   ankerl::unordered_dense::set<XTag *> visited;

   for (auto tag = &Tag; tag; ) {
      visited.insert(tag);

      const auto invalid_value = [&](std::string_view Name) {
         log.warning("Invalid value for attribute '%.*s' @ line %d", int(Name.size()), Name.data(), tag->LineNo);
      };

      XTag *next = nullptr;
      // Declarations are stored in ascending cascade order.  Resolve the highest-priority valid value on this
      // pattern before consulting its href, whose values only fill properties that remain unspecified.
      for (auto a = std::ssize(tag->Attribs); a-- > 1; ) {
         auto &name = tag->Attribs[a].Name;
         auto &val = tag->Attribs[a].Value;
         if (val.empty()) continue;

         if (is_conditional_attrib(name)) continue;

         switch(strhash(name)) {
            case SVF_patternContentUnits:
               if (content_units) break;
               if (iequals("userSpaceOnUse", val)) content_units = VUNIT::USERSPACE;
               else if (iequals("objectBoundingBox", val)) content_units = VUNIT::BOUNDING_BOX;
               else invalid_value(name);
               break;

            case SVF_patternUnits:
               // 'userSpace' is a deprecated option from SVG 1.0 - perhaps due to the introduction of
               // patternContentUnits.
               if (units) break;
               if (iequals("userSpaceOnUse", val) or iequals("userSpace", val)) units = VUNIT::USERSPACE;
               else if (iequals("objectBoundingBox", val)) units = VUNIT::BOUNDING_BOX;
               else invalid_value(name);
               break;

            case SVF_patternTransform: if (not transform) transform = val; break;

            case SVF_id: if (tag IS &Tag) id = val; break;

            case SVF_overflow:
               if (overflow) break;
               switch(strhash(val)) {
                  case SVF_visible: overflow = VOF::VISIBLE; break;
                  case SVF_hidden:  overflow = VOF::HIDDEN; break;
                  case SVF_scroll:  overflow = VOF::SCROLL; break;
                  case SVF_inherit: overflow = VOF::INHERIT; break;
                  default: invalid_value(name);
               }
               break;

            case SVF_opacity: if (not opacity) opacity = svtonum<double>(val); break;
            case SVF_x:       if (not x.defined()) x = SVGUnit(val); break;
            case SVF_y:       if (not y.defined()) y = SVGUnit(val); break;
            case SVF_width:   if (not width.defined()) width = SVGUnit(val); break;
            case SVF_height:  if (not height.defined()) height = SVGUnit(val); break;

            case SVF_preserveAspectRatio: if (not aspect_ratio) aspect_ratio = parse_aspect_ratio(val); break;

            case SVF_viewBox: {
               if (view_box) break;
               std::array<double, 4> box = { 0, 0, 0, 0 };
               read_numseq(val, { &box[0], &box[1], &box[2], &box[3] });
               if ((box[2] > 0) and (box[3] > 0)) view_box = box;
               else invalid_value(name);
               break;
            }

            case SVF_href:
            case SVF_xlink_href:
               if (auto other = find_href_tag(Self, val)) {
                  if (not svg_tag_is(*other, SVF_pattern)) {
                     log.warning("Pattern reference '%s' @ line %d is not a pattern.", val.c_str(), tag->LineNo);
                  }
                  else if (visited.contains(other)) {
                     log.warning("Circular pattern reference '%s' @ line %d.", val.c_str(), tag->LineNo);
                  }
                  else next = other;
               }
               break;

            default:
               log.warning("%s attribute '%s' unrecognised @ line %d", tag->name(), name.c_str(), tag->LineNo);
               break;
         }
      }

      if ((not content) and (tag->hasChildTags())) content = tag;
      tag = next;
   }

   if (id.empty()) {
      log.trace("Failed to create a valid definition.");
      FreeResource(pattern);
      return;
   }

   // NOTE: In SVG 1.0 the default pattern units value is 'userSpaceOnUse'; from 1.1 it changed to 'objectBoundingBox'.

   const bool rel_coords = units.value_or(VUNIT::BOUNDING_BOX) IS VUNIT::BOUNDING_BOX;
   pattern->setUnits(units.value_or(VUNIT::BOUNDING_BOX));
   pattern->setContentUnits(content_units.value_or(VUNIT::USERSPACE));

   if (x.defined())      pattern->setX(Unit(x, rel_coords ? FD_SCALED : 0));
   if (y.defined())      pattern->setY(Unit(y, rel_coords ? FD_SCALED : 0));
   if (width.defined())  pattern->setWidth(Unit(width, rel_coords ? FD_SCALED : 0));
   if (height.defined()) pattern->setHeight(Unit(height, rel_coords ? FD_SCALED : 0));
   if (opacity)          pattern->setOpacity(*opacity);
   if (transform)        pattern->setTransform(*transform);
   if (overflow)         viewport->setOverflow(*overflow);
   if (aspect_ratio)     pattern->setAspectRatio(*aspect_ratio);

   if (view_box) {
      viewport->setViewX((*view_box)[0]);
      viewport->setViewY((*view_box)[1]);
      viewport->setViewWidth((*view_box)[2]);
      viewport->setViewHeight((*view_box)[3]);
   }

   if (!InitObject(pattern)) {
      // Child vectors for the pattern need to be instantiated and belong to the pattern's Viewport.
      if (content) {
         svgState state(Self);
         state.m_processing_definition = true;
         state.process_children(*content, viewport);
      }

      if (!Self->Cloning) {
         Self->Scene->addDef(id, pattern);
         track_object(Self, pattern);
      }
   }
   else {
      FreeResource(pattern);
      log.trace("Pattern initialisation failed.");
   }
}

//********************************************************************************************************************
// Records the UID of the vector generated from Tag in the private '_id' attribute.  An existing '_id' is overwritten
// because a shared subtree (e.g. a <symbol> without parameters) is processed once per <use> instance.  Appending
// would grow the tag with every instance and make processing quadratic in the number of instances.

static void set_vector_id(XTag &Tag, OBJECTID UID)
{
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      if (Tag.Attribs[a].Name IS "_id") {
         Tag.Attribs[a].Value = std::to_string(UID);
         return;
      }
   }
   Tag.Attribs.push_back(XMLAttrib { "_id", std::to_string(UID) });
}

//********************************************************************************************************************

ERR svgState::proc_shape(CLASSID VectorID, XTag &Tag, OBJECTPTR Parent, objVector * &Result) noexcept
{
   objVector *vector;

   Result = nullptr;
   if (auto error = NewObject(VectorID, &vector); !error) {
      SetOwner(vector, Parent);
      svgState state = *this;
      state.applyStateToVector(vector);
      state.applyTag(Tag, VectorID IS CLASSID::VECTORTEXT ? vector->UID : 0);
      if (VectorID IS CLASSID::VECTORTEXT) {
         if (auto error = state.apply_text_properties((objVectorText *)vector); error != ERR::Okay) {
            FreeResource(vector);
            return error;
         }
      }
      state.process_attrib(Tag, vector);
      if (VectorID IS CLASSID::VECTORTEXT) {
         if (auto error = state.collect_text(Tag, (objVectorText *)vector); error != ERR::Okay) {
            FreeResource(vector);
            return error;
         }
      }

      if (!vector->init()) {
         state.process_shape_children(Tag, vector);
         set_vector_id(Tag, vector->UID);
         Result = vector;
         return error;
      }
      else {
         if (VectorID IS CLASSID::VECTORTEXT) Self->TextContent.erase(vector->UID);
         FreeResource(vector);
         return ERR::Init;
      }
   }
   else return ERR::CreateObject;
}

//********************************************************************************************************************
// See also process_children()

ERR svgState::process_tag(XTag &Tag, XTag &ParentTag, OBJECTPTR Parent, objVector * &Vector,
   bool ConditionsChecked) noexcept
{
   const auto hash = svg_tag_hash(Tag);
   if ((not ConditionsChecked) and (not element_conditions_pass(Tag, hash))) return ERR::Okay;

   kt::Log log(__FUNCTION__);
   log.traceBranch("%s", Tag.name());

   switch(hash) {
      case SVF_use:
         if (auto choices = href_choices(Self, Tag)) proc_animated_use(Tag, Parent, Vector, *choices);
         else proc_use(Tag, Parent);
         break;
      case SVF_a:                proc_link(Tag, Parent, Vector); break;
      case SVF_switch:           proc_switch(Tag, Parent, Vector); break;
      case SVF_g:                proc_group(Tag, Parent, Vector); break;
      case SVF_svg:              proc_svg(Tag, Parent, Vector); break;

      case SVF_rect:             proc_shape(CLASSID::VECTORRECTANGLE, Tag, Parent, Vector); break;
      case SVF_ellipse:          proc_shape(CLASSID::VECTORELLIPSE, Tag, Parent, Vector); break;
      case SVF_circle:           proc_shape(CLASSID::VECTORELLIPSE, Tag, Parent, Vector); break;
      case SVF_path:             proc_shape(CLASSID::VECTORPATH, Tag, Parent, Vector); break;
      case SVF_polygon:          proc_shape(CLASSID::VECTORPOLYGON, Tag, Parent, Vector); break;
      case SVF_kotuku_spiral:    proc_shape(CLASSID::VECTORSPIRAL, Tag, Parent, Vector); break;
      case SVF_kotuku_wave:      proc_shape(CLASSID::VECTORWAVE, Tag, Parent, Vector); break;
      case SVF_kotuku_shape:     proc_shape(CLASSID::VECTORSHAPE, Tag, Parent, Vector); break;
      case SVF_image:            proc_image(Tag, Parent, Vector); break;
      // Paint servers are deferred and will only be processed if they are referenced via url()
      case SVF_contourGradient:  process_inherit_refs(Tag); break;
      case SVF_distalGradient:   process_inherit_refs(Tag); break;
      case SVF_radialGradient:   process_inherit_refs(Tag); break;
      case SVF_diamondGradient:  process_inherit_refs(Tag); break;
      case SVF_conicGradient:    process_inherit_refs(Tag); break;
      case SVF_linearGradient:   process_inherit_refs(Tag); break;
      case SVF_meshgradient:     process_inherit_refs(Tag); break;
      case SVF_diffusionGradient: process_inherit_refs(Tag); break;
      case SVF_symbol:           proc_symbol(Tag); break;
      case SVF_animate:          proc_animate(Tag, ParentTag, Parent); break;
      case SVF_animateColour:
      case SVF_animateColor:     proc_animate_colour(Tag, ParentTag, Parent); break;
      case SVF_animateTransform: proc_animate_transform(Tag, Parent); break;
      case SVF_animateMotion:    proc_animate_motion(Tag, Parent); break;
      case SVF_set:              proc_set(Tag, ParentTag, Parent); break;
      case SVF_filter:           proc_filter(Tag); break;
      case SVF_defs:             proc_defs(Tag, Parent); break;
      case SVF_clipPath:         proc_clippath(Tag); break;
      case SVF_mask:             proc_mask(Tag); break;
      case SVF_style:            proc_style(Tag); break;
      case SVF_pattern:          proc_pattern(Tag); break;

      case SVF_title:
         Self->Title.clear();
         if (!Tag.Children.empty()) {
            if (auto buffer = Tag.getContent(); !buffer.empty()) {
               kt::ltrim(buffer);
               Self->Title.assign(buffer);
            }
         }
         break;

      case SVF_line:
         if (auto error = proc_shape(CLASSID::VECTORPOLYGON, Tag, Parent, Vector); !error) {
            ((objVectorPolygon *)Vector)->setClosed(false);
            break;
         }
         else return error;

      case SVF_polyline:
         if (auto error = proc_shape(CLASSID::VECTORPOLYGON, Tag, Parent, Vector); !error) {
            ((objVectorPolygon *)Vector)->setClosed(false);
            break;
         }
         else return error;

      case SVF_text:
         return proc_shape(CLASSID::VECTORTEXT, Tag, Parent, Vector);

      case SVF_desc: break; // Ignore descriptions
      case SVF_param: break; // Parameters are only meaningful as children of <use>; see proc_use()

      case 0: break;

      default: log.warning("Failed to interpret tag <%s/> @ line %d", Tag.name(), Tag.LineNo); return ERR::NoSupport;
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// The Width/Height can be zero if the original image dimensions are desired.

static const std::string * xml_base_attrib(const XTag &Tag)
{
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      if (iequals(Tag.Attribs[a].Name, "xml:base")) return &Tag.Attribs[a].Value;
   }
   return nullptr;
}

//********************************************************************************************************************

static bool has_kotuku_volume(const std::string &Path)
{
   auto volume_end = Path.find(':');
   if ((volume_end IS std::string::npos) or (volume_end IS 0)) return false;
   auto separator = Path.find_first_of("/\\");
   if ((separator != std::string::npos) and (separator < volume_end)) return false;

   auto volume = Path.substr(0, volume_end + 1);

   static std::mutex cache_lock;
   static ankerl::unordered_dense::map<std::string, bool> volume_cache;

   {
      const std::lock_guard<std::mutex> lock(cache_lock);
      if (auto cached = volume_cache.find(volume); cached != volume_cache.end()) return cached->second;
   }

   // AnalysePath() confirms that the leading "<volume>:" prefix names a registered Kotuku volume.
   auto type = LOC::NIL;
   const bool is_volume = (!AnalysePath(volume, &type)) and (type IS LOC::VOLUME);

   const std::lock_guard<std::mutex> lock(cache_lock);
   volume_cache[volume] = is_volume;
   return is_volume;
}

//********************************************************************************************************************

static std::string resolve_image_href(extSVG *Self, XTag &Tag, const std::string &Path)
{
   // Embedded, Kotuku volume and already absolute image references are complete as provided.
   if (Path.empty() or Path.starts_with("data:") or has_kotuku_volume(Path) or xml::uri::is_absolute_uri(Path)) {
      return Path;
   }

   // Walk from the image tag to the root so inherited xml:base declarations can be applied in document order.
   std::vector<XTag *> chain;
   XTag *scan = &Tag;
   while (scan) {
      chain.push_back(scan);
      if (!scan->ParentID or (!Self->XML)) break;

      XTag *parent = nullptr;
      if (Self->XML->getTag(scan->ParentID, &parent) != ERR::Okay) break;
      scan = parent;
   }

   std::string base;
   if (auto doc_folder = folder(Self); not doc_folder.empty()) {
      base = xml::uri::normalise_uri_separators(std::string(doc_folder));
   }

   // xml:base values are themselves relative to the active base URI at the point where they are declared.
   for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
      if (auto attrib = xml_base_attrib(**it)) {
         if (base.empty()) base = *attrib;
         else base = xml::uri::resolve_relative_uri(*attrib, base);
         base = xml::uri::normalise_uri_separators(std::move(base));
      }
   }

   // No base URI is available for statement-only SVG content, so keep the original relative path.
   if (base.empty()) return Path;
   return xml::uri::resolve_relative_uri(Path, base);
}

//********************************************************************************************************************

// Proxy for creating the RSVG class through kt::Create, which has no public C++ interface.

struct objRSVGImage : public objImage {
   static constexpr CLASSID CLASS_ID = CLASSID::RSVG;
   static constexpr CSTRING CLASS_NAME = "RSVG";
};

static ERR load_pic(extSVG *Self, std::string Path, objImage **Image, Unit Width = Unit(), Unit Height = Unit())
{
   kt::Log log(__FUNCTION__);

   *Image = nullptr;
   objFile *file = nullptr;
   std::string_view val(Path);

   ERR error = ERR::Okay;
   if (val.starts_with("icons:")) {
      // Kotuku feature: Load an SVG image from the icon database.  Nothing needs to be done here
      // because the fielsystem volume is built-in.
   }
   else if (val.starts_with("data:")) { // Check for embedded content
      log.branch("Detected embedded source data");
      val.remove_prefix(5);
      if (val.starts_with("image/")) { // Has to be an image type
         val.remove_prefix(6);
         if (auto sep = val.find(';'); sep != std::string_view::npos) val.remove_prefix(sep);
         else val.remove_prefix(val.size());
         if (val.starts_with(";base64")) { // Is it base 64?
            val.remove_prefix(7);
            if (auto comma = val.find(','); comma != std::string_view::npos) val.remove_prefix(comma + 1);
            else val.remove_prefix(val.size());

            kt::BASE64DECODE state;
            clearmem(&state, sizeof(state));

            std::vector<uint8_t> output(val.size());
            int64_t written;
            if (!(error = kt::Base64Decode(&state, val,
                     std::span<int8_t>((int8_t *)output.data(), output.size()), &written))) {
               Path = "temp:svg.img";
               if ((file = objFile::create::local(fl::Path(Path), fl::Flags(FL::NEW|FL::WRITE)))) {
                  int result;
                  file->write(std::span<const int8_t>((const int8_t *)output.data(), size_t(written)), &result);
               }
               else error = ERR::File;
            }
         }
         else error = ERR::StringFormat;
      }
      else error = ERR::StringFormat;
   }
   else log.branch("%s", Path.c_str());

   if (!error) {
      // IdentifyFile() cannot resolve a path that carries an SVG parameter query string, so the RSVG class is
      // targeted directly in that case.  The query is then interpreted by the nested SVG object.

      std::string_view file, query;
      if (split_svg_query(Path, file, query)) {
         if (!(*Image = kt::Create<objRSVGImage>::global(
            fl::Owner(Self->Scene->UID),
            fl::Path(Path),
            fl::DisplayWidth(Width.defined() ? int(Width) : 0), fl::DisplayHeight(Height.defined() ? int(Height) : 0),
            fl::Flags(PCF::FORCE_ALPHA_32)))) error = ERR::CreateObject;
      }
      // Note: A Width/Height of 0 will use the image's actual width/height.
      else if (!(*Image = objImage::create::global(
         fl::Owner(Self->Scene->UID),
         fl::Path(Path),
         fl::BitsPerPixel(32),
         fl::DisplayWidth(Width.defined() ? int(Width) : 0), fl::DisplayHeight(Height.defined() ? int(Height) : 0),
         fl::Flags(PCF::FORCE_ALPHA_32)))) error = ERR::CreateObject;
   }

   if (file) {
      file->del({});
      FreeResource(file);
   }

   if (error != ERR::Okay) log.warning(error);
   return error;
}

//********************************************************************************************************************
// Definition images are stored once, allowing them to be used multiple times via Fill and Stroke references.

void svgState::proc_def_image(XTag &Tag) noexcept
{
   kt::Log log(__FUNCTION__);
   objVectorImage *image;
   std::string id, src;
   Unit width, height;

   if (!NewObject(CLASSID::VECTORIMAGE, &image)) {
      image->setOwner(Self->Scene->UID);
      image->setName("SVGImage");
      image->setUnits(VUNIT::BOUNDING_BOX);
      image->setSpreadMethod(VSPREAD::PAD);

      for (int a=1; a < std::ssize(Tag.Attribs); a++) {
         auto &val = Tag.Attribs[a].Value;
         if (val.empty()) continue;

         if (is_conditional_attrib(Tag.Attribs[a].Name)) continue;

         switch(strhash(Tag.Attribs[a].Name)) {
            case SVF_units:
               if ("userSpaceOnUse" IS val) image->Units = VUNIT::USERSPACE;
               else if ("objectBoundingBox" IS val) image->Units = VUNIT::BOUNDING_BOX;
               else log.warning("Unknown <image> units reference '%s'", val.c_str());
               break;

            case SVF_xlink_href: src = val; break;
            case SVF_id:     id = val; break;
            // Applying (x,y) values as a texture offset here appears to be a mistake because <use> will deep-clone
            // the values also.  SVG documentation is silent on the validity of (x,y) values when an image
            // is in the <defs> area, so a W3C test may be needed to settle the matter.
            case SVF_x:      /*image->setX(SVGUnit(val));*/ break;
            case SVF_y:      /*image->setY(SVGUnit(val));*/ break;
            case SVF_width:  width = SVGUnit(val); break;
            case SVF_height: height = SVGUnit(val); break;
            default: {
               // Check if this was a reference to some other namespace (ignorable).
               int i;
               for (i=0; val[i] and (val[i] != ':'); i++);
               if (val[i] != ':') log.warning("Failed to parse attrib '%s' in <image/> tag @ line %d", Tag.Attribs[a].Name.c_str(), Tag.LineNo);
               break;
            }
         }
      }

      if ((!id.empty()) and (!src.empty())) {
         src = apply_image_params(Self, Tag, src, m_param_scope);

         objImage *pic;
         if (!load_pic(Self, resolve_image_href(Self, Tag, src), &pic, width, height)) {
            image->setImage(pic);
            if (!InitObject(image)) {
               if (!Self->Cloning) {
                  Self->Scene->addDef(id, image);
                  track_object(Self, image);
               }
            }
            else {
               FreeResource(image);
               log.trace("Image initialisation failed.");
            }
         }
         else {
            FreeResource(image);
            log.trace("Unable to load an image for <image/> '%s' at line %d", id.c_str(), Tag.LineNo);
         }
      }
      else {
         FreeResource(image);
         log.trace("No id or src specified in <image/> at line %d", Tag.LineNo);
      }
   }
}

//********************************************************************************************************************
// Index external targets after the document ID index has been populated. Inline endpoints must be read from the
// live instance, which can have different parameter values from the source tag.

static bool is_href_animation(const XTag &Tag)
{
   if (not (svg_tag_is(Tag, SVF_set) or svg_tag_is(Tag, SVF_animate))) return false;
   auto name = Tag.attrib("attributeName");
   return name and ((*name IS "href") or (*name IS "xlink:href"));
}

static void append_href_choices(extSVG *Self, const XTag &Tag, std::set<std::string> &Choices)
{
   for (auto key : { "from", "to" }) {
      if (auto value = Tag.attrib(key)) Choices.insert(*value);
   }
   if (auto values = Tag.attrib("values")) {
      anim_value anim(Self, 0, nullptr);
      set_anim_property(anim, Tag, SVF_values, *values);
      Choices.insert(anim.values.begin(), anim.values.end());
   }
}

static void collect_href_choices(extSVG *Self, XTag &Parent)
{
   for (auto &tag : Parent.Children) {
      if (not tag.isTag()) continue;
      if (is_href_animation(tag)) {
         if (auto ref = animation_href(tag)) {
            if (auto target = find_href_tag(Self, *ref)) append_href_choices(Self, tag, Self->HrefChoices[target->ID]);
         }
      }
      collect_href_choices(Self, tag);
   }
}

//********************************************************************************************************************

static std::optional<std::set<std::string>> href_choices(extSVG *Self, const XTag &Tag)
{
   std::optional<std::set<std::string>> choices;
   if (auto external = Self->HrefChoices.find(Tag.ID); external != Self->HrefChoices.end()) {
      choices = external->second;
   }
   for (const auto &child : Tag.Children) {
      if (child.isTag() and is_href_animation(child) and (not animation_href(child))) {
         if (not choices) choices.emplace();
         append_href_choices(Self, child, *choices);
      }
   }
   return choices;
}

//********************************************************************************************************************

ERR svgState::proc_image(XTag &Tag, OBJECTPTR Parent, objVector * &Vector) noexcept
{
   kt::Log log(__FUNCTION__);

   std::string src, filter, transform, id;
   ARF ratio = ARF::X_MID|ARF::Y_MID|ARF::MEET; // SVG default if the client leaves preserveAspectRatio undefined
   Unit x, y, width, height;

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &value = Tag.Attribs[a].Value;
      switch (strhash(Tag.Attribs[a].Name)) {
         case SVF_xlink_href:
         case SVF_href: src = value; break;
         case SVF_id: id = value; break;
         case SVF_transform: transform = value; break;
         case SVF_preserveAspectRatio: ratio = parse_aspect_ratio(value); break;
         case SVF_x: x = SVGUnit(value); break;
         case SVF_y: y = SVGUnit(value); break;
         case SVF_width:
            width = SVGUnit(value);
            if ((not width.defined()) or (double(width) < 0.001)) return log.warning(ERR::InvalidDimension);
            break;
         case SVF_height:
            height = SVGUnit(value);
            if ((not height.defined()) or (double(height) < 0.001)) return log.warning(ERR::InvalidDimension);
            break;
         case SVF_crossOrigin: break; // Defines the value of the credentials flag for CORS requests.
         case SVF_decoding: break; // Hint as to whether image decoding is synchronous or asynchronous
         case SVF_clip: break; // Deprecated from SVG; allows a rect() to be declared that functions as a clip-path
      }
   }

   const auto choices = href_choices(Self, Tag);
   const bool animated = choices.has_value();
   if (src.empty() and not animated) return ERR::FieldNotSet;

   auto load_paint = [&](const std::string &Source, const std::string &ID) {
      if (Self->Scene->findDef(ID, nullptr) IS ERR::Okay) return ERR::Okay;
      objImage *pic = nullptr;
      if (auto error = load_pic(Self, resolve_image_href(Self, Tag, Source), &pic, width, height); error != ERR::Okay) {
         return error;
      }
      auto image = objVectorImage::create::global(fl::Owner(Self->Scene->UID), fl::Image(pic),
         fl::Units(VUNIT::BOUNDING_BOX), fl::AspectRatio(ratio));
      if (not image) {
         FreeResource(pic);
         return ERR::CreateObject;
      }
      SetOwner(pic, image);
      if (auto error = Self->Scene->addDef(ID, image); error != ERR::Okay) {
         FreeResource(image);
         return error;
      }
      track_object(Self, image);
      return ERR::Okay;
   };

   // Parameterised instances retain their own paint definition without changing the source tag's ID.
   auto source = apply_image_params(Self, Tag, src, m_param_scope);
   const bool has_params = source != src;
   if (id.empty()) {
      id = "img_" + std::to_string(strhash(source));
      if (width.defined()) id += "_" + std::to_string(width);
      if (height.defined()) id += "_" + std::to_string(height);
      if (animated) id += "_" + std::to_string(int(ratio));
      else if (not has_params) xml::NewAttrib(Tag, "id", id);
   }
   else if (has_params) id += std::format("~p{:x}", uint64_t(ankerl::unordered_dense::hash<std::string>{}(source)));

   const bool base_loaded = not source.empty() and (load_paint(source, id) IS ERR::Okay);

   // NOTE: Officially, the SVG standard requires that a viewport is created to host the image (this would still
   // require a filled rectangle to reference the image).  In practice this doesn't seem necessary, as the image
   // object supports built-in viewport concepts like preserveAspectRatio.

   objVectorRectangle *rect = nullptr;
   if (auto error = NewObject(CLASSID::VECTORRECTANGLE, &rect); !error) {
      SetOwner(rect, Parent);
      applyStateToVector(rect);

      // All attributes of <image> will be applied to the rectangle.

      auto state = *this;
      state.applyTag(Tag);
      state.process_attrib(Tag, rect);

      if (x.defined()) rect->setX(x);
      if (y.defined()) rect->setY(y);
      if (width.defined()) rect->setWidth(width);
      if (height.defined()) rect->setHeight(height);

      const auto base_paint = base_loaded ? "url(#" + id + ")" : "none";
      rect->setFill(base_paint);

      if (!rect->init()) {
         if (animated) {
            std::map<std::string, std::string> paints;
            paints[src] = base_paint;
            for (const auto &ref : *choices) {
               if (ref IS src) continue;
               auto paint_id = std::format("img_{}_{}", rect->UID, paints.size());
               auto source = apply_image_params(Self, Tag, ref, m_param_scope);
               paints[ref] = load_paint(source, paint_id) IS ERR::Okay ? "url(#" + paint_id + ")" : "none";
            }
            Self->LiveHrefs[rect->UID] = { src,
               [paints = std::move(paints)](objVector &Target, const std::string &Ref) {
                  auto paint = paints.find(Ref);
                  Target.setFill(paint IS paints.end() ? "none" : paint->second);
               } };
         }
         process_shape_children(Tag, rect);
         set_vector_id(Tag, rect->UID);
         Vector = rect;
         return ERR::Okay;
      }
      else {
         FreeResource(rect);
         return ERR::Init;
      }
   }
   else return ERR::CreateObject;
}

//********************************************************************************************************************

ERR svgState::proc_defs(XTag &Tag, OBJECTPTR Parent) noexcept
{
   kt::Log log(__FUNCTION__);

   log.traceBranch("Tag: %d", Tag.ID);

   auto state = *this;
   state.applyTag(Tag); // Apply all attribute values to the current state.

   const bool group = svg_tag_is(Tag, SVF_g);
   if (Self->TrackStyles and (group or contains_gradient(Tag))) {
      // The definition tree has its own inheritance chain, independent of a gradient's consumer.
      objVector *target;
      if (auto error = NewObject(CLASSID::VECTORGROUP, &target); error != ERR::Okay) return error;
      SetOwner(target, Parent);
      if (auto error = target->init(); error != ERR::Okay) {
         FreeResource(target);
         return error;
      }
      register_style(Self, target->UID, m_style_parent, Tag, m_param_scope);
      state.m_style_parent = target->UID;
      Parent = target;
   }

   for (auto &child : Tag.Children) {
      switch (svg_tag_hash(child)) {
         case SVF_g:
            if (contains_gradient(child)) state.proc_defs(child, Parent);
            break;
         case SVF_animate: case SVF_animateColor: case SVF_animateColour: case SVF_set: {
            auto name = child.attrib("attributeName");
            if ((not Self->TrackStyles) or (not name) or (state.m_style_parent IS m_style_parent)) break;
            if ((not paint_property(strhash(*name))) and (strhash(*name) != SVF_class)) break;
            if (svg_tag_is(child, SVF_set)) state.proc_set(child, Tag, Parent);
            else state.proc_animate(child, Tag, Parent);
            break;
         }
         case SVF_contourGradient: case SVF_distalGradient: case SVF_radialGradient: case SVF_diamondGradient:
         case SVF_conicGradient: case SVF_linearGradient: case SVF_meshgradient: case SVF_diffusionGradient:
            if (Self->TrackStyles) Self->GradientParents[child.ID] = state.m_style_parent;
            state.proc_paint_server(child);
            break;
         case SVF_pattern:         state.proc_pattern(child); break;
         case SVF_image:           state.proc_def_image(child); break;
         case SVF_filter:          state.proc_filter(child); break;
         case SVF_clipPath:        state.proc_clippath(child); break;
         case SVF_mask:            state.proc_mask(child); break;
         case SVF_kotuku_transition: state.proc_pathtransition(child); break;
      }
   }

   return ERR::Okay;
}

//********************************************************************************************************************

ERR svgState::proc_style(XTag &Tag)
{
   // Stylesheets have already been collected before any scene objects are created.
   return ERR::Okay;
}

//********************************************************************************************************************
// Declare a 'symbol' which is basically a template for inclusion elsewhere through the use of a 'use' element.
//
// When a use element is encountered, it looks for the associated symbol ID and then processes the XML child tags that
// belong to it.

void svgState::proc_symbol(XTag &Tag) noexcept
{
   // Symbols are ignored at these stage as they will already have been parsed for their 'id' reference.
}

//********************************************************************************************************************
// Most vector shapes can be morphed to the path of another vector.

void svgState::proc_guide_path(XTag &Tag, OBJECTPTR Parent) noexcept
{
   kt::Log log(__FUNCTION__);

   if ((!Parent) or (Parent->Class->BaseClassID != CLASSID::VECTOR)) {
      log.traceWarning("Unable to apply guidePath to non-vector parent object.");
      return;
   }

   // Find the definition that is being referenced for the guide path.

   std::string ref;
   std::string transition;
   VMF flags = VMF::NIL;
   ARF align = ARF::NIL;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_path:
         case SVF_xlink_href:  ref = val; break;
         case SVF_transition:  transition = val; break;
         case SVF_startOffset:
            log.warning("Guide startOffset is not supported by text layout.");
            break;
         case SVF_method:
            if (iequals("align", val)) flags &= ~VMF::STRETCH;
            else if (iequals("stretch", val)) flags |= VMF::STRETCH;
            break;

         case SVF_spacing:
            if (iequals("auto", val)) {
               flags |= VMF::AUTO_SPACING;
               log.warning("Automatic guide spacing is not supported by text layout.");
            }
            else if (iequals("exact", val)) flags &= ~VMF::AUTO_SPACING;
            break;

         case SVF_align:
            align |= parse_aspect_ratio(val);
            break;
      }
   }

   if (ref.empty()) {
      log.warning("<guidePath> element @ line %d is missing a valid xlink:href attribute.", Tag.LineNo);
      return;
   }

   // Find the matching element with matching ID

   auto uri = uri_name(ref);
   if (uri.empty()) {
      log.warning("Invalid URI string '%s' at line %d", ref.c_str(), Tag.LineNo);
      return;
   }

   auto tag = Self->IDs.find(uri);
   if (tag IS Self->IDs.end()) {
      log.warning("Unable to find element '%s' referenced at line %d", ref.c_str(), Tag.LineNo);
      return;
   }

   OBJECTPTR transvector = nullptr;
   if (!transition.empty()) {
      if (Self->Scene->findDef(transition, &transvector) != ERR::Okay) {
         log.warning("Unable to find element '%s' referenced at line %d", transition.c_str(), Tag.LineNo);
         return;
      }
   }

   auto tagref = tag->second;

   auto class_id = CLASSID::NIL;
   switch (svg_tag_hash(*tagref)) {
      case SVF_path:          class_id = CLASSID::VECTORPATH; break;
      case SVF_rect:          class_id = CLASSID::VECTORRECTANGLE; break;
      case SVF_ellipse:       class_id = CLASSID::VECTORELLIPSE; break;
      case SVF_circle:        class_id = CLASSID::VECTORELLIPSE; break;
      case SVF_polygon:       class_id = CLASSID::VECTORPOLYGON; break;
      case SVF_kotuku_spiral: class_id = CLASSID::VECTORSPIRAL; break;
      case SVF_kotuku_wave:   class_id = CLASSID::VECTORWAVE; break;
      case SVF_kotuku_shape:  class_id = CLASSID::VECTORSHAPE; break;
      default:
         log.warning("Invalid reference '%s', '%s' is not recognised by <guidePath>.", ref.c_str(), tagref->name());
   }

   if ((flags & (VMF::Y_MIN|VMF::Y_MID|VMF::Y_MAX)) IS VMF::NIL) {
      if (Parent->classID() IS CLASSID::VECTORTEXT) flags |= VMF::Y_MIN;
      else flags |= VMF::Y_MID;
   }

   if (class_id != CLASSID::NIL) {
      objVector *shape;
      svgState state(Self);
      state.proc_shape(class_id, *tagref, Self->Scene, shape);
      auto parent_vector = (objVector *)Parent;
      parent_vector->setGuidePath(shape);
      if (transvector) parent_vector->setTransition(transvector);
      parent_vector->setGuideFlags(flags);
      if (!Self->Cloning) Self->Scene->addDef(uri, shape);
   }
}

//********************************************************************************************************************

void svgState::proc_animated_use(XTag &Tag, OBJECTPTR Parent, objVector * &Vector,
   std::set<std::string> &Choices) noexcept
{
   auto host = objVectorGroup::create::global(fl::Owner(Parent->UID), fl::Visibility(VIS::INHERIT));
   if (not host) return;
   Vector = host;
   set_vector_id(Tag, host->UID);
   if (auto id = Tag.attrib("id")) set_property(host, SVF_id, Tag, *id);

   auto state = *this;
   state.m_style_parent = register_style(Self, host->UID, m_style_parent, Tag, m_param_scope);

   auto href = Tag.attrib("href");
   if (not href) href = Tag.attrib("xlink:href");
   const std::string original = href ? *href : "";
   Choices.insert(original);

   // Keep the selection flag on a separate group so display animations inside an instance remain independent.
   std::map<std::string, OBJECTID> instances;
   for (const auto &ref : Choices) {
      if (ref.empty()) continue;
      auto slot = objVectorGroup::create::global(fl::Owner(host->UID), fl::Visibility(VIS::INHERIT));
      if (not slot) continue;
      TagInstance instance(Self, Tag, true);
      auto &use = *instance.tag;
      auto children = std::ranges::remove_if(use.Children, [](const XTag &Child) {
         return not svg_tag_is(Child, SVF_param);
      });
      use.Children.erase(children.begin(), children.end());
      auto attrs = std::ranges::remove_if(use.Attribs, [](const XMLAttrib &Attr) {
         return (Attr.Name IS "href") or (Attr.Name IS "xlink:href") or (Attr.Name IS "id") or (Attr.Name IS "_id");
      });
      use.Attribs.erase(attrs.begin(), attrs.end());
      use.Attribs.emplace_back("href", ref);
      state.proc_use(use, slot);
      instances.emplace(ref, slot->UID);
      if (ref != original) set_svg_display(*slot, "none");
   }

   Self->LiveHrefs[host->UID] = { original,
      [instances = std::move(instances)](objVector &, const std::string &Ref) {
         for (const auto &[href, id] : instances) {
            kt::ScopedObjectLock<objVector> slot(id, 1000);
            if (slot.granted()) set_svg_display(**slot, href IS Ref ? "inline" : "none");
         }
      } };
   process_shape_children(Tag, host);
}

//********************************************************************************************************************

// Duplicates a referenced area of the SVG definition.
//
// "The effect of a 'use' element is as if the contents of the referenced element were deeply cloned into a separate
// non-exposed DOM tree which had the 'use' element as its parent and all of the 'use' element's ancestors as its
// higher-level ancestors.

void svgState::proc_use(XTag &Tag, OBJECTPTR Parent) noexcept
{
   kt::Log log(__FUNCTION__);

   std::string ref;
   for (int a=1; (a < std::ssize(Tag.Attribs)) and ref.empty(); a++) {
      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_href: // SVG2
         case SVF_xlink_href: ref = Tag.Attribs[a].Value; break;
      }
   }

   if (ref.empty()) {
      log.warning("<use> element @ line %d is missing a valid href attribute.", Tag.LineNo);
      return;
   }

   // Find the matching element with matching ID

   auto tagref = find_href_tag(Self, ref);
   if (!tagref) {
      log.warning("Unable to find element '%s'", ref.c_str());
      return;
   }

   if (std::ranges::find(Self->UseReferences, tagref) != Self->UseReferences.end()) {
      log.warning("Ignoring a circular <use> reference to '%s' @ line %d.", ref.c_str(), Tag.LineNo);
      return;
   }

   // Increment the Cloning variable to indicate that we are in a region that is being cloned.
   // This is important for some elements like clip-path, whereby the path only needs to be created
   // once and can then be referenced multiple times.

   Self->UseReferences.push_back(tagref);
   Self->Cloning++;
   auto dc = deferred_call([this] {
      Self->Cloning--;
      Self->UseReferences.pop_back();
   });

   // SVG Parameters: <param> children define values for this instance only.  They inherit the enclosing scope and
   // their values are resolved against it, so <param name="a" value="param(b) red"/> is permitted.  Whitespace and
   // <param> children do not count as content for the purpose of choosing the cloning strategy below.
   //
   // If the document uses CSS custom properties, every instance has a scope so that the referenced content inherits
   // the <use> element's custom properties.

   ParamScope scope;
   bool has_scope = false, has_content = false;
   auto open_scope = [&] {
      if (has_scope) return;
      if (m_param_scope) scope = *m_param_scope;
      has_scope = true;
   };
   if (Self->HasCustomProps) open_scope();

   for (auto &child : Tag.Children) {
      if (child.isContent()) {
         if (not trim_ws(child.Attribs[0].Value).empty()) has_content = true;
         continue;
      }
      else if (not svg_tag_is(child, SVF_param)) {
         has_content = true;
         continue;
      }

      std::string name;
      std::optional<std::string> value;
      if (not read_param_element(Self, child, m_param_scope, name, value)) continue;

      open_scope();
      if (value) scope.Values[name] = std::move(*value);
      else scope.Values.erase(name);
   }

   // Bind env() in custom properties after applying <param>, while <param> values still use the enclosing scope.
   if (Self->HasCustomProps) apply_use_custom_props(Self, Tag, *tagref, m_param_scope, scope);

   auto saved_scope = m_param_scope;
   if (has_scope) m_param_scope = &scope;
   auto restore_scope = deferred_call([this, saved_scope] {
      m_param_scope = saved_scope;
   });

   if ((iequals("symbol", tagref->name())) or (iequals("svg", tagref->name()))) {
      // SVG spec requires that we create a VectorGroup and then create a Viewport underneath that.  However if there
      // are no attributes to apply to the group then there is no sense in creating an empty one.

      // TODO: We should be using the same replace-and-expand tag method that is applied for group
      // handling, as seen further below in this routine.

      objVectorViewport *viewport = nullptr;

      // Preserve nested <use> elements so render instances can apply their own conditions and parameters.

      TagInstance symbol(Self, *tagref, m_param_scope, m_processing_definition);
      tagref = symbol.tag;
      if (not element_conditions_pass(*tagref, svg_tag_hash(*tagref))) return;

      auto state = *this;
      state.applyTag(Tag); // Apply all attribute values to the current state.

      objVector *group = nullptr;
      bool need_group = false;
      for (int a=1; (a < std::ssize(Tag.Attribs)) and (!need_group); a++) {
         switch(strhash(Tag.Attribs[a].Name)) {
            case SVF_x: case SVF_y: case SVF_width: case SVF_height: break;
            default: need_group = true; break;
         }
      }

      if (need_group) {
         if (!NewObject(CLASSID::VECTORGROUP, &group)) {
            SetOwner(group, Parent);
            group->setVisibility(VIS::INHERIT);
            Parent = group;
            group->init();
         }
      }

      if (NewObject(CLASSID::VECTORVIEWPORT, &viewport) != ERR::Okay) return;
      SetOwner(viewport, Parent);
      viewport->setWidth(Unit(1.0, FD_SCALED));
      viewport->setHeight(Unit(1.0, FD_SCALED)); // SVG default

      auto style_target = group ? group : (objVector *)viewport;
      state.m_style_parent = register_style(Self, style_target->UID, m_style_parent, Tag, m_param_scope);

      // Apply attributes from 'use' to the group and/or viewport
      for (int a=1; a < std::ssize(Tag.Attribs); a++) {
         auto &val = Tag.Attribs[a].Value;
         if (val.empty()) continue;

         auto hash = strhash(Tag.Attribs[a].Name);
         switch(hash) {
            // X,Y,Width,Height are applied to the viewport
            case SVF_x:      viewport->setX(SVGUnit(val)); break;
            case SVF_y:      viewport->setY(SVGUnit(val)); break;
            case SVF_width:  viewport->setWidth(SVGUnit(val)); break;
            case SVF_height: viewport->setHeight(SVGUnit(val)); break;

            // All other attributes are applied to the 'g' element
            default:
               if (is_required_params_attrib(Tag.Attribs[a].Name)) break;
               if (group) state.set_property(group, hash, Tag, val);
               else state.set_property(viewport, hash, Tag, val);
               break;
         }
      }

      // Apply attributes from the symbol itself to the viewport

      for (int a=1; a < std::ssize(tagref->Attribs); a++) {
         auto &val = tagref->Attribs[a].Value;
         if (val.empty()) continue;

         switch(strhash(tagref->Attribs[a].Name)) {
            case SVF_x:      viewport->setX(SVGUnit(val)); break;
            case SVF_y:      viewport->setY(SVGUnit(val)); break;
            case SVF_width:  viewport->setWidth(SVGUnit(val)); break;
            case SVF_height: viewport->setHeight(SVGUnit(val)); break;
            case SVF_viewBox:  {
               double x=0, y=0, width=0, height=0;
               read_numseq(val, { &x, &y, &width, &height });
               viewport->setViewX(x);
               viewport->setViewY(y);
               viewport->setViewWidth(width);
               viewport->setViewHeight(height);
               break;
            }
            case SVF_id: break; // Ignore (already processed).
            default:
               if (not is_conditional_attrib(tagref->Attribs[a].Name)) {
                  log.warning("Not processing attribute '%s'", tagref->Attribs[a].Name.c_str());
               }
               break;
         }
      }

      if (viewport->init() != ERR::Okay) { FreeResource(viewport); return; }

      // Add all child elements in <symbol> to the viewport.

      log.traceBranch("Processing all child elements within %s", ref.c_str());
      state.process_children(*tagref, viewport);
   }
   else {
      // W3C: In the generated content, the 'use' will be replaced by 'g', where all attributes from the 'use' element
      // except for 'x', 'y', 'width', 'height' and 'xlink:href' are transferred to the generated 'g' element. An
      // additional transformation translate(x,y) is appended to the end (i.e., right-side) of the 'transform'
      // attribute on the generated 'g', where x and y represent the values of the 'x' and 'y' attributes on the
      // 'use' element. The referenced object and its contents are deep-cloned into the generated tree.

      TagInstance instance(Self, Tag, m_processing_definition or (not Self->ConditionParamNames.empty()));
      auto &expanded = *instance.tag;
      auto use_attribs = expanded.Attribs;
      expanded.Attribs[0].Name = "g";
      expanded.Attribs.resize(1);

      auto *group = &expanded;
      if (not has_content) group->Children = { *tagref };
      else {
         // Inline animation children stay on the outer group, with the cloned content in a subgroup.
         group = &expanded.Children.emplace_back(XTag(0));
         group->Attribs.emplace_back("g");
         group->Children.push_back(*tagref);
      }
      if ((not Self->ParamAttribs.empty()) or (not Self->ConditionParamNames.empty())) {
         rescope_params(Self, group->Children[0], m_param_scope);
      }

      // Apply the use attributes to the generated group. Conditions have already been evaluated in the enclosing scope.
      Unit tx, ty;
      for (int t=1; t < std::ssize(use_attribs); t++) {
         auto &attrib = use_attribs[t];
         if (is_conditional_attrib(attrib.Name)) continue;

         switch (strhash(attrib.Name)) {
            case SVF_x: tx = SVGUnit(attrib.Value); break;
            case SVF_y: ty = SVGUnit(attrib.Value); break;
            case SVF_width:
            case SVF_height:
            case SVF_xlink_href:
            case SVF_href: break;
            default: group->Attribs.push_back(attrib); break;
         }
      }

      const double tx_value = tx.defined() ? double(tx) : 0.0;
      const double ty_value = ty.defined() ? double(ty) : 0.0;
      if (tx_value or ty_value) {
         auto transform = "translate(" + std::to_string(tx_value) + " " + std::to_string(ty_value) + ")";
         group->Attribs.push_back({ "transform", transform });
      }

      objVector *new_group = nullptr;
      proc_group(expanded, Parent, new_group);
      if ((&expanded != &Tag) and (new_group)) set_vector_id(Tag, new_group->UID);
   }
}

//********************************************************************************************************************
// "a href" link support.  The child vectors belonging to the link must be monitored for click events.
// https://www.w3.org/TR/SVG2/linking.html

static ERR link_event(objVector *Vector, const InputEvent *Events, svgLink *Link)
{
   kt::Log log(__FUNCTION__);

   auto Self = (extSVG *)CurrentContext();

   for (auto event=Events; event; event=event->Next) {
      if ((event->Type IS JET::LMB) and ((event->Flags & JTYPE::REPEATED) IS JTYPE::NIL)) {
         if (!event->Value) continue;

         if (Link->ref.starts_with('#')) {
            // The link activates a document node, like an animation.
            if (find_href_tag(Self, Link->ref)) {
               for (auto &record : Self->Animations) {
                  std::visit([ Link, Self ](auto &Anim) {
                     if (Anim.id IS Link->ref.substr(1)) {
                        const double time = Self->AnimEpoch ? Self->anim_clock() - Self->AnimEpoch : 0;
                        Anim.record_event(time);
                        Self->AnimTimingDirty = true;
                     }
                  }, record);
               }
            }
            else log.warning("Unknown reference '%s'", Link->ref.c_str());
         }
         else {
            // The link is a URI that could refer to an HTTP location, local file, etc...
            log.warning("URI links are not yet supported.");
         }
      }
   }

   return ERR::Okay;
}

void svgState::proc_link(XTag &Tag, OBJECTPTR Parent, objVector * &Vector) noexcept
{
   auto link = std::make_unique<svgLink>();

   if (Tag.Children.empty()) return;

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_href:
         case SVF_xlink_href:
            link.get()->ref = val;
            break;
         // SVF_target: _self, _parent, _top, _blank
         // SVF_download, SVF_ping, SVF_rel, SVF_hrefLang, SVF_type, SVF_referrerPolicy
      }
   }

   // Vectors within <a> will be assigned to a group purely because it's easier for us to manage them that way.

   objVector *group;
   if (!NewObject(CLASSID::VECTORGROUP, &group)) {
      SetOwner(group, Parent);
      group->setVisibility(VIS::INHERIT);

      auto state = *this;
      state.applyTag(Tag, group->UID);
      state.process_attrib(Tag, group);
      state.process_children(Tag, group);

      kt::vector<ChildEntry> list;
      if (!ListChildren(group->UID, &list)) {
         for (auto &child : list) {
            auto obj = (objVector *)GetObjectPtr(child.ObjectID);
            obj->subscribeInput(JTYPE::BUTTON, C_FUNCTION(link_event, link.get()));
         }
         if (href_choices(Self, Tag)) {
            Self->LiveHrefs[group->UID] = { link->ref, [dest = link.get()](objVector &, const std::string &Ref) {
               dest->ref = Ref;
            } };
         }
         Self->Links.emplace_back(std::move(link));
      }

      if ((!Self->Links.empty()) and (!group->init())) Vector = group;
      else FreeResource(group);
   }
}

//********************************************************************************************************************
static bool supports_conditions(uint32_t Hash) noexcept
{
   switch (Hash) {
      case SVF_a: case SVF_g: case SVF_image: case SVF_svg: case SVF_switch: case SVF_use:
      case strhash("foreignObject"):
      case SVF_rect: case SVF_ellipse: case SVF_circle: case SVF_path: case SVF_polygon: case SVF_line:
      case SVF_polyline: case SVF_kotuku_spiral: case SVF_kotuku_wave: case SVF_kotuku_shape:
      case SVF_text: case SVF_tspan: case SVF_textPath:
      case SVF_animate: case SVF_animateColour: case SVF_animateColor: case SVF_animateTransform:
      case SVF_animateMotion: case SVF_set:
         return true;
      default:
         return false;
   }
}

bool svgState::element_conditions_pass(const XTag &Tag, uint32_t Hash) const noexcept
{
   return m_processing_definition or (not supports_conditions(Hash)) or conditions_pass(Tag);
}

//********************************************************************************************************************

bool svgState::conditions_pass(const XTag &Tag) const noexcept
{
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &attrib = Tag.Attribs[a];
      auto &val = attrib.Value;
      if (is_required_params_attrib(attrib.Name) and (kotuku_attrib(Self, Tag, attrib.Name) IS "requiredParams")) {
         const auto scope = m_processing_definition ? nullptr : m_param_scope;
         if (not required_params_pass(Self, scope, val)) return false;
         continue;
      }

      switch(strhash(attrib.Name)) {
         case SVF_requiredFeatures:
            // requiredFeatures is deprecated as of SVG2, but the following features are explicitly not supported
            // by our SVG implementation:
            if (val IS "http://www.w3.org/TR/SVG11/feature#SVG-dynamic") return false;
            else if (val IS "http://www.w3.org/TR/SVG11/feature#DocumentEventsAttribute") return false;
            else if (val IS "http://www.w3.org/TR/SVG11/feature#GraphicalEventsAttribute") return false;
            else if (val IS "http://www.w3.org/TR/SVG11/feature#Script") return false;
            break;

         case SVF_requiredExtensions: {
            std::string_view extensions = val;
            auto uri = next_xml_word(extensions);
            if (uri.empty()) return false;
            do {
               if (uri != "http://www.kotuku.dev/TR/Kotuku/1.0") return false;
               uri = next_xml_word(extensions);
            } while (not uri.empty());
            break;
         }

         case SVF_systemLanguage: // Locale matching is not implemented.
            if (trim_ws(val).empty()) return false;
            break;
      }
   }
   return true;
}

//********************************************************************************************************************

// Explicit switch selection also applies when building definition graphics such as a pattern tile.

void svgState::proc_switch(XTag &Tag, OBJECTPTR Parent, objVector * &Vector) noexcept
{
   XTag *selected = nullptr;
   auto animation = [](const XTag &Child) {
      const auto hash = svg_tag_hash(Child);
      return (hash IS SVF_animate) or (hash IS SVF_animateTransform) or (hash IS SVF_animateMotion) or
         (hash IS SVF_animateColor) or (hash IS SVF_animateColour) or (hash IS SVF_set);
   };

   bool animated = false;
   for (auto &child : Tag.Children) {
      if (not child.isTag()) continue;
      if (animation(child)) animated = true;
      else if ((not selected) and supports_conditions(svg_tag_hash(child)) and conditions_pass(child)) selected = &child;
   }

   if ((not selected) and (not animated)) return;
   if ((not animated) and (Tag.Attribs.size() <= 1)) {
      process_tag(*selected, Tag, Parent, Vector, true);
      return;
   }

   objVector *group;
   if (NewObject(CLASSID::VECTORGROUP, &group) != ERR::Okay) return;
   SetOwner(group, Parent);
   group->setVisibility(VIS::INHERIT);
   auto state = *this;
   state.applyTag(Tag, group->UID);
   state.process_attrib(Tag, group);
   if (group->init() != ERR::Okay) {
      FreeResource(group);
      return;
   }

   Vector = group;
   set_vector_id(Tag, group->UID);
   objVector *result = nullptr;
   for (auto &child : Tag.Children) {
      if (&child IS selected) state.process_tag(child, Tag, group, result, true);
      else if (child.isTag() and animation(child)) state.process_tag(child, Tag, group, result);
   }
}

//********************************************************************************************************************

void svgState::proc_group(XTag &Tag, OBJECTPTR Parent, objVector * &Vector) noexcept
{
   kt::Log log(__FUNCTION__);

   log.traceBranch("Tag: %d", Tag.ID);

   auto state = *this;

   objVector *group;
   if (NewObject(CLASSID::VECTORGROUP, &group) != ERR::Okay) return;
   SetOwner(group, Parent);
   // SVG visibility inherits through groups unless an attribute overrides it.
   group->setVisibility(VIS::INHERIT);
   state.applyTag(Tag, group->UID); // Apply all group attribute values to the current state.
   state.process_attrib(Tag, group);
   state.process_children(Tag, group);

   if (!group->init()) {
      Vector = group;
      set_vector_id(Tag, group->UID);
   }
   else FreeResource(group);
}

//********************************************************************************************************************
// <svg/> tags can be embedded inside <svg/> tags - this establishes a new viewport.
// Refer to section 7.9 of the SVG Specification for more information.

void svgState::proc_svg(XTag &Tag, OBJECTPTR Parent, objVector * &Vector) noexcept
{
   kt::Log log(__FUNCTION__);
   int a;

   if (!Parent) {
      log.warning("A Parent object is required.");
      return;
   }

   // If initialising to a VectorScene, prefer to use its existing viewport if there is one.

   objVectorViewport *viewport;
   bool reused_viewport = false;
   if ((Parent->classID() IS CLASSID::VECTORSCENE) and (((objVectorScene *)Parent)->Viewport)) {
      viewport = ((objVectorScene *)Parent)->Viewport;
      reused_viewport = true;
   }
   else {
      if (NewObject(CLASSID::VECTORVIEWPORT, &viewport) != ERR::Okay) return;
      SetOwner(viewport, Parent);
   }

   // The first viewport to be instantiated is stored as a local reference.  This is important if the developer has
   // specified a custom target, in which case there needs to be a way to discover the root of the SVG.

   if (!Self->Viewport) Self->Viewport = viewport;

   // SVG content composites in sRGB by default, as browsers do.  A top-level viewport sets the policy for the document
   // and nested viewports inherit it.  The color-interpolation attribute can override it for a subtree.  A viewport
   // reused from a target scene belongs to the host, so its colour space is left for the host to decide.

   if ((!reused_viewport) and ((Parent IS Self->Scene) or (Parent IS Self->Target))) {
      viewport->setColourSpace(VCS::SRGB);
   }

   // Process <svg> attributes

   auto state = *this;
   register_style(Self, viewport->UID, m_style_parent, Tag, m_param_scope);
   state.m_style_parent = viewport->UID;
   state.applyTag(Tag, viewport->UID); // Apply all attribute values to the current state.

   for (a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;
      const auto &name = Tag.Attribs[a].Name;
      const auto hash = strhash(name);
      if (text_property_initial(hash) or is_conditional_attrib(name)) continue;

      switch(hash) {
         // The viewbox determines what area of the vector definition is to be displayed (in a sense, zooming into the document).
         // The individual x, y, width and height values determine the position and clipping of the displayed SVG content.

         case SVF_viewBox:  {
            auto dim = read_array(val);
            if (dim.size() >= 4) {
               viewport->setViewX(dim[0]);
               viewport->setViewY(dim[1]);
               viewport->setViewWidth(dim[2]);
               viewport->setViewHeight(dim[3]);
            }
            break;
         }

         case SVF_version: {
            auto version = svtonum<double>(val);
            if (version > Self->SVGVersion) Self->SVGVersion = version;
            break;
         }

         case SVF_x: viewport->setX(SVGUnit(val)); break;
         case SVF_y: viewport->setY(SVGUnit(val)); break;

         case SVF_xOffset: viewport->setXOffset(SVGUnit(val)); break;
         case SVF_yOffset: viewport->setYOffset(SVGUnit(val)); break;

         case SVF_width:
            viewport->setWidth(SVGUnit(val));
            viewport->setOverflowX(VOF::HIDDEN);
            break;

         case SVF_height:
            viewport->setHeight(SVGUnit(val));
            viewport->setOverflowY(VOF::HIDDEN);
            break;

         case SVF_preserveAspectRatio: viewport->setAspectRatio(parse_aspect_ratio(val)); break;

         case SVF_opacity: viewport->setOpacity(std::clamp(svtonum<double>(val), 0.0, 1.0)); break;

         case SVF_id:
            state.set_property(viewport, hash, Tag, val);
            break;

         case SVF_enable_background: // Deprecated in favour of 'isolated'
            log.warning("enable-background is deprecated in favour of the isolated attribute.");
            if (iequals("new", val)) viewport->setFlags(viewport->Flags | VF::ISOLATED);
            break;

         case SVF_isolation_mode:
            if (iequals("isolated", val)) viewport->setFlags(viewport->Flags | VF::ISOLATED);
            break;

         case SVF_colour_interpolation:
         case SVF_color_interpolation:
            if (iequals("auto", val)) viewport->setColourSpace(VCS::SRGB);
            else if (iequals("sRGB", val)) viewport->setColourSpace(VCS::SRGB);
            else if (iequals("linearRGB", val)) viewport->setColourSpace(VCS::LINEAR_RGB);
            else if (iequals("inherit", val)) viewport->setColourSpace(VCS::INHERIT);
            else log.warning("Invalid colour-interpolation value '%s' at line %d", val.c_str(), Tag.LineNo);
            break;

         case SVF_zoomAndPan:
            if (iequals("magnify", val)) {
               // This option indicates that the scene graph should be scaled to match the size of the client's
               // viewing window.
               log.warning("zoomAndPan not yet supported.");
            }
            break;

         case SVF_xmlns: break; // Ignored
         case SVF_baseProfile: break; // The minimum required SVG standard that is required for rendering the document.

         case SVF_mask: {
            OBJECTPTR clip;
            auto ref = uri_name(val);
            if (!Self->Scene->findDef(ref, &clip)) viewport->setMask(clip);
            else log.warning("Unable to find mask '%s'", val.c_str());
            break;
         }

         case SVF_clip_path: {
            OBJECTPTR clip;
            auto ref = uri_name(val);
            if (!Self->Scene->findDef(ref, &clip)) viewport->setMask(clip);
            else log.warning("Unable to find clip-path '%s'", val.c_str());
            break;
         }

         case SVF_display: set_svg_display(*viewport, val); break;
         case SVF_paint_order:
         case SVF_xml_space: break; // Element-scoped state is resolved by applyTag().

         default: {
            // Print a warning unless this was a reference to some other namespace.
            if ((val.find(':') IS std::string::npos) and
                (kotuku_attrib(Self, Tag, Tag.Attribs[a].Name) != "compliance")) {
               log.warning("Failed to parse attrib '%s' in <svg/> tag @ line %d", Tag.Attribs[a].Name.c_str(), Tag.LineNo);
            }
         }
      }
   }

   // Percentages use the nearest viewport's user coordinate width, including a nested viewBox.

   double view_width = 0;
   Unit width;
   viewport->getViewWidth(view_width);
   viewport->getWidth(width);

   const double parent_width = (m_viewport_width > 0) ? m_viewport_width : Scene->PageWidth;
   state.m_viewport_width = (view_width > 0) ? view_width :
      (width.scaled() ? double(width) * parent_width : double(width));

   for (size_t a = 1; a < Tag.Attribs.size(); ++a) {
      if (strhash(Tag.Attribs[a].Name) IS SVF_inline_size) {
         state.resolve_text_property(SVF_inline_size, Tag.Attribs[a].Value, *this);
      }
   }

   // Process child tags

   objVector *sibling = nullptr;
   for (auto &child : Tag.Children) {
      if (child.isTag()) {
         log.traceBranch("Processing <%s/>", child.name());

         switch(svg_tag_hash(child)) {
            case SVF_defs: state.proc_defs(child, viewport); break;
            default:       state.process_tag(child, Tag, viewport, sibling);  break;
         }
      }
   }

   if (viewport->initialised()) Vector = viewport;
   else if (!viewport->init()) Vector = viewport;
   else FreeResource(viewport);
}

//********************************************************************************************************************
// <animateTransform attributeType="XML" attributeName="transform" type="rotate" from="0,150,150" to="360,150,150"
//   begin="0s" dur="5s" repeatCount="indefinite"/>

ERR svgState::proc_animate_transform(XTag &Tag, OBJECTPTR Parent) noexcept
{
   kt::Log log(__FUNCTION__);

   auto &new_anim = Self->Animations.emplace_back(anim_transform { Self, Parent->UID });
   auto &anim = std::get<anim_transform>(new_anim);
   set_animation_target(anim, Tag);

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &value = Tag.Attribs[a].Value;
      if (value.empty()) continue;

      auto hash = strhash(Tag.Attribs[a].Name);
      switch (hash) {
         case SVF_type: // translate, scale, rotate, skewX, skewY
            if (iequals("translate", value))   anim.type = AT::TRANSLATE;
            else if (iequals("scale", value))  anim.type = AT::SCALE;
            else if (iequals("rotate", value)) anim.type = AT::ROTATE;
            else if (iequals("skewX", value))  anim.type = AT::SKEW_X;
            else if (iequals("skewY", value))  anim.type = AT::SKEW_Y;
            else log.warning("Unsupported type '%s'", value.c_str());
            break;

         default:
            set_anim_property(anim, Tag, hash, value);
            break;
      }
   }

   if ((anim.type IS AT::SCALE) and anim.values.empty() and anim.from.empty() and anim.to.empty() and
       not anim.by.empty()) anim.additive = ADD::SUM;

   if (!anim.is_valid()) {
      Self->Animations.pop_back();
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// The 'animate' element is used to animate a single attribute or property over time. For example, to make a
// rectangle repeatedly fade away over 5 seconds:

ERR svgState::proc_animate(XTag &Tag, XTag &ParentTag, OBJECTPTR Parent) noexcept
{
   kt::Log log(__FUNCTION__);

   auto &new_anim = Self->Animations.emplace_back(anim_value { Self, Parent->UID, &ParentTag });
   auto &anim = std::get<anim_value>(new_anim);
   anim.root_font_size = m_root_font_size;
   set_animation_target(anim, Tag, &anim.tag);

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &value = Tag.Attribs[a].Value;
      if (value.empty()) continue;

      set_anim_property(anim, Tag, strhash(Tag.Attribs[a].Name), value);
   }

   if ((strhash(anim.target_attrib) IS SVF_font_size) and (anim.calc_mode != CMODE::DISCRETE)) {
      // Interpolate absolute lengths in CSS pixels. Relative sizes still use the text setter at each keyframe.
      auto normalise = [](std::string &Value) {
         if (Value.empty()) return true;
         double pixels;
         const auto relative = std::numeric_limits<double>::quiet_NaN();
         if (not text_length(Value, relative, relative, false, pixels)) return false;
         Value = text_number(pixels);
         return true;
      };
      if (not anim.values.empty()) {
         for (auto &value : anim.values) {
            if (not normalise(value)) {
               anim.calc_mode = CMODE::DISCRETE;
               break;
            }
         }
      }
      else if (not normalise(anim.from) or not normalise(anim.to) or not normalise(anim.by)) {
         anim.calc_mode = CMODE::DISCRETE;
      }
   }

   anim.set_orig_value(*this);

   if (!anim.is_valid()) {
      Self->Animations.pop_back();
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// <set> is largely equivalent to <animate> but does not interpolate values.

ERR svgState::proc_set(XTag &Tag, XTag &ParentTag, OBJECTPTR Parent) noexcept
{
   auto &new_anim = Self->Animations.emplace_back(anim_value { Self, Parent->UID, &ParentTag });
   auto &anim = std::get<anim_value>(new_anim);
   anim.root_font_size = m_root_font_size;
   set_animation_target(anim, Tag, &anim.tag);

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &value = Tag.Attribs[a].Value;
      if (value.empty()) continue;

      set_anim_property(anim, Tag, strhash(Tag.Attribs[a].Name), value);
   }

   anim.set_orig_value(*this);
   anim.calc_mode = CMODE::DISCRETE; // Disables interpolation
   anim.non_interpolating = true;

   if (!anim.is_valid()) {
      Self->Animations.pop_back();
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// The <animateColour> tag is considered deprecated because its functionality can be represented entirely by the
// existing <animate> tag.

ERR svgState::proc_animate_colour(XTag &Tag, XTag &ParentTag, OBJECTPTR Parent) noexcept
{
   auto &new_anim = Self->Animations.emplace_back(anim_value { Self, Parent->UID, &ParentTag });
   auto &anim = std::get<anim_value>(new_anim);
   set_animation_target(anim, Tag, &anim.tag);

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &value = Tag.Attribs[a].Value;
      if (value.empty()) continue;

      set_anim_property(anim, Tag, strhash(Tag.Attribs[a].Name), value);
   }

   anim.set_orig_value(*this);

   if (!anim.is_valid()) {
      Self->Animations.pop_back();
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// <animateMotion from="0,0" to="100,100" dur="4s" fill="freeze"/>

ERR svgState::proc_animate_motion(XTag &Tag, OBJECTPTR Parent) noexcept
{
   auto &new_anim = Self->Animations.emplace_back(anim_motion { Self, Parent->UID });
   auto &anim = std::get<anim_motion>(new_anim);
   set_animation_target(anim, Tag);

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &value = Tag.Attribs[a].Value;
      if (value.empty()) continue;

      auto hash = strhash(Tag.Attribs[a].Name);
      switch (hash) {
         case SVF_path: // List of standard path commands, e.g. "M 0 0 L 100 100"
            anim.path.set(objVectorPath::create::global(
                fl::Name("motion_path"),
                fl::Owner(Self->Scene->UID),
                fl::Sequence(value),
                fl::Visibility(VIS::HIDDEN)));
            break;

         case SVF_rotate:
            // Post-multiplies a supplemental transformation matrix onto the CTM of the target element to apply a
            // rotation transformation about the origin of the current user coordinate system. The rotation
            // transformation is applied after the supplemental translation transformation that is computed due to
            // the 'path' attribute.
            //
            // auto: The object is rotated over time by the angle of the direction (i.e., directional tangent
            // vector) of the motion path.
            //
            // auto-reverse: Indicates that the object is rotated over time by the angle of the direction (i.e.,
            // directional tangent vector) of the motion path plus 180 degrees.
            //
            // <number>: Indicates that the target element has a constant rotation transformation applied to it,
            // where the rotation angle is the specified number of degrees.

            if (iequals("auto", value)) anim.auto_rotate = ART::AUTO;
            else if (iequals("auto-reverse", value)) anim.auto_rotate = ART::AUTO_REVERSE;
            else {
               anim.auto_rotate = ART::FIXED;
               svtonum(value, anim.rotate);
            }
            break;

         case SVF_origin: break; // Officially serves no purpose.

         default:
            set_anim_property(anim, Tag, hash, value);
            break;
      }
   }

   if (!Tag.Children.empty()) {
      // Search for mpath references, e.g. <mpath xlink:href="#mpathRef"/>

      for (auto &child : Tag.Children) {
         if ((child.isTag()) and (svg_tag_hash(child) IS kt::strhash("mpath"))) {
            auto href = child.attrib("xlink:href");
            if (!href) href = child.attrib("href");

            if (href) {
               OBJECTPTR path;
               if (!Self->Scene->findDef(href->c_str(), &path)) {
                  anim.mpath = (objVector *)path;
               }
            }
         }
      }
   }

   if (!anim.is_valid()) {
      Self->Animations.pop_back();
   }
   return ERR::Okay;
}

//********************************************************************************************************************

void svgState::process_attrib(XTag &Tag, objVector *Vector) noexcept
{
   kt::Log log(__FUNCTION__);

   m_style_parent = register_style(Self, Vector->UID, m_style_parent, Tag, m_param_scope);
   for (int t=1; t < std::ssize(Tag.Attribs); t++) {
      if (Tag.Attribs[t].Value.empty()) continue;
      auto &name = Tag.Attribs[t].Name;
      auto &value = Tag.Attribs[t].Value;

      if (name.find(':') != std::string::npos) continue; // Do not interpret non-SVG attributes, e.g. 'inkscape:dx'
      if (name == "_id") continue; // Ignore temporary private attribs like '_id'

      // Resolved once by applyTag(), including on groups.
      if (text_property_initial(strhash(name)) or (strhash(name) IS SVF_font)) continue;

      log.trace("%s = %.40s", name.c_str(), value.c_str());

      if (auto error = set_property(Vector, strhash(name), Tag, value); error != ERR::Okay) {
         if (Vector->classID() != CLASSID::VECTORGROUP) {
            log.warning("Failed to set field '%s' with '%s' in %s; Error %s",
               name.c_str(), value.c_str(), Vector->Class->ClassName.c_str(), GetErrorMsg(error));
         }
      }
   }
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

static constexpr char CSS_CUSTOM_PREFIX[] = "-kt-cp-";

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
         Buffer.append(CSS_CUSTOM_PREFIX);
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
   return Name.starts_with(CSS_CUSTOM_PREFIX);
}

// Compares a document name with a selector identifier, reversing the pre-pass so that '.-kt-cp-x' matches '--x'.

static bool css_name_matches(std::string_view Name, std::string_view Selector) noexcept
{
   if (is_css_custom_property(Selector)) {
      return Name.starts_with("--") and (Name.substr(2) IS Selector.substr(sizeof(CSS_CUSTOM_PREFIX) - 1));
   }
   return Name IS Selector;
}

//********************************************************************************************************************
// Match compounds right to left through child and descendant combinators. Root is the outermost SVG element.

static bool css_matches(const KatanaSelector *Selector, const XTag &Tag, const XTag *Root, size_t &Specificity,
   std::span<const XTag *> Ancestors)
{
   Specificity = 0;
   for (auto sel = Selector; sel; sel = sel->tagHistory) {
      switch (sel->match) {
         case KatanaSelectorMatchTag:
            if (not sel->tag or sel->tag->prefix) return false; // Namespaced selectors are outside this subset.
            if (std::string_view(sel->tag->local) != "*") {
               if (std::string_view(sel->tag->local) != svg_local_name(Tag)) return false;
               Specificity++;
            }
            break;
         case KatanaSelectorMatchId: {
            const auto id = Tag.attrib("id");
            if (not id or not sel->data or not css_name_matches(*id, sel->data->value)) return false;
            Specificity += 0x10000;
            break;
         }
         case KatanaSelectorMatchClass: {
            const auto classes = Tag.attrib("class");
            if (not classes or not sel->data) return false;
            bool found = false;
            std::string_view list(*classes);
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
            if (&Tag != Root) return false;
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
            if (css_matches(sel->tagHistory, *parent, Root, score, Ancestors)) {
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

static constexpr size_t CSS_MAX_SUBSTITUTION = 65536; // Caps exponential growth, e.g. '--b: var(--a) var(--a)' chains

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

         if (Output.size() > CSS_MAX_SUBSTITUTION) return false;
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
         if (is_css_custom_property(name)) Output.append(name.substr(sizeof(CSS_CUSTOM_PREFIX) - 1));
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

static void collect_styles(objXML::TAGS &Tags, std::vector<KatanaOutput *> &Sheets)
{
   for (auto &tag : Tags) {
      if (svg_tag_is(tag, SVF_style)) {
         const auto type = tag.attrib("type");
         if (not type or iequals(*type, "text/css")) {
            auto content = tag.getContent();
            std::string buffer;
            auto css = css_rewrite_custom_names(content, buffer);
            if (auto sheet = katana_parse(css.data(), css.size(), KatanaParserModeStylesheet)) {
               Sheets.push_back(sheet);
            }
         }
      }
      collect_styles(tag.Children, Sheets);
   }
}

//********************************************************************************************************************

static void cascade_styles(extSVG *Self, objXML::TAGS &Tags, const std::vector<KatanaOutput *> &Sheets,
   const XTag *Root, const CSSCustomProps &Inherited, std::vector<const XTag *> &Ancestors)
{
   for (auto &tag : Tags) {
      if (not tag.isTag()) continue;
      std::vector<CSSDeclaration> declarations;
      auto append = [&](KatanaArray *Properties, size_t Specificity) {
         for (unsigned i=0; i < Properties->length; i++) {
            auto prop = (KatanaDeclaration *)Properties->data[i];
            declarations.push_back({prop->property, css_values(prop->values), Specificity, prop->important});
         }
      };

      for (auto sheet : Sheets) {
         for (unsigned i=0; i < sheet->stylesheet->rules.length; i++) {
            auto rule = (KatanaRule *)sheet->stylesheet->rules.data[i];
            if (rule->type != KatanaRuleStyle) continue;
            auto style = (KatanaStyleRule *)rule;
            bool matched = false;
            size_t specificity = 0;
            for (unsigned j=0; j < style->selectors->length; j++) {
               size_t score;
               if (css_matches((KatanaSelector *)style->selectors->data[j], tag, Root, score, Ancestors)) {
                  matched = true;
                  specificity = std::max(specificity, score);
               }
            }
            if (matched) append(style->declarations, specificity);
         }
      }

      std::string buffer;
      for (size_t i=1; i < tag.Attribs.size(); ) {
         if (not iequals(tag.Attribs[i].Name, "style")) { i++; continue; }
         auto value = std::move(tag.Attribs[i].Value);
         tag.Attribs.erase(tag.Attribs.begin() + i);
         auto source = css_rewrite_custom_names(value, buffer);
         if (auto css = katana_parse(source.data(), source.size(), KatanaParserModeDeclarationList)) {
            append(css->declarations, 0x1000000); // Inline author specificity exceeds every supported selector.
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

      for (auto &declaration : declarations) {
         if (is_css_custom_property(declaration.name)) continue;
         if (css_has_substitution(declaration.value)) {
            for (size_t i=1; i < tag.Attribs.size(); ) { // Attribs[0] is the tag name
               if (tag.Attribs[i].Name IS declaration.name) tag.Attribs.erase(tag.Attribs.begin() + i);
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
      Ancestors.push_back(&tag);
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
   std::vector<KatanaOutput *> sheets;
   collect_styles(Tags, sheets);

   const XTag *root = nullptr;
   for (auto &tag : Tags) {
      if (tag.isTag() and svg_tag_is(tag, SVF_svg)) { root = &tag; break; }
   }
   std::vector<const XTag *> ancestors;
   cascade_styles(Self, Tags, sheets, root, {}, ancestors);
   for (auto sheet : sheets) katana_destroy_output(sheet);
}

//********************************************************************************************************************
// Resolve percentage coordinates against the enclosing viewport's user space.

static double text_position_extent(OBJECTPTR Owner, bool Horizontal)
{
   while (Owner and (Owner->classID() != CLASSID::VECTORVIEWPORT)) {
      if (Owner->classID() IS CLASSID::VECTORSCENE) {
         auto scene = (objVectorScene *)Owner;
         return Horizontal ? scene->PageWidth : scene->PageHeight;
      }
      Owner = Owner->Owner;
   }
   if (not Owner) return 0;
   auto vp = (objVectorViewport *)Owner;
   double extent;
   if (Horizontal) vp->getViewWidth(extent);
   else vp->getViewHeight(extent);
   if (extent > 0) return extent;
   // During SVG import the viewport is still collecting children. Its layout has no parent link yet.
   Unit size(0, vp->initialised() ? 0 : FD_PURE);
   if (Horizontal) vp->getWidth(size);
   else vp->getHeight(size);
   if (size.scaled() or not size.defined()) {
      const double parent = text_position_extent(vp->Owner, Horizontal);
      return size.defined() ? parent * size.Value : parent;
   }
   return size.Value;
}

// The first coordinate on the text element stays in X/Y so scalar callers can move it.  The remaining entries are indexed
// by code point in the public array, with NaN at index zero to retain the scalar origin.

static ERR set_text_positions(objVectorText &Text, uint32_t Axis, Unit Origin, std::vector<double> &Positions)
{
   if (Positions.size() <= 1) Positions.clear();
   else Positions.front() = std::numeric_limits<double>::quiet_NaN();
   auto error = (Axis IS SVF_x) ? Text.setCharX(Positions) : Text.setCharY(Positions);
   if (error != ERR::Okay) return error;
   return (Axis IS SVF_x) ? Text.setX(Origin) : Text.setY(Origin);
}

static bool read_text_positions(objVectorText &Text, uint32_t Axis, std::string_view Value, double FontSize,
   double RootSize, std::vector<double> &Positions)
{
   Positions.clear();
   Value = kt::font_traits::trim(Value);
   while (not Value.empty()) {
      const auto end = Value.find_first_of(", \t\r\n");
      const auto token = Value.substr(0, end);
      double pixels;
      const double reference = token.ends_with('%') ? text_position_extent(Text.Owner, Axis IS SVF_x) : FontSize;
      if (not text_length(token, reference, RootSize, true, pixels)) return false;
      Positions.push_back(pixels);
      if (end IS Value.npos) break;
      Value = kt::font_traits::trim(Value.substr(end));
      if (Value.starts_with(',')) {
         Value = kt::font_traits::trim(Value.substr(1));
         if (Value.empty()) return false;
      }
   }
   return not Positions.empty();
}

//********************************************************************************************************************

ERR svgState::set_property(objVector *Vector, uint32_t Hash, XTag &Tag, const std::string StrValue) noexcept
{
   kt::Log log(__FUNCTION__);

   // Ignore attributes handled during styling, text collection or conditional processing.
   if ((Hash IS SVF_class) or (Hash IS SVF_content_value) or is_svg_condition_attrib(Hash)) return ERR::Okay;

   switch(Vector->classID()) {
      case CLASSID::VECTORVIEWPORT: {
         auto vp = (objVectorViewport *)Vector;
         switch (Hash) {
            // The following 'view-*' fields are for defining the SVG view box
            case SVF_viewBox: {
               auto box = read_array(StrValue);
               if (box.size() != 4) return ERR::InvalidValue;
               vp->setViewX(box[0]);
               vp->setViewY(box[1]);
               vp->setViewWidth(box[2]);
               return vp->setViewHeight(box[3]);
            }
            case SVF_viewX:      vp->setViewX(svtonum<double>(StrValue)); return ERR::Okay;
            case SVF_viewY:      vp->setViewY(svtonum<double>(StrValue)); return ERR::Okay;
            case SVF_viewWidth:  vp->setViewWidth(svtonum<double>(StrValue)); return ERR::Okay;
            case SVF_viewHeight: vp->setViewHeight(svtonum<double>(StrValue)); return ERR::Okay;
            // The following dimension fields are for defining the position and clipping of the vector display
            case SVF_x:      vp->setX(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_y:      vp->setY(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_width:  vp->setWidth(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_height: vp->setHeight(SVGUnit(StrValue)); return ERR::Okay;
         }
         break;
      }

      case CLASSID::VECTORELLIPSE: {
         auto ellipse = (objVectorEllipse *)Vector;
         switch (Hash) {
            case SVF_cx:       ellipse->setCX(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_cy:       ellipse->setCY(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_r:        ellipse->setRadius(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_rx:       ellipse->setRadiusX(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_ry:       ellipse->setRadiusY(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_vertices: ellipse->setVertices(SVGUnit(StrValue)); return ERR::Okay;
         }
         break;
      }

      case CLASSID::VECTORWAVE: {
         auto wave = (objVectorWave *)Vector;
         switch (Hash) {
            case SVF_x:         wave->setX(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_y:         wave->setY(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_length:    wave->setLength(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_close:
               if (iequals("top", StrValue) or iequals("true", StrValue) or (StrValue IS "1")) {
                  wave->setClose(WVC::TOP);
               }
               else if (iequals("bottom", StrValue)) wave->setClose(WVC::BOTTOM);
               else wave->setClose(WVC::NIL);
               return ERR::Okay;
            case SVF_amplitude: wave->setAmplitude(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_decay:     wave->setDecay(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_envelope:
               if (iequals("quadratic", StrValue)) wave->setEnvelope(WVE::QUADRATIC);
               else if (iequals("smoothstep", StrValue)) wave->setEnvelope(WVE::SMOOTHSTEP);
               else if (iequals("exponential", StrValue)) wave->setEnvelope(WVE::EXPONENTIAL);
               else wave->setEnvelope(WVE::LINEAR);
               return ERR::Okay;
            case SVF_frequency:     wave->setFrequency(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_frequency_end:
            case SVF_frequencyEnd:  wave->setFrequencyEnd(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_noise:         wave->setNoise(svtonum<double>(StrValue)); return ERR::Okay;
            case SVF_phase:         wave->setPhase(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_thickness:     wave->setThickness(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_type:
               if (iequals("triangle", StrValue)) wave->setType(WVT::TRIANGLE);
               else if (iequals("sawtooth", StrValue)) wave->setType(WVT::SAWTOOTH);
               else if (iequals("square", StrValue)) wave->setType(WVT::SQUARE);
               else wave->setType(WVT::SINE);
               return ERR::Okay;
         }
         break;
      }

      case CLASSID::VECTORRECTANGLE: {
         auto rect = (objVectorRectangle *)Vector;
         switch (Hash) {
            case SVF_x1:
            case SVF_x:      rect->setX(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_y1:
            case SVF_y:      rect->setY(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_width:  rect->setWidth(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_height: rect->setHeight(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_rx:     rect->setCornerX(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_ry:     rect->setCornerY(SVGUnit(StrValue)); return ERR::Okay;

            case SVF_xOffset: rect->setXOffset(SVGUnit(StrValue)); return ERR::Okay; // Kotuku only
            case SVF_yOffset: rect->setYOffset(SVGUnit(StrValue)); return ERR::Okay; // Kotuku only

            case SVF_x2: {
               // Note: For the time being, VectorRectangle doesn't support X2/Y2 as a concept.  This would
               // cause problems if the client was to specify a scaled value here.
               auto width = SVGUnit(StrValue);
               Unit x(0);
               rect->getX(x);
               rect->setWidth(std::abs(width - x));
               return ERR::Okay;
            }

            case SVF_y2: {
               auto height = SVGUnit(StrValue);
               Unit y(0);
               rect->getY(y);
               rect->setHeight(std::abs(height - y));
               return ERR::Okay;
            }
         }
         break;
      }

      // VectorPolygon handles polygon, polyline and line.
      case CLASSID::VECTORPOLYGON: {
         auto polygon = (objVectorPolygon *)Vector;
         switch (Hash) {
            case SVF_points: polygon->setPoints(StrValue); return ERR::Okay;
            case SVF_x1: polygon->setX1(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_y1: polygon->setY1(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_x2: polygon->setX2(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_y2: polygon->setY2(SVGUnit(StrValue)); return ERR::Okay;
         }
         break;
      }

      case CLASSID::VECTORTEXT: {
         auto vt = (objVectorText *)Vector;
         switch (Hash) {
            case SVF_x: case SVF_y: {
               std::vector<double> positions;
               if (not read_text_positions(*vt, Hash, StrValue, m_font_size_px, m_root_font_size, positions)) {
                  return ERR::InvalidValue;
               }
               Unit origin = SVGUnit(StrValue);
               if (not origin.scaled()) origin = Unit(positions.front());
               return set_text_positions(*vt, Hash, origin, positions);
            }

            case SVF_dx: {
               auto values = read_array(StrValue);
               if (auto error = vt->setDX(values); error != ERR::Okay) return error;
               return ERR::NoSupport; // Stored for compatibility; not consumed by the renderer.
            }

            case SVF_dy: {
               auto values = read_array(StrValue);
               if (auto error = vt->setDY(values); error != ERR::Okay) return error;
               return ERR::NoSupport; // Stored for compatibility; not consumed by the renderer.
            }

            case SVF_lengthAdjust: // Can be set to either 'spacing' or 'spacingAndGlyphs'
               //if (iequals("spacingAndGlyphs", va_arg(list, STRING))) vt->VT.SpacingAndGlyphs = TRUE;
               //else vt->VT.SpacingAndGlyphs = FALSE;
               return ERR::NoSupport;

            case SVF_font_size_adjust: return ERR::NoSupport;

            case SVF_rotate: {
               // SVG defines rotate as a comma or whitespace separated list of <number> values.
               auto values = read_array(StrValue);
               if (auto error = vt->setRotate(values); error != ERR::Okay) return error;
               return ERR::NoSupport; // Stored for compatibility; not consumed by the renderer.
            }
            case SVF_string: return vt->setString(StrValue);

            case SVF_textLength:
               if (auto error = vt->setTextLength(SVGUnit(StrValue)); error != ERR::Okay) return error;
               return ERR::NoSupport; // Stored for compatibility; length adjustment is not implemented.
            // TextPath only
            //case SVF_startOffset: vt->set(FID_StartOffset, StrValue); return ERR::Okay;
            //case SVF_method:      // The default is align.  For 'stretch' mode, set VMF::STRETCH in GuideFlags
            //                      vt->set(FID_GuideFlags, StrValue); return ERR::Okay;
            //case SVF_spacing:     vt->set(FID_Spacing, StrValue); return ERR::Okay;
            //case SVF_xlink_href:  // Used for drawing text along a path.
            //   return ERR::Okay;

            //case SVF_pathLength:     vt->set(FID_PathLength, StrValue); return ERR::Okay;

         }
         break;
      }

      case CLASSID::VECTORSPIRAL: {
         auto spiral = (objVectorSpiral *)Vector;
         switch (Hash) {
            case SVF_pathLength: spiral->setPathLength(svtonum<int>(StrValue)); return ERR::Okay;
            case SVF_cx:         spiral->setCX(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_cy:         spiral->setCY(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_radius:
            case SVF_r:          spiral->setRadius(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_offset:     spiral->setOffset(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_step:       spiral->setStep(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_spacing:    spiral->setSpacing(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_decay:      spiral->setDecay(svtonum<double>(StrValue)); return ERR::Okay;
            case SVF_startTurn:  spiral->setStartTurn(svtonum<double>(StrValue)); return ERR::Okay;
            case SVF_endTurn:    spiral->setEndTurn(svtonum<double>(StrValue)); return ERR::Okay;
            case SVF_tolerance:  spiral->setTolerance(svtonum<double>(StrValue)); return ERR::Okay;
            case SVF_thickness:  spiral->setThickness(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_clockwise:  spiral->setClockwise(iequals("true", StrValue) or iequals("1", StrValue)); return ERR::Okay;
            case SVF_reverse:    spiral->setReverse(iequals("true", StrValue) or iequals("1", StrValue)); return ERR::Okay;
            case SVF_loop_limit: // Deprecated dash-style
            case SVF_loopLimit:  spiral->setLoopLimit(SVGUnit(StrValue)); return ERR::Okay;
         }
         break;
      }

      case CLASSID::VECTORSHAPE: {
         auto shape = (objVectorShape *)Vector;
         switch (Hash) {
            case SVF_cx:       shape->setCX(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_cy:       shape->setCY(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_r:        shape->setRadius(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_n1:       shape->setN1(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_n2:       shape->setN2(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_n3:       shape->setN3(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_m:        shape->setM(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_a:        shape->setA(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_b:        shape->setB(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_phi:      shape->setPhi(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_offset:   shape->setOffset(svtonum<double>(StrValue)); return ERR::Okay;
            case SVF_tolerance:  shape->setTolerance(svtonum<double>(StrValue)); return ERR::Okay;
            case SVF_startAngle: shape->setStartAngle(svtonum<double>(StrValue)); return ERR::Okay;
            case SVF_endAngle:   shape->setEndAngle(svtonum<double>(StrValue)); return ERR::Okay;
            case SVF_normalise:
               shape->setNormalise(iequals("true", StrValue) or iequals("1", StrValue));
               return ERR::Okay;
            case SVF_vertices: shape->setVertices(int(SVGUnit(StrValue))); return ERR::Okay;
            case SVF_mod:      shape->setMod(int(SVGUnit(StrValue))); return ERR::Okay;
            case SVF_spiral:   shape->setSpiral(int(SVGUnit(StrValue))); return ERR::Okay;
            case SVF_repeat:   shape->setRepeat(int(SVGUnit(StrValue))); return ERR::Okay;
            case SVF_close:
               if ((iequals("true", StrValue)) or (iequals("1", StrValue))) shape->setClose(TRUE);
               else shape->setClose(FALSE);
               break;
         }
         break;
      }

      case CLASSID::VECTORPATH:
         switch (Hash) {
            case SVF_d: ((objVectorPath *)Vector)->setSequence(StrValue); return ERR::Okay;
            case SVF_pathLength: ((objVectorPath *)Vector)->setPathLength(svtonum<int>(StrValue)); return ERR::Okay;
         }
         break;

      default: break;
   }

   // Fall-through to generic attributes.

   switch (Hash) {
      case SVF_append_path: // Deprecated dash-style
      case SVF_appendPath: {
         // The appendPath option is a Kotuku attribute that requires a reference to an instantiated vector with a path.
         OBJECTPTR other = nullptr;
         if (!Self->Scene->findDef(StrValue, &other)) Vector->setAppendPath(other);
         else log.warning("Unable to find element '%s' referenced at line %d", StrValue.c_str(), Tag.LineNo);
         break;
      }

      case SVF_join_path: // Deprecated dash-style
      case SVF_joinPath: {
         // The joinPath option is a Kotuku attribute that requires a reference to an instantiated vector with a path.
         OBJECTPTR other = nullptr;
         if (!Self->Scene->findDef(StrValue, &other)) {
            Vector->setAppendPath(other);
            Vector->setFlags(VF::JOIN_PATHS|Vector->Flags);
         }
         else log.warning("Unable to find element '%s' referenced at line %d", StrValue.c_str(), Tag.LineNo);
         break;
      }

      case SVF_transition: {
         OBJECTPTR trans = nullptr;
         if (!Self->Scene->findDef(StrValue, &trans)) Vector->setTransition(trans);
         else log.warning("Unable to find element '%s' referenced at line %d", StrValue.c_str(), Tag.LineNo);
         break;
      }

      case SVF_colour_interpolation:
      case SVF_color_interpolation:
         if (iequals("auto", StrValue)) Vector->setColourSpace(VCS::SRGB);
         else if (iequals("sRGB", StrValue)) Vector->setColourSpace(VCS::SRGB);
         else if (iequals("linearRGB", StrValue)) Vector->setColourSpace(VCS::LINEAR_RGB);
         else if (iequals("inherit", StrValue)) Vector->setColourSpace(VCS::INHERIT);
         else log.warning("Invalid colour-interpolation value '%s' at line %d", StrValue.c_str(), Tag.LineNo);
         break;

      case SVF_stroke_linejoin:
         switch(strhash(StrValue)) {
            case SVF_miter:       Vector->setLineJoin(VLJ::MITER); break;
            case SVF_round:       Vector->setLineJoin(VLJ::ROUND); break;
            case SVF_bevel:       Vector->setLineJoin(VLJ::BEVEL); break;
            case SVF_inherit:     Vector->setLineJoin(VLJ::INHERIT); break;
            case SVF_miter_clip:  Vector->setLineJoin(VLJ::MITER_SMART); break; // Special AGG only join type
            case SVF_miter_round: Vector->setLineJoin(VLJ::MITER_ROUND); break; // Special AGG only join type
         }
         break;

      case SVF_stroke_innerjoin: // AGG ONLY
         switch(strhash(StrValue)) {
            case SVF_miter:   Vector->setInnerJoin(VIJ::MITER);  break;
            case SVF_round:   Vector->setInnerJoin(VIJ::ROUND); break;
            case SVF_bevel:   Vector->setInnerJoin(VIJ::BEVEL); break;
            case SVF_inherit: Vector->setInnerJoin(VIJ::INHERIT); break;
            case SVF_jag:     Vector->setInnerJoin(VIJ::JAG); break;
         }
         break;

      case SVF_stroke_linecap:
         switch(strhash(StrValue)) {
            case SVF_butt:    Vector->setLineCap(VLC::BUTT); break;
            case SVF_square:  Vector->setLineCap(VLC::SQUARE); break;
            case SVF_round:   Vector->setLineCap(VLC::ROUND); break;
            case SVF_inherit: Vector->setLineCap(VLC::INHERIT); break;
         }
         break;

      case SVF_visibility:
         if (iequals("visible", StrValue))       Vector->setVisibility(VIS::VISIBLE);
         else if (iequals("hidden", StrValue))   Vector->setVisibility(VIS::HIDDEN);
         else if (iequals("collapse", StrValue)) Vector->setVisibility(VIS::COLLAPSE); // Same effect as hidden, kept for SVG compatibility
         else if (iequals("inherit", StrValue))  Vector->setVisibility(VIS::INHERIT);
         else log.warning("Unsupported visibility value '%s'", StrValue.c_str());
         break;

      case SVF_fill_rule:
         if (iequals("nonzero", StrValue))      Vector->setFillRule(VFR::NON_ZERO);
         else if (iequals("evenodd", StrValue)) Vector->setFillRule(VFR::EVEN_ODD);
         else if (iequals("inherit", StrValue)) Vector->setFillRule(VFR::INHERIT);
         else log.warning("Unsupported fill-rule value '%s'", StrValue.c_str());
         break;

      case SVF_paint_order:
         if (m_paint_order != VPO::END) Vector->setPaintOrder(m_paint_order);
         break;

      case SVF_clip_rule:
         if (iequals("nonzero", StrValue)) Vector->setClipRule(VFR::NON_ZERO);
         else if (iequals("evenodd", StrValue)) Vector->setClipRule(VFR::EVEN_ODD);
         else if (iequals("inherit", StrValue)) Vector->setClipRule(VFR::INHERIT);
         else log.warning("Unsupported clip-rule value '%s'", StrValue.c_str());
         break;

      case SVF_enable_background: // Deprecated in favour of 'isolated'
         log.warning("enable-background is deprecated in favour of the isolated attribute.");
         if (iequals("new", StrValue)) Vector->setFlags(Vector->Flags | VF::ISOLATED);
         break;

      case SVF_isolation_mode:
         if (iequals("isolated", StrValue)) Vector->setFlags(Vector->Flags | VF::ISOLATED);
         break;

      case SVF_id:
         if (!Self->Cloning) {
            Vector->setSID(StrValue);
            if ((Self->Scene->addDef(StrValue, Vector) IS ERR::Okay) and
                (m_processing_definition) and (Vector->Owner IS Self->Scene)) {
               // Lazy feImage sources live outside the SVG viewport and need explicit tracking.
               track_object(Self, Vector);
            }
            SetName(Vector, StrValue);
         }
         break;

      case SVF_display:
         set_svg_display(*Vector, StrValue);
         break;

      case SVF_overflow: // visible | hidden | scroll | auto | inherit
         log.trace("overflow is not supported.");
         break;

      case SVF_marker:       log.warning("marker is not supported."); break;
      case SVF_marker_end:   log.warning("marker-end is not supported."); break;
      case SVF_marker_mid:   log.warning("marker-mid is not supported."); break;
      case SVF_marker_start: log.warning("marker-start is not supported."); break;

      case SVF_filter:       Vector->setFilter(StrValue); break;

      case SVF_colour:
      case SVF_color:
         // Handled by svgState::applyTag() for inherited currentColor.
         break;

      case SVF_stroke:
         if (StrValue IS "inherit") break; // applyStateToVector already supplied the parent paint.
         if ((iequals("currentColor", StrValue)) or (iequals("currentColour", StrValue))) {
            FRGB rgb;
            if (current_colour(Vector, rgb)) Vector->setStrokeColour(rgb);
         }
         else {
            auto paint = resolve_paint_server(StrValue);
            Vector->setStroke(paint);
            if (paint != StrValue) {
               auto it = Self->LiveStyles.find(Vector->UID);
               if (it != Self->LiveStyles.end()) it->second.declarations[Hash] = paint;
            }
         }
         break;

      case SVF_fill:
         if (StrValue IS "inherit") break; // applyStateToVector already supplied the parent paint.
         if ((iequals("currentColor", StrValue)) or (iequals("currentColour", StrValue))) {
            FRGB rgb;
            if (current_colour(Vector, rgb)) Vector->setFillColour(rgb);
         }
         else {
            auto paint = resolve_paint_server(StrValue);
            Vector->setFill(paint);
            if (paint != StrValue) {
               auto it = Self->LiveStyles.find(Vector->UID);
               if (it != Self->LiveStyles.end()) it->second.declarations[Hash] = paint;
            }
         }
         break;

      case SVF_transform: parse_transform(Vector, StrValue, MTAG_SVG_TRANSFORM); break;

      case SVF_stroke_dasharray: {
         auto values = read_array(StrValue);
         Vector->setDashArray(values);
         break;
      }

      case SVF_opacity:          Vector->setOpacity(std::clamp(svtonum<double>(StrValue), 0.0, 1.0)); break;
      case SVF_fill_opacity:     Vector->setFillOpacity(std::clamp(svtonum<double>(StrValue), 0.0, 1.0)); break;
      case SVF_shape_rendering:  Vector->setPathQuality(shape_rendering_to_render_quality(StrValue)); break;

      case SVF_stroke_width:            Vector->setStrokeWidth(SVGUnit(StrValue)); break;
      case SVF_stroke_opacity:          Vector->setStrokeOpacity(std::clamp(svtonum<double>(StrValue), 0.0, 1.0)); break;
      case SVF_stroke_miterlimit:       Vector->setMiterLimit(svtonum<double>(StrValue)); break;
      //case SVF_stroke_miterlimit_theta: Vector->setMiterLimitTheta(svtonum<double>(StrValue)); break;
      //case SVF_stroke_inner_miterlimit: Vector->setInnerMiterLimit(svtonum<double>(StrValue)); break;
      case SVF_stroke_dashoffset:       Vector->setDashOffset(SVGUnit(StrValue)); break;

      case SVF_mask: {
         OBJECTPTR clip;
         auto ref = uri_name(StrValue);
         if (!Self->Scene->findDef(ref, &clip)) {
            Vector->setMask(clip);
         }
         else {
            log.warning("Unable to find mask '%s'", StrValue.c_str());
            return ERR::Search;
         }
         break;
      }

      case SVF_clip_path: {
         OBJECTPTR clip;
         auto ref = uri_name(StrValue);
         if (!Self->Scene->findDef(ref, &clip)) {
            Vector->setMask(clip);
         }
         else {
            log.warning("Unable to find clip-path '%s'", StrValue.c_str());
            return ERR::Search;
         }
         break;
      }

      default: return ERR::UnsupportedField;
   }

   return ERR::Okay;
}
