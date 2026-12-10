// Discrete SMIL animation of CompositeFX operators.

bool anim_composite::prepare(VSC Compliance, bool Blend)
{
   const auto read_op = [&](std::string_view Value) {
      return composite_modes::read_svg(trim_ws(Value), Compliance, Blend);
   };

   if (non_interpolating) {
      const auto op = read_op(to);
      if (not op) return false;
      samples.push_back(op);
      timing.clear();
   }
   else if (not values.empty()) {
      for (const auto &value : values) {
         const auto op = read_op(value);
         if (not op) return false;
         samples.push_back(op);
      }
   }
   else {
      const auto end = read_op(to);
      const auto start = read_op(from);
      if ((not end) or ((not from.empty()) and (not start))) return false;
      samples = { start, end };
   }

   return timing.empty() or ((timing.size() IS samples.size()) and (timing.front() IS 0.0));
}

std::optional<OP> anim_composite::sample() const
{
   if (not std::isfinite(seek)) return std::nullopt;
   if (not timing.empty()) {
      const auto next = std::upper_bound(timing.begin(), timing.end(), seek);
      if (next IS timing.begin()) return std::nullopt;
      return samples[size_t(next - timing.begin() - 1)];
   }
   const auto position = std::clamp(seek, 0.0, 1.0) * samples.size();
   return samples[std::min(size_t(position), samples.size() - 1)];
}

// Compose the active samples in document order and restore the base operator when the effect is removed.  An
// operator that conflicts with the current alpha policy can be skipped in favour of the next applicable value.

static void apply_composite_animations(extSVG *SVG)
{
   struct composite_state {
      OP base;
      std::vector<OP> values;
   };

   std::map<OBJECTID, composite_state> effects;
   for (auto &record : SVG->Animations) {
      auto anim = std::get_if<anim_composite>(&record);
      if (not anim) continue;

      const auto op = anim->contributes() ? anim->sample() : std::nullopt;
      if (op or anim->applied) {
         auto &state = effects.try_emplace(anim->target_vector, composite_state { anim->base, {} }).first->second;
         if (op) state.values.push_back(*op);
      }
      anim->applied = op.has_value();
   }

   for (auto &[target, state] : effects) {
      kt::ScopedObjectLock<objCompositeFX> effect(target, 1000);
      if ((not effect.granted()) or (effect->classID() != CLASSID::COMPOSITEFX)) continue;
      bool applied = false;
      for (auto value : state.values | std::views::reverse) {
         if (effect->setOperator(value) IS ERR::Okay) {
            applied = true;
            break;
         }
      }
      if (not applied) effect->setOperator(state.base);
   }
}
