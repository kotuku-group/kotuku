//********************************************************************************************************************
// Only rebuild timing when parsing or an event changes the instance lists.

static void resolve_animations(extSVG *SVG)
{
   if (not SVG->AnimTimingDirty and SVG->LastAnimTime <= SVG->AnimResolvedUntil) return;

   std::vector<anim_timeline *> timelines;
   for (auto &record : SVG->Animations) {
      std::visit([&timelines](auto &Anim) { timelines.push_back(&Anim); }, record);
   }

   SVG->AnimResolvedUntil = resolve_animation_times(timelines, SVG->LastAnimTime);
   SVG->AnimationDuration = 0;
   kt::Log log(__FUNCTION__);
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
// Finalise animation targets after parsing. Each animated attribute has one base value and an ordered list of
// effects, including group effects on children without client-defined attributes.

static void prepare_value_animations(extSVG *SVG)
{
   // Resolve forward references now that all renderable targets have been instantiated.
   SVG->Animations.remove_if([SVG](auto &Record) {
      return std::visit([SVG](auto &Anim) {
         if (Anim.target_vector) return false;
         OBJECTPTR target;
         if (Anim.target_ref.empty() or (SVG->Scene->findDef(Anim.target_ref, &target) != ERR::Okay)) return true;
         Anim.target_vector = target->UID;
         Anim.target_ref.clear();
         return false;
      }, Record);
   });

   auto previous = std::move(SVG->ValueAnimations);
   SVG->ValueAnimations.clear();
   using key_type = std::pair<OBJECTID, uint32_t>;
   std::map<key_type, size_t> attributes, originals;

   for (size_t i=0; i < previous.size(); i++) originals.emplace(key_type(previous[i].target, previous[i].field), i);

   for (auto &record : SVG->Animations) {
      auto anim = std::get_if<anim_value>(&record);
      if (!anim) continue;
      auto bind = [&](OBJECTID Target, XTag *Tag) {
         kt::ScopedObjectLock<objVector> vector(Target, 1000);
         if (!vector.granted()) return;
         auto desc = resolve_anim_attr(Tag, **vector, anim->target_attrib);
         if (not desc) return;
         switch (desc->codec) {
            case AnimCodec::POINTS: case AnimCodec::VIEWBOX: case AnimCodec::NUMBER_LIST:
               if (not anim->prepare_list(strhash(desc->name))) return;
               break;
            case AnimCodec::LENGTH_LIST: {
               auto text = (vector->classID() IS CLASSID::VECTORTEXT) ? (objVectorText *)*vector : nullptr;
               if (not anim->prepare_list(strhash(desc->name), text)) return;
               break;
            }
            default: break;
         }
         auto key = std::make_pair(Target, desc->key_hash);
         const auto [entry, inserted] = attributes.emplace(key, SVG->ValueAnimations.size());

         if (inserted) {
            if (auto old = originals.find(key); old != originals.end()) {
               auto &value = SVG->ValueAnimations.emplace_back(std::move(previous[old->second]));
               value.animations.clear();
            }
            else SVG->ValueAnimations.push_back({ Target, desc->key_hash, anim->target_attrib,
               anim->read_base_value(**vector, *desc, Tag, anim->target_attrib_orig), {} });
            SVG->ValueAnimations.back().desc = desc;
            SVG->ValueAnimations.back().tag = Tag;
         }
         SVG->ValueAnimations[entry->second].animations.push_back(anim);
      };

      kt::ScopedObjectLock<objVector> target(anim->target_vector, 1000);

      if (!target.granted()) continue;

      const auto target_desc = resolve_anim_attr(anim->tag, **target, anim->target_attrib);
      if (target_desc and (target_desc->codec IS AnimCodec::HREF)) {
         auto id = anim->target_vector;
         // An image ID names its reusable paint definition. The animated consumer is its rendered rectangle.
         if ((not SVG->LiveHrefs.contains(id)) and anim->tag and svg_tag_is(*anim->tag, SVF_image)) {
            if (auto rect = anim->tag->attrib("_id")) id = svtonum<OBJECTID>(*rect);
         }
         if (SVG->LiveHrefs.contains(id)) bind(id, anim->tag);
         continue;
      }

      // Each href variant has its own viewport and base geometry.  Sample all variants before they can be shown.
      if (target_desc and (target_desc->hook IS apply_use_geometry)) {
         if (auto href = SVG->LiveHrefs.find(anim->target_vector); href != SVG->LiveHrefs.end()) {
            for (auto viewport : href->second.viewports) bind(viewport, anim->tag);
            continue;
         }
      }

      if (target->classID() != CLASSID::VECTORGROUP) {
         bind(anim->target_vector, anim->tag);
         continue;
      }

      // Attributes that a container does not render are applied to its children.
      switch (target_desc ? target_desc->propagate : AnimPropagate::CHILDREN) {
         case AnimPropagate::NONE:
         case AnimPropagate::LIVE_STYLE:
            bind(anim->target_vector, anim->tag);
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
                        if (inherits_text_property(SVG, uid, anim->target_vector, property)) bind(uid, &child);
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
               if (auto id = child.attrib("_id")) bind(svtonum<OBJECTID>(*id), &child);
            }
            break;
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

   // Text percentages depend on viewport geometry, even when the text animation appears first in the XML.
   std::stable_partition(SVG->ValueAnimations.begin(), SVG->ValueAnimations.end(), [](const auto &Value) {
      return Value.desc->eval_order IS AnimEvalOrder::VIEWPORT;
   });
}

//********************************************************************************************************************
// Matrix storage belongs to the target vector.  Lock the owner before touching a cached matrix pointer.

static void reset_animation_matrices(extSVG *SVG)
{
   for (auto &[id, record] : SVG->Animatrix) {
      record.transforms.clear();
      kt::ScopedObjectLock<objVector> vector(id, 1000);
      if (vector.granted() and record.matrix) {
         vec::ResetMatrix(record.matrix);
         vec::FlushMatrix(record.matrix);
      }
   }

   for (auto &record : SVG->Animations) {
      if (auto motion = std::get_if<anim_motion>(&record); motion and motion->matrix) {
         kt::ScopedObjectLock<objVector> vector(motion->target_vector, 1000);
         if (vector.granted()) {
            vec::ResetMatrix(motion->matrix);
            vec::FlushMatrix(motion->matrix);
         }
      }
   }
}

//********************************************************************************************************************
// Returns true if an animation's value is computed from the underlying value, so the effects beneath it must be
// applied first.  This is the case for to-only animations, and for path animations that are by-only or additive.

static bool needs_underlying(const anim_value &Anim, const AnimAttrDesc &Attr)
{
   if (Anim.non_interpolating) return false;
   const bool no_start = Anim.from.empty() and Anim.values.empty();
   switch (Attr.codec) {
      case AnimCodec::PATH: case AnimCodec::POINTS: case AnimCodec::VIEWBOX: case AnimCodec::LENGTH_LIST:
      case AnimCodec::NUMBER_LIST:
         return no_start or (Anim.additive IS ADD::SUM);
      default: break;
   }
   return no_start and (not Anim.to.empty());
}

//********************************************************************************************************************
// Follow the underlying effects required by an animation.  Frozen to-only effects sample the lower layers at their
// endpoint; frozen additive paths retain their offset while the underlying path continues to animate.

static bool apply_value_animation(svgValueAnimation &Value, objVector &Vector, double Time)
{
   auto apply = [&](anim_value &Anim, bool Underlying) {
      std::string lower_value;
      auto &original = Underlying ? lower_value : Value.original;
      if (Underlying) {
         if (Value.desc->codec IS AnimCodec::PAINT) {
            original = resolved_paint(Anim.svg, Vector.UID, paint_property(strhash(Value.desc->name)));
         }
         else original = Anim.read_base_value(Vector, *Value.desc, Value.tag, Value.original);
      }
      std::swap(Anim.target_attrib_orig, original);
      const bool applied = Anim.set_value(Vector, *Value.desc, Value.tag);
      std::swap(Anim.target_attrib_orig, original);
      return applied;
   };

   // Descend until a replacement succeeds or the base is reached. Defer effects which need that underlying
   // result. A failed frozen effect may need to revisit lower effects at the requested time.
   struct Pending { size_t index; double time; };
   std::vector<Pending> pending;
   size_t count = Value.animations.size();
   double time = Time;
   bool applied = false;
   bool retimed = false;
   for (;;) {
      while (count) {
         auto &anim = *Value.animations[--count];
         if (retimed) anim.evaluate(time);
         if (not anim.contributes()) continue;
         if (not needs_underlying(anim, *Value.desc)) {
            applied = apply(anim, false);
            if (applied) break;
            continue;
         }
         pending.push_back({ count, time });
         const bool to_only = anim.values.empty() and anim.from.empty() and not anim.to.empty();
         if (anim.effect_ended and ((Value.desc->codec != AnimCodec::PATH) or to_only)) {
            time = anim.start_time + anim.sampled_duration;
            retimed = true;
         }
      }
      if (pending.empty()) break;
      const auto effect = pending.back();
      pending.pop_back();
      count = 0;
      if (apply(*Value.animations[effect.index], applied)) applied = true;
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
// Each supported definition has one animated field. Compose samples in document order before changing the
// live field, so a held sample does not repeatedly invalidate a shared gradient, clip or filter graph.

static void apply_definition_animations(extSVG *SVG)
{
   std::map<OBJECTID, definition_sample> fields;
   for (auto &record : SVG->Animations) {
      auto anim = std::get_if<anim_definition>(&record);
      if (not anim) continue;
      const bool active = anim->contributes();
      if (active or anim->applied) {
         auto &value = fields.try_emplace(anim->target_vector, anim->base).first->second;
         if (active) {
            const auto &sample = anim->samples[anim->discrete_index(anim->samples.size())];
            if (not std::holds_alternative<std::monostate>(sample)) value = sample;
         }
      }
      anim->applied = active;
   }

   for (auto &[id, value] : fields) {
      kt::ScopedObjectLock<Object> target(id, 1000);
      if (not target.granted()) continue;
      if (auto spread = std::get_if<VSPREAD>(&value)) {
         auto gradient = (objGradient *)*target;
         if (gradient->SpreadMethod != *spread) gradient->setSpreadMethod(*spread);
      }
      else if (auto units = std::get_if<VUNIT>(&value)) {
         auto clip = (objVectorClip *)*target;
         if (clip->Units != *units) {
            clip->setUnits(*units);
            // Import gives bounding-box clips a unit viewBox. Drawing one also moves its viewport to the
            // consumer's bounds. Restore the SVG viewport defaults when switching coordinate systems.
            const bool bounding = *units IS VUNIT::BOUNDING_BOX;
            clip->Viewport->setViewWidth(bounding ? 1.0 : 0.0);
            clip->Viewport->setViewHeight(bounding ? 1.0 : 0.0);
            if (not bounding) {
               clip->Viewport->setX(0);
               clip->Viewport->setY(0);
            }
         }
      }
      else {
         auto effect = (objFilterEffect *)*target;
         if (auto source = std::get_if<VSF>(&value)) {
            if (effect->Input) effect->setInput(nullptr);
            if (effect->SourceType != *source) effect->setSourceType(*source);
         }
         else if (auto reference = std::get_if<OBJECTID>(&value)) {
            kt::ScopedObjectLock<objFilterEffect> input(*reference, 1000);
            if (input.granted() and ((effect->Input != *input) or (effect->SourceType != VSF::REFERENCE))) {
               effect->setInput(*input);
            }
         }
      }
   }
}

//********************************************************************************************************************
// Render a frame at the given document time in seconds, relative to AnimEpoch.

static void render_frame(extSVG *SVG, double Time)
{
   if (Time < SVG->LastAnimTime) {
      for (auto &record : SVG->Animations) {
         std::visit([SVG, Time](auto &Anim) {
            if (Anim.discard_events_after(Time)) SVG->AnimTimingDirty = true;
         }, record);
      }
   }

   SVG->LastAnimTime = Time;
   resolve_animations(SVG);

   reset_animation_matrices(SVG);
   for (auto &record : SVG->Animations) {
      std::visit([Time](auto &Anim) { Anim.evaluate(Time); }, record);
   }

   update_animated_classes(SVG);
   svgState state(SVG);
   for (auto &value : SVG->ValueAnimations) {
      if (value.desc->eval_order IS AnimEvalOrder::CLASS) continue;
      anim_value *selected = nullptr;
      for (auto anim : value.animations) {
         if (anim->contributes()) selected = anim;
      }

      if (!selected and !value.applied) continue;

      kt::ScopedObjectLock<objVector> vector(value.target, 1000);

      if (!vector.granted()) continue;

      const auto property = (value.desc->codec IS AnimCodec::PAINT) ? paint_property(strhash(value.desc->name)) : 0;
      std::map<uint32_t, std::string>::node_type previous;
      if (property) {
         auto it = SVG->LiveStyles.find(value.target);
         if (it IS SVG->LiveStyles.end()) continue;
         previous = it->second.animated.extract(property);
         value.original = resolved_paint(SVG, value.target, property);
      }
      const bool applied = selected and apply_value_animation(value, **vector, Time);
      if (property) {
         auto &animated = SVG->LiveStyles.find(value.target)->second.animated;
         auto now = animated.find(property);
         if ((now IS animated.end()) ? bool(previous) : (not previous or (now->second != previous.mapped()))) {
            SVG->PaintsDirty = true;
         }
      }
      if ((not applied) and (not property)) {
         // Restore the base value, falling back to the static attribute parser if the codec cannot.
         const AnimSample restore { nullptr, value.original };
         if (not apply_generated_attr(SVG, *vector, anim_target(**vector, value.tag), *value.desc, restore)) {
            if (value.tag) state.set_property(*vector, strhash(value.attribute), *value.tag, value.original);
         }
      }
      value.applied = applied;
   }

   refresh_animated_paints(SVG);
   apply_definition_animations(SVG);
   apply_light_animations(SVG);

   for (auto &record : SVG->Animations) {
      if (auto motion = std::get_if<anim_motion>(&record)) {
         if (motion->contributes()) motion->perform();
      }
      else if (auto transform = std::get_if<anim_transform>(&record)) {
         if (transform->contributes()) transform->perform();
      }
   }

   // Apply transforms

   for (auto &record : SVG->Animatrix) {
      kt::ScopedObjectLock<objVector> vector(record.first, 1000);
      if (!vector.granted() or record.second.transforms.empty()) continue;

      auto &vt = record.second;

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

      VectorMatrix *m = nullptr;
      if (vt.transforms.front()->additive IS ADD::REPLACE) {
         for (vector->getMatrices(m); (m); m=m->Next) {
            if ((unsigned int)m->Tag IS MTAG_SVG_TRANSFORM) {
               double d = 1.0 / (m->ScaleX * m->ScaleY - m->ShearY * m->ShearX);

               double t0 = m->ScaleY * d;
               vt.matrix->ScaleY = m->ScaleX * d;
               vt.matrix->ShearY = -m->ShearY * d;
               vt.matrix->ShearX = -m->ShearX * d;

               double t4 = -m->TranslateX * t0 - m->TranslateY * vt.matrix->ShearX;
               vt.matrix->TranslateY = -m->TranslateX * vt.matrix->ShearY - m->TranslateY * vt.matrix->ScaleY;

               vt.matrix->ScaleX = t0;
               vt.matrix->TranslateX = t4;
               break;
            }
         }
      }

      if (!m) vec::ResetMatrix(vt.matrix);

      // Apply the transforms in reverse.

      for (auto t = vt.transforms.rbegin(); t != vt.transforms.rend(); t++) {
         vt.matrix[0] *= t[0]->matrix;
         vec::FlushMatrix(vt.matrix);
         if (t[0]->additive IS ADD::REPLACE) break;
      }
   }

   SVG->Scene->Viewport->draw();

   if (SVG->FrameCallback.stale()) {
      SVG->FrameCallback.unpin();
      SVG->FrameCallback.clear();
   }

   if (SVG->FrameCallback.defined()) {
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

static ERR animation_timer(extSVG *SVG, int64_t TimeElapsed, int64_t CurrentTime)
{
   kt::Log log(__FUNCTION__);

   if (SVG->Animations.empty()) {
      log.msg("All animations processed, timer suspended.");
      SVG->AnimationTimer = nullptr;
      if (SVG->Scene) UnsubscribeAction(SVG->Scene, AC::Free);
      return ERR::Terminate;
   }

   const double current_time = (double(CurrentTime) / 1000000.0) - SVG->PausedTime;
   if (!SVG->AnimEpoch) SVG->AnimEpoch = current_time;
   render_frame(SVG, current_time - SVG->AnimEpoch);

   return ERR::Okay;
}
