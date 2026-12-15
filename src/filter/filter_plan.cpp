// Construction and validation of the draw plan.

//********************************************************************************************************************
// Reports why the authored effect order is invalid, distinguishing a dependency cycle from a producer that merely
// follows its consumer.  Any cycle includes a forward edge, so this walk is only needed when a forward reference has
// been found, and successful draws do not need a second graph pass.

static ERR diagnose_filter_order(const filter_plan &Plan, const extFilterEffect *Consumer, const filter_input &Forward)
{
   enum class visit { UNSEEN, ACTIVE, DONE };
   struct frame {
      const filter_step *Step;
      size_t NextInput = 0;
   };

   const auto first = Plan.Steps.data();
   std::vector<visit> visited(Plan.Steps.size(), visit::UNSEEN);
   std::vector<frame> stack;
   for (const auto &step : Plan.Steps) {
      if (visited[&step - first] != visit::UNSEEN) continue;
      visited[&step - first] = visit::ACTIVE;
      stack.push_back({ &step });

      while (not stack.empty()) {
         auto &current = stack.back();
         if (current.NextInput IS current.Step->Inputs.size()) {
            visited[current.Step - first] = visit::DONE;
            stack.pop_back();
            continue;
         }

         const auto &input = current.Step->Inputs[current.NextInput++];
         if (not input.Producer) continue;
         auto &state = visited[input.Producer - first];

         if (state IS visit::ACTIVE) {
            return filter_input_error(current.Step->Effect, input.Role, input.Slot, ERR::Recursion,
               "dependency cycle", input.Producer->Effect->UID);
         }

         if (state IS visit::UNSEEN) {
            state = visit::ACTIVE;
            stack.push_back({ input.Producer });
         }
      }
   }

   return filter_input_error(Consumer, Forward.Role, Forward.Slot, ERR::InvalidValue,
      "producer must precede its consumer", Forward.Producer->Effect->UID);
}

//********************************************************************************************************************
// Resolves the frame that each FeedbackFX retains at the end of the draw.  The capture is not an input of the
// FeedbackFX step, so it can name a later effect without forming a cycle in the single-frame graph.  It holds a
// consumer count on its source until commit_filter_feedback() runs, or until an aborted draw releases every step.
//
// Commit happens after the final result has been resolved, which adapts a scaled final step to the composition grid.
// A final step can only be captured on the composition grid for this reason.

static ERR plan_feedback_captures(filter_plan &Plan, const filter_positions &Positions)
{
   kt::Log log("FilterPlan");

   for (auto &step : Plan.Steps) {
      const auto effect = step.Effect;
      if (effect->classID() != CLASSID::FEEDBACKFX) continue;

      objFilterEffect *source_effect;
      bool paused;
      feedbackfx_capture_settings(effect, source_effect, paused);

      auto source = Plan.Final;
      if (source_effect) {
         if (source_effect IS effect) {
            log.warning("%s #%d FeedbackSource: self-reference.", effect->className(), effect->UID);
            return ERR::Recursion;
         }

         const auto position = Positions.find(source_effect);
         if ((position IS Positions.end()) or (source_effect->Owner != effect->Filter) or
             source_effect->collecting()) {
            log.warning("%s #%d FeedbackSource: reference must name a live sibling (producer #%d).",
               effect->className(), effect->UID, source_effect->UID);
            return ERR::InvalidValue;
         }
         source = &Plan.Steps[position->second];
      }

      if ((source->Format != step.Format) or (source->Scale != step.Scale) or
          ((source IS Plan.Final) and (source->Scale != 1.0))) {
         log.warning("%s #%d FeedbackSource: effect #%d does not match the format and resolution of the frame.",
            effect->className(), effect->UID, source->Effect->UID);
         return ERR::NoSupport;
      }

      if (paused) continue;
      Plan.FeedbackCaptures.push_back({ &step, source });
      source->Consumers++;
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Validates the filter's effects and builds the draw plan.  The first pass checks each effect, sizes the input
// array and enforces the resource limits.  The second pass resolves every input binding, counts consumers for
// producers and standard sources, and detects references that do not precede their consumer.
//
// Scene composition requires an RGBA8 final result.  Set SceneOutput to false to permit a numerical final step, as
// for an off-scene draw.

ERR prepare_filter_plan(extVectorFilter *Filter, filter_plan &Plan, bool SceneOutput)
{
   kt::Log log(__FUNCTION__);

   const auto &effects = Filter->Effects;
   if (effects.size() > MAX_FILTER_EFFECTS) return log.warning(ERR::ArrayFull);
   filter_positions positions;
   positions.reserve(effects.size());
   Plan.Steps.reserve(effects.size());
   size_t input_count = 0;

   for (size_t i = 0; i < effects.size(); i++) {
      auto effect = effects[i];
      if ((effect->Filter != Filter) or (effect->Owner != Filter) or effect->collecting() or
          (not effect->initialised())) {
         log.warning("%s #%d is not an initialised, live child of filter #%d.", effect->className(), effect->UID,
            Filter->UID);
         return ERR::InvalidState;
      }

      // Effects without an SVG equivalent are rejected by strict scenes.

      const auto class_id = effect->classID();
      if (((class_id IS CLASSID::FEEDBACKFX) or (class_id IS CLASSID::ISOLINEFX) or
           (class_id IS CLASSID::GRADEFX) or (class_id IS CLASSID::SLOPEBLURFX)) and Filter->Scene and
          (Filter->Scene->Compliance != VSC::NONE)) {
         log.warning("%s #%d requires scene Compliance NONE.", effect->className(), effect->UID);
         return ERR::NoSupport;
      }

      if (effect->ResolutionScale != 1.0) {
         if (Filter->Scene and (Filter->Scene->Compliance != VSC::NONE)) {
            log.warning("%s #%d requires scene Compliance NONE for ResolutionScale.", effect->className(),
               effect->UID);
            return ERR::NoSupport;
         }
         Plan.Scaled = true;
      }

      const auto prev = i ? effects[i - 1] : nullptr;
      const auto next = (i + 1 < effects.size()) ? effects[i + 1] : nullptr;
      if ((effect->Prev != prev) or (effect->Next != next)) {
         log.warning("%s #%d has an invalid %s link.", effect->className(), effect->UID,
            (effect->Prev != prev) ? "Prev" : "Next");
         return ERR::InvalidState;
      }

      positions.emplace(effect, i);
      auto operation = describe_filter_operation(effect);
      if (operation.NormalMap) {
         // Intermediate maps feed lighting and displacement in image axes.  Only export uses the application setting.
         if (next) operation.NormalOutput = NMC::Y_DOWN;
         else if (operation.NormalOutput IS NMC::AUTO) operation.NormalOutput = gfx::NormalConvention(NMC::NIL);
      }
      const auto extension = effect->FilterExtension;
      auto format = extension ? extension->Format : operation.Format;

      if (operation.InputFormat) {
         // A valid producer precedes its consumer, so its format is already known.  An invalid reference keeps the
         // RGBA8 default.  Keep explicit format restrictions for the binding check below.

         auto input_format = filter_surface_format::RGBA8;
         if (effect->SourceType IS VSF::REFERENCE) {
            if (auto producer = positions.find(effect->Input); (producer != positions.end()) and
                (producer->second < i)) {
               input_format = Plan.Steps[producer->second].Format;
            }
         }

         if ((operation.Primary IS filter_input_kind::IMAGE) or
             supports_filter_input(input_format, { .Kind = operation.Primary })) {
            format = input_format;
            operation.Primary = filter_input_kind_of(format);
         }
      }

      if ((effect->classID() IS CLASSID::TRANSFORMFX) and Filter->Scene and (Filter->Scene->Compliance != VSC::NONE) and
          ((format != filter_surface_format::RGBA8) or (not transformfx_svg_compatible(effect)))) {
         log.warning("%s #%d requires scene Compliance NONE for extended transforms.", effect->className(),
            effect->UID);
         return ERR::NoSupport;
      }

      Plan.Steps.push_back({ .Effect = effect, .Operation = operation, .Inputs = {}, .Format = format,
         .Scale = effect->ResolutionScale, .ScaleFilter = effect->ScaleFilter });
      if ((format != filter_surface_format::RGBA8) and
          (CheckAction(effect, AC::Draw) != ERR::True)) {
         log.warning("Numerical filter effect #%d requires a Draw action.", effect->UID);
         return ERR::NoSupport;
      }

      size_t count = 0;
      switch (operation.Inputs) {
         case filter_inputs::GENERATOR: break;
         case filter_inputs::SINGLE: count = 1; break;
         case filter_inputs::DUAL: count = 2; break;
         case filter_inputs::MERGE: count = mergefx_layer_count(effect); break;
         case filter_inputs::SCATTER: count = scatterfx_particle_count(effect); break;
      }

      if (count > MAX_FILTER_INPUTS - input_count) return log.warning(ERR::ArrayFull);

      input_count += count;

      if (extension) {
         if (extension->Inputs.size() > MAX_FILTER_INPUTS - input_count) return log.warning(ERR::ArrayFull);
         input_count += extension->Inputs.size();
         const auto map_count = size_t(std::ranges::distance(planned_filter_params(effect, format)));
         if (map_count > MAX_FILTER_INPUTS - input_count) return log.warning(ERR::ArrayFull);
         input_count += map_count;

         for (const auto &slot : extension->Curves) {
            const auto curve = slot.Get(effect);
            if (not curve) continue;
            if ((Filter->Scene and (Filter->Scene->Compliance != VSC::NONE)) or
                (extension->CurvesAllowed and (not extension->CurvesAllowed(effect)))) {
               log.warning("%s #%d %s requires Compliance NONE.", effect->className(), effect->UID, slot.Name);
               return ERR::NoSupport;
            }
            if (auto owner = curve_filter(curve); owner and (owner != Filter)) return ERR::InvalidValue;
            if (extension->CurveActive and (not extension->CurveActive(effect, slot.CurveSlotID))) continue;
            if (curve->MapBindings.size() > MAX_FILTER_INPUTS - input_count) return log.warning(ERR::ArrayFull);
            input_count += curve->MapBindings.size();
         }
      }
   }

   Plan.Inputs.reserve(input_count);
   Plan.Final = &Plan.Steps.back();
   if (SceneOutput and (Plan.Final->Format != filter_surface_format::RGBA8)) {
      log.warning("Final filter effect #%d produces a numerical result; an RGBA8 image is required.",
         Plan.Final->Effect->UID);
      return ERR::NoSupport;
   }

   const extFilterEffect *forward_consumer = nullptr;
   const filter_input *forward_input = nullptr;

   for (size_t i = 0; i < Plan.Steps.size(); i++) {
      auto &step = Plan.Steps[i];
      auto effect = step.Effect;
      const auto &operation = step.Operation;
      const size_t first = Plan.Inputs.size();

      auto add_input = [&](VSF Type, objFilterEffect *Reference, filter_input_role Role, size_t Slot = 0,
                           const filter_input_contract &Contract = {}) -> ERR {
         if ((Role != filter_input_role::PARAMETER) and (Role != filter_input_role::CURVE_PARAM) and
             (Contract.Kind != filter_input_kind::IMAGE) and
             (Contract.Kind != filter_input_kind::ANY) and
             ((not std::isfinite(Contract.Fallback[0])) or (not std::isfinite(Contract.Fallback[1])))) {
            const bool permitted = Contract.InvalidFallback and
               (Contract.Interpolation IS filter_interpolation::NEAREST);
            if (not permitted) return filter_input_error(effect, Role, Slot, ERR::InvalidValue, "non-finite fallback");
         }

         filter_step *producer = nullptr;

         switch (Type) {
            case VSF::REFERENCE: {
               if (auto error = check_filter_reference(effect, Reference, Role, Slot, &positions);
                   error != ERR::Okay) {
                  return error;
               }
               producer = &Plan.Steps[positions.find(Reference)->second];
               producer->Consumers++;
               break;
            }
            case VSF::ALPHA: {
               // SourceAlpha derives from the shared capture once, regardless of how many effects use its alpha.
               auto &alpha = Plan.standard_source(Type);
               if (not alpha.Consumers) Plan.standard_source(VSF::GRAPHIC).Consumers++;
               alpha.Consumers++;
               break;
            }
            case VSF::GRAPHIC:
            case VSF::BKGD:
            case VSF::BKGD_ALPHA:
               Plan.standard_source(Type).Consumers++;
               break;
            case VSF::NONE:
               if (Contract.Optional or (Role IS filter_input_role::MERGE)) break;
               return filter_input_error(effect, Role, Slot, ERR::FieldNotSet, "input is required");
            default: {
               char reason[64];
               std::snprintf(reason, sizeof(reason), "unsupported source kind %d", int(Type));
               return filter_input_error(effect, Role, Slot, ERR::NoSupport, reason);
            }
         }

         if ((Type != VSF::NONE) and
             (not supports_filter_input(producer ? producer->Format : filter_surface_format::RGBA8, Contract))) {
            return filter_input_error(effect, Role, Slot, ERR::NoSupport, "incompatible producer format",
               Reference ? Reference->UID : 0);
         }

         const auto &input = Plan.Inputs.emplace_back(Type, Role, Slot, producer, Contract);
         if (producer and (producer > &step) and (not forward_input)) {
            forward_consumer = effect;
            forward_input = &input;
         }

         return ERR::Okay;
      };

      switch (operation.Inputs) {
         case filter_inputs::GENERATOR:
            break;

         case filter_inputs::DUAL:
         case filter_inputs::SINGLE:
            if (auto error = add_input(effect->SourceType, effect->Input, filter_input_role::INPUT, 0,
                { .Kind = operation.Primary, .ContributesRegion = operation.InputRegion,
                  .Optional = operation.PrimaryOptional, .NativeOnly = operation.PrimaryNativeOnly });
                error != ERR::Okay) {
               return error;
            }

            if (operation.Inputs IS filter_inputs::DUAL) {
               if (auto error = add_input(effect->MixType, effect->Mix, filter_input_role::MIX, 0,
                   { .Kind = operation.Secondary, .Optional = operation.SecondaryOptional }); error != ERR::Okay) {
                  return error;
               }
            }
            break;

         case filter_inputs::MERGE: {
            const size_t count = mergefx_layer_count(effect);
            for (size_t j = 0; j < count; j++) {
               VSF source;
               objFilterEffect *producer;
               mergefx_layer_input(effect, j, source, producer);
               if (auto error = add_input(source, producer, filter_input_role::MERGE, j); error != ERR::Okay) {
                  return error;
               }
            }
            break;
         }

         case filter_inputs::SCATTER: {
            // Dormant entries are planned as unset inputs, so that they consume no bindings or surfaces.
            const size_t count = scatterfx_particle_count(effect);
            for (size_t j = 0; j < count; j++) {
               VSF source;
               objFilterEffect *producer;
               filter_input_contract contract;
               scatterfx_particle_input(effect, j, source, producer, contract);
               if (auto error = add_input(source, producer, filter_input_role::PARTICLE, j, contract);
                   error != ERR::Okay) return error;
            }
            break;
         }
      }

      if (auto extension = effect->FilterExtension; extension) {
         for (const auto &binding : planned_filter_params(effect, step.Format)) {
            const auto id = binding.Desc->ParamID;
            auto contract = filter_param_contract(binding);
            if (extension->ParamSampling) extension->ParamSampling(effect, id, contract.Sampling);

            if (auto error = add_input(binding.Source, binding.Reference, filter_input_role::PARAMETER, id, contract);
                error != ERR::Okay) return error;
         }

         // Curve parameter maps precede the named inputs, which planned_named_input() expects at the end.

         for (const auto &slot : extension->Curves) {
            const auto curve = filter_effect_curve(effect, slot.CurveSlotID);
            if (not curve) continue;
            for (size_t map = 0; map < curve->MapBindings.size(); map++) {
               const auto &binding = curve->MapBindings[map].Binding;
               if (auto error = add_input(binding.Source, binding.Reference, filter_input_role::CURVE_PARAM,
                   encode_curve_input(slot.CurveSlotID, map), filter_param_contract(binding)); error != ERR::Okay) {
                  return error;
               }
            }
         }

         for (size_t slot = 0; slot < extension->Inputs.size(); slot++) {
            const auto &input = extension->Inputs[slot];
            const bool active = (not extension->Active) or extension->Active(effect, slot);
            auto contract = input.Contract;
            if (not active) contract.Optional = true;
            if (auto error = add_input(active ? input.Source : VSF::NONE, active ? input.Reference : nullptr,
                filter_input_role::NAMED, slot, contract); error != ERR::Okay) return error;
         }
      }

      step.Inputs = std::span(Plan.Inputs).subspan(first);
   }

   if (forward_input) return diagnose_filter_order(Plan, forward_consumer, *forward_input);
   return plan_feedback_captures(Plan, positions);
}
