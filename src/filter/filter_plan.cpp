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

      const bool shim = is_colour_format(source->Format) and is_colour_format(step.Format) and
         (not source->Operation.NormalMap) and (not step.Operation.NormalMap);
      if (((source->Format != step.Format) and (not shim)) or (source->Scale != step.Scale) or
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
// Map queries follow current input bindings and formats, including edits since the previous draw.

VFM available_filter_maps(extVectorFilter *Filter)
{
   extFilterEffect *lighting;
   auto maps = resolve_filter_maps(Filter, lighting);
   VFM result = VFM::FINAL;
   for (auto mode : filter_map_bindings::Modes) {
      const auto &map = maps[mode];
      if (not map.Effect) continue;
      const auto image = (mode IS VFM::DIFFUSE) or ((mode IS VFM::NORMAL) and (not map.Derived));
      const auto kind = image ? filter_input_kind::IMAGE : filter_input_kind::SCALAR_MAP;
      if (validate_filter_producer_format(Filter, { .Kind = kind }, map.Effect) IS ERR::Okay) result |= mode;
   }
   return result;
}

//********************************************************************************************************************
// Only FINAL and DIFFUSE can export floating-point colour.  Skip planning ordinary SDR filters, but honour
// explicit colour formats even at SDR precision.  The plan resolves inherited formats without drawing any pixels.

bool filter_hdr_query::has_hdr_output(extVectorFilter *Filter)
{
   if (Filter->Effects.empty() or (Filter->Scene and (Filter->Scene->Compliance != VSC::NONE))) return false;
   if ((Filter->OutputMode != VFM::FINAL) and (Filter->OutputMode != VFM::DIFFUSE)) return false;

   // A back edge sees false while this filter is being planned.  Later references reuse the completed result.
   auto [entry, inserted] = Results.try_emplace(Filter, false);
   if (not inserted) return entry->second;
   auto &hdr = entry->second; // References survive rehashing during nested queries.

   if (Filter->Precision IS VFP::SDR) {
      extFilterEffect *lighting;
      auto source = Filter->OutputMode IS VFM::FINAL ? Filter->Effects.back() :
         (extFilterEffect *)resolve_filter_maps(Filter, lighting)[VFM::DIFFUSE].Effect;
      if ((not source) or (not describe_filter_operation(source).ExplicitColourFormat)) return false;
   }

   filter_plan plan;
   hdr = (prepare_filter_plan(Filter, plan, filter_output_format::RGBA8, this) IS ERR::Okay) and
      (plan.Final->Format IS filter_surface_format::RGBA_F32);
   return hdr;
}

bool filter_has_hdr_output(extVectorFilter *Filter)
{
   filter_hdr_query query;
   return query.has_hdr_output(Filter);
}

//********************************************************************************************************************
// Visit the same active bindings for dependency discovery and validation.  In particular, a numerical
// producer can disable colour-only parameter maps on an effect that inherits its input format.

template<class Visit>
static ERR visit_filter_inputs(const filter_step &Step, Visit AddInput)
{
   const auto effect = Step.Effect;
   const auto &operation = Step.Operation;
   switch (operation.Inputs) {
      case filter_inputs::GENERATOR:
         break;

      case filter_inputs::DUAL:
      case filter_inputs::SINGLE:
         if (auto error = AddInput(effect->SourceType, effect->Input, filter_input_role::INPUT, 0,
             { .Kind = operation.Primary, .ContributesRegion = operation.InputRegion,
               .Optional = operation.PrimaryOptional, .NativeOnly = operation.PrimaryNativeOnly,
               .NativeGrid = operation.PrimaryNativeGrid });
             error != ERR::Okay) {
            return error;
         }

         if (operation.Inputs IS filter_inputs::DUAL) {
            if (auto error = AddInput(effect->MixType, effect->Mix, filter_input_role::MIX, 0,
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
            if (auto error = AddInput(source, producer, filter_input_role::MERGE, j); error != ERR::Okay) {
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
            if (auto error = AddInput(source, producer, filter_input_role::PARTICLE, j, contract);
                error != ERR::Okay) return error;
         }
         break;
      }
   }

   if (auto extension = effect->FilterExtension; extension) {
      for (const auto &binding : planned_filter_params(effect, Step.Format)) {
         const auto id = binding.Desc->ParamID;
         auto contract = filter_param_contract(binding);
         if (extension->ParamSampling) extension->ParamSampling(effect, id, contract.Sampling);

         if (auto error = AddInput(binding.Source, binding.Reference, filter_input_role::PARAMETER, id, contract);
             error != ERR::Okay) return error;
      }

      // Curve parameter maps precede the named inputs, which planned_named_input() expects at the end.

      for (const auto &slot : extension->Curves) {
         const auto curve = filter_effect_curve(effect, slot.CurveSlotID);
         if (not curve) continue;
         for (size_t map = 0; map < curve->MapBindings.size(); map++) {
            const auto &binding = curve->MapBindings[map].Binding;
            if (auto error = AddInput(binding.Source, binding.Reference, filter_input_role::CURVE_PARAM,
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
         if (auto error = AddInput(active ? input.Source : VSF::NONE, active ? input.Reference : nullptr,
             filter_input_role::NAMED, slot, contract); error != ERR::Okay) return error;
      }
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Mark the requested producer and its ancestors before validating the graph.  Following references in either
// direction leaves invalid ordering and cycles for the usual binding checks and diagnostics.

static ERR select_filter_dependencies(filter_plan &Plan, const filter_positions &Positions,
   std::vector<bool> &Selected, bool &ReadsClient)
{
   std::vector<size_t> pending;
   for (size_t i = 0; i < Selected.size(); ++i) {
      if (Selected[i]) pending.push_back(i);
   }
   auto select = [&](VSF Type, objFilterEffect *Reference, filter_input_role, size_t,
                     const filter_input_contract & = {}) -> ERR {
      if (Type IS VSF::REFERENCE) {
         const auto pos = Positions.find(Reference);
         if ((pos != Positions.end()) and (not Selected[pos->second])) {
            Selected[pos->second] = true;
            pending.push_back(pos->second);
         }
      }
      else if (is_client_source(Type)) ReadsClient = true;

      return ERR::Okay;
   };

   while (not pending.empty()) {
      const auto &step = Plan.Steps[pending.back()];
      pending.pop_back();
      if (not step.Effect) return ERR::InvalidState;
      if (auto error = visit_filter_inputs(step, select); error != ERR::Okay) return error;
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR select_filter_steps(filter_plan &Plan, const filter_positions &Positions, size_t Final,
   const filter_map_bindings &Maps, std::vector<bool> &Selected, const extVectorFilter *Filter)
{
   const auto client = Filter->Render ? Filter->Render->ClientVector : nullptr;
   Selected.resize(Plan.Steps.size());
   if (Plan.MapMode IS VFM::FINAL) {
      // Only prune branches introduced for map exports.  Keep independent authored steps and anything that can
      // call back, retain feedback state or report a strict numerical error.
      for (const auto &map : Maps.Maps) {
         if (auto pos = Positions.find(map.Effect); pos != Positions.end()) Selected[pos->second] = true;
      }
      bool reads_client = false;
      if (auto error = select_filter_dependencies(Plan, Positions, Selected, reads_client); error != ERR::Okay) {
         return error;
      }
      Selected.flip();

      // Capturing SourceGraphic or SourceAlpha can run a nested filter.  Keep the original readers in
      // draw order when the client can invoke callbacks or update feedback during capture.
      const bool keep_capture = reads_client and client and (not Filter->Render->ChainSource) and
         (not trackable_capture_branch(client, (const extVectorScene *)client->Scene, Filter));
      for (size_t i = 0; i < Plan.Steps.size(); ++i) {
         const auto &step = Plan.Steps[i];
         const auto effect = step.Effect;
         const auto id = effect->classID();
         Selected[i] = Selected[i] or step.Operation.StrictErrors or has_filter_draw_subscribers(effect) or
            (id IS CLASSID::CUSTOMFX) or (id IS CLASSID::FEEDBACKFX) or
            ((id IS CLASSID::SOURCEFX) and step.Operation.ContentKeyed) or
            (keep_capture and std::ranges::any_of(step.Inputs, [](const filter_input &Input) {
               return is_client_source(Input.Source);
            }));
         if (id IS CLASSID::FEEDBACKFX) {
            objFilterEffect *source;
            bool paused;
            feedbackfx_capture_settings(effect, source, paused);
            if (auto pos = Positions.find(source); pos != Positions.end()) Selected[pos->second] = true;
         }
      }
   }
   Selected[Final] = true;
   bool reads_client = false;
   if (auto error = select_filter_dependencies(Plan, Positions, Selected, reads_client); error != ERR::Okay) {
      return error;
   }

   // SourceGraphic and SourceAlpha share one capture at the highest reader density.  A pruned reader can
   // still determine that density, even when it follows the selected producer in the authored graph.

   if (client and reads_client) {
      auto &scale = Plan.SourceCapture.Scale;
      for (size_t i = 0; i < Plan.Steps.size(); ++i) {
         const auto &step = Plan.Steps[i];
         if (Selected[i] or (not step.Effect) or (step.Scale <= scale)) continue;
         auto measure = [&](VSF Type, objFilterEffect *, filter_input_role, size_t,
                            const filter_input_contract & = {}) -> ERR {
            if (is_client_source(Type)) scale = step.Scale;
            return ERR::Okay;
         };
         if (auto error = visit_filter_inputs(step, measure); error != ERR::Okay) return error;
      }
      Plan.Scaled = scale > 1.0;
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// FINAL validates the authored graph before discarding unneeded map outputs, so invalid authored bindings still
// report their usual errors.  Input spans remain in place while their producer pointers follow the compacted steps.

static void prune_filter_steps(filter_plan &Plan, const std::vector<bool> &Selected)
{
   const auto first = Plan.Steps.data();
   std::vector<filter_step *> retained(Plan.Steps.size());
   auto next = first;
   for (size_t i = 0; i < Plan.Steps.size(); ++i) {
      if (Selected[i]) retained[i] = next++;
      else {
         for (const auto &input : first[i].Inputs) {
            if (input.Producer) input.Producer->Consumers--;
            else if (input.Source != VSF::NONE) {
               auto &source = Plan.standard_source(input.Source);
               if ((not --source.Consumers) and (input.Source IS VSF::ALPHA)) {
                  Plan.standard_source(VSF::GRAPHIC).Consumers--;
               }
            }
         }
      }
   }

   Plan.Scaled = Plan.SourceCapture.Scale > 1.0;
   for (size_t i = 0; i < Plan.Steps.size(); ++i) {
      if (auto step = retained[i]) {
         if (step != first + i) *step = first[i];
         Plan.Scaled |= step->Scale != 1.0;
      }
   }

   for (auto &input : Plan.Inputs) {
      if (input.Producer) input.Producer = retained[input.Producer - first];
   }
   for (auto &capture : Plan.FeedbackCaptures) {
      capture.FeedbackStep = retained[capture.FeedbackStep - first];
      capture.SourceStep = retained[capture.SourceStep - first];
   }
   Plan.Final = retained[Plan.Final - first];
   Plan.Steps.resize(size_t(next - first));
}

//********************************************************************************************************************
// Direct exports keep the original producer's cache identity.  Channel extraction, format conversion and derived
// maps use a private terminal separate from the authored effects.

static ERR prepare_map_terminal(extVectorFilter *Filter, filter_plan &Plan, filter_map_bindings &Maps,
   extFilterEffect *Lighting, filter_output_format Output)
{
   auto source = Plan.Final;
   const auto mode = Plan.MapMode;
   const auto &map = Maps[mode];
   const bool scalar = Output IS filter_output_format::SCALAR_F32;
   if (scalar) {
      if (not is_scalar_map(mode)) return ERR::NoSupport;
      Plan.CacheNativeFinal = true;
      if ((not map.Derived) and (source->Format IS filter_surface_format::SCALAR_F32)) return ERR::Okay;
   }

   auto normal_output = [Filter]() {
      if (Filter->Scene and Filter->Scene->InternalNormalMap) return NMC::Y_DOWN;
      return gfx::NormalConvention(NMC::NIL);
   };

   if ((mode IS VFM::DIFFUSE) or ((mode IS VFM::NORMAL) and (not map.Derived))) {
      if (not is_colour_format(source->Format)) return ERR::NoSupport;
      if ((mode IS VFM::NORMAL) and (source->Format != filter_surface_format::RGBA8)) return ERR::NoSupport;
      Plan.CacheNativeFinal = true;
      if (mode IS VFM::NORMAL) {
         const bool stored_up = Maps.NormalConvention IS NMC::Y_UP;
         const bool export_up = normal_output() IS NMC::Y_UP;
         Plan.MapOutput = (stored_up != export_up) ? NMC::Y_UP : NMC::Y_DOWN;
      }
      return ERR::Okay;
   }

   if (source->Format IS filter_surface_format::VECTOR_F32) return ERR::NoSupport;
   const auto channel = (mode IS VFM::BUMP) ? MCH::ALPHA : map.Channel;
   filter_operation operation = { .Inputs = filter_inputs::SINGLE, .Primary = filter_input_kind::SCALAR_MAP,
      .LocalCoordinates = true };
   if (map.Derived) {
      Plan.Terminal = create_lighting_terminal(Filter, Lighting, mode, scalar);
      operation = describe_lightingfx(Plan.Terminal.get());
      if (mode IS VFM::NORMAL) operation.NormalOutput = normal_output();
   }
   else {
      Plan.Terminal = std::make_shared<filter_terminal<extFilterEffect>>(Filter);
      Plan.Terminal->EditRevision = uint64_t(channel);
   }

   if (scalar) operation.Format = filter_surface_format::SCALAR_F32;
   auto &input = Plan.Inputs.emplace_back(VSF::REFERENCE, filter_input_role::INPUT, 0, source,
      filter_input_contract { .Kind = filter_input_kind::SCALAR_MAP, .XChannel = map_channel(channel),
         .Edge = operation.NormalMap ? Maps.NormalEdge : FEM::TRANSPARENT });
   source->Consumers++;
   auto terminal = Plan.Terminal.get();
   Plan.Scaled |= terminal->ResolutionScale != 1.0;
   Plan.Steps.push_back({ .Effect = terminal, .Operation = operation, .Inputs = { &input, 1 },
      .Format = operation.Format, .Scale = terminal->ResolutionScale, .ScaleFilter = terminal->ScaleFilter });
   Plan.Final = &Plan.Steps.back();
   return ERR::Okay;
}

//********************************************************************************************************************
// Resolve formats in authored order, then select the dependencies of a requested map.  Validate and size only
// the retained steps before binding their inputs and counting consumers.

ERR prepare_filter_plan(extVectorFilter *Filter, filter_plan &Plan, filter_output_format Output,
   filter_hdr_query *Query)
{
   kt::Log log(__FUNCTION__);

   if ((Filter->Precision IS VFP::HDR) and Filter->Scene and (Filter->Scene->Compliance != VSC::NONE)) {
      log.warning("HDR filter precision requires scene Compliance NONE.");
      return ERR::NoSupport;
   }

   const auto &effects = Filter->Effects;
   if (effects.size() > MAX_FILTER_EFFECTS) return log.warning(ERR::ArrayFull);

   // Lighting effects that follow the scene's lighting resolve it before anything reads their settings.

   for (auto effect : effects) {
      if ((effect->classID() IS CLASSID::LIGHTINGFX) and effect->initialised() and (not effect->collecting())) {
         resolve_lightingfx_scene(effect);
      }
   }

   // A map draw is a read of the surface.  It does not capture a replacement frame for FeedbackFX.

   Plan.MapMode = Filter->OutputMode;
   const bool exporting = Plan.MapMode != VFM::FINAL;
   const bool scene = Filter->Render and Filter->Render->ClientVector;
   if (scene and (Filter->Precision IS VFP::HDR)) Plan.SourceCapture.Format = filter_surface_format::RGBA_F32;
   size_t map_index = 0;
   size_t limit = effects.size();
   filter_map_bindings maps;
   extFilterEffect *lighting = nullptr;
   if (exporting) {
      if (not filter_map_bindings::valid(Plan.MapMode)) return ERR::NoSupport;
      maps = resolve_filter_maps(Filter, lighting);
      const auto source = maps[Plan.MapMode].Effect;
      const auto pos = std::ranges::find(effects, source);
      if (pos IS effects.end()) return ERR::NoSupport;
      map_index = size_t(pos - effects.begin());
      if (not scene) limit = map_index + 1;
   }

   std::optional<filter_hdr_query> local_query;
   filter_positions positions;
   positions.reserve(limit);
   Plan.Steps.reserve(limit + exporting);

   for (size_t i = 0; i < limit; i++) {
      auto effect = effects[i];
      positions.emplace(effect, i);
      if ((effect->Filter != Filter) or (effect->Owner != Filter) or effect->collecting() or
          (not effect->initialised())) {
         if (exporting) {
            Plan.Steps.push_back({});
            continue;
         }

         log.warning("%s #%d is not an initialised, live child of filter #%d.", effect->className(), effect->UID,
            Filter->UID);
         return ERR::InvalidState;
      }

      // Only HDR plans with fragment sources need a query.  Mark the outer filter before following any back edge.
      if ((not Query) and (Filter->Precision IS VFP::HDR) and (effect->classID() IS CLASSID::SOURCEFX)) {
         Query = &local_query.emplace();
         Query->Results.emplace(Filter, false);
      }

      auto operation = describe_filter_operation(effect, Query);
      if (operation.NormalMap) {
         // Intermediate maps feed lighting and displacement in image axes.  Only export uses the application setting.
         if ((i + 1 < effects.size()) or exporting) operation.NormalOutput = NMC::Y_DOWN;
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
               const auto &input = Plan.Steps[producer->second];
               input_format = input.Format;
               if (operation.PropagatesNormalMap and input.Operation.NormalMap) operation.NormalMap = true;
            }
         }

         if ((operation.Primary IS filter_input_kind::IMAGE) or
             supports_filter_input(input_format, { .Kind = operation.Primary })) {
            format = input_format;
            operation.Primary = filter_input_kind_of(format);
         }
      }

      // Format-preserving legacy effects receive a byte image at the boundary.  Normal maps store signed data.
      if (is_colour_format(format) and (not operation.ExplicitColourFormat)) {
         const bool hdr = (Filter->Precision IS VFP::HDR) and operation.SupportsHDR and (not operation.NormalMap);
         format = hdr ? filter_surface_format::RGBA_F32 : filter_surface_format::RGBA8;
      }

      Plan.Steps.push_back({ .Effect = effect, .Operation = operation, .Inputs = {}, .Format = format,
         .Scale = effect->ResolutionScale, .ScaleFilter = effect->ScaleFilter });
   }

   if (Plan.Steps.empty()) return ERR::FieldNotSet;
   std::vector<bool> selected;
   if (exporting) {
      if (auto error = select_filter_steps(Plan, positions, map_index, maps, selected, Filter); error != ERR::Okay) {
         return error;
      }
      positions.clear();
   }

   size_t retained = 0, input_count = 0;
   for (size_t i = 0; i < limit; i++) {
      if (exporting and (not selected[i])) continue;
      const auto effect = effects[i];
      const auto &step = Plan.Steps[i];
      const auto &operation = step.Operation;
      const auto format = step.Format;
      const auto extension = effect->FilterExtension;

      // Effects without an SVG equivalent are rejected by strict scenes.

      const auto class_id = effect->classID();
      if (((format IS filter_surface_format::RGBA_F32) or (class_id IS CLASSID::FEEDBACKFX) or
           (class_id IS CLASSID::ISOLINEFX) or
           (class_id IS CLASSID::GRADEFX) or (class_id IS CLASSID::TONEMAPFX) or
           (class_id IS CLASSID::SLOPEBLURFX)) and Filter->Scene and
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
      }

      const auto prev = i ? effects[i - 1] : nullptr;
      const auto next = (i + 1 < effects.size()) ? effects[i + 1] : nullptr;
      if ((effect->Prev != prev) or (effect->Next != next)) {
         log.warning("%s #%d has an invalid %s link.", effect->className(), effect->UID,
            (effect->Prev != prev) ? "Prev" : "Next");
         return ERR::InvalidState;
      }

      if ((effect->classID() IS CLASSID::TRANSFORMFX) and Filter->Scene and (Filter->Scene->Compliance != VSC::NONE) and
          ((format != filter_surface_format::RGBA8) or (not transformfx_svg_compatible(effect)))) {
         log.warning("%s #%d requires scene Compliance NONE for extended transforms.", effect->className(),
            effect->UID);
         return ERR::NoSupport;
      }

      if (is_float_format(format) and (CheckAction(effect, AC::Draw) != ERR::True)) {
         log.warning("Floating-point filter effect #%d requires a Draw action.", effect->UID);
         return ERR::NoSupport;
      }

      if ((not selected.empty()) and (not selected[i])) continue;
      if (not selected.empty()) {
         positions.emplace(effect, retained);
         if (retained != i) Plan.Steps[retained] = step;
      }
      ++retained;
      Plan.Scaled |= effect->ResolutionScale != 1.0;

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

   Plan.Steps.resize(retained);
   Plan.Inputs.reserve(input_count + exporting);
   Plan.Final = &Plan.Steps.back();
   if ((not exporting) and Filter->SurfaceMaps.Explicit) {
      const auto &bindings = Filter->SurfaceMaps.Maps;
      Plan.CacheNativeFinal = std::ranges::find(bindings, Plan.Final->Effect, &filter_map_binding::Effect) !=
         bindings.end();
   }

   if (not exporting) {
      const auto format = Plan.Final->Format;
      if (format IS filter_surface_format::RGBA_F32) Plan.CacheNativeFinal = true;
      if ((Output IS filter_output_format::RGBA8) and (not is_colour_format(format))) return ERR::NoSupport;
      if ((Output IS filter_output_format::SCALAR_F32) and (format != filter_surface_format::SCALAR_F32)) {
         return ERR::NoSupport;
      }
   }

   const extFilterEffect *forward_consumer = nullptr;
   const filter_input *forward_input = nullptr;

   for (size_t i = 0; i < Plan.Steps.size(); i++) {
      auto &step = Plan.Steps[i];
      auto effect = step.Effect;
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

      if (auto error = visit_filter_inputs(step, add_input); error != ERR::Okay) return error;
      step.Inputs = std::span(Plan.Inputs).subspan(first);
   }

   if (forward_input) return diagnose_filter_order(Plan, forward_consumer, *forward_input);
   if (exporting) return prepare_map_terminal(Filter, Plan, maps, lighting, Output);
   if (auto error = plan_feedback_captures(Plan, positions); error != ERR::Okay) return error;

   if (Filter->SurfaceMaps.Explicit) {
      if (auto error = select_filter_steps(Plan, positions, limit - 1, Filter->SurfaceMaps, selected, Filter);
          error != ERR::Okay) return error;
      prune_filter_steps(Plan, selected);
   }
   return ERR::Okay;
}
