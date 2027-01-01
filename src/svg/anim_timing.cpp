//********************************************************************************************************************
// Only rebuild timing when parsing or an event changes the instance lists.

static void resolve_animations(extSVG *SVG)
{
   if (SVG->Animations.empty()) {
      SVG->AnimationDuration = SVG->HasDynamicFilters ? std::numeric_limits<double>::infinity() : 0;
      return;
   }
   if (not SVG->AnimTimingDirty and SVG->LastAnimTime <= SVG->AnimResolvedUntil) return;

   std::vector<anim_timeline *> timelines;
   for (auto &record : SVG->Animations) {
      std::visit([&timelines](auto &Anim) { timelines.push_back(&Anim); }, record);
   }

   SVG->AnimResolvedUntil = resolve_animation_times(timelines, SVG->LastAnimTime);
   SVG->AnimationDuration = 0;
   svg_log log(__FUNCTION__);
   for (auto anim : timelines) {
      if (anim->cyclic) log.warning("Cyclic animation timing for '%s'; begin remains unresolved.", anim->id.c_str());
      const double end = anim->starts.empty() ? std::numeric_limits<double>::infinity() :
         anim->interval_end(anim->starts.size()-1);
      SVG->AnimationDuration = std::max(SVG->AnimationDuration, end);
   }

   SVG->AnimTimingDirty = false;
}

//********************************************************************************************************************
// Follow the live instance's ancestry. A declaration on an intervening element blocks inheritance.

static bool inherits_text_property(extSVG *SVG, OBJECTID Text, OBJECTID Group, unsigned Property)
{
   if (not SVG->TextContent.contains(Text)) return false;
   for (auto id = Text; id; id = GetOwnerID(id)) {
      if (id IS Group) return true;
      if (auto it = SVG->TextCascade.find(id); it != SVG->TextCascade.end() and (it->second.overrides & Property)) {
         return false;
      }
   }
   return false;
}

//********************************************************************************************************************
// Materialise fragment sources after rendering the document tree so a forward reference can reuse a visible vector.

static void prepare_filter_image_sources(extSVG *SVG)
{
   svgState state(SVG);
   for (const auto &record : SVG->Animations) {
      const auto anim = std::get_if<anim_value>(&record);
      if (not anim or not svg_href_attrib(anim->target_attrib)) continue;

      auto id = anim->target_vector;
      auto tag = anim->tag;
      if (not id) {
         auto target = SVG->AnimationTargets.find(anim->target_ref);
         if (target IS SVG->AnimationTargets.end()) continue;
         id = target->second.owner;
         tag = target->second.tag;
      }
      if (not tag or not svg_tag_is(*tag, SVF_feImage)) continue;
      {
         kt::ScopedObjectLock<Object> effect(id, 1000);
         if (not effect.granted() or (effect->classID() != CLASSID::SOURCEFX)) continue;
      }

      auto prepare = [&](std::string_view Value) {
         if (trim_ws(Value).starts_with('#')) state.resolve_filter_source(*tag, Value);
      };
      if (anim->values.empty()) {
         prepare(anim->from);
         prepare(anim->to);
      }
      else for (const auto &value : anim->values) prepare(value);
   }
}

//********************************************************************************************************************
// Reuse drawable paths once forward references are available, or materialise a hidden definition for motion.

static objVector * resolve_motion_path(extSVG *SVG, std::string_view Reference)
{
   OBJECTPTR definition;
   if (SVG->Scene->findDef(Reference, &definition) IS ERR::Okay) {
      if ((definition->baseClassID() IS CLASSID::VECTOR) or (definition->classID() IS CLASSID::VECTOR)) {
         return (objVector *)definition;
      }
      return nullptr;
   }

   const auto tag = find_href_tag(SVG, Reference);
   if (not tag or not svg_tag_is(*tag, SVF_path)) return nullptr;
   const auto sequence = tag->attrib("d");
   if (not sequence or sequence->empty()) return nullptr;

   auto path = objVectorPath::create::global(fl::Owner(SVG->Scene->UID), fl::Sequence(*sequence),
      fl::Visibility(VIS::HIDDEN));
   if (not path) return nullptr;

   if (SVG->Scene->addDef(uri_name(Reference), path) != ERR::Okay) {
      FreeResource(path);
      return nullptr;
   }
   track_object(SVG, path);
   return path;
}

//********************************************************************************************************************
// Finalise animation targets after parsing. Each animated attribute has one base value and an ordered list of
// effects, including group effects on children without client-defined attributes.

static void prepare_value_animations(extSVG *SVG)
{
   clear_animation_input(SVG);
   prepare_filter_image_sources(SVG);

   // Resolve forward references now that all renderable targets have been instantiated.
   SVG->Animations.remove_if([SVG](auto &Record) {
      return std::visit([SVG](auto &Anim) {
         if constexpr (std::is_same_v<std::decay_t<decltype(Anim)>, anim_motion>) {
            if (not Anim.mpath_ref.empty()) {
               Anim.mpath = resolve_motion_path(SVG, Anim.mpath_ref);
               Anim.mpath_ref.clear();
               if (not Anim.is_valid()) return true;
            }
         }
         if (not Anim.has_valid_splines()) {
            Anim.no_effect = true;
            svg_log log("prepare_value_animations");
            log.warning("Animation of '%s' has no effect; calcMode 'spline' requires %d keySplines, not %d.",
               Anim.target_attrib.c_str(), int(Anim.spline_intervals()), int(Anim.spline_paths.size()));
         }

         if (Anim.target_vector) return false;
         if (Anim.target_ref.empty()) return true;
         if (auto entry = SVG->AnimationTargets.find(Anim.target_ref); entry != SVG->AnimationTargets.end()) {
            Anim.target_vector = entry->second.owner;
            if constexpr (std::is_same_v<std::decay_t<decltype(Anim)>, anim_value>) {
               Anim.location = entry->second;
               Anim.tag = entry->second.tag;
            }
            else if (entry->second.kind != AnimTargetKind::VECTOR) return true;
         }
         else {
            OBJECTPTR target;
            if (SVG->Scene->findDef(Anim.target_ref, &target) != ERR::Okay) return true;
            if constexpr (not std::is_same_v<std::decay_t<decltype(Anim)>, anim_value>) {
               if (target->baseClassID() != CLASSID::VECTOR and target->classID() != CLASSID::VECTOR) return true;
            }
            Anim.target_vector = target->UID;
         }
         Anim.target_ref.clear();
         return false;
      }, Record);
   });

   auto previous = std::move(SVG->ValueAnimations);
   SVG->ValueAnimations.clear();
   using key_type = std::tuple<OBJECTID, uint32_t, int, std::string_view, uint32_t>;
   auto stack_key = [](const AnimTarget &Loc, uint32_t Field) -> key_type {
      return { Loc.owner, Loc.sub_field_hash, Loc.sub_index, Loc.key, Field };
   };
   std::map<key_type, size_t> attributes, originals;

   for (size_t i=0; i < previous.size(); i++) originals.emplace(stack_key(previous[i].location, previous[i].field), i);

   for (auto &record : SVG->Animations) {
      auto anim = std::get_if<anim_value>(&record);
      if (!anim) continue;
      auto bind = [&](AnimTarget Loc) {
         kt::ScopedObjectLock<Object> target(Loc.owner, 1000);
         if (not target.granted()) return;
         const auto element = Loc.tag_hash ? find_anim_element(Loc.tag_hash) : anim_element(Loc.tag, **target);
         auto desc = element ? anim_attribute(*element, anim->target_attrib) : nullptr;
         if (not desc) return;
         if (Loc.kind IS AnimTargetKind::SUBELEMENT and element->kind != AnimTargetKind::SUBELEMENT) return;
         switch (desc->codec) {
            case AnimCodec::POINTS: case AnimCodec::VIEWBOX:
               if (not anim->prepare_list(strhash(desc->name))) return;
               break;
            case AnimCodec::NUMBER_LIST: case AnimCodec::LENGTH_LIST: {
               const auto hash = strhash(desc->name);
               auto text = ((target->classID() IS CLASSID::VECTORTEXT) and (hash != SVF_stroke_dasharray)) ?
                  (objVectorText *)*target : nullptr;
               if (not anim->prepare_list(hash, text)) return;
               break;
            }
            default: break;
         }
         auto key = stack_key(Loc, desc->key_hash);
         const auto [entry, inserted] = attributes.emplace(key, SVG->ValueAnimations.size());

         if (inserted) {
            if (auto old = originals.find(key); old != originals.end()) {
               auto &value = SVG->ValueAnimations.emplace_back(std::move(previous[old->second]));
               value.animations.clear();
            }
            else SVG->ValueAnimations.push_back({ Loc.owner, desc->key_hash, anim->target_attrib,
               anim->read_base_value(**target, *desc, Loc, anim->target_attrib_orig), {} });
            SVG->ValueAnimations.back().location = Loc;
            SVG->ValueAnimations.back().desc = desc;
            SVG->ValueAnimations.back().tag = Loc.tag;
         }
         SVG->ValueAnimations[entry->second].animations.push_back(anim);
      };

      if (anim->location.owner and anim->location.kind != AnimTargetKind::VECTOR) {
         bind(anim->location);
         continue;
      }

      auto bind_vector = [&](OBJECTID Target, XTag *Tag) { bind({ .owner = Target, .key = {}, .tag = Tag }); };
      kt::ScopedObjectLock<Object> target(anim->target_vector, 1000);

      if (!target.granted()) continue;

      const auto target_desc = resolve_anim_attr(anim->tag, **target, anim->target_attrib);
      if (target_desc and (target_desc->codec IS AnimCodec::HREF)) {
         auto id = anim->target_vector;
         // An image ID names its reusable paint definition. The animated consumer is its rendered rectangle.
         if ((not SVG->LiveHrefs.contains(id)) and anim->tag and svg_tag_is(*anim->tag, SVF_image)) {
            if (auto rect = anim->tag->attrib("_id")) id = svtonum<OBJECTID>(*rect);
         }
         if (SVG->LiveHrefs.contains(id)) bind_vector(id, anim->tag);
         continue;
      }

      // Each href variant has its own viewport and base geometry.  Sample all variants before they can be shown.
      if (target_desc and (target_desc->hook IS apply_use_geometry)) {
         if (auto href = SVG->LiveHrefs.find(anim->target_vector); href != SVG->LiveHrefs.end()) {
            for (auto viewport : href->second.viewports) bind_vector(viewport, anim->tag);
            continue;
         }
      }

      if (target->classID() != CLASSID::VECTORGROUP) {
         bind_vector(anim->target_vector, anim->tag);
         continue;
      }

      // Attributes that a container does not render are applied to its children.
      switch (target_desc ? target_desc->propagate : AnimPropagate::CHILDREN) {
         case AnimPropagate::NONE:
         case AnimPropagate::LIVE_STYLE:
            bind_vector(anim->target_vector, anim->tag);
            break;

         case AnimPropagate::TEXT_CASCADE: {
            const auto property = animated_text_property(strhash(anim->target_attrib));
            if ((not property) or (not anim->tag)) break;
            auto visit = [&](auto &Visit, XTag &Tag) -> void {
               for (auto &child : Tag.Children) {
                  if (not child.isTag()) continue;
                  if (svg_tag_is(child, SVF_text)) {
                     if (auto id = child.attrib("_id")) {
                        const auto uid = svtonum<OBJECTID>(*id);
                        if (inherits_text_property(SVG, uid, anim->target_vector, property)) bind_vector(uid, &child);
                     }
                  }
                  else {
                     const auto kind = svg_tag_hash(child);
                     if ((kind IS SVF_g) or (kind IS SVF_a) or (kind IS SVF_svg) or (kind IS SVF_switch)) {
                        Visit(Visit, child);
                     }
                  }
               }
            };
            visit(visit, *anim->tag);
            break;
         }

         case AnimPropagate::CHILDREN:
            if (not anim->tag) break;
            for (auto &child : anim->tag->Children) {
               if (!child.isTag() or child.attrib(anim->target_attrib)) continue;
               if (auto id = child.attrib("_id")) bind_vector(svtonum<OBJECTID>(*id), &child);
            }
            break;
      }
   }

   // Definition scanners collect explicit targets separately from nested stop animations.
   for (auto &value : SVG->ValueAnimations) {
      if ((value.location.tag_hash IS kt::strhash("stop")) and (value.animations.size() > 1)) {
         std::ranges::stable_sort(value.animations, {}, &anim_value::source_tag_id);
      }
   }

   // Resolve ancestor paint before dependent animation endpoints, even if the child is first in the XML.
   auto rank = [SVG](const svgValueAnimation &Value) {
      if (Value.desc->codec != AnimCodec::PAINT) return 0;
      const auto property = paint_property(strhash(Value.desc->name));
      if (not property) return 0;
      int order = property IS SVF_color ? 1 : 2;
      auto node = SVG->LiveStyles.find(Value.target);
      while (node != SVG->LiveStyles.end()) {
         order += 2;
         node = SVG->LiveStyles.find(node->second.parent);
      }
      return order;
   };
   if (SVG->TrackStyles) std::stable_sort(SVG->ValueAnimations.begin(), SVG->ValueAnimations.end(),
      [&](const auto &Left, const auto &Right) { return rank(Left) < rank(Right); });

   // Definition fields run after the paint cascade, which may replace a gradient's underlying stop ramp.
   auto definitions = std::stable_partition(SVG->ValueAnimations.begin(), SVG->ValueAnimations.end(),
      [](const auto &Value) { return Value.desc->eval_order != AnimEvalOrder::DEFINITION; });

   // Mixed gradient lengths depend on the units selected for this frame.
   std::stable_partition(definitions, SVG->ValueAnimations.end(), [](const auto &Value) {
      return strhash(Value.desc->name) IS SVF_gradientUnits;
   });

   // Resolve viewport and font sizes before dependent text lengths, regardless of their order in the XML.
   auto after_viewports = std::stable_partition(SVG->ValueAnimations.begin(), SVG->ValueAnimations.end(),
      [](const auto &Value) { return Value.desc->eval_order IS AnimEvalOrder::VIEWPORT; });
   std::stable_partition(after_viewports, SVG->ValueAnimations.end(), [](const auto &Value) {
      return strhash(Value.desc->name) IS SVF_font_size;
   });
}

//********************************************************************************************************************
// Matrix storage belongs to the target vector.  Lock the owner before touching a cached matrix pointer.

static void reset_animation_matrices(extSVG *SVG)
{
   for (auto &[id, record] : SVG->Animatrix) {
      record.transforms.clear();
      record.motions.clear();
      kt::ScopedObjectLock<objVector> vector(id, 1000);
      if (not vector.granted()) continue;
      if (record.singular_base) {
         if (auto base = find_svg_transform_matrix(**vector, false)) {
            vec::ResetMatrix(base);
            vec::MultiplyMatrix(base, &*record.singular_base);
         }
         record.singular_base.reset();
      }
      for (auto matrix : { record.matrix, record.motion_matrix }) {
         if (not matrix) continue;
         vec::ResetMatrix(matrix);
         vec::FlushMatrix(matrix);
      }
   }
}

//********************************************************************************************************************
// Apply motions to one matrix at the end of the target's transform list.  A restart can change the order in
// which translations and rotations compose, even when the set of contributing animations stays the same.

static void apply_motion_animations(objVector &Vector, svgAnimState &State, double Time)
{
   if (std::ranges::none_of(State.motions, &anim_motion::contributes)) return;

   if (not State.motion_matrix) {
      if (Vector.newMatrix(&State.motion_matrix, true) != ERR::Okay) return;
      State.motion_matrix->Tag = MTAG_ANIMATE_MOTION;
   }

   if (State.motions.size() IS 1) {
      State.motions.front()->perform(Vector, *State.motion_matrix);
      return;
   }

   auto ordered = State.motions;
   std::ranges::stable_sort(ordered, {}, &anim_motion::start_time);

   // A frozen to-only motion needs the underlying position at its endpoint.  Defer it and higher layers while
   // sampling earlier times.  Include motions which have since ended or restarted, preserving document order
   // for tied starts at each sample.

   struct Pending { anim_motion *motion; double time; };
   std::vector<Pending> pending;
   pending.reserve(ordered.size());
   double time = Time;
   while (not ordered.empty()) {
      auto motion = ordered.back();
      ordered.pop_back();
      if (not motion->contributes()) continue;
      pending.push_back({ motion, time });
      if (not motion->effect_ended or not motion->to_only()) continue;
      const double endpoint = motion->start_time + motion->sampled_duration;
      if (endpoint >= time) continue;

      time = endpoint;
      ordered = State.motions;
      for (auto lower : ordered) lower->evaluate(time);
      std::ranges::stable_sort(ordered, {}, &anim_motion::start_time);
      ordered.erase(std::ranges::find(ordered, motion), ordered.end());
   }

   for (const auto &sample : pending | std::views::reverse) {
      if (sample.time != time) sample.motion->evaluate(sample.time);
      sample.motion->perform(Vector, *State.motion_matrix);
   }
   if (time != Time) {
      for (auto motion : State.motions) motion->evaluate(Time);
   }
}

//********************************************************************************************************************
// Returns true if the attribute is sampled as one or more independent numbers by anim_base::sample_scalar().

static bool scalar_attribute(const AnimAttrDesc &Attr)
{
   switch (Attr.codec) {
      case AnimCodec::NUMBER: case AnimCodec::INTEGER: case AnimCodec::INT64: case AnimCodec::LENGTH:
      case AnimCodec::ANGLE: case AnimCodec::NUMBER_OPT_PAIR: case AnimCodec::LENGTH_OPT_PAIR:
      case AnimCodec::LENGTH_PAIR: case AnimCodec::NUMBER_PAIR: case AnimCodec::INT_OPT_PAIR:
         return true;
      case AnimCodec::PAINT:  return strhash(Attr.name) IS SVF_stop_opacity;
      case AnimCodec::CUSTOM: return strhash(Attr.name) IS SVF_font_size;
      default: return false;
   }
}

//********************************************************************************************************************
// Returns true if an animation's value is computed from the underlying value, so the effects beneath it must be
// applied first.  This includes to-only animations and effects that add to an underlying number, path or matrix.

static bool needs_underlying(const anim_value &Anim, const AnimAttrDesc &Attr)
{
   if (Anim.non_interpolating) return false;
   const bool no_start = Anim.from.empty() and Anim.values.empty();
   if (scalar_attribute(Attr)) return no_start or (Anim.additive IS ADD::SUM);
   switch (Attr.codec) {
      case AnimCodec::PATH: case AnimCodec::POINTS: case AnimCodec::VIEWBOX: case AnimCodec::LENGTH_LIST:
      case AnimCodec::NUMBER_LIST:
         return no_start or (Anim.additive IS ADD::SUM);
      case AnimCodec::TRANSFORM:
         return adds_definition_transform(Anim) or (no_start and (not Anim.to.empty()));
      default: break;
   }
   return no_start and (not Anim.to.empty());
}

//********************************************************************************************************************
// Follow the underlying effects required by an animation.  Frozen to-only effects sample the lower layers at their
// endpoint; frozen additive numbers, paths and transforms continue to compose with the live underlying value.

static bool apply_value_animation(svgValueAnimation &Value, Object &Target, double Time)
{
   auto apply = [&](anim_value &Anim, bool Underlying) {
      std::string lower_value;
      auto &original = Underlying ? lower_value : Value.original;
      if (Underlying) {
         if (Value.desc->codec IS AnimCodec::PAINT) {
            original = resolved_paint(Anim.svg, Target.UID, paint_property(strhash(Value.desc->name)));
         }
         // Read the applied sample without an inherited fallback.  In particular, a fill opacity of 1 is explicit.
         else if (not read_generated_attr(Anim.svg, &Target, Value.location, *Value.desc, original)) {
            original = Value.original;
         }
      }
      std::swap(Anim.target_attrib_orig, original);
      const bool applied = Anim.set_value(Target, *Value.desc, Value.location);
      std::swap(Anim.target_attrib_orig, original);
      return applied;
   };

   // Descend until a replacement succeeds or the base is reached. Defer effects which need that underlying
   // result. A failed frozen effect may need to revisit lower effects at the requested time.
   struct Pending { size_t index; double time; };
   std::vector<Pending> pending;
   std::vector<anim_value *> ordered;
   const auto effects = order_value_effects(Value, ordered);
   size_t count = effects.size();
   double time = Time;
   bool applied = false;
   bool retimed = false;
   for (;;) {
      while (count) {
         auto &anim = *effects[--count];
         if (retimed) anim.evaluate(time);
         if (not anim.contributes()) continue;
         if (not needs_underlying(anim, *Value.desc)) {
            applied = apply(anim, false);
            if (applied) break;
            continue;
         }
         pending.push_back({ count, time });
         const bool to_only = anim.values.empty() and anim.from.empty() and not anim.to.empty();
         const bool live_base = (Value.desc->codec IS AnimCodec::PATH) or
            (Value.desc->codec IS AnimCodec::TRANSFORM) or scalar_attribute(*Value.desc);
         if (anim.effect_ended and (not live_base or to_only)) {
            time = anim.start_time + anim.sampled_duration;
            retimed = true;
         }
      }
      if (pending.empty()) break;
      const auto effect = pending.back();
      pending.pop_back();
      count = 0;
      if (apply(*effects[effect.index], applied)) applied = true;
      else if (time != effect.time) {
         count = effect.index;
         applied = false;
      }
      time = effect.time;
   }
   if (retimed) {
      for (auto anim : Value.animations) anim->evaluate(Time);
   }
   return applied;
}

//********************************************************************************************************************

static void apply_value_animations(extSVG *SVG, double Time)
{
   std::optional<svgState> state;
   std::vector<double> restored_list;
   bool refreshed_paints = false;
   for (auto &value : SVG->ValueAnimations) {
      if ((not refreshed_paints) and (value.desc->eval_order IS AnimEvalOrder::DEFINITION)) {
         refresh_animated_paints(SVG);
         refreshed_paints = true;
      }
      if (value.desc->eval_order IS AnimEvalOrder::CLASS) continue;

      const bool selected = std::ranges::any_of(value.animations, [](auto Anim) { return Anim->contributes(); });
      if (not selected and not value.applied) continue;

      kt::ScopedObjectLock<Object> target(value.target, 1000);
      if (not target.granted()) continue;

      const auto property = (value.desc->codec IS AnimCodec::PAINT) ? paint_property(strhash(value.desc->name)) : 0;
      std::map<uint32_t, std::string>::node_type previous;
      if (property) {
         auto it = SVG->LiveStyles.find(value.target);
         if (it IS SVG->LiveStyles.end()) continue;
         previous = it->second.animated.extract(property);
         value.original = resolved_paint(SVG, value.target, property);
      }
      const bool applied = selected and apply_value_animation(value, **target, Time);
      if (property) {
         auto &animated = SVG->LiveStyles.find(value.target)->second.animated;
         auto now = animated.find(property);
         if ((now IS animated.end()) ? bool(previous) : (not previous or (now->second != previous.mapped()))) {
            SVG->PaintsDirty = true;
         }
      }
      if ((not applied) and (not property)) {
         // Restore the base value, falling back to the static attribute parser if the codec cannot.
         const AnimSample restore { nullptr, value.original, restored_list };
         if (not apply_animation_sample(SVG, *target, value.location, *value.desc, restore)) {
            if (value.tag and value.location.kind IS AnimTargetKind::VECTOR) {
               if (not state) state.emplace(SVG);
               state->set_property((objVector *)*target, strhash(value.attribute), *value.tag, value.original);
            }
         }
      }
      value.applied = applied;
   }

   if (not refreshed_paints) refresh_animated_paints(SVG);
   apply_transition_stops(SVG);
}

//********************************************************************************************************************

static void apply_transform_animations(extSVG *SVG, double Time)
{
   for (auto &record : SVG->Animations) {
      if (auto motion = std::get_if<anim_motion>(&record)) {
         SVG->Animatrix[motion->target_vector].motions.push_back(motion);
      }
      else if (auto transform = std::get_if<anim_transform>(&record)) {
         if (transform->contributes()) transform->perform();
      }
   }

   // Apply transforms

   for (auto &record : SVG->Animatrix) {
      kt::ScopedObjectLock<objVector> vector(record.first, 1000);
      if (not vector.granted()) continue;

      auto &vt = record.second;
      if (not vt.motions.empty()) apply_motion_animations(**vector, vt, Time);
      if (vt.transforms.empty()) continue;

      // SVG rules state that only one transformation matrix is active at any time, irrespective of however many
      // <animateTransform> elements are active for a vector.  Multiple transformations are multiplicative by default.
      // If a transform is in REPLACE mode, all prior transforms are overwritten, INCLUDING the vector's 'transform'
      // attribute.

      if (not vt.matrix) {
         if (vector->newMatrix(&vt.matrix, false) != ERR::Okay) continue;
         vt.matrix->Tag = MTAG_ANIMATE_TRANSFORM;
      }

      // Replace mode is a little tricky if the vector has a transform attribute applied to it.  We want to
      // override the existing transform, but we could cause problems if we were to permanently destroy
      // that information.  The solution we're taking is to create an inversion of the transform declaration
      // in order to undo it.
      //
      // Tested in: w3-animate-elem-(24|81)-t.svg

      const bool replaces = std::ranges::any_of(vt.transforms, [](auto Anim) {
         return Anim->additive IS ADD::REPLACE;
      });
      auto m = replaces ? find_svg_transform_matrix(**vector, false) : nullptr;
      const double det = m ? m->ScaleX * m->ScaleY - m->ShearY * m->ShearX : 0;
      if (m and std::isnormal(det)) {
         const double d = 1.0 / det;
         vt.matrix->ScaleX = m->ScaleY * d;
         vt.matrix->ScaleY = m->ScaleX * d;
         vt.matrix->ShearY = -m->ShearY * d;
         vt.matrix->ShearX = -m->ShearX * d;
         vt.matrix->TranslateX = -m->TranslateX * vt.matrix->ScaleX - m->TranslateY * vt.matrix->ShearX;
         vt.matrix->TranslateY = -m->TranslateX * vt.matrix->ShearY - m->TranslateY * vt.matrix->ScaleY;
      }
      else {
         // A singular transform has no inverse. Suspend it for this sample and restore it before the next one.
         if (m) {
            vt.singular_base.emplace(*m);
            vec::ResetMatrix(m);
         }
         vec::ResetMatrix(vt.matrix);
      }

      // Apply the transforms in reverse.

      for (auto t = vt.transforms.rbegin(); t != vt.transforms.rend(); t++) {
         vt.matrix[0] *= t[0]->matrix;
         vec::FlushMatrix(vt.matrix);
         if (t[0]->additive IS ADD::REPLACE) break;
      }
   }
}

//********************************************************************************************************************

static void dispatch_frame_callback(extSVG *SVG)
{
   // Inline input from a frame callback can update the sample immediately. Suppress recursive notification.
   if (SVG->InFrameCallback) return;
   if (SVG->FrameCallback.stale()) {
      SVG->FrameCallback.unpin();
      SVG->FrameCallback.clear();
   }

   if (SVG->FrameCallback.defined()) {
      SVG->InFrameCallback = true;
      auto end_callback = kt::Defer([SVG] { SVG->InFrameCallback = false; });
      if (SVG->FrameCallback.isC()) {
         kt::SwitchContext context(SVG->FrameCallback.Context);
         auto routine = (void (*)(extSVG *, APTR))SVG->FrameCallback.Routine;
         routine(SVG, SVG->FrameCallback.Meta);
      }
      else if (SVG->FrameCallback.isScript()) {
         sc::Call(SVG->FrameCallback, std::to_array<ScriptArg>({ { "SVG", SVG, FD_OBJECTPTR } }));
      }
   }
}

//********************************************************************************************************************
// Render a frame at the given document time in seconds.

static void render_frame(extSVG *SVG, double Time)
{
   if (not SVG->Scene) return; // The target scene has been freed

   if (Time < SVG->LastAnimTime) {
      for (auto &record : SVG->Animations) {
         std::visit([SVG, Time](auto &Anim) {
            if (Anim.discard_events_after(Time)) SVG->AnimTimingDirty = true;
         }, record);
      }
   }

   SVG->LastAnimTime = Time;
   SVG->Scene->Time = Time;
   resolve_animations(SVG);

   reset_animation_matrices(SVG);
   for (auto &record : SVG->Animations) {
      std::visit([Time](auto &Anim) { Anim.evaluate(Time); }, record);
   }

   update_animated_classes(SVG);
   apply_value_animations(SVG, Time);
   apply_transform_animations(SVG, Time);

   if (SVG->IsEffect) {
      if (auto target = (objVector *)SVG->Target; target and target->Scene->SurfaceID) acDraw(target);
   }
   else if (SVG->Scene and SVG->Scene->SurfaceID and SVG->Scene->Viewport) SVG->Scene->Viewport->draw();

   dispatch_frame_callback(SVG);
}

//********************************************************************************************************************

static ERR animation_timer(extSVG *SVG, int64_t TimeElapsed, int64_t CurrentTime)
{
   svg_log log(__FUNCTION__);

   if (not SVG->has_playback()) {
      log.msg("All animations processed, timer suspended.");
      SVG->AnimationTimer = nullptr;
      return ERR::Terminate;
   }

   if (!SVG->AnimEpoch) SVG->AnimEpoch = CurrentTime;
   render_frame(SVG, SVG->anim_position(CurrentTime));

   return ERR::Okay;
}
