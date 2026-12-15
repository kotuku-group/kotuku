// Input references between effects, and the links that track them.

//********************************************************************************************************************
// Logs a problem with one of an effect's inputs, identifying the field or named slot, and returns Error.

ERR filter_input_error(const extFilterEffect *Effect, filter_input_role Role, size_t Slot, ERR Error,
   CSTRING Reason, OBJECTID Producer)
{
   kt::Log log("FilterPlan");

   const auto class_name = Effect->Class->ClassName.c_str();

   if (Role IS filter_input_role::NAMED) {
      log.warning("%s #%d %s: %s (producer #%d).", class_name, Effect->UID,
         Effect->FilterExtension->Inputs[Slot].Name, Reason, Producer);
      return Error;
   }

   if (Role IS filter_input_role::CURVE_PARAM) {
      const auto slot = find_filter_curve_slot(Effect, curve_input_slot(Slot));
      log.warning("%s #%d %s map[%zu]: %s (producer #%d).", class_name, Effect->UID, slot ? slot->Name : "Curve",
         curve_input_map(Slot), Reason, Producer);
      return Error;
   }

   if ((Role IS filter_input_role::MERGE) or (Role IS filter_input_role::PARAMETER) or
       (Role IS filter_input_role::PARTICLE)) {
      const auto field = (Role IS filter_input_role::MERGE) ? "SourceList" :
         ((Role IS filter_input_role::PARTICLE) ? "Particles" : "Parameter");
      log.warning("%s #%d %s[%zu]: %s (producer #%d).", class_name, Effect->UID, field, Slot, Reason, Producer);
   }
   else log.warning("%s #%d %s: %s (producer #%d).", class_name, Effect->UID,
      (Role IS filter_input_role::MIX) ? "Mix" : "Input", Reason, Producer);

   return Error;
}

//********************************************************************************************************************
// Confirms that Producer is a live sibling of Effect within the same filter.  If Positions is provided it is used in
// place of a linear search of the filter's effect list.

ERR check_filter_reference(extFilterEffect *Effect, objFilterEffect *Producer, filter_input_role Role,
   size_t Slot, const filter_positions *Positions)
{
   if (not Producer) {
      return filter_input_error(Effect, Role, Slot, ERR::FieldNotSet, "missing reference");
   }

   if (Producer IS Effect) {
      return filter_input_error(Effect, Role, Slot, ERR::Recursion, "self-reference", Effect->UID);
   }

   const auto filter = Effect->Filter;
   const bool member = filter and (Positions ? Positions->contains(Producer) :
      std::ranges::find(filter->Effects, Producer) != filter->Effects.end());

   if (not member) {
      return filter_input_error(Effect, Role, Slot, ERR::InvalidValue, "reference must name a live sibling");
   }

   if ((Producer->Owner != filter) or Producer->collecting()) {
      return filter_input_error(Effect, Role, Slot, ERR::InvalidValue, "producer is no longer a live sibling",
         Producer->UID);
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Assigns the source of a named input declared by the effect's extension.  Map inputs and optional images
// may be cleared with VSF::NONE.

ERR set_named_filter_input(extFilterEffect *Effect, std::string_view Name, VSF Source, objFilterEffect *Reference)
{
   if (not Effect->FilterExtension) return ERR::NoSupport;

   const auto inputs = Effect->FilterExtension->Inputs;
   const auto slot = std::ranges::find_if(inputs, [&](const auto &Input) { return Name IS Input.Name; });

   if (slot IS inputs.end()) return ERR::Search;

   if (Source IS VSF::REFERENCE) {
      if (auto error = check_filter_reference(Effect, Reference, filter_input_role::NAMED, slot - inputs.begin());
          error != ERR::Okay) return error;
      if (slot->Contract.NativeOnly or slot->Contract.ValidateProducerFormat) {
         if (auto error = validate_filter_input_format(Effect, slot->Contract, Reference);
             error != ERR::Okay) return error;
      }
   }
   else if ((Source < VSF::GRAPHIC) or (Source > VSF::BKGD_ALPHA)) {
      if (Source != VSF::NONE) return ERR::NoSupport;
      if ((slot->Contract.Kind IS filter_input_kind::IMAGE) and (not slot->Contract.Optional)) return ERR::FieldNotSet;
   }

   slot->Source = Source;
   slot->Reference = (Source IS VSF::REFERENCE) ? Reference : nullptr;
   if (Effect->Filter) Effect->Filter->GraphRevision++;
   effect_modified(Effect);
   return ERR::Okay;
}

//********************************************************************************************************************
// Clears every reference from Effect to Producer, or all of its references if Producer is null.  Dormant references
// are also detached, because a later SourceType or MixType write can reactivate them.

void clear_filter_references(extFilterEffect *Effect, objFilterEffect *Producer)
{
   if ((not Producer) or (Effect->Input IS Producer)) Effect->Input = nullptr;

   if ((not Producer) or (Effect->Mix IS Producer)) Effect->Mix = nullptr;

   if (Effect->classID() IS CLASSID::MERGEFX) clear_mergefx_references(Effect, Producer);
   if (Effect->classID() IS CLASSID::SCATTERFX) clear_scatterfx_references(Effect, Producer);
   if (Effect->classID() IS CLASSID::FEEDBACKFX) clear_feedbackfx_references(Effect, Producer);

   if (auto extension = Effect->FilterExtension; extension) {
      for (auto &input : extension->Inputs) {
         if ((not Producer) or (input.Reference IS Producer)) {
            input.Reference = nullptr;
            if (input.Contract.Optional and (input.Source IS VSF::REFERENCE)) input.Source = VSF::NONE;
         }
      }

      detach_filter_curves(Effect, Producer);
   }
}

//********************************************************************************************************************
// Rebuilds the Prev and Next links of the filter's effects to match their order, and invalidates any active plan.

void update_filter_links(extVectorFilter *Filter)
{
   auto &effects = Filter->Effects;
   for (size_t i = 0; i < effects.size(); i++) {
      effects[i]->Prev = i ? effects[i - 1] : nullptr;
      effects[i]->Next = (i + 1 < effects.size()) ? effects[i + 1] : nullptr;
   }

   Filter->GraphRevision++;
   filter_modified(Filter);
}

//********************************************************************************************************************
// Removes an effect from its filter and clears all references to it held by the remaining effects.  A retained
// feedback frame is released while its storage is still charged to the filter.

void unlink_filter_effect(extFilterEffect *Effect)
{
   auto filter = Effect->Filter;
   if (not filter) return;

   release_feedbackfx_state(Effect);

   std::erase(filter->Effects, Effect);

   for (auto &map : filter->SurfaceMaps.Maps) {
      if (map.Effect IS Effect) map = {};
   }

   for (auto consumer : filter->Effects) clear_filter_references(consumer, Effect);
   std::erase_if(filter->ParamMaps, [&](const filter_param_binding &Binding) {
      if (Binding.Consumer IS Effect) return true;
      if (Binding.Reference != Effect) return false;
      effect_modified(Binding.Consumer);
      return true;
   });

   clear_curve_references(filter, Effect);

   // Free the removed effect's cached results.  Any that are pinned by an aborted draw age out of the cache.

   if (filter->StepCache) filter->SurfaceBytes -= filter->StepCache->evict_effect(Effect->UID);

   Effect->Filter = nullptr;
   Effect->Prev = Effect->Next = nullptr;
   Effect->Target = nullptr;
   update_filter_links(filter);
}

//********************************************************************************************************************

extFilterEffect::~extFilterEffect()
{
   unlink_filter_effect(this);
}
