// SVG animation adapters for filter graphs, paint servers and their sub-elements.

static std::string anim_sample_text(const AnimSample &Sample)
{
   return Sample.anim ? Sample.anim->get_string() : std::string(Sample.value);
}

static std::optional<double> anim_sample_number(const AnimSample &Sample, const AnimAttrDesc &Attr)
{
   auto parse = [](std::string_view Value) { return kt::font_traits::parse_number(Value); };
   auto value = (Sample.anim and not Sample.anim->non_interpolating) ?
      std::optional(Sample.anim->sample_scalar(parse)) : parse(anim_sample_text(Sample));
   if (not value or not std::isfinite(*value)) return std::nullopt;
   if (Attr.clamp) *value = std::clamp(*value, Attr.min, Attr.max);
   else if ((*value < Attr.min) or (*value > Attr.max)) return std::nullopt;
   return value;
}

static bool anim_sample_length(Object &Target, const AnimAttrDesc &Attr, const AnimSample &Sample, Unit &Value)
{
   if (Sample.anim) return sample_anim_length(*Sample.anim, Target, Attr, Value);
   if (auto length = parse_fixed_length(Target, Attr, Sample.value, 16.0)) {
      Value = *length;
      return true;
   }
   return false;
}

static bool anim_sample_list(const AnimSample &Sample, const AnimAttrDesc &Attr, std::vector<double> &Values)
{
   if (Sample.anim) return Sample.anim->sample_list(strhash(Attr.name), Values);
   auto values = read_array(std::string(Sample.value));
   Values.assign(values.begin(), values.end());
   return true;
}

static std::string format_anim_list(std::span<const double> Values)
{
   std::string result;
   for (auto value : Values) {
      if (not result.empty()) result += ' ';
      result += animation_number(value);
   }
   return result;
}

static std::optional<FRGB> anim_sample_colour(Object &Target, const AnimSample &Sample)
{
   if (Sample.anim and not Sample.anim->non_interpolating and (Sample.anim->calc_mode != CMODE::DISCRETE)) {
      return Sample.anim->get_colour_value(Target);
   }
   VectorPainter painter {};
   auto text = anim_sample_text(Sample);
   if (Sample.anim and is_current_colour(text)) text = style_value(Sample.anim->svg, Target.UID, SVF_color);
   if (vec::ReadPainter(nullptr, text, &painter, nullptr) != ERR::Okay) return std::nullopt;
   if (painter.Gradient or painter.Pattern or painter.Image) return std::nullopt;
   return painter.Colour;
}

static std::string format_anim_colour(const FRGB &Colour)
{
   return std::format("rgba({},{},{},{})", Colour.Red * 255.0, Colour.Green * 255.0, Colour.Blue * 255.0,
      Colour.Alpha);
}

static bool same_anim_colour(const FRGB &Left, const FRGB &Right)
{
   return (Left.Red IS Right.Red) and (Left.Green IS Right.Green) and (Left.Blue IS Right.Blue) and
      (Left.Alpha IS Right.Alpha);
}

//********************************************************************************************************************
// Use a UID for the base value because the default producer can be unnamed. Authored result names are scoped to the
// consumer's filter and resolve against the results visible at its position in that filter.

static std::optional<OBJECTID> anim_effect_reference(extSVG *SVG, Object &Target, std::string_view Name)
{
   if (Name.empty() or (Name IS "none")) return OBJECTID(0);
   if (Name.starts_with('#')) {
      Name.remove_prefix(1);
      OBJECTID id = 0;
      const auto [end, error] = std::from_chars(Name.data(), Name.data() + Name.size(), id);
      if ((error IS std::errc()) and (end IS Name.data() + Name.size()) and (id > 0) and
          (GetOwnerID(id) IS GetOwnerID(Target.UID))) return id;
      return std::nullopt;
   }

   if (auto inputs = SVG->EffectInputs.find(Target.UID); inputs != SVG->EffectInputs.end()) {
      if (auto it = inputs->second.find(Name); it != inputs->second.end()) return it->second;
      return std::nullopt;
   }

   if (auto filter = SVG->FilterResults.find(GetOwnerID(Target.UID)); filter != SVG->FilterResults.end()) {
      if (auto result = filter->second.find(Name); result != filter->second.end()) {
         for (auto effect = ((objFilterEffect &)Target).Prev; effect; effect = effect->Prev) {
            if (effect->UID IS result->second) return result->second;
         }
      }
   }
   return std::nullopt;
}

static std::string format_filter_input(VSF Type, OBJECTID Reference)
{
   switch (Type) {
      case VSF::GRAPHIC: return "SourceGraphic";
      case VSF::ALPHA: return "SourceAlpha";
      case VSF::BKGD: return "BackgroundImage";
      case VSF::BKGD_ALPHA: return "BackgroundAlpha";
      case VSF::FILL: return "FillPaint";
      case VSF::STROKE: return "StrokePaint";
      case VSF::REFERENCE: return Reference ? "#" + std::to_string(Reference) : "";
      default: return "none";
   }
}

static std::pair<OBJECTID, FIELD> shadow_field(extSVG *SVG, Object *Target, const AnimAttrDesc &Attr)
{
   auto shadow = SVG->DropShadows.find(Target->UID);
   if (shadow IS SVG->DropShadows.end()) return {};
   const auto &stages = shadow->second;
   switch (strhash(Attr.name)) {
      case SVF_dx: return { stages.offset, kt::fieldhash("XOffset") };
      case SVF_dy: return { stages.offset, kt::fieldhash("YOffset") };
      case SVF_flood_color: return { stages.flood, kt::fieldhash("Colour") };
      case SVF_flood_opacity: return { stages.flood, kt::fieldhash("Opacity") };
      default: return { stages.output, kt::fieldhash(Attr.name) };
   }
}

static bool apply_shadow_field(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   auto [id, field] = shadow_field(SVG, Target, Attr);
   kt::ScopedObjectLock<Object> stage(id, 1000);
   if (not stage.granted()) return false;
   auto binding = Attr;
   binding.field_hash = field;
   return apply_anim_field(SVG, *stage, Loc, binding, Sample);
}

static bool read_shadow_field(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   std::string &Out) noexcept
{
   auto [id, field] = shadow_field(SVG, Target, Attr);
   kt::ScopedObjectLock<Object> stage(id, 1000);
   if (not stage.granted()) return false;
   auto binding = Attr;
   binding.field_hash = field;
   return read_anim_field(SVG, *stage, Loc, binding, Out);
}

//********************************************************************************************************************

static bool apply_anim_filter_input(extSVG *SVG, Object *Target, const AnimAttrDesc &Attr, const AnimSample &Sample)
{
   auto text = anim_sample_text(Sample);
   const auto name = kt::font_traits::trim(std::string_view(text));
   if (Attr.codec IS AnimCodec::EFFECT_REF) {
      const auto field = FindField(Target, Attr.field_hash, nullptr);
      if (not field) return false;
      auto id = anim_effect_reference(SVG, *Target, name);
      if (not id) return false;
      if (not *id) return Target->set(field, (const void *)nullptr) IS ERR::Okay;
      kt::ScopedObjectLock<objFilterEffect> producer(*id, 1000);
      if (not producer.granted()) return false;
      return Target->set(field, (const void *)*producer) IS ERR::Okay;
   }

   if (Attr.input_count != 1) return false;
   const auto &input = glAnimInputs[Attr.first_input];
   auto type = standard_filter_input(name);
   if ((name IS "none") and input.allow_none) type = VSF::NONE;
   if ((not input.allow_paint) and ((type IS VSF::FILL) or (type IS VSF::STROKE))) return false;
   const bool primary = input.ref_field_hash IS kt::fieldhash("Input");
   const bool mix = input.ref_field_hash IS kt::fieldhash("Mix");
   auto effect = (objFilterEffect *)Target;
   auto update_shadow = [&](OBJECTID Reference) {
      auto shadow = SVG->DropShadows.find(Target->UID);
      if (shadow IS SVG->DropShadows.end()) return true;
      kt::ScopedObjectLock<objMergeFX> output(shadow->second.output, 1000);
      if (not output.granted()) return false;
      std::span<MergeLayer> layers;
      if ((output->getLayers(layers) != ERR::Okay) or (layers.size() != 2)) return false;
      if ((layers[1].SourceType IS type) and (layers[1].EffectID IS Reference)) return true;
      auto copy = std::array { layers[0], MergeLayer { type, Reference, 1, 1 } };
      return output->setLayers(copy) IS ERR::Okay;
   };
   if (type IS VSF::REFERENCE) {
      auto id = anim_effect_reference(SVG, *Target, name);
      if (not id or not *id) return false;
      kt::ScopedObjectLock<objFilterEffect> producer(*id, 1000);
      if (not producer.granted()) return false;
      if (mix) {
         return ((effect->Mix IS *producer) and (effect->MixType IS VSF::REFERENCE)) or
            (effect->setMix(*producer) IS ERR::Okay);
      }
      if (primary) {
         return update_shadow(*id) and (((effect->Input IS *producer) and (effect->SourceType IS VSF::REFERENCE)) or
            (effect->setInput(*producer) IS ERR::Okay));
      }
      objFilterEffect *reference;
      if ((Target->get(input.ref_field_hash, reference) IS ERR::Okay) and (reference IS *producer)) return true;
      const auto field = FindField(Target, input.ref_field_hash, nullptr);
      return field and (Target->set(field, (const void *)*producer) IS ERR::Okay);
   }
   if (mix) {
      if (effect->Mix and (effect->setMix(nullptr) != ERR::Okay)) return false;
      return (effect->MixType IS type) or (effect->setMixType(type) IS ERR::Okay);
   }
   if (not primary) {
      int current;
      if ((Target->get(input.type_field_hash, current) IS ERR::Okay) and (VSF(current) IS type)) return true;
      const auto field = FindField(Target, input.type_field_hash, nullptr);
      return field and (Target->set(field, int(type)) IS ERR::Okay);
   }
   if (not update_shadow(0)) return false;
   if (effect->Input and (effect->setInput(nullptr) != ERR::Okay)) return false;
   return (effect->SourceType IS type) or (effect->setSourceType(type) IS ERR::Okay);
}

static bool read_anim_filter_input(Object *Target, const AnimAttrDesc &Attr, std::string &Out)
{
   objFilterEffect *reference = nullptr;
   if (Attr.codec IS AnimCodec::EFFECT_REF) {
      if (Target->get(Attr.field_hash, reference) != ERR::Okay) return false;
      Out = reference ? format_filter_input(VSF::REFERENCE, reference->UID) : "none";
      return true;
   }

   if (Attr.input_count != 1) return false;
   const auto &input = glAnimInputs[Attr.first_input];
   int type;
   if (Target->get(input.type_field_hash, type) != ERR::Okay) return false;
   if (VSF(type) IS VSF::REFERENCE) Target->get(input.ref_field_hash, reference);
   Out = format_filter_input(VSF(type), reference ? reference->UID : 0);
   return true;
}

//********************************************************************************************************************
// Compound attributes sample each slot independently, using the same keyTimes and underlying value.

static std::string_view anim_slot_value(std::string_view Value, const AnimAttrDesc &Attr, size_t Slot)
{
   std::array<std::string_view, 4> tokens;
   for (size_t i=0; i <= Slot; i++) {
      Value = next_value(Value);
      const auto end = Value.find_first_of(" ,\t\n\r");
      tokens[i] = Value.substr(0, end);
      if (end IS Value.npos) Value = {};
      else Value.remove_prefix(end);
   }
   if (not tokens[Slot].empty()) return tokens[Slot];
   const auto fallback = glAnimSlots[Attr.first_slot + Slot].fallback_slot;
   return fallback >= 0 ? tokens[fallback] : std::string_view();
}

static bool apply_anim_slots(Object *Target, const AnimAttrDesc &Attr, const AnimSample &Sample)
{
   if (Attr.slot_count > 4) return false;
   std::array<Unit, 4> values;
   std::array<Unit, 4> previous;
   std::array<const Field *, 4> fields;
   std::array<Object *, 4> owners;
   const bool lengths = (Attr.codec IS AnimCodec::LENGTH_PAIR) or (Attr.codec IS AnimCodec::LENGTH_OPT_PAIR);
   const bool integers = Attr.codec IS AnimCodec::INT_OPT_PAIR;

   for (size_t i=0; i < Attr.slot_count; i++) {
      const auto &slot = glAnimSlots[Attr.first_slot + i];
      auto parse = [&](std::string_view Text) -> std::optional<double> {
         const auto token = anim_slot_value(Text, Attr, i);
         if (lengths) {
            if (auto unit = parse_anim_length(token, 16, 16, false)) {
               return unit->percent ? unit->value * anim_reference_length(*Target, slot.unit_ctx) : unit->value;
            }
            return std::nullopt;
         }
         return kt::font_traits::parse_number(token);
      };

      if (lengths) {
         AnimAttrDesc component = Attr;
         component.unit_ctx = slot.unit_ctx;
         if (Sample.anim and not Sample.anim->non_interpolating) {
            auto &animation = *Sample.anim;
            bool percent = false, fixed = false;
            auto inspect = [&](std::string_view Text) {
               if (auto unit = parse_anim_length(anim_slot_value(Text, Attr, i), 16, animation.root_font_size, false)) {
                  (unit->percent ? percent : fixed) = true;
               }
            };

            if (not animation.values.empty()) {
               for (const auto &value : animation.values) inspect(value);
            }
            else {
               inspect(animation.from);
               inspect(animation.to);
               inspect(animation.by);
               if (animation.from.empty()) inspect(animation.target_attrib_orig);
            }
            if (animation.additive IS ADD::SUM) inspect(animation.target_attrib_orig);

            if (percent and not fixed) {
               const auto scaled = animation.sample_scalar([&](std::string_view Text) -> std::optional<double> {
                  auto unit = parse_anim_length(anim_slot_value(Text, Attr, i), 16, animation.root_font_size, false);
                  return unit ? std::optional(unit->value) : std::nullopt;
               });

               values[i] = Unit(scaled, FD_SCALED);
            }
            else values[i] = Unit(animation.sample_scalar(parse));
         }
         else {
            auto text = anim_sample_text(Sample);
            auto value = parse_fixed_length(*Target, component, anim_slot_value(text, Attr, i), 16);
            if (not value) return false;
            values[i] = *value;
         }

         if (Target->get(slot.field_hash, previous[i]) != ERR::Okay) return false;
      }
      else {
         auto value = (Sample.anim and not Sample.anim->non_interpolating) ?
            std::optional(Sample.anim->sample_scalar(parse)) : parse(anim_sample_text(Sample));
         if (not value) return false;
         values[i] = Unit(*value);

         if (Target->get(slot.field_hash, previous[i].Value) != ERR::Okay) return false;
      }

      if (not std::isfinite(values[i].Value)) return false;
      if (Attr.clamp) values[i].Value = std::clamp(values[i].Value, Attr.min, Attr.max);
      else if ((values[i].Value < Attr.min) or (values[i].Value > Attr.max)) return false;
      if (integers and ((values[i].Value < INT_MIN) or (values[i].Value > INT_MAX))) return false;
      fields[i] = FindField(Target, slot.field_hash, &owners[i]);
      if (not fields[i]) return false;
   }

   auto write = [&](size_t Index, const Unit &Value) {
      if (lengths) return owners[Index]->set(fields[Index], Value);
      if (integers) return owners[Index]->set(fields[Index], int(std::lround(Value.Value)));
      return owners[Index]->set(fields[Index], Value.Value);
   };

   std::array<size_t, 4> order { 0, 1, 2, 3 };

   if (Attr.ordered_slots) {
      if (values[0].Value > values[1].Value) return false;
      if (values[0].Value > previous[1].Value) std::swap(order[0], order[1]);
   }

   for (size_t i=0; i < Attr.slot_count; i++) {
      const auto index = order[i];
      if ((values[index].Value IS previous[index].Value) and
          (values[index].scaled() IS previous[index].scaled())) continue;

      if (write(index, values[index]) != ERR::Okay) {
         while (i) {
            const auto written = order[--i];
            write(written, previous[written]);
         }

         return false;
      }
   }

   return true;
}

static bool read_anim_slots(Object *Target, const AnimAttrDesc &Attr, std::string &Out)
{
   const bool lengths = (Attr.codec IS AnimCodec::LENGTH_PAIR) or (Attr.codec IS AnimCodec::LENGTH_OPT_PAIR);
   std::string value;

   for (const auto &slot : std::span(glAnimSlots).subspan(Attr.first_slot, Attr.slot_count)) {
      if (not value.empty()) value += ' ';

      if (lengths) {
         Unit unit;
         if (Target->get(slot.field_hash, unit) != ERR::Okay) return false;
         value += format_anim_length(unit);
      }
      else {
         double number;
         if (Target->get(slot.field_hash, number) != ERR::Okay) return false;
         value += animation_number(number);
      }
   }

   Out = std::move(value);
   return true;
}

//********************************************************************************************************************

static std::string matrix_string(const VectorMatrix &Matrix)
{
   return "matrix(" + format_anim_list(std::array { Matrix.ScaleX, Matrix.ShearY, Matrix.ShearX, Matrix.ScaleY,
      Matrix.TranslateX, Matrix.TranslateY }) + ')';
}

static bool adds_definition_transform(const anim_value &Animation)
{
   return (not Animation.non_interpolating) and (Animation.additive IS ADD::SUM) and
      ((not Animation.values.empty()) or (not Animation.from.empty()) or Animation.to.empty());
}

static bool sample_definition_transform(const AnimSample &Sample, VectorMatrix &Result)
{
   Result.reset();
   if (Sample.restoring() or Sample.anim->non_interpolating) {
      const auto text = anim_sample_text(Sample);
      return text.empty() or (vec::ParseTransform(&Result, text) IS ERR::Okay);
   }

   auto &animation = *Sample.anim;
   const auto function = animation.transform_function;
   const bool additive = adds_definition_transform(animation);
   const bool by_only = additive and animation.values.empty() and animation.from.empty() and animation.to.empty();

   auto sample_component = [&](auto &&Parse, double Neutral) {
      if (not by_only) return animation.sample_scalar(Parse, false);
      const auto value = Parse(animation.by).value_or(Neutral);
      const auto offset = function.empty() ? value - Neutral : value;
      return animation.interpolate_numeric(Neutral, Neutral + offset, animation.range_progress(), offset);
   };

   if ((animation.calc_mode IS CMODE::DISCRETE) and (not by_only)) {
      const auto text = animation.get_string();
      if ((not text.empty()) and (vec::ParseTransform(&Result, text) != ERR::Okay)) return false;
   }
   else if (not function.empty()) {
      std::array<double, 3> values {};
      const bool scale = function IS "scale";
      const int count = (function IS "rotate") ? 3 : ((function IS "skewX") or (function IS "skewY")) ? 1 : 2;

      for (int i=0; i < count; i++) {
         values[i] = sample_component([&](std::string_view Value) -> std::optional<double> {
            if (not Value.starts_with(function)) return scale ? 1.0 : 0.0;
            auto arguments = Value.substr(function.size() + 1);
            double x = scale ? 1 : 0, y = std::numeric_limits<double>::quiet_NaN(), z = 0;
            read_numseq(arguments, { &x, &y, &z });
            if (std::isnan(y)) y = scale ? x : 0;
            return i IS 0 ? x : i IS 1 ? y : z;
         }, scale ? 1.0 : 0.0);
      }

      const auto transform = std::string(function) + '(' + format_anim_list(std::span(values).first(count)) + ')';
      if (vec::ParseTransform(&Result, transform) != ERR::Okay) return false;
   }
   else {
      bool valid = true;
      auto members = std::array { &VectorMatrix::ScaleX, &VectorMatrix::ShearY, &VectorMatrix::ShearX,
         &VectorMatrix::ScaleY, &VectorMatrix::TranslateX, &VectorMatrix::TranslateY };

      for (auto member : members) {
         Result.*member = sample_component([&](std::string_view Value) -> std::optional<double> {
            VectorMatrix keyframe;
            keyframe.reset();
            if ((not Value.empty()) and (vec::ParseTransform(&keyframe, Value) != ERR::Okay)) {
               valid = false;
               return std::nullopt;
            }

            return keyframe.*member;
         }, Result.*member);
      }

      if (not valid) return false;
   }

   if (additive and (not animation.target_attrib_orig.empty())) {
      // Appending to an SVG transform list applies the sampled matrix first, then the underlying matrix.
      VectorMatrix underlying;
      underlying.reset();
      if (vec::ParseTransform(&underlying, animation.target_attrib_orig) != ERR::Okay) return false;
      return vec::MultiplyMatrix(&Result, &underlying) IS ERR::Okay;
   }

   return true;
}

//********************************************************************************************************************

template<class Item, class Access>
static bool visit_anim_array(Object *Target, const AnimTarget &Loc, FIELD Hash, bool Write, Access &&Visitor)
{
   Object *owner = nullptr;
   const auto field = FindField(Target, Hash, &owner);
   if (not field or (Loc.sub_index < 0)) return false;
   std::span<Item> values;
   if ((Target->get(Hash, values, false) != ERR::Okay) or (size_t(Loc.sub_index) >= values.size())) return false;

   if (not Write) return Visitor(values[Loc.sub_index]);
   auto copy = std::vector<Item>(values.begin(), values.end());
   if (not Visitor(copy[Loc.sub_index])) return false;
   return owner->set(field, copy, FD_STRUCT) IS ERR::Okay;
}

template<class Visit>
static bool visit_anim_member(svgGradientStop &Stop, uint32_t Member, Visit &&Visitor)
{
   if (Member IS kt::strhash("RGB.Alpha")) return Visitor(Stop.opacity);
   return visit_anim_member(Stop.stop, Member, Visitor);
}

template<class Access>
static bool visit_anim_subfield(extSVG *SVG, Object *Target, const AnimTarget &Loc, bool Write, Access &&Visitor)
{
   switch (Loc.sub_storage) {
      case AnimSubStorage::ARRAY_FIELD:
         switch (Loc.sub_field_hash) {
            case kt::strhash("Layers"):
               return visit_anim_array<MergeLayer>(Target, Loc, kt::fieldhash("Layers"), Write, Visitor);

            case kt::strhash("Particles"):
               return visit_anim_array<ScatterParticle>(Target, Loc, kt::fieldhash("Particles"), Write, Visitor);

            case kt::strhash("Stops"): {
               if (Target->classID() IS CLASSID::VECTORTRANSITION) {
                  auto it = SVG->TransitionStops.find(Target->UID);
                  if (it IS SVG->TransitionStops.end() or (Loc.sub_index < 0) or
                      (size_t(Loc.sub_index) >= it->second.stops.size())) return false;
                  if (not Visitor(it->second.stops[Loc.sub_index])) return false;
                  if (Write) {
                     it->second.dirty = true; // See apply_transition_stops()
                     SVG->TransitionStopsDirty = true;
                  }
                  return true;
               }

               auto raw = SVG->AnimatedStops.find(Target->UID);
               if (raw IS SVG->AnimatedStops.end() or (Loc.sub_index < 0) or
                   (size_t(Loc.sub_index) >= raw->second.size())) return false;
               if (not Write) return Visitor(raw->second[Loc.sub_index]);

               auto copy = raw->second;
               if (not Visitor(copy[Loc.sub_index])) return false;
               auto ramp = gradient_stop_ramp(copy);
               Object *owner = nullptr;
               const auto field = FindField(Target, kt::fieldhash("Stops"), &owner);
               if (not field or (owner->set(field, ramp, FD_STRUCT) != ERR::Okay)) return false;
               raw->second = std::move(copy);
               return true;
            }

            default: return false;
         }

      case AnimSubStorage::STRUCT_FIELD: {
         static constexpr std::array transfers {
            std::pair(kt::strhash("RedTransfer"), kt::fieldhash("RedTransfer")),
            std::pair(kt::strhash("GreenTransfer"), kt::fieldhash("GreenTransfer")),
            std::pair(kt::strhash("BlueTransfer"), kt::fieldhash("BlueTransfer")),
            std::pair(kt::strhash("AlphaTransfer"), kt::fieldhash("AlphaTransfer"))
         };

         const auto channel = std::ranges::find(transfers, Loc.sub_field_hash, &decltype(transfers)::value_type::first);
         if (channel IS transfers.end()) return false;
         RemapTransfer *live;
         if ((Target->get(channel->second, live) != ERR::Okay) or (not live)) return false;
         if (not Write) return Visitor(*live);
         auto copy = *live;
         if (not Visitor(copy)) return false;
         const auto field = FindField(Target, channel->second, nullptr);
         return field and (Target->set(field, (const void *)&copy) IS ERR::Okay);
      }

      case AnimSubStorage::INDEXED_API: {
         auto lighting = (objLightingFX *)Target;
         LightGeometry geometry;
         if (lighting->getLight(Loc.sub_index, &geometry) != ERR::Okay) return false;
         if (not Visitor(geometry)) return false;
         return (not Write) or (lighting->setLight(Loc.sub_index, &geometry) IS ERR::Okay);
      }

      default: return false;
   }
}

//********************************************************************************************************************
// Pass the animated stops of each transition to its object.  All of the stops for a frame are applied together, because
// a stop can legitimately move past the position that its neighbour had in the previous frame.  As for gradients, an
// offset that is lower than its predecessor is raised to match it.

static void apply_transition_stops(extSVG *SVG)
{
   if (not SVG->TransitionStopsDirty) return;

   bool remaining = false;
   for (auto &[id, record] : SVG->TransitionStops) {
      if (not record.dirty) continue;

      kt::ScopedObjectLock<objVectorTransition> transition(id, 1000);
      if (not transition.granted()) {
         remaining = true;
         continue;
      }

      double last_offset = 0;
      bool needs_clamp = false;
      for (const auto &stop : record.stops) {
         if (stop.Offset < last_offset) {
            needs_clamp = true;
            break;
         }
         last_offset = stop.Offset;
      }

      ERR error;
      if (not needs_clamp) error = transition->setStops(record.stops);
      else {
         auto stops = record.stops;
         last_offset = 0;
         for (auto &stop : stops) stop.Offset = last_offset = std::max(stop.Offset, last_offset);
         error = transition->setStops(stops);
      }

      if (error IS ERR::Okay) record.dirty = false;
      else remaining = true;
   }

   SVG->TransitionStopsDirty = remaining;
}

//********************************************************************************************************************

static std::string_view anim_parameter_value(std::string_view Binding, std::string_view Name)
{
   for (auto token : Binding | std::views::split(' ')) {
      const std::string_view entry(token.begin(), token.end());
      const auto separator = entry.find('=');
      if (entry.substr(0, separator) IS Name) return entry.substr(separator + 1);
   }

   return {};
}

static bool apply_parameter(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   std::string binding;
   if (acGetKey(Target, Loc.key, binding) != ERR::Okay) return false;
   std::string text;

   if (Attr.codec IS AnimCodec::LENGTH) {
      Unit unit;
      if (not anim_sample_length(*Target, Attr, Sample, unit)) return false;
      text = format_anim_length(unit);
   }
   else text = anim_sample_text(Sample);

   if ((Attr.name IS "in") and (standard_filter_input(text) IS VSF::REFERENCE)) {
      auto id = anim_effect_reference(SVG, *Target, text);
      if (not id or not *id) return false;
      text = "#" + std::to_string(*id);
   }

   if (text IS anim_parameter_value(binding, Attr.name)) return true;

   std::string updated;
   for (const auto name : { "in", "min", "max", "channel", "transfer", "edge" }) {
      const auto value = (Attr.name IS name) ? std::string_view(text) : anim_parameter_value(binding, name);
      if (value.empty()) continue;
      if (not updated.empty()) updated += ' ';
      updated += name;
      updated += '=';
      updated += value;
   }

   return acSetKey(Target, Loc.key, updated) IS ERR::Okay;
}

static bool read_parameter(extSVG *, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   std::string &Out) noexcept
{
   std::string binding;
   if (acGetKey(Target, Loc.key, binding) != ERR::Okay) return false;
   Out = anim_parameter_value(binding, Attr.name);
   return true;
}

//********************************************************************************************************************

static bool apply_anim_subfield(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   if (Loc.sub_storage IS AnimSubStorage::KEY_API) return apply_parameter(SVG, Target, Loc, Attr, Sample);
   bool unchanged = false;
   const bool applied = visit_anim_subfield(SVG, Target, Loc, true, [&](auto &Record) {
      return visit_anim_member(Record, Attr.member_hash, [&](auto &Value, auto &...Count) {
         using value_type = std::decay_t<decltype(Value)>;

         if constexpr (std::is_same_v<value_type, FRGB>) {
            if (auto colour = anim_sample_colour(*Target, Sample)) {
               if ((unchanged = same_anim_colour(*colour, Value))) return false;
               Value = *colour;
               return true;
            }
         }
         else if constexpr (std::is_same_v<value_type, std::string>) {
            std::string text;
            if (Attr.codec IS AnimCodec::TRANSFORM) {
               VectorMatrix matrix;
               if (not sample_definition_transform(Sample, matrix)) return false;
               text = matrix_string(matrix);
            }
            else text = anim_sample_text(Sample);

            if ((unchanged = (Value IS text))) return false;
            Value = std::move(text);
            return true;
         }
         else if constexpr (sizeof...(Count) > 0) {
            std::vector<double> values;
            if (not anim_sample_list(Sample, Attr, values) or (values.size() > std::size(Value))) return false;
            ((Count = int(values.size())), ...);
            std::copy(values.begin(), values.end(), Value);
            return true;
         }
         else if constexpr (std::is_enum_v<value_type>) {
            if (auto number = lookup_anim_enum(Attr.enum_id, anim_sample_text(Sample), AnimNsRule::SVG)) {
               if ((unchanged = (Value IS value_type(*number)))) return false;
               Value = value_type(*number);
               return true;
            }
         }
         else {
            std::optional<double> number;
            if (Attr.codec IS AnimCodec::LENGTH) {
               Unit unit;
               if (anim_sample_length(*Target, Attr, Sample, unit)) number = unit.Value;
            }
            else if (Attr.codec IS AnimCodec::BOOL) {
               const auto text = anim_sample_text(Sample);
               if ((text IS "true") or (text IS "1")) number = 1;
               else if ((text IS "false") or (text IS "0")) number = 0;
            }
            else number = anim_sample_number(Sample, Attr);

            if (not number) return false;
            if (Attr.clamp) *number = std::clamp(*number, Attr.min, Attr.max);

            if constexpr (std::is_integral_v<value_type>) {
               if ((*number < INT_MIN) or (*number > INT_MAX)) return false;
               *number = std::round(*number);
            }

            if ((unchanged = (Value IS value_type(*number)))) return false;
            Value = value_type(*number);
            return true;
         }

         return false;
      });
   });

   return applied or unchanged;
}

static bool read_anim_subfield(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   std::string &Out) noexcept
{
   if (Loc.sub_storage IS AnimSubStorage::KEY_API) return read_parameter(SVG, Target, Loc, Attr, Out);

   return visit_anim_subfield(SVG, Target, Loc, false, [&](auto &Record) {
      return visit_anim_member(Record, Attr.member_hash, [&](auto &Value, auto &...Count) {
         using value_type = std::decay_t<decltype(Value)>;
         if constexpr (std::is_same_v<value_type, FRGB>) Out = format_anim_colour(Value);
         else if constexpr (std::is_same_v<value_type, std::string>) Out = Value;
         else if constexpr (sizeof...(Count) > 0) Out = format_anim_list(std::span(Value, (size_t(Count), ...)));
         else if constexpr (std::is_enum_v<value_type>) Out = format_anim_enum(Attr.enum_id, int(Value));
         else Out = animation_number(double(Value));
         return true;
      });
   });
}

//********************************************************************************************************************

static bool apply_layer_input(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   const auto text = anim_sample_text(Sample);
   const auto type = text IS "none" ? VSF::NONE : standard_filter_input(text);
   const auto reference = (type IS VSF::REFERENCE) ? anim_effect_reference(SVG, *Target, text) : std::optional(0);
   if (not reference or ((type IS VSF::REFERENCE) and not *reference)) return false;
   bool unchanged = false;

   const bool applied = visit_anim_subfield(SVG, Target, Loc, true, [&](auto &Record) {
      if constexpr (requires { Record.SourceType; Record.EffectID; }) {
         unchanged = (Record.SourceType IS type) and (Record.EffectID IS *reference);
         if (unchanged) return false;
         Record.SourceType = type;
         Record.EffectID = *reference;
         return true;
      }
      else return false;
   });

   return applied or unchanged;
}

static bool read_layer_input(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   return visit_anim_subfield(SVG, Target, Loc, false, [&](const auto &Record) {
      if constexpr (requires { Record.SourceType; Record.EffectID; }) {
         Out = format_filter_input(Record.SourceType, Record.EffectID);
         return true;
      }
      else return false;
   });
}

static bool apply_particle_rect(extSVG *, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   std::vector<double> values;
   if (not anim_sample_list(Sample, Attr, values) or (values.size() != 4)) return false;
   return visit_anim_array<ScatterParticle>(Target, Loc, kt::fieldhash("Particles"), true, [&](auto &Particle) {
      Particle.X = values[0];
      Particle.Y = values[1];
      Particle.Width = values[2];
      Particle.Height = values[3];
      return true;
   });
}

static bool read_particle_rect(extSVG *, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   return visit_anim_array<ScatterParticle>(Target, Loc, kt::fieldhash("Particles"), false, [&](const auto &Particle) {
      Out = format_anim_list(std::array { Particle.X, Particle.Y, Particle.Width, Particle.Height });
      return true;
   });
}

//********************************************************************************************************************

static bool apply_light_option(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   auto it = SVG->LightSettings.find({ Target->UID, Loc.sub_index });
   if (it IS SVG->LightSettings.end()) return false;
   auto options = it->second;
   if (Attr.name IS "colour") {
      if (Sample.restoring() and Sample.value.empty()) options.Flags &= ~LOF::COLOUR;
      else if (auto colour = anim_sample_colour(*Target, Sample)) {
         options.Colour = *colour;
         options.Flags |= LOF::COLOUR;
      }
      else return false;
   }
   else if (Attr.name IS "shadows") {
      const auto text = anim_sample_text(Sample);
      if (text IS "true") options.Flags &= ~LOF::NO_SHADOWS;
      else if (text IS "false") options.Flags |= LOF::NO_SHADOWS;
      else return false;
   }
   else {
      auto value = anim_sample_number(Sample, Attr);
      if (not value or (*value < 0)) return false;
      if (Attr.name IS "range") options.Range = *value;
      else options.Intensity = *value;
   }
   if (((objLightingFX *)Target)->setLightOptions(Loc.sub_index, &options) != ERR::Okay) return false;
   it->second = options;
   return true;
}

static bool read_light_option(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   std::string &Out) noexcept
{
   auto it = SVG->LightSettings.find({ Target->UID, Loc.sub_index });
   if (it IS SVG->LightSettings.end()) return false;
   const auto &options = it->second;
   if (Attr.name IS "colour") Out = (options.Flags & LOF::COLOUR) != LOF::NIL ?
      format_anim_colour(options.Colour) : "";
   else if (Attr.name IS "shadows") Out = (options.Flags & LOF::NO_SHADOWS) IS LOF::NIL ? "true" : "false";
   else Out = animation_number((Attr.name IS "range") ? options.Range : options.Intensity);
   return true;
}

//********************************************************************************************************************

static bool apply_clip_units(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   auto units = lookup_anim_enum(Attr.enum_id, anim_sample_text(Sample), AnimNsRule::SVG);
   if (not units) return false;
   auto clip = (objVectorClip *)Target;
   if (clip->Units IS VUNIT(*units)) return true;
   if (clip->setUnits(VUNIT(*units)) != ERR::Okay) return false;
   const bool relative = clip->Units IS VUNIT::BOUNDING_BOX;
   clip->Viewport->setViewWidth(relative ? 1 : 0);
   clip->Viewport->setViewHeight(relative ? 1 : 0);
   if (not relative) {
      clip->Viewport->setX(0);
      clip->Viewport->setY(0);
   }
   return true;
}

//********************************************************************************************************************

static bool read_clip_units(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   std::string &Out) noexcept
{
   Out = format_anim_enum(Attr.enum_id, int(((objVectorClip *)Target)->Units));
   return true;
}

//********************************************************************************************************************

static bool read_definition_transform(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   VectorMatrix combined;
   combined.reset();
   if (Target->classID() IS CLASSID::VECTORCLIP) {
      VectorMatrix *matrices = nullptr;
      ((objVectorClip *)Target)->Viewport->getMatrices(matrices);
      for (auto matrix = matrices; matrix; matrix = matrix->Next) vec::MultiplyMatrix(&combined, matrix);
   }
   else {
      std::span<VectorMatrix> matrices;
      if (Target->get(kt::fieldhash("Matrices"), matrices, false) != ERR::Okay) return false;
      for (auto &matrix : matrices) vec::MultiplyMatrix(&combined, &matrix);
   }
   Out = matrix_string(combined);
   return true;
}

//********************************************************************************************************************

static bool apply_definition_transform(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   VectorMatrix matrix;
   if (not sample_definition_transform(Sample, matrix)) return false;

   auto text = matrix_string(matrix);
   std::string current;
   if (read_definition_transform(SVG, Target, Loc, Attr, current) and (current IS text)) return true;
   if (Target->classID() IS CLASSID::VECTORCLIP) {
      auto viewport = ((objVectorClip *)Target)->Viewport;
      VectorMatrix *existing = nullptr;
      viewport->getMatrices(existing);
      while (existing and (unsigned(existing->Tag) != MTAG_SVG_TRANSFORM)) existing = existing->Next;
      if (not existing) {
         if (viewport->newMatrix(&existing, false) != ERR::Okay) return false;
         existing->Tag = MTAG_SVG_TRANSFORM;
      }
      vec::ResetMatrix(existing);
      vec::MultiplyMatrix(existing, &matrix);
      vec::FlushMatrix(existing);
      return true;
   }
   return Target->set(FindField(Target, Attr.field_hash, nullptr), text) IS ERR::Okay;
}

//********************************************************************************************************************

static bool apply_pattern_viewbox(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   std::vector<double> values;
   if (not anim_sample_list(Sample, Attr, values) or (values.size() != 4)) return false;
   auto viewport = ((objVectorPattern *)Target)->Viewport;
   viewport->setViewX(values[0]);
   viewport->setViewY(values[1]);
   viewport->setViewWidth(values[2]);
   viewport->setViewHeight(values[3]);
   return true;
}

static bool read_pattern_viewbox(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   auto viewport = ((objVectorPattern *)Target)->Viewport;
   std::array<double, 4> values;
   viewport->getViewX(values[0]);
   viewport->getViewY(values[1]);
   viewport->getViewWidth(values[2]);
   viewport->getViewHeight(values[3]);
   Out = format_anim_list(values);
   return true;
}

//********************************************************************************************************************

static bool apply_filter_aspect(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   return Target->set(FindField(Target, Attr.field_hash, nullptr), int(parse_aspect_ratio(anim_sample_text(Sample))))
      IS ERR::Okay;
}

static bool read_filter_aspect(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   std::string &Out) noexcept
{
   int value;
   if (Target->get(Attr.field_hash, value) != ERR::Okay) return false;
   Out = save_aspect_ratio(ARF(value));
   return true;
}

//********************************************************************************************************************

static bool apply_filter_image(extSVG *SVG, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   auto text = anim_sample_text(Sample);
   if (Target->classID() IS CLASSID::SOURCEFX) {
      return ((objSourceFX *)Target)->setSourceName(filter_source_name(SVG, uri_name(text))) IS ERR::Okay;
   }
   if (Target->classID() != CLASSID::IMAGEFX) return false;

   auto image = (objImageFX *)Target;
   std::string_view previous;
   constexpr auto field = kt::fieldhash("ImageHref");
   if ((image->get(field, previous) IS ERR::Okay) and (text IS previous)) return true;

   const auto href = FindField(image, field, nullptr);
   if (not href) return false;
   if (text.empty()) return image->set(href, text) IS ERR::Okay;
   if (not safe_filter_path(text)) return false;

   // A missing image or map is a transparent result.  Path preserves the previous bitmap on failure, so clear it
   // before recording the unavailable reference so we only try loading it once per change.
   if (image->setPath(filter_image_path(SVG, text)) != ERR::Okay) {
      if (image->set(href, "") != ERR::Okay) return false;
   }
   return image->set(href, text) IS ERR::Okay;
}

static bool read_filter_image(extSVG *SVG, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   if (Target->classID() IS CLASSID::SOURCEFX) {
      Object *source = nullptr;
      if (((objSourceFX *)Target)->getSource(source) != ERR::Okay) return false;
      if (source) {
         std::string_view id;
         ((objVector *)source)->getSID(id);
         Out = "#" + std::string(id);
      }
      else Out.clear();
      return true;
   }

   if (Target->get(kt::fieldhash("ImageHref"), Out) IS ERR::Okay) return true;
   std::string_view path;
   if (((objImageFX *)Target)->getPath(path) != ERR::Okay) return false;
   if (const auto base = folder(SVG); path.starts_with(base)) path.remove_prefix(base.size());
   Out = path;
   return true;
}

//********************************************************************************************************************

static bool apply_stitch(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &, const AnimSample &Sample)
   noexcept
{
   const auto text = anim_sample_text(Sample);
   auto noise = (objTurbulenceFX *)Target;
   if (iequals(text, "stitch")) return noise->setStitch(true) IS ERR::Okay;
   if (iequals(text, "noStitch")) return noise->setStitch(false) IS ERR::Okay;
   return false;
}

static bool read_stitch(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &, std::string &Out) noexcept
{
   int enabled;
   if (Target->get(kt::fieldhash("Stitch"), enabled) != ERR::Okay) return false;
   Out = enabled ? "stitch" : "noStitch";
   return true;
}

static bool apply_matrix_values(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   std::vector<double> values;
   if (not anim_sample_list(Sample, Attr, values) or (values.size() > 20)) return false;
   return ((objColourFX *)Target)->setValues(values) IS ERR::Okay;
}

static bool read_matrix_values(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &, std::string &Out)
   noexcept
{
   std::span<double> values;
   if (((objColourFX *)Target)->getValues(values) != ERR::Okay) return false;
   Out = format_anim_list(values);
   return true;
}
