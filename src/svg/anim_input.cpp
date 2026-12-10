//********************************************************************************************************************

static double animation_input_time(const extSVG *SVG)
{
   if (not SVG->AnimEpoch) return 0;
   const double time = std::max(0.0, SVG->anim_clock() - SVG->AnimEpoch);
   // A paused seek records the exact requested sample.  Clock subtraction can introduce rounding.
   if (SVG->PauseStart and (std::abs(time - SVG->LastAnimTime) < 1e-9)) return SVG->LastAnimTime;
   return time;
}

//********************************************************************************************************************

static std::vector<OBJECTID> animation_input_path(const extSVG *SVG, OBJECTID Target)
{
   std::vector<OBJECTID> path;
   if (not Target or not SVG->InputNodes.contains(Target)) return path;

   kt::ScopedObjectLock<objVector> vector(Target);
   if (not vector.granted()) return path;

   for (auto node = *vector; node; ) {
      path.push_back(node->UID);
      if (not node->Parent or (node->Parent->baseClassID() != CLASSID::VECTOR)) break;
      node = (objVector *)node->Parent;
   }
   return path;
}

//********************************************************************************************************************

static bool record_pointer_animation(extSVG *SVG, OBJECTID Source, ANIM_EVENT Kind, double Time)
{
   bool changed = false;
   const auto [first, last] = SVG->PointerEvents.equal_range(Source);
   for (auto it = first; it != last; ++it) {
      const auto &binding = it->second;
      if (binding.kind != Kind) continue;
      binding.timeline->record_event(Time, binding.offset, binding.begin);
      changed = true;
   }
   return changed;
}

//********************************************************************************************************************

static bool activate_animation_link(extSVG *SVG, const std::vector<OBJECTID> &Path, double Time)
{
   for (auto id : Path) {
      auto link = SVG->Links.find(id);
      if (link IS SVG->Links.end()) continue;
      if (not link->second.starts_with('#')) return false;
      auto name = std::string_view(link->second).substr(1);
      bool changed = false;
      for (auto &record : SVG->Animations) {
         std::visit([&](auto &Anim) {
            if (Anim.id IS name) {
               Anim.record_event(Time);
               changed = true;
            }
         }, record);
      }
      return changed;
   }
   return false;
}

//********************************************************************************************************************

static ERR animation_pointer_event(objVector *Vector, const InputEvent *Event, APTR)
{
   kt::ScopedObjectLock<extSVG> svg(CurrentContext()->UID);
   if (not svg.granted() or svg->terminating()) return ERR::Terminate;
   auto self = *svg;

   const auto time = animation_input_time(self);
   bool changed = false;
   if ((Event->Type IS JET::CROSSED_IN) or (Event->Type IS JET::CROSSED_OUT)) {
      // Vector sends the new leaf's entry and the old leaf's exit separately.  Process the entire transition once.
      auto &to = self->HoveredInputPath;
      if ((Event->Type IS JET::CROSSED_OUT) and (to.empty() or (to.front() != Vector->UID))) return ERR::Okay;
      const auto from = std::move(to);
      to = animation_input_path(self, Event->OverID);

      for (auto id : from) {
         if (std::ranges::find(to, id) IS to.end()) {
            changed |= record_pointer_animation(self, id, ANIM_EVENT::MOUSE_OUT, time);
         }
      }
      for (auto id : to) {
         if (std::ranges::find(from, id) IS from.end()) {
            changed |= record_pointer_animation(self, id, ANIM_EVENT::MOUSE_OVER, time);
         }
      }
   }
   else if ((Event->Type IS JET::LMB) and ((Event->Flags & JTYPE::REPEATED) IS JTYPE::NIL)) {
      const auto path = animation_input_path(self, Event->OverID);
      if (Event->Value) {
         self->PressedInputPath = path;
         for (auto id : path) changed |= record_pointer_animation(self, id, ANIM_EVENT::MOUSE_DOWN, time);
         changed |= activate_animation_link(self, path, time);
      }
      else {
         const auto pressed = std::move(self->PressedInputPath);
         self->PressedInputPath.clear();
         for (auto id : path) {
            changed |= record_pointer_animation(self, id, ANIM_EVENT::MOUSE_UP, time);
            if (std::ranges::find(pressed, id) != pressed.end()) {
               changed |= record_pointer_animation(self, id, ANIM_EVENT::CLICK, time);
            }
         }
      }
   }

   if (changed) {
      self->AnimTimingDirty = true;
      render_frame(self, time);
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR animation_key_event(const evKey *Event, APTR)
{
   auto self = (extSVG *)CurrentContext();
   if ((Event->Qualifiers & (KQ::PRESSED | KQ::REPEAT)) != KQ::PRESSED) return ERR::Okay;

   const auto [first, last] = self->AccessKeys.equal_range(Event->Unicode);
   if (first IS last) return ERR::Okay;

   const auto time = animation_input_time(self);
   for (auto it = first; it != last; ++it) {
      const auto &binding = it->second;
      binding.timeline->record_event(time, binding.offset, binding.begin);
   }
   self->AnimTimingDirty = true;
   render_frame(self, time);
   return ERR::Okay;
}

//********************************************************************************************************************

static void clear_animation_input(extSVG *SVG)
{
   kt::SwitchContext context(SVG);
   const auto callback = C_FUNCTION(animation_pointer_event);
   for (auto id : SVG->InputSubscriptions) {
      kt::ScopedObjectLock<objVector> vector(id);
      if (vector.granted() and not vector->terminating()) vector->subscribeInput(JTYPE::NIL, callback);
   }
   SVG->InputSubscriptions.clear();
   SVG->PointerEvents.clear();
   SVG->AccessKeys.clear();
   if (SVG->AccessKeyHandle) {
      gfx::UnsubscribeKeyboard(SVG->AccessKeyHandle);
      SVG->AccessKeyHandle = 0;
   }
}

//********************************************************************************************************************

static void prepare_animation_input(extSVG *SVG)
{
   if (not SVG->Scene or not SVG->Scene->SurfaceID) return;

   std::erase_if(SVG->InputNodes, [](const auto &Entry) {
      return CheckResourceExists(Entry.first) != ERR::True;
   });

   std::unordered_multimap<int, OBJECTID> instances;
   SVGStringLookupMap<std::vector<OBJECTID>> names;
   for (const auto &[id, node] : SVG->InputNodes) {
      if (node.source_tag) instances.emplace(node.source_tag, id);
      if (not node.id.empty()) names[node.id].push_back(id);
   }

   const auto bind = [&](anim_base &Anim, const anim_timeline::event_ref &Ref, bool Begin) {
      const svgEventBinding binding { &Anim, Ref.kind, Ref.offset, Begin };
      if (Ref.kind IS ANIM_EVENT::ACCESS_KEY) {
         SVG->AccessKeys.emplace(Ref.key, binding);
      }
      else if (not Ref.id.empty()) {
         if (auto target = SVG->AnimationTargets.find(Ref.id); (target != SVG->AnimationTargets.end()) and
             (target->second.kind IS AnimTargetKind::VECTOR) and SVG->InputNodes.contains(target->second.owner)) {
            SVG->PointerEvents.emplace(target->second.owner, binding);
         }
         else if (auto sources = names.find(Ref.id); sources != names.end()) {
            for (auto id : sources->second) SVG->PointerEvents.emplace(id, binding);
         }
      }
      else if (auto target = SVG->InputNodes.find(Anim.target_vector); target != SVG->InputNodes.end()) {
         if (target->second.source_tag) {
            const auto [first, last] = instances.equal_range(target->second.source_tag);
            for (auto it = first; it != last; ++it) SVG->PointerEvents.emplace(it->second, binding);
         }
         else SVG->PointerEvents.emplace(Anim.target_vector, binding);
      }
   };

   for (auto &record : SVG->Animations) {
      std::visit([&](auto &Anim) {
         for (const auto &ref : Anim.begin_events) bind(Anim, ref, true);
         for (const auto &ref : Anim.end_events) bind(Anim, ref, false);
      }, record);
   }

   kt::SwitchContext context(SVG);
   if (not SVG->AccessKeys.empty()) {
      auto callback = C_FUNCTION(animation_key_event);
      gfx::SubscribeKeyboard(SVG->Scene->SurfaceID, 0, KBF::DEFAULT | KBF::NO_REPEAT, &callback, &SVG->AccessKeyHandle);
   }

   // Hit eligible siblings can occlude an event target even when they have no animations of their own.
   if (not SVG->PointerEvents.empty() or not SVG->Links.empty()) {
      const auto callback = C_FUNCTION(animation_pointer_event);
      for (const auto &[id, node] : SVG->InputNodes) {
         kt::ScopedObjectLock<objVector> vector(id);
         if (not vector.granted() or (vector->Scene != SVG->Scene) or vector->terminating()) continue;
         if ((vector->classID() IS CLASSID::VECTORGROUP) or (vector->classID() IS CLASSID::VECTORVIEWPORT)) continue;
         if (vector->subscribeInput(JTYPE::BUTTON | JTYPE::CROSSING, callback) IS ERR::Okay) {
            SVG->InputSubscriptions.push_back(id);
         }
      }
   }
}
