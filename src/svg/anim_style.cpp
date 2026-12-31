// A live <use> instance can have its own animation times. Cascade a branch of the source tree with
// class values from this instance's ancestry. Child and descendant selectors need only that branch.

static objXML::TAGS cascade_style_branch(extSVG *SVG, const svgLiveStyle &Style,
   const std::map<int, std::string> &Classes, const std::vector<CSSStyleSheet> &Sheets)
{
   objXML::TAGS branch;
   for (auto it = SVG->StyleSources.find(Style.tag.ID); it != SVG->StyleSources.end();
        it = SVG->StyleSources.find(it->second->ParentID)) {
      auto &source = *it->second;
      XTag tag(source.ID, source.LineNo, source.Attribs);
      tag.NamespaceID = source.NamespaceID;
      if (branch.empty() and Style.gradient) tag.Children = source.Children;
      else tag.Children.swap(branch);
      if (auto value = Classes.find(tag.ID); value != Classes.end()) {
         auto attr = std::ranges::find(tag.Attribs, "class", &XMLAttrib::Name);
         if (attr IS tag.Attribs.end()) tag.Attribs.emplace_back("class", value->second);
         else attr->Value = value->second;
      }
      branch.emplace_back(std::move(tag));
   }
   if (not branch.empty()) {
      std::vector<CSSSelectorTarget> ancestors;
      cascade_styles(nullptr, branch, Sheets, &branch.front(), {}, ancestors);
   }
   return branch;
}

// Compute the properties inherited by a flattened vector. Apply only changed values so that an
// unrelated class transition does not overwrite another live field or restart its animation.

struct svgClassStyle {
   svgState state;
   std::map<uint32_t, std::string> properties;
   svgClassStyle(extSVG *SVG) : state(SVG) { }

   void apply(const XTag &Tag) {
      state.applyTag(Tag);
      for (auto key : { SVF_opacity, SVF_display, SVF_visibility, SVF_filter, SVF_clip_path, SVF_mask,
           SVF_x, SVF_y, SVF_width, SVF_height, SVF_cx, SVF_cy, SVF_r, SVF_rx, SVF_ry, SVF_d }) {
         properties.erase(key);
      }
      for (const auto &attr : Tag.Attribs) {
         auto key = strhash(attr.Name);
         if (attr.Value != "inherit") properties[key] = attr.Value;
      }
   }

   std::string value(uint32_t Key, const char *Initial) const {
      auto it = properties.find(Key);
      return it IS properties.end() ? Initial : it->second;
   }
};

template <class MATCH>
static void refresh_value_originals(extSVG *SVG, Object &Target, MATCH Matches, const std::string *Fallback = nullptr)
{
   for (auto &effect : SVG->ValueAnimations) {
      if ((effect.target != Target.UID) or not Matches(effect)) continue;
      effect.original = effect.animations.front()->read_base_value(Target, *effect.desc, effect.location,
         Fallback ? *Fallback : effect.original);
   }
}

static void apply_class_style(extSVG *SVG, OBJECTID ID, svgLiveStyle &Style, XTag &Tag,
   const svgClassStyle &Old, svgClassStyle &New)
{
   for (auto property : { SVF_fill, SVF_stroke, SVF_color, SVF_stop_color, SVF_stop_opacity }) {
      Style.declarations.erase(property);
   }
   for (const auto &attr : Tag.Attribs) {
      if (auto key = paint_property(strhash(attr.Name))) {
         Style.declarations[key] = ((key IS SVF_fill) or (key IS SVF_stroke)) ?
            New.state.resolve_paint_server(attr.Value).value_or(attr.Value) : attr.Value;
      }
   }
   if (Style.gradient) {
      Style.tag.Children = Tag.Children;
      Style.colour.clear();
      return;
   }

   kt::ScopedObjectLock<objVector> vector(ID, 1000);
   if (not vector.granted()) return;
   if ((vector->classID() IS CLASSID::VECTORTEXT) and
       ((Old.state.m_text_properties != New.state.m_text_properties) or
        (Old.state.m_font_size != New.state.m_font_size) or (Old.state.m_font_family != New.state.m_font_family) or
        (Old.state.m_font_weight != New.state.m_font_weight) or (Old.state.m_font_style != New.state.m_font_style))) {
      New.state.apply_text_properties((objVectorText *)*vector);
   }

   // Reset the shared mask field, then apply both declarations in the same order as the static parser.
   if ((New.value(SVF_clip_path, "none") != Old.value(SVF_clip_path, "none")) or
       (New.value(SVF_mask, "none") != Old.value(SVF_mask, "none"))) {
      vector->setMask(nullptr);
      for (const auto &attr : Tag.Attribs) {
         const auto key = strhash(attr.Name);
         if (((key IS SVF_clip_path) or (key IS SVF_mask)) and (attr.Value != "none")) {
            New.state.set_property(*vector, key, Tag, attr.Value);
         }
      }
      const std::string none = "none";
      refresh_value_originals(SVG, **vector, [](const auto &Effect) {
         return Effect.field IS kt::fieldhash("Mask");
      }, &none);
   }

   // Keep only this element's declaration. The parent mode is resolved by Vector during each hit test.
   const auto pointer_mode = [SVG, ID](const XTag &Element) {
      for (const auto &attr : Element.Attribs | std::views::reverse) {
         if (attr.Name IS "pointer-events") {
            if (auto mode = parse_pointer_events(attr.Value)) return *mode;
         }
      }
      return (SVG->Viewport and (SVG->Viewport->UID IS ID)) ? VPE::VISIBLE_PAINTED : VPE::INHERIT;
   };
   const auto mode = pointer_mode(Tag);
   if (mode != pointer_mode(Style.tag)) {
      vector->setPointerEvents(mode);
      refresh_value_originals(SVG, **vector, [](const auto &Effect) {
         return strhash(Effect.attribute) IS SVF_pointer_events;
      });
   }

   const bool rectangle = vector->classID() IS CLASSID::VECTORRECTANGLE;
   const auto initial_position = rectangle or (vector->classID() IS CLASSID::VECTORVIEWPORT) ? "auto" : "0";
   const auto initial_corner = rectangle ? "auto" : "0";
   for (const auto &[key, initial] : { std::pair(SVF_display, "inline"), {SVF_visibility, "inherit"},
        {SVF_opacity, "1"}, {SVF_fill_opacity, "1"}, {SVF_stroke_opacity, "1"}, {SVF_stroke_width, "1"},
        {SVF_stroke_dasharray, "none"}, {SVF_stroke_dashoffset, "0"}, {SVF_stroke_miterlimit, "4"},
        {SVF_stroke_linejoin, "miter"}, {SVF_stroke_linecap, "butt"}, {SVF_fill_rule, "nonzero"},
        {SVF_clip_rule, "nonzero"}, {SVF_shape_rendering, "auto"}, {SVF_paint_order, "normal"},
        {SVF_color_interpolation, "sRGB"}, {SVF_filter, "none"},
        {SVF_x, initial_position}, {SVF_y, initial_position}, {SVF_width, "auto"}, {SVF_height, "auto"},
        {SVF_cx, "0"}, {SVF_cy, "0"}, {SVF_r, "0"}, {SVF_rx, initial_corner}, {SVF_ry, initial_corner},
        {SVF_d, ""} }) {
      auto value = New.value(key, initial);
      if (value IS Old.value(key, initial)) continue;
      if ((key IS SVF_d) and (value IS "none")) value.clear();
      if (key IS SVF_paint_order) vector->setPaintOrder(parse_paint_order(value).value_or(VPO::NORMAL));
      else New.state.set_property(*vector, key, Tag, value);
      refresh_value_originals(SVG, **vector, [&](const auto &Effect) {
         return strhash(Effect.attribute) IS key;
      }, &value);
   }
}

//********************************************************************************************************************
// Later interval starts take priority. Stable ordering preserves document order for equal starts.

static std::span<anim_value *const> order_value_effects(const svgValueAnimation &Value,
   std::vector<anim_value *> &Ordered)
{
   if (Value.animations.size() <= 1) return Value.animations;

   Ordered = Value.animations;
   std::stable_sort(Ordered.begin(), Ordered.end(), [](const anim_value *Left, const anim_value *Right) {
      return Left->start_time < Right->start_time;
   });
   return Ordered;
}

//********************************************************************************************************************

static void update_animated_classes(extSVG *SVG)
{
   if (SVG->StyleSource.empty()) return;
   std::set<OBJECTID> changed;
   std::vector<anim_value *> ordered;
   for (auto &value : SVG->ValueAnimations) {
      if (strhash(value.attribute) != SVF_class) continue;
      auto it = SVG->LiveStyles.find(value.target);
      if (it IS SVG->LiveStyles.end()) continue;
      std::optional<std::string> selected;
      for (auto anim : order_value_effects(value, ordered)) {
         if (anim->contributes()) {
            anim->target_attrib_orig = selected.value_or(value.original);
            selected = anim->get_string();
         }
      }
      if (it->second.sampled_class != selected) changed.insert(value.target);
      it->second.sampled_class = std::move(selected);
   }
   if (changed.empty()) return;
   SVG->PaintsDirty = true;

   std::vector<CSSStyleSheet> sheets;
   collect_styles(SVG, SVG->StyleSource, sheets);
   auto cleanup = kt::Defer([&sheets] {
      for (const auto &sheet : sheets) katana_destroy_output(sheet.output);
   });

   std::map<OBJECTID, XTag> updates;
   for (auto &[id, style] : SVG->LiveStyles) {
      std::vector<svgLiveStyle *> path;
      std::map<int, std::string> classes;
      bool affected = false;
      for (auto it = SVG->LiveStyles.find(id); it != SVG->LiveStyles.end();
           it = SVG->LiveStyles.find(it->second.parent)) {
         path.push_back(&it->second);
         if (changed.contains(it->first)) affected = true;
         if (it->second.sampled_class) classes[it->second.tag.ID] = *it->second.sampled_class;
      }
      if (not affected) continue;
      auto branch = cascade_style_branch(SVG, style, classes, sheets);
      if (branch.empty()) continue;
      svgClassStyle old(SVG), current(SVG);
      for (auto it = path.rbegin(); it != path.rend(); ++it) old.apply((*it)->tag);
      current.state.m_param_scope = style.scope ? &*style.scope : nullptr;
      auto tag = &branch.front();
      for (;;) {
         auto raw = tag->Attribs;
         resolve_tag_params(SVG, *tag, raw, current.state.m_param_scope);
         current.apply(*tag);
         if ((tag->ID IS style.tag.ID) or tag->Children.empty()) break;
         tag = &tag->Children.front();
      }
      apply_class_style(SVG, id, style, *tag, old, current);
      updates.emplace(id, std::move(*tag));
   }
   for (auto &[id, tag] : updates) SVG->LiveStyles.at(id).tag.Attribs = std::move(tag.Attribs);
}

// Gradient stops inherit from the definition tree. The consumer can use a different colour and opacity.
// Rebuild only when a resolved input changes, retaining the authored stops and their local overrides.

static void refresh_animated_paints(extSVG *SVG)
{
   if (not SVG->PaintsDirty) return;
   SVG->PaintsDirty = false;
   for (auto &[id, style] : SVG->LiveStyles) {
      if (style.gradient) {
         auto colour = style_value(SVG, id, SVF_color);
         auto stop = resolved_paint(SVG, id, SVF_stop_color);
         auto opacity = style_value(SVG, id, SVF_stop_opacity);
         if ((colour IS style.colour) and (stop IS style.stop_colour) and (opacity IS style.stop_opacity)) continue;
         kt::ScopedObjectLock<objGradient> gradient(id, 1000);
         if (not gradient.granted()) continue;
         svgState state(SVG);
         state.m_colour = colour;
         state.m_stop_colour = stop;
         state.m_stop_opacity = std::clamp(svtonum<double>(opacity), 0.0, 1.0);
         auto stops = state.parse_gradient_stops(style.tag);
         auto ramp = gradient_stop_ramp(stops);
         if (ramp.empty() or (gradient->setStops(std::span<GradientStop>(ramp.data(), ramp.size())) != ERR::Okay)) {
            continue;
         }
         style.colour = std::move(colour);
         style.stop_colour = std::move(stop);
         style.stop_opacity = std::move(opacity);

         // Refresh the underlying values before the active stop effects are sampled again.
         if (auto animated = SVG->AnimatedStops.find(id); animated != SVG->AnimatedStops.end()) {
            animated->second = std::move(stops);
            refresh_value_originals(SVG, **gradient, [](const auto &Effect) {
               return Effect.location.tag_hash IS kt::strhash("stop");
            });
         }
      }
      else {
         // Image rectangles use their fill to hold the bitmap.
         auto fill = svg_tag_is(style.tag, SVF_image) ? style.fill : style_value(SVG, id, SVF_fill);
         auto stroke = style_value(SVG, id, SVF_stroke);
         auto resolve = [&](std::string &Paint, std::string &Previous) {
            if (is_current_colour(Paint)) {
               Paint = style_value(SVG, id, SVF_color);
            }
            else if (not style.paint_initialised) Previous = Paint; // Already applied by the importer.
         };
         resolve(fill, style.fill);
         resolve(stroke, style.stroke);
         style.paint_initialised = true;
         if ((style.fill IS fill) and (style.stroke IS stroke)) continue;
         kt::ScopedObjectLock<objVector> vector(id, 1000);
         if (not vector.granted()) continue;
         if ((style.fill != fill) and (vector->setFill(fill) IS ERR::Okay)) style.fill = fill;
         if ((style.stroke != stroke) and (vector->setStroke(stroke) IS ERR::Okay)) style.stroke = stroke;
      }
   }
}
