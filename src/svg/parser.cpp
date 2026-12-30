//********************************************************************************************************************

void svgState::proc_paint_server(XTag &Tag) noexcept
{
   if (not passes_xvg_condition(Self, Tag, m_param_scope)) return;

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

std::string svgState::scoped_paint_id(const XTag &Tag, std::string_view ID) noexcept
{
   // Other definitions, including patterns, retain their document values.

   if (not is_gradient_tag(Tag)) return {};
   if ((not Self->ParamsModified) and m_param_scope->Values.empty()) return {};

   const bool use_cache = (m_param_scope->ScopeID != 0);
   if (use_cache) {
      if ((Self->ScopedPaintCacheScopeID != m_param_scope->ScopeID) or
          (Self->ScopedPaintCacheEpoch != Self->ParamEpoch)) {
         Self->ScopedPaintCache.clear();
         Self->ScopedPaintCacheScopeID = m_param_scope->ScopeID;
         Self->ScopedPaintCacheEpoch = Self->ParamEpoch;
      }
      else if (auto cached = Self->ScopedPaintCache.find(ID); cached != Self->ScopedPaintCache.end()) {
         return cached->second;
      }
   }

   auto cache_result = [&](std::string Result) {
      if (use_cache) Self->ScopedPaintCache.emplace(std::string(ID), Result);
      return Result;
   };

   auto deps = Self->ParamDeps.find(ID);
   if (deps IS Self->ParamDeps.end()) {
      SVGParamDependencies dependencies;
      std::vector<const XTag *> referenced = { &Tag };
      for (size_t i=0; i < referenced.size(); i++) {
         auto &tag = *referenced[i];
         collect_param_names(Self, tag, dependencies);
         for (int a=1; a < std::ssize(tag.Attribs); a++) {
            auto hash = strhash(tag.Attribs[a].Name);
            if ((hash != SVF_href) and (hash != SVF_xlink_href)) continue;
            if (auto other = find_href_tag(Self, tag.Attribs[a].Value)) {
               if (std::ranges::find(referenced, other) IS referenced.end()) referenced.push_back(other);
            }
         }
      }
      auto &names = dependencies.Names;
      std::sort(names.begin(), names.end());
      names.erase(std::unique(names.begin(), names.end()), names.end());
      deps = Self->ParamDeps.emplace(std::string(ID), std::move(dependencies)).first;
   }

   if (deps->second.Names.empty() and (not deps->second.ReadsDynamicParams)) return cache_result({});

   uint64_t hash = 0;
   bool differs = false;
   auto mix = [](uint64_t Seed, uint64_t Value) noexcept -> uint64_t {
      return ankerl::unordered_dense::hash<uint64_t>{}(Seed ^ Value);
   };

   auto process_param = [&](std::string_view Name) {
      auto original = Self->ParsedParams.find(Name);
      auto document = (original != Self->ParsedParams.end()) ? &original->second.Text : nullptr;
      const auto document_kind = document ? original->second.Kind : XvgValueKind::AUTO;

      const std::string *scoped = nullptr;
      auto scoped_kind = XvgValueKind::AUTO;
      if (not Self->ParamsModified) {
         if (auto it = m_param_scope->Values.find(Name); it != m_param_scope->Values.end()) {
            scoped = it->second ? &*it->second : nullptr;
            if (scoped) scoped_kind = declared_value_kind(Self, Name, *scoped);
         }
         else {
            scoped = document;
            scoped_kind = document_kind;
         }
      }
      else scoped = find_param(Self, m_param_scope, Name, nullptr, &scoped_kind);

      if (scoped_kind != document_kind) differs = true;
      if ((scoped != document) and ((not scoped) or (not document) or (*scoped != *document))) differs = true;

      hash = mix(hash, ankerl::unordered_dense::hash<std::string_view>{}(Name));
      if (scoped) {
         hash = mix(hash, uint64_t(scoped_kind) + 1);
         hash = mix(hash, ankerl::unordered_dense::hash<std::string_view>{}(*scoped));
      }
      else hash = mix(hash, 0);
   };

   // A computed helper argument can access any parameter. Include every value that can differ from the document.

   if (deps->second.ReadsDynamicParams) {
      kt::vector<std::string_view> dynamic_names;
      size_t capacity = deps->second.Names.size() + Self->ParsedParams.size() + m_param_scope->Values.size();
      if (Self->ParamsModified) {
         capacity += Self->Params.size() + Self->QueryParams.size() + Self->DerivedParams.size();
      }
      dynamic_names.reserve(capacity);

      auto add_names = [&](const auto &Values) {
         for (const auto &[name, value] : Values) dynamic_names.emplace_back(name);
      };

      for (const auto &name : deps->second.Names) dynamic_names.emplace_back(name);
      add_names(Self->ParsedParams);
      if (Self->ParamsModified) {
         add_names(Self->Params);
         add_names(Self->QueryParams);
         add_names(Self->DerivedParams);
      }

      add_names(m_param_scope->Values);
      std::sort(dynamic_names.begin(), dynamic_names.end());
      dynamic_names.erase(std::unique(dynamic_names.begin(), dynamic_names.end()), dynamic_names.end());
      for (auto name : dynamic_names) process_param(name);
   }
   else {
      for (const auto &name : deps->second.Names) process_param(name);
   }

   if (not differs) return cache_result({});
   return cache_result(std::format("{}~p{:x}", ID, hash));
}

//********************************************************************************************************************
// Initialise deferred paint servers in every layer.  Preserve the original spelling, replacing only the IDs that
// need a parameter-scoped instance.

std::string svgState::resolve_paint_server(const std::string &Value) noexcept
{
   if (Value.find("url(#") IS Value.npos) return Value;

   std::string result;
   std::string_view remaining(Value), source(Value);
   while (not remaining.empty()) {
      auto end = find_painter_separator(remaining);
      auto layer = trim_ws(remaining.substr(0, end));
      if (layer.starts_with("url(#")) {
         auto close = layer.find(')', 5);
         if (close != layer.npos) {
            auto id = layer.substr(5, close - 5);
            if (auto scoped_id = resolve_paint_id(id); not scoped_id.empty()) {
               result.append(source.data(), id.data() - source.data());
               result += scoped_id;
               source.remove_prefix(id.data() - source.data() + id.size());
            }
         }
      }
      if (end IS remaining.size()) break;
      remaining.remove_prefix(end + 1);
   }
   if (result.empty()) return Value;
   result.append(source);
   return result;
}

//********************************************************************************************************************

std::string svgState::resolve_paint_id(std::string_view ID) noexcept
{
   auto tag = Self->IDs.find(ID);
   if (tag IS Self->IDs.end()) return {};

   if (m_param_scope and (Self->HasXvgConditions or not Self->ParamAttribs.empty())) {
      if (auto scoped_id = scoped_paint_id(*tag->second, ID); not scoped_id.empty()) {
         if (Self->Scene->findDef(scoped_id, nullptr) != ERR::Okay) {
            auto &clone = Self->TagInstances.emplace_back(*tag->second);
            auto paint_scope = param_values_only(*m_param_scope);
            rescope_params(Self, clone, &paint_scope);
            for (int a=1; a < std::ssize(clone.Attribs); a++) {
               if (clone.Attribs[a].Name IS "id") { clone.Attribs[a].Value = scoped_id; break; }
            }
            proc_paint_server(clone);
         }

         return scoped_id;
      }
   }

   if (Self->Scene->findDef(ID, nullptr) != ERR::Okay) proc_paint_server(*tag->second);
   return {};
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
// Collect supported text containers without letting metadata or animation children contribute characters.
// This is deliberately a content model, not a styled-run layout implementation.

ERR svgState::collect_text(XTag &Tag, objVectorText *Text) noexcept
{
   svg_log log(__FUNCTION__);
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
         svg_log log(__FUNCTION__);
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
   svg_log log(__FUNCTION__);

   log.traceBranch("%s: Fill: %s, Stroke: %s, Font: %s %s",
      Vector->Class->ClassName.c_str(), m_fill.c_str(), m_stroke.c_str(), m_font_family.c_str(), m_font_size.c_str());

   if (!m_fill.empty())   Vector->setFill(m_fill);
   if (!m_stroke.empty()) Vector->setStroke(m_stroke);
   if (m_stroke_width.defined()) Vector->setStrokeWidth(m_stroke_width);
   else if (Vector->classID() IS CLASSID::VECTORTEXT) {
      // VectorText defaults to a width of zero; SVG's initial stroke-width is 1.
      Vector->setStrokeWidth(1);
   }

   if (m_line_join)              Vector->setLineJoin(*m_line_join);
   if (m_inner_join != VIJ::NIL) Vector->setInnerJoin(m_inner_join);
   if (m_line_cap != VLC::NIL)   Vector->setLineCap(m_line_cap);
   if (m_miter_limit)            Vector->setMiterLimit(*m_miter_limit);
   if (m_dash_offset)            Vector->setDashOffset(*m_dash_offset);
   if (m_dash_array)             Vector->setDashArray(*m_dash_array);
   if (m_stroke_opacity)         Vector->setStrokeOpacity(*m_stroke_opacity);

   // Browsers ignore fill-rule for text.  Even-odd filling would leave holes where the contours of a glyph overlap.

   if ((m_fill_rule != VFR::NIL) and (Vector->classID() != CLASSID::VECTORTEXT)) Vector->setFillRule(m_fill_rule);

   if (m_paint_order != VPO::END) Vector->setPaintOrder(m_paint_order);
   else if (Vector->classID() IS CLASSID::VECTORTEXT) {
      // VectorText defaults to painting the stroke first; SVG's initial paint-order is normal.
      Vector->setPaintOrder(VPO::NORMAL);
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
// Ignore invalid declarations so an earlier stroke opacity remains in effect.

static std::optional<double> parse_stroke_opacity(std::string_view Value, double Inherited) noexcept
{
   Value = kt::font_traits::trim(Value);
   if (iequals(Value, "inherit") or iequals(Value, "unset")) return Inherited;
   if (iequals(Value, "initial")) return 1.0;

   bool percent;
   if (auto number = kt::font_traits::parse_number(Value, &percent)) {
      return std::clamp(percent ? *number * 0.01 : *number, 0.0, 1.0);
   }
   return std::nullopt;
}

//********************************************************************************************************************
// Copy a tag's attributes to the current state.
// If you're adding more to this, matching code is needed in svgState::applyStateToVector()

void svgState::applyTag(const XTag &Tag, OBJECTID Target) noexcept
{
   svg_log log(__FUNCTION__);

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
            break;

         case SVF_stop_colour:
         case SVF_stop_color:
            m_stop_colour = val IS "inherit" ? parent.m_stop_colour : val;
            break;

         case SVF_stroke_linejoin:
            switch(strhash(val)) {
               case SVF_miter:       m_line_join = VLJ::MITER; break;
               case SVF_round:       m_line_join = VLJ::ROUND; break;
               case SVF_bevel:       m_line_join = VLJ::BEVEL; break;
               case SVF_inherit:     m_line_join = parent.m_line_join; break;
               case SVF_miter_clip:  m_line_join = VLJ::MITER_SMART; break; // Special AGG only join type
               case SVF_miter_round: m_line_join = VLJ::MITER_ROUND; break; // Special AGG only join type
            }
            break;

         case SVF_stroke_innerjoin: // AGG ONLY
            switch(strhash(val)) {
               case SVF_miter:   m_inner_join = VIJ::MITER; break;
               case SVF_round:   m_inner_join = VIJ::ROUND; break;
               case SVF_bevel:   m_inner_join = VIJ::BEVEL; break;
               case SVF_inherit: m_inner_join = parent.m_inner_join; break;
               case SVF_jag:     m_inner_join = VIJ::JAG; break;
            }
            break;

         case SVF_stroke_linecap:
            switch(strhash(val)) {
               case SVF_butt:    m_line_cap = VLC::BUTT; break;
               case SVF_square:  m_line_cap = VLC::SQUARE; break;
               case SVF_round:   m_line_cap = VLC::ROUND; break;
               case SVF_inherit: m_line_cap = parent.m_line_cap; break;
            }
            break;

         case SVF_stroke_width:
            if (val IS "inherit") m_stroke_width = parent.m_stroke_width;
            else if (auto width = SVGUnit(val); std::isfinite(width.Value) and (width.Value >= 0)) {
               m_stroke_width = width;
            }
            break;

         case SVF_stroke_opacity:
            if (auto opacity = parse_stroke_opacity(val, parent.m_stroke_opacity.value_or(1.0))) {
               m_stroke_opacity = *opacity;
            }
            break;

         case SVF_stroke_miterlimit:
            if (val IS "inherit") m_miter_limit = parent.m_miter_limit;
            else if (auto limit = svtonum<double>(val); limit >= 1.0) m_miter_limit = limit;
            break;

         case SVF_stroke_dasharray:
            if (val IS "inherit") m_dash_array = parent.m_dash_array;
            else {
               auto values = read_array(val);
               m_dash_array.emplace(values.begin(), values.end());
            }
            break;

         case SVF_stroke_dashoffset:
            if (val IS "inherit") m_dash_offset = parent.m_dash_offset;
            else if (auto offset = SVGUnit(val); std::isfinite(offset.Value)) m_dash_offset = double(offset);
            break;

         case SVF_fill_rule:
            if (iequals("nonzero", val)) m_fill_rule = VFR::NON_ZERO;
            else if (iequals("evenodd", val)) m_fill_rule = VFR::EVEN_ODD;
            else if (iequals("inherit", val)) m_fill_rule = parent.m_fill_rule;
            break;

         case SVF_fill_opacity:
            m_fill_opacity = val IS "inherit" ? parent.m_fill_opacity : std::clamp(svtonum<double>(val), 0.0, 1.0);
            break;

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
   svg_log log;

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
         case SVF_param: case SVF_kotuku_param: break; // Consumed by proc_image() and proc_use()
         case SVF_kotuku_let:       break; // Validated before parsing the scene.
         case SVF_kotuku_params:    break;
         case SVF_title:
         case SVF_desc:
         case strhash("metadata"):  break; // Metadata is not rendered text.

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
   svg_log log(__FUNCTION__);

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
               scan_definition_animations(Tag, trans);
               Self->TransitionStops.try_emplace(trans->UID, std::move(stops));
               int index = 0;
               for (auto &child : Tag.Children) {
                  if (svg_tag_is(child, kt::strhash("stop"))) {
                     scan_definition_animations(child, trans, index++, {}, kt::strhash("xvg:transitionStop"));
                  }
               }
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

static bool is_value_animation(uint32_t Kind)
{
   return (Kind IS SVF_animate) or (Kind IS SVF_set) or (Kind IS SVF_animateColor) or (Kind IS SVF_animateColour);
}

//********************************************************************************************************************

static bool set_definition_transform(anim_value &Animation, const XTag &Tag)
{
   const auto type = Tag.attrib("type");
   if (not type or (*type != "translate" and *type != "scale" and *type != "rotate" and
       *type != "skewX" and *type != "skewY")) return false;

   Animation.transform_function = *type;
   auto wrap = [&](std::string &Value) {
      if (not Value.empty()) Value = *type + '(' + Value + ')';
   };
   wrap(Animation.from);
   wrap(Animation.to);
   wrap(Animation.by);
   for (auto &value : Animation.values) wrap(value);
   return true;
}

//********************************************************************************************************************

void svgState::scan_definition_animations(XTag &Tag, Object *Target, int Index, std::string_view Key,
   uint32_t TagHash) noexcept
{
   const auto hash = TagHash ? TagHash : svg_tag_hash(Tag);
   const auto element = find_anim_element(hash);
   if (not element) return;
   if ((element->kind IS AnimTargetKind::SUBELEMENT) and (Target->classID() != element->class_id) and
       (Target->baseClassID() != element->class_id) and
       not ((element->class_id IS CLASSID::GRADIENT) and (Target->baseClassID() IS CLASSID::FILTEREFFECT))) return;

   AnimTarget location {
      .owner = Target->UID,
      .kind = element->kind,
      .sub_storage = element->sub_storage,
      .sub_index = Index,
      .tag_hash = hash,
      .sub_field_hash = element->sub_field_hash,
      .key = Key,
      .tag = &Tag
   };

   if (not Self->Cloning) {
      if (const auto id = Tag.attrib("id"); id and not id->empty()) Self->AnimationTargets.try_emplace(*id, location);
   }

   for (auto &child : Tag.Children) {
      if (not child.isTag()) continue;
      const auto kind = svg_tag_hash(child);
      const bool transform = kind IS SVF_animateTransform;
      if ((not is_value_animation(kind) and not transform) or not element_conditions_pass(child, kind)) continue;

      const auto href = animation_href(child);
      if (transform and href) {
         const auto tag = find_href_tag(Self, uri_name(*href));
         const auto target_element = tag ? find_anim_element(svg_tag_hash(*tag)) : nullptr;
         if (not target_element or (target_element->kind IS AnimTargetKind::VECTOR)) {
            proc_animate_transform(child, Target);
            continue;
         }
      }

      const auto name = child.attrib("attributeName");
      if (not name) continue;
      if ((not href) and (not anim_attribute(*element, *name))) continue;

      const auto count = Self->Animations.size();
      if (kind IS SVF_set) proc_set(child, Tag, Target);
      else proc_animate(child, Tag, Target);
      if (Self->Animations.size() > count) {
         auto &animation = std::get<anim_value>(Self->Animations.back());
         if (animation.target_vector) animation.location = location;
         if (transform and not set_definition_transform(animation, child)) Self->Animations.pop_back();
      }
   }
}

//********************************************************************************************************************

void svgState::proc_clippath(XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);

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
            if (is_general_attrib(Self, Tag, Tag.Attribs[a].Name)) break;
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
            parse_transform(vp, transform, MTAG_SVG_TRANSFORM);
            objVector *sibling = nullptr;
            for (auto &child : Tag.Children) {
               if (not child.isTag()) continue;
               if (not is_value_animation(svg_tag_hash(child)) and not svg_tag_is(child, SVF_animateTransform)) {
                  state.process_tag(child, Tag, vp, sibling);
               }
            }

            scan_definition_animations(Tag, clip);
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
   svg_log log(__FUNCTION__);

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
            if (is_general_attrib(Self, Tag, Tag.Attribs[a].Name)) break;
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

      if (!InitObject(clip)) {
         svgState state(Self);
         state.m_processing_definition = true;
         objVectorViewport *vp;
         clip->getViewport(vp);
         parse_transform(vp, transform, MTAG_SVG_TRANSFORM);
         objVector *sibling = nullptr;
         for (auto &child : Tag.Children) {
            if (child.isTag() and not is_value_animation(svg_tag_hash(child)) and
                not svg_tag_is(child, SVF_animateTransform)) {
               state.process_tag(child, Tag, vp, sibling);
            }
         }
         scan_definition_animations(Tag, clip);

         Self->Scene->addDef(id, clip);
         track_object(Self, clip);
      }
      else FreeResource(clip);
   }
}

//********************************************************************************************************************
// Without a scrolling mechanism SVG treats auto as visible.

static std::optional<VOF> parse_overflow(std::string_view Value)
{
   switch(strhash(trim_ws(Value))) {
      case SVF_auto:
      case SVF_visible: return VOF::VISIBLE;
      case SVF_hidden:  return VOF::HIDDEN;
      case SVF_scroll:  return VOF::SCROLL;
      case SVF_inherit: return VOF::INHERIT;
      default: return std::nullopt;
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
   svg_log log(__FUNCTION__);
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
               overflow = parse_overflow(val);
               if (not overflow) invalid_value(name);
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
               if (is_general_attrib(Self, *tag, name)) break;
               log.warning("%s attribute '%s' unrecognised @ line %d", tag->name(), name.c_str(), tag->LineNo);
               break;
         }
      }

      if ((not content) and std::ranges::any_of(tag->Children, [](const XTag &Child) {
         return Child.isTag() and not is_value_animation(svg_tag_hash(Child)) and
            not svg_tag_is(Child, SVF_animateTransform);
      })) content = tag;
      tag = next;
   }

   if (id.empty()) {
      log.trace("Failed to create a valid definition.");
      FreeResource(pattern);
      return;
   }

   // NOTE: In SVG 1.0 the default pattern units value is 'userSpaceOnUse'; from 1.1 it changed to 'objectBoundingBox'.

   pattern->setUnits(units.value_or(VUNIT::BOUNDING_BOX));
   pattern->setContentUnits(content_units.value_or(VUNIT::USERSPACE));

   // Bounding-box numbers are fractions.  In user space only explicit percentages are relative to the viewport.
   if (pattern->Units IS VUNIT::BOUNDING_BOX) {
      x.Type      |= FD_SCALED;
      y.Type      |= FD_SCALED;
      width.Type  |= FD_SCALED;
      height.Type |= FD_SCALED;
   }

   if (x.defined())      pattern->setX(x);
   if (y.defined())      pattern->setY(y);
   if (width.defined())  pattern->setWidth(width);
   if (height.defined()) pattern->setHeight(height);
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
         objVector *sibling = nullptr;
         for (auto &child : content->Children) {
            if (child.isTag() and not is_value_animation(svg_tag_hash(child)) and
                not svg_tag_is(child, SVF_animateTransform)) {
               state.process_tag(child, *content, viewport, sibling);
            }
         }
      }

      if (!Self->Cloning) {
         scan_definition_animations(Tag, pattern);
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
// Record live SVG nodes separately from definitions, which may have multiple render instances.

static void track_svg_input(extSVG *SVG, const XTag &Tag, objVector *Vector, bool Clone)
{
   auto id = Tag.attrib("id");
   SVG->InputNodes.insert_or_assign(Vector->UID, svgInputNode { id ? *id : "", Clone ? Tag.ID : 0 });
}

//********************************************************************************************************************

static void register_vector_id(extSVG *SVG, objVector *Vector, XTag &Tag, const std::string &ID)
{
   Vector->setSID(ID);
   SVG->AnimationTargets.try_emplace(ID, AnimTarget {
      .owner = Vector->UID, .tag_hash = svg_tag_hash(Tag), .key = {}, .tag = &Tag
   });
   SVG->Scene->addDef(ID, Vector);
   SetName(Vector, ID);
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
      state.m_rect_sizes = 0;
      state.process_attrib(Tag, vector);

      // SVG computes a missing or invalid <rect> width or height to 'auto', which is 0 and disables rendering.
      // VectorRectangle would otherwise fill the parent.  The Kotuku xOffset and yOffset extensions can size the
      // rectangle instead.

      if (VectorID IS CLASSID::VECTORRECTANGLE) {
         auto rect = (objVectorRectangle *)vector;
         if (not (state.m_rect_sizes & (RECT_WIDTH|RECT_XOFFSET))) rect->setWidth(0);
         if (not (state.m_rect_sizes & (RECT_HEIGHT|RECT_YOFFSET))) rect->setHeight(0);
      }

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

   svg_log log(__FUNCTION__);
   log.traceBranch("%s", Tag.name());
   svg_error_tag error_tag(Self, Tag);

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
      case SVF_kotuku_lighting:  proc_lighting(Tag); break;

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

      case SVF_desc: case strhash("metadata"): break; // Ignore descriptions
      case SVF_kotuku_let:       break; // Evaluated before parsing the scene.
      case SVF_kotuku_params:    break;
      case SVF_param: case SVF_kotuku_param: break;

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
// Use the original href expressions to find the image elements even when the current parameter is empty.  Different
// branches of the same document can supply different base URIs for a shared parameter.

static ERR check_image_param(extSVG *Self, std::string_view Name, const std::string &Value)
{
   if (not Self->XML) return ERR::NotInitialised;

   // Image elements can share a file even when they pass different queries to the nested SVG.
   std::set<std::string> checked;
   auto check_file = [&](XTag &Tag, const std::string &Href) {
      auto path = resolve_image_href(Self, Tag, Href);
      std::string_view file = path, query;
      if (split_svg_query(path, file, query)) path.resize(file.size());
      auto [it, inserted] = checked.emplace(std::move(path));
      if (not inserted) return ERR::Okay;

      CLASSID class_id;
      if (auto error = IdentifyFile(*it, CLASSID::NIL, &class_id, nullptr); error != ERR::Okay) return error;
      return class_id IS CLASSID::IMAGE ? ERR::Okay : ERR::InvalidValue;
   };

   ParamScope proposed;
   proposed.Values.emplace(std::string(Name), Value);
   for (auto &[id, raw] : Self->ParamAttribs) {
      for (size_t i = 1; i < raw.size(); i++) {
         if ((raw[i].Name != "href") and (raw[i].Name != "xlink:href")) continue;
         XTag *tag;
         if ((Self->XML->getTag(id, &tag) != ERR::Okay) or (not svg_tag_is(*tag, SVF_image))) continue;

         bool matches = false, dynamic = false;
         for_each_svg_param_name(Self, *tag, raw[i], i, [&](std::string_view Key) {
            if (Key IS Name) matches = true;
         }, dynamic);
         if (not matches) continue;
         auto href = resolve_svg_attribute(Self, *tag, raw[i], i, &proposed);
         if (not href or href->empty()) return ERR::InvalidValue;
         if (auto error = check_file(*tag, *href); error != ERR::Okay) return error;
         break;
      }
   }
   if (not checked.empty()) return ERR::Okay;

   for (auto &tag : Self->XML->Tags) {
      if (svg_tag_is(tag, SVF_svg)) return check_file(tag, Value);
   }
   return ERR::NotFound;
}

//********************************************************************************************************************

// Proxy for creating the RSVG class through kt::Create, which has no public C++ interface.

struct objRSVGImage : public objImage {
   static constexpr CLASSID CLASS_ID = CLASSID::RSVG;
   static constexpr CSTRING CLASS_NAME = "RSVG";
};

//********************************************************************************************************************

// Kōtuku image extensions, which are ignored in SVG1 and SVG2 scenes.  xvg:edgeMode="wrap" declares the image as a
// seamless tile, so that edge samples wrap without the image being repeated.  xvg:spreadMethod="repeat" is a paint
// server option for definition images, and tiles the image across the filled shape.

static VIF image_flags(extSVG *Self, const XTag &Tag)
{
   if (Self->Scene->Compliance != VSC::NONE) return VIF::NIL;
   const auto mode = find_kotuku_attrib(Self, Tag, "edgeMode");
   if (not mode) return VIF::NIL;
   if (iequals("wrap", *mode)) return VIF::WRAP_EDGES;
   if (not iequals("none", *mode)) {
      svg_log(__FUNCTION__).warning("Unsupported xvg:edgeMode '%s' in <image/> at line %d", mode->c_str(), Tag.LineNo);
   }
   return VIF::NIL;
}

static VSPREAD def_image_spread(extSVG *Self, const XTag &Tag)
{
   if (Self->Scene->Compliance != VSC::NONE) return VSPREAD::PAD;
   const auto spread = find_kotuku_attrib(Self, Tag, "spreadMethod");
   if (not spread) return VSPREAD::PAD;
   if (iequals("repeat", *spread)) return VSPREAD::REPEAT;
   if (not iequals("pad", *spread)) {
      svg_log(__FUNCTION__).warning("Unsupported xvg:spreadMethod '%s' in <image/> at line %d", spread->c_str(),
         Tag.LineNo);
   }
   return VSPREAD::PAD;
}

//********************************************************************************************************************

static ERR load_pic(extSVG *Self, std::string Path, objImage **Image, Unit Width = Unit(), Unit Height = Unit())
{
   svg_log log(__FUNCTION__);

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

   if (error != ERR::Okay) {
      // Embedded data is replaced with the path of a temporary file on success, so Path is not always printable.
      log.warning("Unable to load image '%.100s': %s", Path.c_str(), GetErrorMsg(error));
   }
   return error;
}

//********************************************************************************************************************
// Definition images are stored once, allowing them to be used multiple times via Fill and Stroke references.

void svgState::proc_def_image(XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);
   objVectorImage *image;
   std::string id, src;
   Unit width, height;

   if (!NewObject(CLASSID::VECTORIMAGE, &image)) {
      image->setOwner(Self->Scene->UID);
      image->setName("SVGImage");
      image->setUnits(VUNIT::BOUNDING_BOX);
      image->setSpreadMethod(def_image_spread(Self, Tag));
      image->setFlags(image_flags(Self, Tag));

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

            // SVG 2 gives href precedence over xlink:href
            case SVF_xlink_href: if (src.empty()) src = val; break;
            case SVF_href:       src = val; break;
            case SVF_id:     id = val; break;
            case SVF_preserveAspectRatio: image->setAspectRatio(parse_aspect_ratio(val)); break;
            // Applying (x,y) values as a texture offset here appears to be a mistake because <use> will deep-clone
            // the values also.  SVG documentation is silent on the validity of (x,y) values when an image
            // is in the <defs> area, so a W3C test may be needed to settle the matter.
            case SVF_x:      /*image->setX(SVGUnit(val));*/ break;
            case SVF_y:      /*image->setY(SVGUnit(val));*/ break;
            case SVF_width:  width = SVGUnit(val); break;
            case SVF_height: height = SVGUnit(val); break;
            default: {
               if (const auto local = kotuku_attrib(Self, Tag, Tag.Attribs[a].Name);
                   (local IS "spreadMethod") or (local IS "edgeMode")) break;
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

static void collect_external_animations(extSVG *Self, XTag &Parent)
{
   for (auto &tag : Parent.Children) {
      if (not tag.isTag()) continue;
      const auto kind = svg_tag_hash(tag);
      if (is_value_animation(kind) or (kind IS SVF_animateTransform) or (kind IS SVF_animateMotion)) {
         if (auto ref = animation_href(tag)) {
            if (auto target = find_href_tag(Self, *ref)) {
               if (svg_tag_is(*target, SVF_use)) Self->AnimatedUses.insert(target->ID);
               if (is_href_animation(tag)) append_href_choices(Self, tag, Self->HrefChoices[target->ID]);
            }
         }
      }
      collect_external_animations(Self, tag);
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
   svg_log log(__FUNCTION__);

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

   const VIF flags = image_flags(Self, Tag);
   const bool wrap_edges = (flags & VIF::WRAP_EDGES) != VIF::NIL;
   auto load_paint = [&](const std::string &Source, const std::string &ID) {
      if (Self->Scene->findDef(ID, nullptr) IS ERR::Okay) return ERR::Okay;
      objImage *pic = nullptr;
      if (auto error = load_pic(Self, resolve_image_href(Self, Tag, Source), &pic, width, height); error != ERR::Okay) {
         return error;
      }
      auto image = objVectorImage::create::global(fl::Owner(Self->Scene->UID), fl::Image(pic),
         fl::Units(VUNIT::BOUNDING_BOX), fl::AspectRatio(ratio), fl::Flags(flags));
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
      // The unsuffixed definition name belongs to the paint for images with default edge sampling.
      else if ((not has_params) and (not wrap_edges)) xml::NewAttrib(Tag, "id", id);
   }
   else if (has_params) id += std::format("~p{:x}", uint64_t(ankerl::unordered_dense::hash<std::string>{}(source)));
   if (wrap_edges) id += "~wrap";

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
   svg_log log(__FUNCTION__);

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
            if (animation_href(child)) {
               if (svg_tag_is(child, SVF_set)) state.proc_set(child, Tag, Parent);
               else state.proc_animate(child, Tag, Parent);
               break;
            }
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
         case SVF_animateTransform:
            if (animation_href(child)) state.proc_animate_transform(child, Parent);
            break;
         case SVF_pattern:         state.proc_pattern(child); break;
         case SVF_image:           state.proc_def_image(child); break;
         case SVF_filter:          state.proc_filter(child); break;
         case SVF_clipPath:        state.proc_clippath(child); break;
         case SVF_mask:            state.proc_mask(child); break;
         case SVF_kotuku_pathTransition: case SVF_kotuku_transition: state.proc_pathtransition(child); break;
         case SVF_kotuku_lighting: state.proc_lighting(child); break;
      }
   }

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
   svg_log log(__FUNCTION__);

   if ((!Parent) or (Parent->Class->BaseClassID != CLASSID::VECTOR)) {
      log.traceWarning("Unable to apply guidePath to non-vector parent object.");
      return;
   }

   // Find the definition that is being referenced for the guide path.

   std::string ref;
   std::string transition;
   VMF flags = VMF::NIL;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_path:
         case SVF_xlink_href:  if (ref.empty()) ref = val; break;
         case SVF_href:        ref = val; break; // SVG 2 gives href precedence over xlink:href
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

         case SVF_align: {
            // The fit mode has no meaning for a guide, and an axis that isn't specified will use the default.
            const auto align = parse_aspect_ratio(val);
            if ((align & ARF::X_MIN) != ARF::NIL) flags |= VMF::X_MIN;
            else if ((align & ARF::X_MID) != ARF::NIL) flags |= VMF::X_MID;
            else if ((align & ARF::X_MAX) != ARF::NIL) flags |= VMF::X_MAX;

            if ((align & ARF::Y_MIN) != ARF::NIL) flags |= VMF::Y_MIN;
            else if ((align & ARF::Y_MID) != ARF::NIL) flags |= VMF::Y_MID;
            else if ((align & ARF::Y_MAX) != ARF::NIL) flags |= VMF::Y_MAX;
            break;
         }
      }
   }

   if (ref.empty()) {
      log.warning("<guidePath> element @ line %d is missing a valid href attribute.", Tag.LineNo);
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
   if (not m_processing_definition) track_svg_input(Self, Tag, host, Self->Cloning);
   host->setPointerEvents(VPE::INHERIT);
   if (auto id = Tag.attrib("id")) set_property(host, SVF_id, Tag, *id);
   for (const auto &attr : Tag.Attribs) {
      const auto hash = strhash(attr.Name);
      if ((hash IS SVF_pointer_events) or (hash IS SVF_visibility)) set_property(host, hash, Tag, attr.Value);
   }

   auto state = *this;
   state.m_style_parent = register_style(Self, host->UID, m_style_parent, Tag, m_param_scope);

   auto href = Tag.attrib("href");
   if (not href) href = Tag.attrib("xlink:href");
   const std::string original = href ? *href : "";
   Choices.insert(original);

   // Keep the selection flag on a separate group so display animations inside an instance remain independent.
   std::map<std::string, OBJECTID> instances;
   std::vector<OBJECTID> viewports;
   for (const auto &ref : Choices) {
      if (ref.empty()) continue;
      auto slot = objVectorGroup::create::global(fl::Owner(host->UID), fl::Visibility(VIS::INHERIT));
      if (not slot) continue;
      slot->setPointerEvents(VPE::INHERIT);
      TagInstance instance(Self, Tag, true);
      auto &use = *instance.tag;
      auto children = std::ranges::remove_if(use.Children, [](const XTag &Child) {
         return not svg_tag_is(Child, SVF_param);
      });
      use.Children.erase(children.begin(), children.end());
      auto attrs = std::ranges::remove_if(use.Attribs, [](const XMLAttrib &Attr) {
         return (Attr.Name IS "href") or (Attr.Name IS "xlink:href") or (Attr.Name IS "id") or
            (Attr.Name IS "_id") or (Attr.Name IS "pointer-events") or (Attr.Name IS "visibility");
      });
      use.Attribs.erase(attrs.begin(), attrs.end());
      use.Attribs.emplace_back("href", ref);
      OBJECTID viewport = 0;
      state.proc_use(use, slot, &viewport);
      if (viewport) viewports.push_back(viewport);
      instances.emplace(ref, slot->UID);
      if (ref != original) set_svg_display(*slot, "none");
   }

   Self->LiveHrefs[host->UID] = { original,
      [instances = std::move(instances)](objVector &, const std::string &Ref) {
         for (const auto &[href, id] : instances) {
            kt::ScopedObjectLock<objVector> slot(id, 1000);
            if (slot.granted()) set_svg_display(**slot, href IS Ref ? "inline" : "none");
         }
      }, std::move(viewports) };
   process_shape_children(Tag, host);
}

//********************************************************************************************************************

// Keep simple instance placement on the cloned geometry.  A separate group translation loses percentage units
// and changes the bounds seen by enclosing clips.  Curve tessellation also depends on the shape's own matrix.
// Retain group composition for styled instances and targets with their own transforms or children.

static bool place_on_clone(const svgState &State, const XTag &Use, const XTag &Shape)
{
   if (not svg_instance_shape(Shape) or Shape.attrib("transform")) return false;
   if (Use.attrib("x") or Use.attrib("y")) {
      if ((Shape.Attribs[0].Name != "rect") or Shape.attrib("x") or Shape.attrib("y")) return false;

      // Inherited user-space paints need the instance translation as much as explicit ones do.
      auto inherits_paint = [&](std::string_view Name, std::string_view Paint) {
         const auto value = Shape.attrib(Name);
         return (not value or (*value IS "inherit")) and (Paint.find("url(") != Paint.npos);
      };
      if (inherits_paint("fill", State.m_fill) or inherits_paint("stroke", State.m_stroke)) return false;
   }
   for (size_t i=1; i < Use.Attribs.size(); i++) {
      const auto &field = Use.Attribs[i].Name;
      if ((field != "href") and (field != "xlink:href") and not svg_instance_attribute(field)) return false;
   }
   return true;
}

//********************************************************************************************************************
// Duplicates a referenced area of the SVG definition.
//
// "The effect of a 'use' element is as if the contents of the referenced element were deeply cloned into a separate
// non-exposed DOM tree which had the 'use' element as its parent and all of the 'use' element's ancestors as its
// higher-level ancestors.

void svgState::proc_use(XTag &Tag, OBJECTPTR Parent, OBJECTID *ViewportID) noexcept
{
   svg_log log(__FUNCTION__);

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
      const bool xvg_param = svg_tag_is(child, SVF_kotuku_param);
      if (not xvg_param and not svg_tag_is(child, SVF_param)) {
         has_content = true;
         continue;
      }

      std::string name;
      std::optional<std::string> value;
      if (not read_param_element(Self, child, m_param_scope, name, value)) continue;

      open_scope();
      if (value or xvg_param) scope.Values[name] = std::move(value);
      else scope.Values.erase(name);
   }

   // Bind env() in custom properties after applying <param>, while <param> values still use the enclosing scope.
   if (Self->HasCustomProps) apply_use_custom_props(Self, Tag, *tagref, m_param_scope, scope);

   auto saved_scope = m_param_scope;
   if (has_scope) {
      scope.ScopeID = ++Self->NextParamScopeID;
      m_param_scope = &scope;
   }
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

      viewport->setPointerEvents(VPE::INHERIT);
      viewport->setVisibility(VIS::INHERIT);
      auto style_target = group ? group : (objVector *)viewport;
      style_target->setPointerEvents(VPE::INHERIT);
      if (not m_processing_definition) {
         track_svg_input(Self, Tag, style_target, Self->Cloning > 1);
         if (group) track_svg_input(Self, *tagref, viewport, true);
      }
      if (Self->Cloning IS 1) {
         if (auto id = Tag.attrib("id")) register_vector_id(Self, style_target, Tag, *id);
      }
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
            case SVF_pointer_events:
               if (group) state.set_property(viewport, SVF_pointer_events, *tagref, val);
               break;
            case SVF_id: break; // Ignore (already processed).
            default:
               if (const auto &name = tagref->Attribs[a].Name; not (is_conditional_attrib(name) or
                   is_general_attrib(Self, *tagref, name))) {
                  log.warning("<%s> attribute '%s' unrecognised @ line %d", tagref->name(), name.c_str(),
                     tagref->LineNo);
               }
               break;
         }
      }

      if (viewport->init() != ERR::Okay) { FreeResource(viewport); return; }
      if (ViewportID) *ViewportID = viewport->UID;

      // Add all child elements in <symbol> to the viewport.

      log.traceBranch("Processing all child elements within %s", ref.c_str());
      state.process_children(*tagref, viewport);

      // Animations declared inside the <use> target the instance.  x, y, width and height reach the viewport.
      state.process_shape_children(Tag, style_target);
   }
   else {
      // W3C: In the generated content, the 'use' will be replaced by 'g', where all attributes from the 'use' element
      // except for 'x', 'y', 'width', 'height' and 'xlink:href' are transferred to the generated 'g' element. An
      // additional transformation translate(x,y) is appended to the end (i.e., right-side) of the 'transform'
      // attribute on the generated 'g', where x and y represent the values of the 'x' and 'y' attributes on the
      // 'use' element. The referenced object and its contents are deep-cloned into the generated tree.

      TagInstance instance(Self, Tag, m_processing_definition or Self->HasXvgConditions or
         (not Self->ConditionParamNames.empty()));
      auto &expanded = *instance.tag;

      // Keep the instance's matrix on the animation target so a replacement animation can override it.
      const bool direct = not has_content and not has_scope and not Self->TrackStyles and
         not Self->AnimatedUses.contains(Tag.ID) and place_on_clone(*this, expanded, *tagref);
      const bool wrapper = not m_processing_definition and (direct or svg_tag_is(*tagref, SVF_g));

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
      if (Self->HasXvgConditions or (not Self->ParamAttribs.empty()) or (not Self->ConditionParamNames.empty())) {
         rescope_params(Self, group->Children[0], m_param_scope);
      }

      // Apply the use attributes to the generated group. Conditions have already been evaluated in the enclosing scope.
      Unit tx, ty;
      for (int t=1; t < std::ssize(use_attribs); t++) {
         auto &attrib = use_attribs[t];
         if (is_conditional_attrib(attrib.Name)) continue;
         if (direct and (attrib.Name != "id") and svg_instance_attribute(attrib.Name)) {
            group->Children[0].Attribs.push_back(attrib);
            continue;
         }

         switch (strhash(attrib.Name)) {
            case SVF_x: tx = SVGUnit(attrib.Value); break;
            case SVF_y: ty = SVGUnit(attrib.Value); break;
            case SVF_width:
            case SVF_height:
            case SVF_xlink_href:
            case SVF_href: break;
            case SVF_pointer_events:
            case SVF_visibility:
            case SVF_id: expanded.Attribs.push_back(attrib); break;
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
      if (new_group) {
         if (wrapper) new_group->CreatorMeta = &glUseGroupMarker;
         if (&expanded != &Tag) set_vector_id(Tag, new_group->UID);
         if (not m_processing_definition) track_svg_input(Self, Tag, new_group, Self->Cloning > 1);
         if (Self->Cloning IS 1) {
            if (auto id = Tag.attrib("id")) register_vector_id(Self, new_group, Tag, *id);
         }
      }
   }
}

//********************************************************************************************************************
void svgState::proc_link(XTag &Tag, OBJECTPTR Parent, objVector * &Vector) noexcept
{
   std::string link;

   if (Tag.Children.empty()) return;

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      switch(strhash(Tag.Attribs[a].Name)) {
         case SVF_href:
         case SVF_xlink_href:
            link = val;
            break;
         // SVF_target: _self, _parent, _top, _blank
         // SVF_download, SVF_ping, SVF_rel, SVF_hrefLang, SVF_type, SVF_referrerPolicy
      }
   }

   // Vectors within <a> will be assigned to a group purely because it's easier for us to manage them that way.

   objVector *group;
   if (!NewObject(CLASSID::VECTORGROUP, &group)) {
      SetOwner(group, Parent);

      auto state = *this;
      state.applyTag(Tag, group->UID);
      state.process_attrib(Tag, group);
      state.process_children(Tag, group);

      if (group->init() IS ERR::Okay) {
         Vector = group;
         auto &destination = Self->Links.emplace(group->UID, std::move(link)).first->second;
         if (href_choices(Self, Tag)) {
            Self->LiveHrefs[group->UID] = { destination, [link = &destination](objVector &, const std::string &Ref) {
               *link = Ref;
            } };
         }
      }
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
   // Definition graphics honour XVG conditions.  Standard SVG tests only apply there when selecting a switch branch.
   if (supports_conditions(Hash)) return conditions_pass(Tag, not m_processing_definition);
   if ((Hash IS SVF_symbol) and not m_processing_definition) return passes_xvg_condition(Self, Tag, m_param_scope);
   return true;
}

//********************************************************************************************************************

bool svgState::conditions_pass(const XTag &Tag, bool CheckSVG) const noexcept
{
   // Definitions start in document scope, but a <use> inside one can supply its own parameters.
   if (not passes_xvg_condition(Self, Tag, m_param_scope)) return false;

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &attrib = Tag.Attribs[a];
      auto &val = attrib.Value;
      if (is_required_params_attrib(attrib.Name) and (kotuku_attrib(Self, Tag, attrib.Name) IS "requiredParams")) {
         if (not required_params_pass(Self, m_param_scope, val)) return false;
         continue;
      }

      if (not CheckSVG) continue;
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
   svg_log log(__FUNCTION__);

   log.traceBranch("Tag: %d", Tag.ID);

   auto state = *this;

   objVector *group;
   if (NewObject(CLASSID::VECTORGROUP, &group) != ERR::Okay) return;
   SetOwner(group, Parent);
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
// Paint servers can be declared later in the document, supplied by the host scene or loaded from a collection.
// A layer with a fallback colour does not require its paint server to exist.

static void check_paint_references(extSVG *Self, const std::string &Name, std::string_view Value)
{
   for (auto pos = Value.find("url(#"); pos != Value.npos; pos = Value.find("url(#", pos)) {
      const auto start = pos;
      pos += 5;
      const auto close = Value.find(')', pos);
      if (close IS Value.npos) return;
      const auto id = Value.substr(pos, close - pos);
      pos = close + 1;

      const auto remaining = Value.substr(pos);
      if (not trim_ws(remaining.substr(0, find_painter_separator(remaining))).empty()) continue;

      if (auto it = Self->IDs.find(id); it != Self->IDs.end()) {
         const auto &tag = *it->second;
         if (is_gradient_tag(tag) or svg_tag_is(tag, SVF_pattern) or svg_tag_is(tag, SVF_image)) continue;
      }
      if (vec::CheckPainterList(Self->Scene, Value.substr(start, pos - start)) IS ERR::Okay) continue;
      svg_log(__FUNCTION__).warning("Unable to find paint '#%.*s' for the %s attribute", int(id.size()), id.data(),
         Name.c_str());
   }
}

//********************************************************************************************************************
// <svg/> tags can be embedded inside <svg/> tags - this establishes a new viewport.
// Refer to section 7.9 of the SVG Specification for more information.

void svgState::proc_svg(XTag &Tag, OBJECTPTR Parent, objVector * &Vector) noexcept
{
   svg_log log(__FUNCTION__);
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

   const bool document_root = (Parent IS Self->Scene) or (Parent IS Self->Target);
   viewport->setPointerEvents(document_root ? VPE::VISIBLE_PAINTED : VPE::INHERIT);
   if (not document_root) viewport->setVisibility(VIS::INHERIT);
   if (not m_processing_definition) track_svg_input(Self, Tag, viewport, Self->Cloning);

   std::map<OBJECTID, PendingFilter> pending_filters;
   auto state = *this;
   if (not state.m_pending_filters) state.m_pending_filters = &pending_filters;
   register_style(Self, viewport->UID, m_style_parent, Tag, m_param_scope);
   state.m_style_parent = viewport->UID;
   state.applyTag(Tag, viewport->UID); // Apply all attribute values to the current state.

   std::optional<VOF> overflow;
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
            if (document_root) viewport->setOverflowX(VOF::HIDDEN);
            break;

         case SVF_height:
            viewport->setHeight(SVGUnit(val));
            if (document_root) viewport->setOverflowY(VOF::HIDDEN);
            break;

         case SVF_overflow:
            if (auto mode = parse_overflow(val)) overflow = mode;
            else log.warning("Invalid overflow value '%s' at line %d", val.c_str(), Tag.LineNo);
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

         case SVF_mask:
         case SVF_clip_path: state.set_property(viewport, hash, Tag, val); break;

         case SVF_filter: break; // Applied after the child tags, as they can define the filter.

         case SVF_display: set_svg_display(*viewport, val); break;
         case SVF_pointer_events:
         case SVF_visibility: state.set_property(viewport, hash, Tag, val); break;
         case SVF_paint_order:
         case SVF_xml_space: break; // Element-scoped state is resolved by applyTag().

         // Inherited properties have no effect on the viewport itself, and are resolved by applyTag().

         case SVF_fill: case SVF_stroke: check_paint_references(Self, name, val); break;
         case SVF_color: case SVF_colour:
         case SVF_fill_opacity: case SVF_fill_rule:
         case SVF_shape_rendering:
         case SVF_stop_color: case SVF_stop_colour: case SVF_stop_opacity:
         case SVF_stroke_dasharray: case SVF_stroke_dashoffset: case SVF_stroke_innerjoin:
         case SVF_stroke_linecap: case SVF_stroke_linejoin: case SVF_stroke_miterlimit: case SVF_stroke_opacity:
         case SVF_stroke_width: break;

         default: {
            // Print a warning unless this was a reference to some other namespace.
            if ((val.find(':') IS std::string::npos) and (not is_general_attrib(Self, Tag, name)) and
                (kotuku_attrib(Self, Tag, name) != "compliance")) {
               log.warning("Failed to parse attrib '%s' in <svg/> tag @ line %d", name.c_str(), Tag.LineNo);
            }
         }
      }
   }

   // Nested SVGs clip by default.  Explicit overflow overrides both axes regardless of attribute order.

   if (overflow or not document_root) viewport->setOverflow(overflow.value_or(VOF::HIDDEN));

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

   // Some tags append children without updating sibling.  Advance the tail before each potential artwork tag
   // so that a scene import skips both existing children and style groups created by preceding definitions.

   const bool scene_target = is_targeted(Self) and (Parent IS Self->Target) and
      (Parent->classID() IS CLASSID::VECTORSCENE);
   objVector *tail = nullptr;
   objVector *sibling = nullptr;
   bool has_artwork = false;
   for (auto &child : Tag.Children) {
      if (child.isTag()) {
         log.traceBranch("Processing <%s/>", child.name());

         switch(svg_tag_hash(child)) {
            case SVF_defs: state.proc_defs(child, viewport); break;
            default: {
               if (scene_target and (not has_artwork)) {
                  if (not tail) tail = viewport->Child;
                  while (tail and tail->Next) tail = tail->Next;
               }
               state.process_tag(child, Tag, viewport, sibling);
               if (scene_target and (not has_artwork)) {
                  has_artwork = sibling or (tail ? tail->Next : viewport->Child);
               }
               break;
            }
         }
      }
   }

   // Loading a definitions-only document with a VectorScene target imports its definitions without applying the
   // document's public root filter to the host scene.

   const bool importing_defs = scene_target and (not has_artwork);
   if (not importing_defs) {
      bool has_filter = false;
      for (size_t a = 1; a < Tag.Attribs.size(); ++a) {
         if (strhash(Tag.Attribs[a].Name) IS SVF_filter) {
            const auto &filter = Tag.Attribs[a].Value;
            if ((not filter.empty()) and ((filter != "none") or has_filter)) {
               state.set_property(viewport, SVF_filter, Tag, filter);
               has_filter = true;
            }
         }
      }
   }

   // A filter can follow its clients, including those inside a nested viewport.  Retry after all definitions
   // have been registered.  A client that failed to initialise may have been freed during parsing.

   for (const auto &[id, pending] : pending_filters) {
      kt::ScopedObjectLock<objVector> client(id);
      if (not client.granted()) continue;
      if (auto error = client->setFilter(pending.Value); error != ERR::Okay) {
         log.warning("Unable to apply filter '%s' at line %d: %s", pending.Value.c_str(), pending.Line,
            GetErrorMsg(error));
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
   svg_log log(__FUNCTION__);

   if (auto href = animation_href(Tag)) {
      if (auto target = find_href_tag(Self, uri_name(*href))) {
         const auto element = find_anim_element(svg_tag_hash(*target));
         const auto name = Tag.attrib("attributeName");
         if (element and name and (element->kind != AnimTargetKind::VECTOR)) {
            const auto attr = find_anim_attr(*element, strhash(*name), AnimNsRule::SVG);
            if (attr and (attr->codec IS AnimCodec::TRANSFORM)) {
               const auto count = Self->Animations.size();
               auto result = proc_animate(Tag, *target, Parent);
               if ((Self->Animations.size() > count) and
                   not set_definition_transform(std::get<anim_value>(Self->Animations.back()), Tag)) {
                  Self->Animations.pop_back();
               }
               return result;
            }
         }
      }
   }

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
   svg_log log(__FUNCTION__);

   auto &new_anim = Self->Animations.emplace_back(anim_value { Self, Parent->UID, &ParentTag, Tag.ID });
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
   auto &new_anim = Self->Animations.emplace_back(anim_value { Self, Parent->UID, &ParentTag, Tag.ID });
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
   auto &new_anim = Self->Animations.emplace_back(anim_value { Self, Parent->UID, &ParentTag, Tag.ID });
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
   const bool has_key_points = bool(Tag.attrib("keyPoints"));
   bool invalid_keyframes = false;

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

         case SVF_keyPoints:
         case SVF_keyTimes:
            if (set_anim_property(anim, Tag, hash, value) != ERR::Okay) invalid_keyframes = true;
            break;

         default:
            set_anim_property(anim, Tag, hash, value);
            break;
      }
   }

   if (has_key_points and (anim.calc_mode != CMODE::PACED)) {
      const auto count = anim.key_points.size();
      if (invalid_keyframes or (count IS 0) or (anim.timing.size() != count) or (anim.timing.front() != 0.0) or
          ((anim.calc_mode != CMODE::DISCRETE) and ((count < 2) or (anim.timing.back() != 1.0))) or
          ((anim.calc_mode IS CMODE::SPLINE) and (anim.spline_paths.size() != count - 1))) {
         Self->Animations.pop_back();
         svg_log log(__FUNCTION__);
         log.warning("Invalid keyPoints, keyTimes or keySplines in <animateMotion> at line %d.", Tag.LineNo);
         return ERR::InvalidValue;
      }
   }

   for (const auto &child : Tag.Children) {
      if (not svg_tag_is(child, kt::strhash("mpath"))) continue;
      auto href = child.attrib("xlink:href");
      if (not href) href = child.attrib("href");
      if (href and not trim_ws(*href).empty()) {
         anim.mpath_ref = trim_ws(*href);
         break;
      }
   }

   if (anim.mpath_ref.empty() and not anim.is_valid()) {
      Self->Animations.pop_back();
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static std::optional<VPE> parse_pointer_events(std::string_view Value)
{
   const auto element = find_anim_element(SVF_rect);
   const auto field = find_anim_attr(*element, SVF_pointer_events, AnimNsRule::SVG);
   if (auto mode = lookup_anim_enum(field->enum_id, trim_ws(Value), AnimNsRule::SVG)) return VPE(*mode);
   return std::nullopt;
}

//********************************************************************************************************************

void svgState::process_attrib(XTag &Tag, objVector *Vector) noexcept
{
   svg_log log(__FUNCTION__);
   const bool image = svg_tag_is(Tag, SVF_image);

   // The renderer resolves inherited visibility against the live parent state.
   Vector->setVisibility(VIS::INHERIT);
   Vector->setPointerEvents(VPE::INHERIT);
   if (not m_processing_definition) track_svg_input(Self, Tag, Vector, Self->Cloning);
   m_style_parent = register_style(Self, Vector->UID, m_style_parent, Tag, m_param_scope);
   for (int t=1; t < std::ssize(Tag.Attribs); t++) {
      if (Tag.Attribs[t].Value.empty()) continue;
      auto &name = Tag.Attribs[t].Name;
      auto &value = Tag.Attribs[t].Value;

      if (name.find(':') != std::string::npos) continue; // Do not interpret non-SVG attributes, e.g. 'inkscape:dx'
      if (name == "_id") continue; // Ignore temporary private attribs like '_id'
      if ((name != "class") and is_general_attrib(Self, Tag, name)) continue; // Class is retained for styling

      // Resolved once by applyTag(), including on groups.
      if (text_property_initial(strhash(name)) or (strhash(name) IS SVF_font)) continue;

      // Consumed by proc_image()
      if (image and ((strhash(name) IS SVF_href) or (strhash(name) IS SVF_preserveAspectRatio))) continue;

      log.trace("%s = %.40s", name.c_str(), value.c_str());
      const auto hash = strhash(name);
      if ((hash IS SVF_fill) or (hash IS SVF_stroke)) check_paint_references(Self, name, value);

      if (auto error = set_property(Vector, hash, Tag, value); error != ERR::Okay) {
         if (Vector->classID() != CLASSID::VECTORGROUP) {
            log.warning("Failed to set field '%s' with '%s' in %s; Error %s",
               name.c_str(), value.c_str(), Vector->Class->ClassName.c_str(), GetErrorMsg(error));
         }
      }
   }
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

static bool horizontal_text_position(uint32_t Attribute)
{
   return (Attribute IS SVF_x) or (Attribute IS SVF_dx);
}

static bool read_text_positions(objVectorText &Text, uint32_t Attribute, std::string_view Value, double FontSize,
   double RootSize, std::vector<double> &Positions, text_position_metrics *Metrics = nullptr,
   std::vector<std::pair<size_t, double>> *Relative = nullptr)
{
   Positions.clear();
   Value = kt::font_traits::trim(Value);
   std::optional<double> extent;
   while (not Value.empty()) {
      const auto end = Value.find_first_of(", \t\r\n");
      const auto token = Value.substr(0, end);
      if (token.starts_with("+-")) return false;
      if (Attribute IS SVF_rotate) {
         auto angle = kt::font_traits::parse_number(token);
         if (not angle) return false;
         Positions.push_back(*angle);
      }
      else {
         double pixels;
         if (token.ends_with('%')) {
            double fraction;
            if (not text_length(token, 1, RootSize, true, fraction)) return false;
            if (not extent) extent = text_position_extent(Text.Owner, horizontal_text_position(Attribute));
            if (Metrics) Metrics->extent = *extent;
            pixels = fraction * *extent;
            if (not std::isfinite(pixels)) return false;
            if (Relative) Relative->emplace_back(Positions.size(), fraction);
         }
         else {
            if (not text_length(token, FontSize, RootSize, false, pixels)) return false;
            if (Metrics and (token.size() >= 3)) {
               const auto unit = token.substr(token.size() - 2);
               if (iequals(unit, "em") or iequals(unit, "ex")) Metrics->font_size = FontSize;
            }
         }
         Positions.push_back(pixels);
      }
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
// Retain percentages alongside the resolved offsets.  The scene can acquire its page size after import.

static ERR set_text_offsets(objVectorText &Text, uint32_t Axis, std::string_view Value, double FontSize,
   double RootSize)
{
   std::vector<double> positions;
   std::vector<std::pair<size_t, double>> relative;
   if (not read_text_positions(Text, Axis, Value, FontSize, RootSize, positions, nullptr, &relative)) {
      return ERR::InvalidValue;
   }
   auto error = (Axis IS SVF_dx) ? Text.setDX(positions) : Text.setDY(positions);
   if ((error IS ERR::Okay) and not relative.empty()) text_relative_offsets(Text, Axis IS SVF_dx) = std::move(relative);
   return error;
}

//********************************************************************************************************************

ERR svgState::set_property(objVector *Vector, uint32_t Hash, XTag &Tag, const std::string StrValue) noexcept
{
   svg_log log(__FUNCTION__);

   // Ignore attributes handled during styling, text collection or conditional processing.
   if ((Hash IS SVF_class) or (Hash IS SVF_content_value) or is_svg_condition_attrib(Hash)) return ERR::Okay;

   switch(Vector->classID()) {
      case CLASSID::VECTORVIEWPORT: {
         auto vp = (objVectorViewport *)Vector;
         switch (Hash) {
            case SVF_overflow:
               if (auto mode = parse_overflow(StrValue)) return vp->setOverflow(*mode);
               return ERR::InvalidValue;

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
            // 'auto' computes to 0.  An invalid dimension is ignored, which keeps any value from an earlier
            // declaration.  proc_shape() gives a dimension that was never validly set the initial value of 0.

            case SVF_width:
               set_rect_size(rect, RECT_WIDTH, (StrValue IS "auto") ? Unit(0) : SVGUnit(StrValue));
               return ERR::Okay;
            case SVF_height:
               set_rect_size(rect, RECT_HEIGHT, (StrValue IS "auto") ? Unit(0) : SVGUnit(StrValue));
               return ERR::Okay;
            case SVF_rx:      rect->setCornerX(SVGUnit(StrValue)); return ERR::Okay;
            case SVF_ry:      rect->setCornerY(SVGUnit(StrValue)); return ERR::Okay;

            case SVF_xOffset: set_rect_size(rect, RECT_XOFFSET, SVGUnit(StrValue)); return ERR::Okay; // Kotuku only
            case SVF_yOffset: set_rect_size(rect, RECT_YOFFSET, SVGUnit(StrValue)); return ERR::Okay; // Kotuku only

            case SVF_x2: {
               // Note: For the time being, VectorRectangle doesn't support X2/Y2 as a concept.  This would
               // cause problems if the client was to specify a scaled value here.
               auto width = SVGUnit(StrValue);
               Unit x(0);
               rect->getX(x);
               set_rect_size(rect, RECT_WIDTH, Unit(std::abs(width - x)));
               return ERR::Okay;
            }

            case SVF_y2: {
               auto height = SVGUnit(StrValue);
               Unit y(0);
               rect->getY(y);
               set_rect_size(rect, RECT_HEIGHT, Unit(std::abs(height - y)));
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
            case SVF_dx: case SVF_dy:
               return set_text_offsets(*vt, Hash, StrValue, m_font_size_px, m_root_font_size);

            case SVF_x: case SVF_y: case SVF_rotate: {
               std::vector<double> positions;
               if (not read_text_positions(*vt, Hash, StrValue, m_font_size_px, m_root_font_size, positions)) {
                  return ERR::InvalidValue;
               }
               if (Hash IS SVF_rotate) return vt->setRotate(positions);

               Unit origin = SVGUnit(StrValue);
               if (not origin.scaled()) origin = Unit(positions.front());
               return set_text_positions(*vt, Hash, origin, positions);
            }

            case SVF_lengthAdjust: // Can be set to either 'spacing' or 'spacingAndGlyphs'
               //if (iequals("spacingAndGlyphs", va_arg(list, STRING))) vt->VT.SpacingAndGlyphs = TRUE;
               //else vt->VT.SpacingAndGlyphs = FALSE;
               return ERR::NoSupport;

            case SVF_font_size_adjust: return ERR::NoSupport;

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

      // An inline 'inherit' can override a presentation attribute even when the parent has no declaration.
      // Restore the shape's own defaults in that case.  VectorWave uses round joins and caps.

      case SVF_stroke_linejoin:
         switch(strhash(StrValue)) {
            case SVF_miter:       Vector->setLineJoin(VLJ::MITER); break;
            case SVF_round:       Vector->setLineJoin(VLJ::ROUND); break;
            case SVF_bevel:       Vector->setLineJoin(VLJ::BEVEL); break;
            case SVF_inherit:
               Vector->setLineJoin(m_line_join.value_or(Vector->classID() IS CLASSID::VECTORWAVE ?
                  VLJ::ROUND : VLJ::MITER));
               break;
            case SVF_miter_clip:  Vector->setLineJoin(VLJ::MITER_SMART); break; // Special AGG only join type
            case SVF_miter_round: Vector->setLineJoin(VLJ::MITER_ROUND); break; // Special AGG only join type
         }
         break;

      case SVF_stroke_innerjoin: // AGG ONLY
         switch(strhash(StrValue)) {
            case SVF_miter:   Vector->setInnerJoin(VIJ::MITER);  break;
            case SVF_round:   Vector->setInnerJoin(VIJ::ROUND); break;
            case SVF_bevel:   Vector->setInnerJoin(VIJ::BEVEL); break;
            case SVF_inherit:
               Vector->setInnerJoin(m_inner_join != VIJ::NIL ? m_inner_join :
                  (Vector->classID() IS CLASSID::VECTORWAVE ? VIJ::ROUND : VIJ::MITER));
               break;
            case SVF_jag:     Vector->setInnerJoin(VIJ::JAG); break;
         }
         break;

      case SVF_stroke_linecap:
         switch(strhash(StrValue)) {
            case SVF_butt:    Vector->setLineCap(VLC::BUTT); break;
            case SVF_square:  Vector->setLineCap(VLC::SQUARE); break;
            case SVF_round:   Vector->setLineCap(VLC::ROUND); break;
            case SVF_inherit:
               Vector->setLineCap(m_line_cap != VLC::NIL ? m_line_cap :
                  (Vector->classID() IS CLASSID::VECTORWAVE ? VLC::ROUND : VLC::BUTT));
               break;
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
         if (Vector->classID() IS CLASSID::VECTORTEXT) break;
         if (iequals("nonzero", StrValue))      Vector->setFillRule(VFR::NON_ZERO);
         else if (iequals("evenodd", StrValue)) Vector->setFillRule(VFR::EVEN_ODD);
         else if (iequals("inherit", StrValue)) {
            Vector->setFillRule(m_fill_rule != VFR::NIL ? m_fill_rule : VFR::NON_ZERO);
         }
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
         if (not Self->Cloning) register_vector_id(Self, Vector, Tag, StrValue);
         break;

      case SVF_pointer_events:
         if (auto mode = parse_pointer_events(StrValue)) return Vector->setPointerEvents(*mode);
         return ERR::InvalidValue;

      case SVF_display:
         set_svg_display(*Vector, StrValue);
         break;

      case SVF_overflow: break; // Only viewport elements establish an overflow clip.

      case SVF_marker:       log.warning("marker is not supported."); break;
      case SVF_marker_end:   log.warning("marker-end is not supported."); break;
      case SVF_marker_mid:   log.warning("marker-mid is not supported."); break;
      case SVF_marker_start: log.warning("marker-start is not supported."); break;

      case SVF_filter: {
         if (m_pending_filters) m_pending_filters->erase(Vector->UID);
         const auto error = Vector->setFilter(StrValue);
         if ((error IS ERR::Search) and m_pending_filters) {
            (*m_pending_filters)[Vector->UID] = { StrValue, Tag.LineNo };
         }
         else if (error != ERR::Okay) {
            log.warning("Unable to apply filter '%s' at line %d: %s", StrValue.c_str(), Tag.LineNo, GetErrorMsg(error));
         }
         break;
      }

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
         if (StrValue IS "inherit") {
            if (m_dash_array) Vector->setDashArray(*m_dash_array);
            else Vector->setDashArray({});
         }
         else {
            auto values = read_array(StrValue);
            Vector->setDashArray(values);
         }
         break;
      }

      case SVF_opacity:          Vector->setOpacity(std::clamp(svtonum<double>(StrValue), 0.0, 1.0)); break;
      case SVF_fill_opacity:
         if (StrValue IS "inherit") Vector->setFillOpacity(m_fill_opacity >= 0.0 ? m_fill_opacity : 1.0);
         else Vector->setFillOpacity(std::clamp(svtonum<double>(StrValue), 0.0, 1.0));
         break;

      case SVF_shape_rendering:  Vector->setPathQuality(shape_rendering_to_render_quality(StrValue)); break;

      case SVF_stroke_width:
         if (StrValue IS "inherit") Vector->setStrokeWidth(m_stroke_width.defined() ? m_stroke_width : Unit(1));
         else Vector->setStrokeWidth(SVGUnit(StrValue));
         break;

      case SVF_stroke_opacity:
         if (auto opacity = parse_stroke_opacity(StrValue, m_stroke_opacity.value_or(1.0))) {
            Vector->setStrokeOpacity(*opacity);
         }
         break;

      case SVF_stroke_miterlimit:
         if (StrValue IS "inherit") Vector->setMiterLimit(m_miter_limit.value_or(4.0));
         else Vector->setMiterLimit(svtonum<double>(StrValue));
         break;

      //case SVF_stroke_miterlimit_theta: Vector->setMiterLimitTheta(svtonum<double>(StrValue)); break;
      //case SVF_stroke_inner_miterlimit: Vector->setInnerMiterLimit(svtonum<double>(StrValue)); break;

      case SVF_stroke_dashoffset:
         if (StrValue IS "inherit") Vector->setDashOffset(m_dash_offset.value_or(0.0));
         else Vector->setDashOffset(SVGUnit(StrValue));
         break;

      case SVF_mask:
      case SVF_clip_path: {
         // Both properties share the vector's mask.  An explicit 'none' must leave the other property intact.
         if (iequals(trim_ws(StrValue), "none")) break;
         OBJECTPTR clip;
         auto ref = uri_name(StrValue);
         if ((Self->Scene->findDef(ref, &clip) != ERR::Okay) or (Vector->setMask(clip) != ERR::Okay)) {
            log.warning("Unable to apply %s '%s' at line %d", Hash IS SVF_mask ? "mask" : "clip-path",
               StrValue.c_str(), Tag.LineNo);
         }
         break;
      }

      default: return ERR::UnsupportedField;
   }

   return ERR::Okay;
}
