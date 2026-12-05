// Parameter maps: parsing, serialisation and lookup.

//********************************************************************************************************************
// Parameter maps share a single table grouped by consumer.  The descriptor span is static for each effect class.

static auto filter_param_bindings(const extFilterEffect *Effect)
{
   auto &maps = Effect->Filter->ParamMaps;
   return std::ranges::equal_range(maps, Effect->UID, {}, [](const filter_param_binding &Binding) {
      return Binding.Consumer->UID;
   });
}

std::span<const filter_param_binding> active_filter_params(const extFilterEffect *Effect)
{
   const auto extension = Effect->FilterExtension;
   if ((not extension) or extension->Params.empty() or (not Effect->Filter) or Effect->Filter->ParamMaps.empty() or
       (extension->ParamsActive and (not extension->ParamsActive(Effect)))) return {};
   return std::span(filter_param_bindings(Effect));
}

bool has_param_maps(const extFilterEffect *Effect)
{
   return not active_filter_params(Effect).empty();
}

const filter_param_binding * active_filter_param(const extFilterEffect *Effect, uint16_t ParamID)
{
   auto maps = planned_filter_params(Effect);
   const auto binding = std::ranges::find_if(maps, [&](const filter_param_binding &Binding) {
      return Binding.Desc->ParamID IS ParamID;
   });
   return (binding != maps.end()) ? &*binding : nullptr;
}

const filter_param_desc * find_filter_param(const extFilterEffect *Effect, std::string_view Name)
{
   if (not Effect->FilterExtension) return nullptr;
   const auto params = Effect->FilterExtension->Params;
   const auto desc = std::ranges::find_if(params, [&](const filter_param_desc &Desc) {
      return kt::iequals(Desc.Name, Name) or kt::iequals(Desc.XMLName, Name) or
         (Desc.LegacyXMLName and kt::iequals(Desc.LegacyXMLName, Name));
   });
   return desc != params.end() ? &*desc : nullptr;
}

static ERR find_filter_effect(const extVectorFilter *Filter, std::string_view Key, extFilterEffect *&Result)
{
   Result = nullptr;
   if (Key.empty()) return ERR::NullArgs;
   OBJECTID id = 0;
   if (Key.starts_with('#')) {
      Key.remove_prefix(1);
      const auto end = Key.data() + Key.size();
      const auto parsed = std::from_chars(Key.data(), end, id);
      if ((parsed.ec != std::errc()) or (parsed.ptr != end) or (id <= 0)) return ERR::Search;
   }

   for (const auto effect : Filter->Effects) {
      if ((effect->Owner != Filter) or effect->collecting()) continue;
      if (id ? (effect->UID IS id) : kt::iequals(effect->Name, Key)) {
         if (Result) {
            kt::Log("FilterParameter").warning("Effect name '%.*s' is ambiguous in filter #%d.",
               int(Key.size()), Key.data(), Filter->UID);
            return ERR::InvalidValue;
         }
         Result = effect;
         if (id) break;
      }
   }
   if (Result) return ERR::Okay;
   return (id and GetObjectPtr(id)) ? ERR::InvalidValue : ERR::Search;
}

static constexpr std::array glParamSources {
   std::string_view("SourceGraphic"), std::string_view("SourceAlpha"),
   std::string_view("BackgroundImage"), std::string_view("BackgroundAlpha")
};
static constexpr std::array glParamSourceAliases {
   std::string_view("GRAPHIC"), std::string_view("ALPHA"), std::string_view("BKGD"), std::string_view("BKGD_ALPHA")
};
static constexpr std::array glParamChannels {
   std::string_view("red"), std::string_view("green"), std::string_view("blue"),
   std::string_view("alpha"), std::string_view("luminance")
};
static constexpr std::array glParamTransfers { std::string_view("stored"), std::string_view("linear") };
static constexpr std::array glParamEdges {
   std::string_view("transparent"), std::string_view("clamp"), std::string_view("repeat"), std::string_view("mirror")
};

static filter_map_transfer default_param_transfer(MCH Channel)
{
   return (Channel IS MCH::LUMINANCE) ? filter_map_transfer::LINEAR : filter_map_transfer::STORED;
}

filter_input_contract filter_param_contract(const filter_param_binding &Binding)
{
   const bool point = Binding.Desc->Cadence IS filter_param_cadence::POINT;
   const bool wrap = (Binding.Edge IS FEM::REPEAT) or (Binding.Edge IS FEM::MIRROR);
   return {
      .Kind = filter_input_kind::SCALAR_MAP,
      .ContributesRegion = false,
      .Optional = true,
      .XChannel = map_channel(Binding.Channel),
      .Transfer = Binding.Transfer,
      .Fallback = { INVALID_FILTER_SAMPLE, 0.0f },
      .Interpolation = point ? filter_interpolation::BILINEAR : filter_interpolation::NEAREST,
      .Edge = Binding.Edge,
      .Sampling = { .EntireRegion = point and wrap and (Binding.Source != VSF::REFERENCE) },
      .TransparentFallback = Binding.Channel != MCH::ALPHA,
      .WholeProducer = point or (Binding.Edge != FEM::TRANSPARENT)
   };
}

ERR parse_filter_decimal(std::string_view Token, double &Number)
{
   if (Token.starts_with('+')) {
      Token.remove_prefix(1);
      if (Token.starts_with('-')) return ERR::Syntax;
   }
   if (Token.empty()) return ERR::Syntax;
   const auto end = Token.data() + Token.size();
   const auto parsed = std::from_chars(Token.data(), end, Number);
   if (parsed.ptr != end) return ERR::Syntax;
   if (parsed.ec IS std::errc::result_out_of_range) return ERR::OutOfRange;
   if (parsed.ec != std::errc()) return ERR::Syntax;
   return std::isfinite(Number) ? ERR::Okay : ERR::InvalidValue;
}

static ERR parse_filter_param_endpoint(std::string_view Token, const filter_param_desc &Desc, Unit &Value)
{
   const bool scaled = Token.ends_with('%');
   if (scaled) {
      if (Desc.Kind != filter_param_kind::UNIT) return ERR::InvalidValue;
      Token.remove_suffix(1);
   }

   double number;
   if (auto error = parse_filter_decimal(Token, number); error != ERR::Okay) return error;
   if (scaled) number /= 100.0;
   if ((number < Desc.MinLimit) or (number > Desc.MaxLimit)) return ERR::OutOfRange;
   Value = Unit(number, scaled ? FD_SCALED : 0);
   return ERR::Okay;
}

static constexpr char glParamWhitespace[] = " \t\r\n\f\v";

static ERR parse_filter_param(std::string_view Value, filter_param_binding &Binding)
{
   enum option { IN, MIN, MAX, CHANNEL, TRANSFER, EDGE, COUNT };
   constexpr std::array<std::string_view, COUNT> keys { "in", "min", "max", "channel", "transfer", "edge" };
   std::array<std::string_view, COUNT> tokens = {};
   const bool key_value = Value.substr(0, Value.find_first_of(glParamWhitespace)).find('=') != Value.npos;
   size_t index = 0;
   while (not Value.empty()) {
      const auto split = Value.find_first_of(glParamWhitespace);
      auto token = Value.substr(0, split);
      if (key_value) {
         const auto equals = token.find('=');
         if (equals IS std::string_view::npos) return ERR::Syntax;
         const auto key = token.substr(0, equals);
         const auto it = std::ranges::find_if(keys, [&](auto Name) { return kt::iequals(Name, key); });
         if (it IS keys.end()) return ERR::Syntax;
         index = it - keys.begin();
         token.remove_prefix(equals + 1);
      }
      if ((index >= tokens.size()) or token.empty() or (token.find('=') != token.npos) or
          (not tokens[index].empty())) {
         return ERR::Syntax;
      }
      tokens[index++] = token;
      if (split IS std::string_view::npos) break;
      Value.remove_prefix(Value.find_first_not_of(glParamWhitespace, split));
   }
   if (tokens[IN].empty() or tokens[MIN].empty() or tokens[MAX].empty()) return ERR::Syntax;

   if (auto error = parse_filter_param_endpoint(tokens[MIN], *Binding.Desc, Binding.Min); error != ERR::Okay) {
      return error;
   }
   if (auto error = parse_filter_param_endpoint(tokens[MAX], *Binding.Desc, Binding.Max); error != ERR::Okay) {
      return error;
   }

   auto read_option = [](auto &Setting, std::string_view Token, const auto &Names) {
      if (Token.empty()) return true;
      const auto it = std::ranges::find_if(Names, [&](auto Name) { return kt::iequals(Name, Token); });
      if (it IS Names.end()) return false;
      Setting = std::remove_reference_t<decltype(Setting)>(it - Names.begin());
      return true;
   };
   Binding.Edge = Binding.Desc->DefaultEdge;
   if ((not read_option(Binding.Edge, tokens[EDGE], glParamEdges)) or
       (not read_option(Binding.Channel, tokens[CHANNEL], glParamChannels))) return ERR::InvalidValue;
   Binding.Transfer = default_param_transfer(Binding.Channel);
   if (not read_option(Binding.Transfer, tokens[TRANSFER], glParamTransfers)) return ERR::InvalidValue;
   if (((Binding.Channel IS MCH::LUMINANCE) or (Binding.Channel IS MCH::ALPHA)) and
       (Binding.Transfer != default_param_transfer(Binding.Channel))) return ERR::InvalidValue;

   for (size_t i = 0; i < glParamSources.size(); i++) {
      if ((tokens[IN] IS glParamSources[i]) or (tokens[IN] IS glParamSourceAliases[i])) {
         Binding.Source = VSF(size_t(VSF::GRAPHIC) + i);
         return ERR::Okay;
      }
   }

   auto effect = Binding.Consumer;
   extFilterEffect *producer;
   auto error = find_filter_effect(effect->Filter, tokens[IN], producer);
   if (error != ERR::Okay) return error;
   if ((error = check_filter_reference(effect, producer, filter_input_role::PARAMETER, Binding.Desc->ParamID)) !=
       ERR::Okay) return error;
   Binding.Source = VSF::REFERENCE;
   Binding.Reference = producer;
   return validate_filter_input_format(effect, filter_param_contract(Binding), producer);
}

ERR set_filter_param(extFilterEffect *Effect, std::string_view Key, std::string_view Value)
{
   auto filter = Effect->Filter;
   if ((not filter) or (Effect->Owner != filter) or Effect->collecting()) return ERR::InvalidState;
   if (Key.empty()) return ERR::NullArgs;
   if (filter->Render or filter->Composing) return ERR::InUse;
   const auto desc = find_filter_param(Effect, Key);
   if (not desc) return ERR::NoSupport;

   auto &maps = filter->ParamMaps;
   const auto bindings = filter_param_bindings(Effect);
   const auto binding = std::ranges::find(bindings, desc, &filter_param_binding::Desc);
   Value = Value.substr(0, Value.find_last_not_of(glParamWhitespace) + 1);
   Value.remove_prefix(std::min(Value.size(), Value.find_first_not_of(glParamWhitespace)));
   if (Value.empty() or kt::iequals(Value, "none")) {
      if (binding IS bindings.end()) return ERR::Okay;
      maps.erase(binding);
   }
   else {
      filter_param_binding parsed { .Consumer = Effect, .Desc = desc };
      if (auto error = parse_filter_param(Value, parsed); error != ERR::Okay) return error;
      if (const auto validate = Effect->FilterExtension->ValidateParam) {
         if (auto error = validate(Effect, desc->ParamID, parsed.Min, parsed.Max); error != ERR::Okay) return error;
      }
      if (binding != bindings.end()) *binding = parsed;
      else {
         if (maps.size() >= MAX_FILTER_INPUTS) return ERR::ArrayFull;
         maps.insert(binding, parsed);
      }
   }
   filter->GraphRevision++;
   effect_modified(Effect);
   return ERR::Okay;
}

static std::string format_filter_param_endpoint(const Unit &Endpoint)
{
   double number = Endpoint.Value;
   if (Endpoint.scaled()) {
      number = std::clamp(number * 100.0, std::numeric_limits<double>::lowest(), std::numeric_limits<double>::max());
      // Multiplication can round to an adjacent percentage.  Preserve the scaled value when it is parsed again.
      if (number / 100.0 != Endpoint.Value) {
         number = std::nextafter(number, (number / 100.0 < Endpoint.Value) ?
            std::numeric_limits<double>::infinity() : -std::numeric_limits<double>::infinity());
      }
   }
   char buffer[64];
   const auto formatted = std::to_chars(buffer, buffer + sizeof(buffer), number, std::chars_format::general);
   std::string value(buffer, formatted.ptr);
   if (Endpoint.scaled()) value += '%';
   return value;
}

template<class ATTRIBUTE>
static void write_filter_param_attributes(const filter_param_binding &Binding, ATTRIBUTE Attribute)
{
   Attribute("min", format_filter_param_endpoint(Binding.Min));
   Attribute("max", format_filter_param_endpoint(Binding.Max));
   if (Binding.Channel != MCH::LUMINANCE) Attribute("channel", glParamChannels[size_t(Binding.Channel)]);
   if (Binding.Transfer != default_param_transfer(Binding.Channel)) {
      Attribute("transfer", glParamTransfers[size_t(Binding.Transfer)]);
   }
   if (Binding.Edge != Binding.Desc->DefaultEdge) Attribute("edge", glParamEdges[size_t(Binding.Edge)]);
}

void write_filter_param_xml_attributes(const filter_param_binding &Binding, filter_xml_element &Element)
{
   write_filter_param_attributes(Binding, [&](std::string_view Name, std::string_view Value) {
      Element.attribute(Name, Value);
   });
}

ERR get_filter_param(extFilterEffect *Effect, std::string_view Key, std::string &Value)
{
   if ((not Effect->Filter) or (Effect->Owner != Effect->Filter) or Effect->collecting()) return ERR::InvalidState;
   const auto bindings = filter_param_bindings(Effect);
   if (Key.empty()) {
      Value.clear();
      for (const auto &binding : bindings) {
         if (not Value.empty()) Value += ',';
         Value += binding.Desc->Name;
      }
      return ERR::Okay;
   }

   const auto desc = find_filter_param(Effect, Key);
   if (not desc) return ERR::NoSupport;
   const auto binding = std::ranges::find(bindings, desc, &filter_param_binding::Desc);
   if (binding IS bindings.end()) return ERR::Search;
   Value = "in=";
   if (binding->Reference) {
      Value += '#';
      Value += std::to_string(binding->Reference->UID);
   }
   else Value += glParamSources[size_t(binding->Source) - size_t(VSF::GRAPHIC)];
   write_filter_param_attributes(*binding, [&](std::string_view Name, std::string_view Setting) {
      Value += ' ';
      Value += Name;
      Value += '=';
      Value += Setting;
   });
   return ERR::Okay;
}

ERR resolve_filter_param_key(extVectorFilter *Filter, std::string_view &Key, extFilterEffect *&Effect)
{
   const auto split = Key.rfind('.');
   if ((split IS std::string_view::npos) or (split + 1 IS Key.size())) return ERR::NullArgs;
   const auto error = find_filter_effect(Filter, Key.substr(0, split), Effect);
   Key.remove_prefix(split + 1);
   return error;
}
