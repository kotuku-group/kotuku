// XVG parameter declarations, substitution, scopes and schema discovery.

static bool can_substitute_param(std::string_view Name) noexcept
{
   return (Name != "id") and (not is_required_params_attrib(Name));
}

//********************************************************************************************************************

static bool is_param_value(std::string_view Value) noexcept
{
   if (Value.find_first_of(std::string_view("\x01\x04", 2)) != std::string_view::npos) return true;
   return trim_ws(Value).starts_with("param(");
}

//********************************************************************************************************************
// Parameter names are shared with CSS env(--name), so a leading '--' is not part of the name.

static std::string_view param_key(std::string_view Name) noexcept
{
   if (Name.starts_with("--")) Name.remove_prefix(2);
   return Name;
}

// The editor must be able to pass every declared key back through SetKey().

static bool valid_param_key(std::string_view Key) noexcept
{
   if (Key.empty()) return false;
   for (unsigned char ch : Key) {
      if ((ch <= 0x20) or (ch IS '(') or (ch IS ')')) return false;
   }
   return true;
}

//********************************************************************************************************************
// Locates the deferred reference that opens at Pos.  Returns the index of its PARAM_REF_CLOSE, or npos if the
// encoding is malformed.  Name and Fallback receive the parts; HasFallback is false if no fallback was given.

static size_t parse_param_ref(std::string_view Value, size_t Pos, std::string_view &Name, std::string_view &Fallback,
   bool &HasFallback) noexcept
{
   int depth = 0;
   size_t separator = std::string_view::npos;
   for (size_t i = Pos; i < Value.size(); i++) {
      if (Value[i] IS PARAM_REF_OPEN) depth++;
      else if ((Value[i] IS PARAM_REF_FALLBACK) and (depth IS 1) and (separator IS std::string_view::npos)) {
         separator = i;
      }
      else if ((Value[i] IS PARAM_REF_CLOSE) and (--depth IS 0)) {
         HasFallback = separator != std::string_view::npos;
         Name = Value.substr(Pos + 1, (HasFallback ? separator : i) - Pos - 1);
         Fallback = HasFallback ? Value.substr(separator + 1, i - separator - 1) : std::string_view{};
         return i;
      }
   }
   return std::string_view::npos;
}


//********************************************************************************************************************
// Locates the deferred custom property reference that opens at Pos (see CP_REF_OPEN).  Returns the index of its
// CP_REF_CLOSE, or npos if the encoding is malformed.

struct CustomPropRef {
   std::string_view name, value, fallback;
   int decl_id = 0;
   bool has_value = false, has_fallback = false;
};

static size_t parse_custom_prop_ref(std::string_view Value, size_t Pos, CustomPropRef &Ref) noexcept
{
   constexpr auto npos = std::string_view::npos;
   int depth = 0;
   size_t id = npos, value = npos, fallback = npos;
   for (size_t i = Pos; i < Value.size(); i++) {
      switch (Value[i]) {
         case CP_REF_OPEN: depth++; break;
         case CP_REF_ID:       if ((depth IS 1) and (id IS npos)) id = i; break;
         case CP_REF_VALUE:    if ((depth IS 1) and (value IS npos)) value = i; break;
         case CP_REF_FALLBACK: if ((depth IS 1) and (fallback IS npos)) fallback = i; break;
         case CP_REF_CLOSE:
            if (--depth IS 0) {
               if (id IS npos) return npos;
               Ref.name = Value.substr(Pos + 1, id - Pos - 1);
               auto id_text = Value.substr(id + 1, std::min({ value, fallback, i }) - id - 1);
               std::from_chars(id_text.data(), id_text.data() + id_text.size(), Ref.decl_id);
               Ref.has_value = value != npos;
               if (Ref.has_value) Ref.value = Value.substr(value + 1, std::min(fallback, i) - value - 1);
               Ref.has_fallback = fallback != npos;
               if (Ref.has_fallback) Ref.fallback = Value.substr(fallback + 1, i - fallback - 1);
               return i;
            }
            break;
      }
   }
   return npos;
}

//********************************************************************************************************************
// Declaration blocks are consumed by the metadata pass, before styles, queries or lets can interpret their text.

static XvgParamDecl & param_entry(extSVG *Self, std::string_view Name)
{
   if (auto it = Self->ParamIndex.find(Name); it != Self->ParamIndex.end()) return Self->ParamDecls[it->second];
   Self->ParamIndex.emplace(std::string(Name), Self->ParamDecls.size());
   auto &entry = Self->ParamDecls.emplace_back();
   entry.Name = Name;
   return entry;
}

static bool parse_param_number(std::string_view Value, double &Number) noexcept
{
   auto text = trim_ws(Value);
   if (text.empty()) return false;
   if (text.starts_with('+') and not text.starts_with("+-")) text.remove_prefix(1);
   auto end = text.data() + text.size();
   auto result = std::from_chars(text.data(), end, Number);
   return (result.ec IS std::errc()) and (result.ptr IS end) and std::isfinite(Number);
}

static bool parse_param_bool(std::string_view Value, bool &Result) noexcept
{
   auto text = trim_ws(Value);
   if (iequals(text, "true") or (text IS "1") or iequals(text, "yes") or iequals(text, "on")) {
      Result = true;
      return true;
   }
   if (iequals(text, "false") or (text IS "0") or iequals(text, "no") or iequals(text, "off")) {
      Result = false;
      return true;
   }
   return false;
}

static void collect_document_params(extSVG *Self, const XTag &Block, std::string_view Group)
{
   svg_log log("XVG");
   for (auto &tag : Block.Children) {
      if (svg_tag_is(tag, SVF_kotuku_group)) {
         auto label = tag.attrib("label");
         collect_document_params(Self, tag, label ? std::string_view(*label) : Group);
         continue;
      }
      if (not svg_tag_is(tag, SVF_kotuku_param)) continue;

      auto name = tag.attrib("name");
      auto key = name ? param_key(trim_ws(*name)) : std::string_view();
      if (not valid_param_key(key)) {
         log.warning("<xvg:param> requires a valid name @ line %d.", tag.LineNo);
         continue;
      }
      auto &param = param_entry(Self, key);
      if (param.Declared) {
         log.warning("Duplicate parameter '%s' @ line %d.", param.Name.c_str(), tag.LineNo);
         continue;
      }
      param.Declared = true;
      param.LineNo = tag.LineNo;
      param.Group = Group;
      if (auto type = tag.attrib("type")) {
         if (*type IS "color") param.Type = "colour";
         else if ((*type IS "string") or (*type IS "number") or (*type IS "int") or (*type IS "bool") or
                  (*type IS "colour") or (*type IS "image") or (*type IS "paint")) param.Type = *type;
         else log.warning("Unknown parameter type '%s' @ line %d.", type->c_str(), tag.LineNo);
      }
      if (auto value = tag.attrib("default")) {
         param.Default = *value;
         if ((param.Type IS "number") or (param.Type IS "int")) {
            double number;
            if (not parse_param_number(*value, number)) {
               log.warning("Invalid default '%s' for numeric parameter '%s' @ line %d.",
                  value->c_str(), param.Name.c_str(), tag.LineNo);
            }
         }
         else if (param.Type IS "bool") {
            bool flag;
            if (not parse_param_bool(*value, flag)) {
               log.warning("Invalid default '%s' for boolean parameter '%s' @ line %d.",
                  value->c_str(), param.Name.c_str(), tag.LineNo);
            }
         }
         else if (param.Type IS "paint") {
            // References cannot be checked here because the document's definitions have not been parsed.
            const auto paint = trim_ws(*value);
            if ((paint.find("url(") IS paint.npos) and (vec::CheckPainterList(nullptr, paint) != ERR::Okay)) {
               log.warning("Invalid default '%s' for paint parameter '%s' @ line %d.",
                  value->c_str(), param.Name.c_str(), tag.LineNo);
            }
         }
      }
      if (auto label = tag.attrib("label")) param.Label = *label;
      if (auto desc = tag.attrib("desc")) param.Desc = *desc;
      if (auto group = tag.attrib("group")) param.Group = *group;
      if (auto pattern = tag.attrib("pattern")) param.Pattern = *pattern;
      if (auto strict = tag.attrib("strict")) param.Strict = not iequals(*strict, "false");
      if (auto alpha = tag.attrib("alpha")) param.Alpha = not iequals(*alpha, "false");
      if (auto hidden = tag.attrib("hidden")) param.Hidden = iequals(*hidden, "true");
      if (auto clamp = tag.attrib("clamp")) param.Clamp = iequals(*clamp, "true");
      if (auto expr = tag.attrib("expr")) {
         if (trim_ws(*expr).empty()) log.warning("<xvg:param> expr cannot be empty @ line %d.", tag.LineNo);
         else param.Expr = *expr;
      }

      auto hint = [&](const char *Field, bool Positive = false) -> std::optional<double> {
         if (auto value = tag.attrib(Field)) {
            double number;
            if (parse_param_number(*value, number) and (not Positive or (number > 0))) return number;
            log.warning("Invalid parameter %s '%s' @ line %d.", Field, value->c_str(), tag.LineNo);
         }
         return {};
      };
      param.Min = hint("min");
      param.Max = hint("max");
      param.Step = hint("step", true);
      if (param.Min and param.Max and (*param.Min > *param.Max)) {
         log.warning("Parameter minimum exceeds maximum @ line %d.", tag.LineNo);
         param.Min.reset();
         param.Max.reset();
      }

      bool has_options = false;
      for (auto &option : tag.Children) {
         if (not svg_tag_is(option, SVF_kotuku_option)) continue;
         has_options = true;
         if (auto value = option.attrib("value")) {
            auto label = option.attrib("label");
            param.Options.push_back({ *value, label ? *label : *value });
         }
         else log.warning("<xvg:option> requires a value @ line %d.", option.LineNo);
      }
      auto values = tag.attrib("values");
      if (values and not has_options) {
         std::string_view list(*values);
         while (not list.empty()) {
            auto comma = list.find(',');
            auto value = trim_ws(list.substr(0, comma));
            if (not value.empty()) param.Options.push_back({ std::string(value), std::string(value) });
            if (comma IS std::string_view::npos) break;
            list.remove_prefix(comma+1);
         }
      }
   }
}

//********************************************************************************************************************
// These hints describe references only. Inferred fallbacks must never define a key or override another reference.

static void infer_param(extSVG *Self, std::string_view Name, std::string_view Attribute,
   std::optional<std::string_view> Fallback, bool Numeric)
{
   auto &param = param_entry(Self, Name);
   if (param.Declared) return;
   if (Fallback and not param.Default) param.Default = *Fallback;
   if (Numeric) param.Type = "number";
   if (param.Type != "string") return;

   auto text = trim_ws(Fallback.value_or(""));
   if (iequals(text, "none") or iequals(text.substr(0, 4), "url(")) return;
   switch (strhash(Attribute)) {
      case SVF_fill: case SVF_stroke: case SVF_stop_color: case SVF_flood_color: case SVF_lighting_color:
         param.Type = "colour";
         return;
   }
   if (text.empty() or ((text.front() != '#') and not xvg_name_start_char(text.front()))) return;
   if (xvg_colour_literal(text)) {
      VectorPainter painter;
      std::string_view tail;
      if ((!vec::ReadPainter(nullptr, text, &painter, &tail)) and tail.empty()) param.Type = "colour";
   }
}

//********************************************************************************************************************

static void append_json_string(std::string &Output, std::string_view Value)
{
   constexpr char hex[] = "0123456789abcdef";
   Output += '"';
   for (unsigned char ch : Value) {
      if (ch < 0x20) {
         Output += "\\u00";
         Output += hex[ch >> 4];
         Output += hex[ch & 15];
      }
      else {
         if ((ch IS '"') or (ch IS '\\')) Output += '\\';
         Output += char(ch);
      }
   }
   Output += '"';
}

static void build_param_schema(extSVG *Self)
{
   if (Self->ParamNames.empty()) return;
   auto &json = Self->ParamSchemaJSON;
   json = R"({"version":1,"params":[)";
   auto append = [&](const XvgParamDecl &Param) {
      if (json.back() != '[') json += ',';
      json += R"({"name":)";
      append_json_string(json, Param.Name);
      json += R"(,"type":)";
      append_json_string(json, Param.Type);
      json += Param.Declared ? R"(,"declared":true)" : R"(,"declared":false)";
      auto field = [&](std::string_view Key, std::string_view Value) {
         json += Key;
         append_json_string(json, Value);
      };
      auto number = [&](std::string_view Key, const std::optional<double> &Value) {
         if (not Value) return;
         char buffer[64];
         auto result = std::to_chars(buffer, buffer + sizeof(buffer), *Value);
         json += Key;
         json.append(buffer, result.ptr);
      };
      if (Param.Default) field(R"(,"default":)", *Param.Default);
      if (not Param.Label.empty()) field(R"(,"label":)", Param.Label);
      if (not Param.Desc.empty()) field(R"(,"desc":)", Param.Desc);
      if (not Param.Group.empty()) field(R"(,"group":)", Param.Group);
      if (not Param.Pattern.empty()) field(R"(,"pattern":)", Param.Pattern);
      if (Param.Hidden) json += R"(,"hidden":true)";
      if (Param.Type IS "colour") json += Param.Alpha ? R"(,"alpha":true)" : R"(,"alpha":false)";
      number(R"(,"min":)", Param.Min);
      number(R"(,"max":)", Param.Max);
      number(R"(,"step":)", Param.Step);
      if (Param.Clamp and ((Param.Type IS "number") or (Param.Type IS "int")) and (Param.Min or Param.Max)) {
         json += R"(,"clamp":true)";
      }
      if (not Param.Options.empty()) {
         json += Param.Strict ? R"(,"strict":true)" : R"(,"strict":false)";
         json += R"(,"options":[)";
         for (auto &option : Param.Options) {
            if (json.back() != '[') json += ',';
            field(R"({"value":)", option.Value);
            field(R"(,"label":)", option.Label);
            json += '}';
         }
         json += ']';
      }
      json += '}';
   };

   for (auto &param : Self->ParamDecls) {
      if (param.Declared) append(param);
   }
   for (auto &name : Self->ParamNames) {
      auto &param = param_entry(Self, name);
      if (not param.Declared) append(param);
   }
   json += "]}";
}

//********************************************************************************************************************
// Splits a param() expression into its name and fallback.  Returns false if the name is malformed, in which case the
// fallback still applies.

static bool parse_param_value(std::string_view Value, std::string_view &Name, std::string_view &Fallback) noexcept
{
   Name = {};
   Fallback = {};

   Value = trim_ws(Value);
   if (not Value.starts_with("param(")) return false;
   Value.remove_prefix(6);

   auto end = Value.find(')');
   if (end IS std::string_view::npos) return false;

   Fallback = trim_ws(Value.substr(end + 1));
   Name = param_key(trim_ws(Value.substr(0, end)));

   for (auto ch : Name) {
      if ((unsigned(ch) <= 0x20) or (ch IS '(')) { Name = {}; break; }
   }

   return not Name.empty();
}

//********************************************************************************************************************
// Restore CSS syntax for nested fallbacks so the schema never exposes the cascade's internal control bytes.

static std::string param_fallback_text(std::string_view Text)
{
   std::string result;
   for (size_t i = 0; i < Text.size(); ++i) {
      if (Text[i] IS PARAM_REF_OPEN) result += "env(--";
      else if (Text[i] IS PARAM_REF_FALLBACK) result += ", ";
      else if (Text[i] IS PARAM_REF_CLOSE) result += ')';
      else if (Text[i] IS CP_REF_OPEN) {
         CustomPropRef ref;
         auto end = parse_custom_prop_ref(Text, i, ref);
         if (end IS std::string_view::npos) break;
         result += "var(";
         result += ref.name;
         if (ref.has_fallback) result += ", " + param_fallback_text(ref.fallback);
         result += ')';
         i = end;
      }
      else if ((Text[i] IS CP_REF_CLOSE) or (Text[i] IS CP_REF_FALLBACK)) break;
      else result += Text[i];
   }
   return result;
}

// Calls Function with the name of every parameter that Value references: a whole-value param() and each deferred
// reference, including those nested in fallbacks.

template <class T> static void for_each_param_name(std::string_view Value, T Function, extSVG *Self = nullptr,
   std::string_view Attribute = {})
{
   std::string_view name, fallback;

   auto report = [&](bool HasFallback, bool Whole) {
      Function(name);
      if (not Self) return;
      // A component such as env(--red) inside rgb() does not have the type of the enclosing paint.
      auto attribute = Whole ? Attribute : std::string_view();
      if (HasFallback) infer_param(Self, name, attribute, param_fallback_text(trim_ws(fallback)), false);
      else infer_param(Self, name, attribute, {}, false);
   };

   Value = trim_ws(Value);
   if (parse_param_value(Value, name, fallback)) report(not fallback.empty(), true);

   // A param() carried by a custom property or fallback becomes a whole value once its reference is substituted.

   for (auto pos = Value.find_first_of(std::string_view("\x02\x06\x07", 3)); pos != std::string_view::npos;
        pos = Value.find_first_of(std::string_view("\x02\x06\x07", 3), pos + 1)) {
      auto nested = Value.substr(pos + 1);

      if (parse_param_value(nested.substr(0, nested.find_first_of("\x03\x07\x08")), name, fallback)) {
         report(not fallback.empty(), false);
      }
   }

   for (auto pos = Value.find(PARAM_REF_OPEN); pos != std::string_view::npos;
        pos = Value.find(PARAM_REF_OPEN, pos + 1)) {
      bool has_fallback;
      auto end = parse_param_ref(Value, pos, name, fallback, has_fallback);
      if ((end != std::string_view::npos) and (not name.empty())) {
         report(has_fallback, (pos IS 0) and (end+1 IS Value.size()));
      }
   }
}

//********************************************************************************************************************
// Lookup order: instance overrides, document expressions, SetKey(), Path query string and declared defaults.

static const std::string * find_param(extSVG *Self, const ParamScope *Scope, std::string_view Name,
   const SVGDerivedParams *Derived, XvgValueKind *Kind) noexcept
{
   if (Kind) *Kind = XvgValueKind::AUTO;

   if (Scope) {
      if (auto it = Scope->Values.find(Name); it != Scope->Values.end()) {
         if (not it->second) return nullptr;
         if (Kind) *Kind = declared_value_kind(Self, Name, *it->second);
         return &*it->second;
      }
   }

   const auto &derived = Derived ? *Derived : Self->DerivedParams;
   if (auto it = derived.find(Name); it != derived.end()) {
      if (not it->second) return nullptr;
      if (Kind) *Kind = it->second->Kind;
      return &it->second->Text;
   }

   if (auto it = Self->Params.find(Name); it != Self->Params.end()) return &it->second;
   if (auto it = Self->QueryParams.find(Name); it != Self->QueryParams.end()) return &it->second;

   if (auto it = Self->ParamIndex.find(Name); it != Self->ParamIndex.end()) {
      auto &param = Self->ParamDecls[it->second];
      if (param.Declared and param.Default) return &*param.Default;
   }

   return nullptr;
}

// Values are split before decoding, so percent escapes can represent separators or white-space.

enum class ParamTestOp { DEFINED, UNDEFINED, EQUAL, UNEQUAL };

struct ParamTest {
   ParamTestOp op;
   std::string_view name;
   std::vector<std::string> values;
};

static std::string percent_decode(std::string_view Value);

static bool parse_required_params(std::string_view Value, std::vector<ParamTest> &Tests)
{
   for (auto word = next_xml_word(Value); not word.empty(); word = next_xml_word(Value)) {
      const auto equals = word.find('=');
      auto name = word.substr(0, equals);
      auto op = ParamTestOp::DEFINED;

      if (equals IS std::string_view::npos) {
         if (name.starts_with('!')) {
            name.remove_prefix(1);
            op = ParamTestOp::UNDEFINED;
         }
      }
      else if (name.ends_with('!')) {
         name.remove_suffix(1);
         op = ParamTestOp::UNEQUAL;
      }
      else op = ParamTestOp::EQUAL;

      name = param_key(name);
      if (name.empty() or std::ranges::any_of(name, [](char Ch) {
         return (unsigned(Ch) <= 0x20) or (Ch IS '(') or (Ch IS ')') or (Ch IS '!') or (Ch IS ',');
      })) return false;

      auto &test = Tests.emplace_back(ParamTest{ op, name, {} });
      if (equals != std::string_view::npos) {
         auto values = word.substr(equals + 1);
         if (values.find('=') != std::string_view::npos) return false;

         while (true) {
            auto comma = values.find(',');
            test.values.push_back(percent_decode(values.substr(0, comma)));
            if (comma IS std::string_view::npos) break;
            values.remove_prefix(comma + 1);
         }
      }
   }

   return not Tests.empty();
}

static bool required_params_pass(extSVG *Self, const ParamScope *Scope, std::string_view Value)
{
   std::vector<ParamTest> tests;
   if (not parse_required_params(Value, tests)) return false;

   for (auto &test : tests) {
      auto actual = find_param(Self, Scope, test.name);
      switch (test.op) {
         case ParamTestOp::DEFINED:
            if (not actual) return false;
            break;
         case ParamTestOp::UNDEFINED:
            if (actual) return false;
            break;
         case ParamTestOp::EQUAL:
            if ((not actual) or (std::ranges::find(test.values, *actual) IS test.values.end())) return false;
            break;
         case ParamTestOp::UNEQUAL:
            if ((actual) and (std::ranges::find(test.values, *actual) != test.values.end())) return false;
            break;
      }
   }

   return true;
}

//********************************************************************************************************************
// Substitutes every deferred reference in Value, appending the result to Output.  Returns false if a reference has
// no value and no fallback, in which case the attribute must be erased.

static bool resolve_param_refs(extSVG *Self, std::string_view Value, const ParamScope *Scope, std::string &Output);

// Inside a <use> instance, a custom property declared outside the referenced content takes the instance's value, and
// is undefined if the instance has none.  Otherwise the document value applies.  The fallback is used if the chosen
// value is undefined or cannot be resolved.

static bool resolve_custom_prop_ref(extSVG *Self, const CustomPropRef &Ref, const ParamScope *Scope,
   std::string &Output)
{
   if ((Scope) and (Scope->Instance) and (not Scope->InstanceIDs.contains(Ref.decl_id))) {
      if (auto it = Scope->CustomProps.find(Ref.name); it != Scope->CustomProps.end()) {
         Output.append(it->second);
         return true;
      }
   }
   else if (Ref.has_value) {
      std::string value;
      if (resolve_param_refs(Self, Ref.value, Scope, value)) {
         Output.append(value);
         return true;
      }
   }

   if (Ref.has_fallback) return resolve_param_refs(Self, Ref.fallback, Scope, Output);
   return false;
}

static bool resolve_param_refs(extSVG *Self, std::string_view Value, const ParamScope *Scope, std::string &Output)
{
   size_t i = 0;
   while (i < Value.size()) {
      auto pos = Value.find_first_of(std::string_view("\x01\x04", 2), i);
      Output.append(Value.substr(i, pos - i));
      if (pos IS std::string_view::npos) break;

      size_t end;
      if (Value[pos] IS CP_REF_OPEN) {
         CustomPropRef ref;
         end = parse_custom_prop_ref(Value, pos, ref);
         if (end IS std::string_view::npos) return false;
         if (not resolve_custom_prop_ref(Self, ref, Scope, Output)) return false;
      }
      else {
         std::string_view name, fallback;
         bool has_fallback;
         end = parse_param_ref(Value, pos, name, fallback, has_fallback);
         if (end IS std::string_view::npos) return false;

         if (auto value = find_param(Self, Scope, name)) Output.append(*value);
         else if ((not has_fallback) or (not resolve_param_refs(Self, fallback, Scope, Output))) return false;
      }
      i = end + 1;
   }
   return true;
}

//********************************************************************************************************************
// Identifies the source of the first non-empty contribution to the expansion of Value.  A supplied value is inserted
// once, so a leading "param(" within it must not be interpreted as a whole-value expression.  References that expand
// to nothing (e.g. an empty fallback) are passed over.  Custom property references count as authored text, because
// they are the means by which a whole param() expression is carried.

enum class LEAD : uint8_t { NONE, VALUE, TEXT };

static LEAD leading_source(extSVG *Self, std::string_view Value, const ParamScope *Scope) noexcept
{
   size_t i = 0;
   while (i < Value.size()) {
      if (is_ws(Value[i])) { i++; continue; }
      if (Value[i] != PARAM_REF_OPEN) return LEAD::TEXT;

      std::string_view name, fallback;
      bool has_fallback;
      const auto end = parse_param_ref(Value, i, name, fallback, has_fallback);
      if (end IS std::string_view::npos) return LEAD::TEXT;

      if (auto value = find_param(Self, Scope, name)) {
         if (not trim_ws(*value).empty()) return LEAD::VALUE;
      }
      else if (has_fallback) {
         if (auto lead = leading_source(Self, fallback, Scope); lead != LEAD::NONE) return lead;
      }
      i = end + 1;
   }
   return LEAD::NONE;
}

// Returns the substituted value, or nullopt if the attribute must be erased (no value and no fallback).  An authored
// param() only applies to a whole value, whereas deferred references are substituted anywhere.

static std::optional<std::string> resolve_param_value(extSVG *Self, std::string_view Value, const ParamScope *Scope)
{
   // Returns true if Value was a param() expression that resolved; otherwise Value becomes its fallback.
   auto whole_param = [&](std::string_view &Value, std::string &Result) -> bool {
      std::string_view name, fallback;
      if (parse_param_value(Value, name, fallback)) {
         if (auto value = find_param(Self, Scope, name)) { Result = *value; return true; }
      }
      Value = fallback; // Also applies to a malformed name
      return false;
   };

   std::string result;
   const bool authored_param = trim_ws(Value).starts_with("param(");
   if (authored_param and whole_param(Value, result)) return result;

   // A param() can also arrive whole through a custom property, e.g. '--a: param(x) red; fill: var(--a)'.

   std::string expanded;
   if (Value.find_first_of(std::string_view("\x01\x04", 2)) != std::string_view::npos) {
      const bool carried = (not authored_param) and (leading_source(Self, Value, Scope) != LEAD::VALUE);
      if (not resolve_param_refs(Self, Value, Scope, expanded)) return std::nullopt;
      Value = expanded;
      if (carried and trim_ws(Value).starts_with("param(") and whole_param(Value, result)) return result;
   }

   if (Value.empty()) return std::nullopt;
   return std::string(Value);
}

//********************************************************************************************************************

static bool is_xvg_expr_attrib(extSVG *Self, const XTag &Tag, std::string_view Name)
{
   if (not Self->HasXvgNamespace) return false;
   if (is_xvg_if_attrib(Name)) return kotuku_attrib(Self, Tag, Name) IS "if";
   return (Name IS "expr") and (svg_tag_is(Tag, SVF_kotuku_let) or svg_tag_is(Tag, SVF_kotuku_param));
}

static bool is_xvg_avt(extSVG *Self, const XTag &Tag, const XMLAttrib &Attrib, size_t Index)
{
   if (not Self->HasXvgNamespace or Self->GeneratedTags.contains(Tag.ID) or
       (Attrib.Value.find_first_of("{}") IS std::string::npos)) return false;
   if (auto css = Self->XvgCssStart.find(Tag.ID); (css != Self->XvgCssStart.end()) and (Index >= css->second)) {
      return false;
   }
   const auto &name = Attrib.Name;
   return (name != "style") and (name != "xmlns") and (not name.starts_with("xmlns:")) and
      can_substitute_param(name) and (not is_xvg_expr_attrib(Self, Tag, name));
}

static std::optional<std::string> resolve_svg_attribute(extSVG *Self, const XTag &Tag, const XMLAttrib &Attrib,
   size_t Index, const ParamScope *Scope)
{
   if (Self->GeneratedTags.contains(Tag.ID)) {
      auto css = Self->XvgCssStart.find(Tag.ID);
      if ((css IS Self->XvgCssStart.end()) or (Index < css->second)) return Attrib.Value;
   }
   if (is_xvg_avt(Self, Tag, Attrib, Index)) return eval_xvg_avt(Self, Scope, Attrib, Tag.LineNo);
   if (not is_xvg_expr_attrib(Self, Tag, Attrib.Name) and is_param_value(Attrib.Value)) {
      return resolve_param_value(Self, Attrib.Value, Scope);
   }
   return Attrib.Value;
}

//********************************************************************************************************************
// Rebuilds the attributes of a tag from its raw (unresolved) copy.  The 'id' attribute is never substituted because
// it must remain stable for href lookups.

static void resolve_tag_params(extSVG *Self, XTag &Tag, const kt::vector<XMLAttrib> &Raw, const ParamScope *Scope)
{
   kt::vector<XMLAttrib> attribs;
   attribs.reserve(Raw.size());
   attribs.push_back(Raw[0]);

   for (size_t a=1; a < Raw.size(); a++) {
      auto &attrib = Raw[a];
      if (can_substitute_param(attrib.Name)) {
         if (auto value = resolve_svg_attribute(Self, Tag, attrib, a, Scope)) {
            attribs.emplace_back(attrib.Name, *value);
         }
      }
      else attribs.push_back(attrib);
   }
   Tag.Attribs = std::move(attribs);
}

//********************************************************************************************************************
// Inline parameter expressions (a Kotuku extension): list-valued attributes may contain param(name) or
// param(name, fallback) as individual items, e.g. points="0,0 param(x, 10),20".  The fallback is bounded by the
// matching parenthesis.  Each expression is converted to a deferred reference (PARAM_REF_OPEN) so that it resolves
// with env() references in the parameter pass.  A value that starts with the legacy "param(name) fallback" form keeps
// whole-attribute semantics, but inline expressions within its fallback are still converted.

static bool supports_inline_params(std::string_view Name) noexcept
{
   switch (strhash(Name)) {
      case SVF_points: case SVF_values: case SVF_transform: case SVF_gradientTransform: case SVF_patternTransform:
         return true;
      default:
         return false;
   }
}

static bool is_ident_char(char C) noexcept
{
   return ((C >= 'a') and (C <= 'z')) or ((C >= 'A') and (C <= 'Z')) or ((C >= '0') and (C <= '9')) or
      (C IS '_') or (C IS '-');
}

// Returns the index just past the quoted literal that starts at Pos.  XML attribute values have no escape sequences.

static size_t skip_quoted(std::string_view Text, size_t Pos) noexcept
{
   const auto end = Text.find(Text[Pos], Pos + 1);
   return (end IS std::string_view::npos) ? Text.size() : end + 1;
}

static bool is_inline_param_call(std::string_view Text, size_t Pos) noexcept
{
   return Text.substr(Pos).starts_with("param(") and ((Pos IS 0) or (not is_ident_char(Text[Pos-1])));
}

//********************************************************************************************************************
// Locates the arguments of the param( call at Pos.  Returns the index of the matching parenthesis, or npos if it is
// unbalanced.  Comma receives the first top-level comma, or npos.

static size_t inline_param_args(std::string_view Text, size_t Pos, size_t &Comma) noexcept
{
   Comma = std::string_view::npos;
   int depth = 1;
   size_t i = Pos + 6;
   while (i < Text.size()) {
      const char c = Text[i];
      if ((c IS '"') or (c IS '\'')) { i = skip_quoted(Text, i); continue; }
      if (c IS '(') depth++;
      else if (c IS ')') { if (--depth IS 0) return i; }
      else if ((c IS ',') and (depth IS 1) and (Comma IS std::string_view::npos)) Comma = i;
      i++;
   }
   return std::string_view::npos;
}

//********************************************************************************************************************
// A legacy "param(name) fallback" at the start of a value keeps whole-value semantics.  This applies to an attribute
// value and to each value carried by a deferred CSS reference, e.g. '--t: param(t) translate(3,4)' read through
// var(--t), because those values are substituted whole before the legacy form is interpreted.  If such a prefix
// starts at Pos, it is copied to Output and the index following it is returned; otherwise Pos is returned.  The
// value is bounded by the next deferred-reference control character.  A legacy prefix without a closing parenthesis
// is copied to the end of the value unchanged, for the existing whole-value handling.

static size_t copy_legacy_param(std::string_view Text, size_t Pos, std::string &Output)
{
   auto start = Pos;
   while ((start < Text.size()) and is_ws(Text[start])) start++;
   if (not Text.substr(start).starts_with("param(")) return Pos;

   size_t comma;
   const auto close = inline_param_args(Text, start, comma);
   if ((close != std::string_view::npos) and (comma != std::string_view::npos)) return Pos; // Inline form

   auto limit = Text.find_first_of(std::string_view("\x01\x02\x03\x04\x05\x06\x07\x08", 8), start);
   if (limit IS std::string_view::npos) limit = Text.size();
   auto end = Text.substr(0, limit).find(')', start);
   end = (end IS std::string_view::npos) ? limit : end + 1;
   Output.append(Text.substr(Pos, end - Pos));
   return end;
}

// Appends Text to Output with each inline param() converted to a deferred reference.  Quoted literals are copied
// verbatim.  If Whole is true, Text is an attribute value whose leading legacy param() is retained, as is that of
// each value carried by a deferred CSS reference.  Returns false if an expression is malformed.

static bool encode_inline_params(std::string_view Text, std::string &Output, bool Whole)
{
   size_t i = Whole ? copy_legacy_param(Text, 0, Output) : 0;
   while (i < Text.size()) {
      const char c = Text[i];
      if ((c IS '"') or (c IS '\'')) {
         const auto end = skip_quoted(Text, i);
         Output.append(Text.substr(i, end - i));
         i = end;
      }
      else if (is_inline_param_call(Text, i)) {
         size_t comma;
         const auto close = inline_param_args(Text, i, comma);
         if (close IS std::string_view::npos) return false;

         const auto name = param_key(trim_ws(Text.substr(i + 6, std::min(comma, close) - i - 6)));
         if (name.empty()) return false;
         for (auto ch : name) {
            if ((uint8_t(ch) <= 0x20) or (std::string_view("(),'\"").find(ch) != std::string_view::npos)) {
               return false;
            }
         }

         Output.push_back(PARAM_REF_OPEN);
         Output.append(name);
         if (comma != std::string_view::npos) {
            Output.push_back(PARAM_REF_FALLBACK);
            const auto fallback = trim_ws(Text.substr(comma + 1, close - comma - 1));
            if (not encode_inline_params(fallback, Output, false)) return false;
         }
         Output.push_back(PARAM_REF_CLOSE);
         i = close + 1;
      }
      else {
         Output.push_back(Text[i++]);
         if (Whole and ((c IS PARAM_REF_FALLBACK) or (c IS CP_REF_VALUE) or (c IS CP_REF_FALLBACK))) {
            i = copy_legacy_param(Text, i, Output);
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Converts the inline expressions of a supported attribute value.  Returns false if the value is malformed, in which
// case the attribute must be erased.

static bool apply_inline_params(std::string &Value)
{
   if (Value.find("param(") IS std::string::npos) return true;

   std::string output;
   if (not encode_inline_params(Value, output, true)) return false;
   Value = std::move(output);
   return true;
}

//********************************************************************************************************************
// Finds parameter references for a scoped definition and for document introspection.

template<class Callback>
static void for_each_svg_param_name(extSVG *Self, const XTag &Tag, const XMLAttrib &Attrib, size_t Index,
   Callback Report, bool &ReadsDynamicParams)
{
   auto expression = [&](std::string_view Expr) {
      for_each_xquery_param_name(Expr, Report, &ReadsDynamicParams);
      // A shared function or variable can depend on instance inputs through other declarations.
      if (Self->XQuery) {
         ReadsDynamicParams |= Self->XQuery->PrologReadsDynamicParams;
         for (const auto &name : Self->XQuery->PrologParams) Report(name);
      }
   };

   if (is_xvg_avt(Self, Tag, Attrib, Index)) {
      std::vector<XvgAvtSegment> segments;
      if (parse_xvg_avt(Attrib.Value, segments)) {
         for (auto &part : segments) {
            if (part.Expression) expression(part.Text);
         }
      }
   }
   else if (is_xvg_expr_attrib(Self, Tag, Attrib.Name)) expression(Attrib.Value);
   else if (can_substitute_param(Attrib.Name)) for_each_param_name(Attrib.Value, Report);
}

//********************************************************************************************************************
// After the cascade, keep unresolved parameter attributes and templates for <use> and ParseSymbol().

static void apply_document_params(extSVG *Self, objXML::TAGS &Tags)
{
   for (auto &tag : Tags) {
      if (not tag.isTag()) continue;

      bool warned = false, keep_raw = false;
      auto css = Self->XvgCssStart.find(tag.ID);
      const bool generated = Self->GeneratedTags.contains(tag.ID);
      auto erase = [&](size_t Index) {
         if ((css != Self->XvgCssStart.end()) and (Index < css->second)) --css->second;
         tag.Attribs.erase(tag.Attribs.begin() + Index);
      };
      for (int a=1; a < std::ssize(tag.Attribs); a++) {
         auto &attrib = tag.Attribs[a];
         if (generated and ((css IS Self->XvgCssStart.end()) or (size_t(a) < css->second))) continue;
         if (is_required_params_attrib(attrib.Name)) {
            if (kotuku_attrib(Self, tag, attrib.Name) IS "requiredParams") {
               std::vector<ParamTest> tests;
               if (parse_required_params(attrib.Value, tests)) {
                  for (auto &test : tests) Self->ConditionParamNames.emplace_back(test.name);
               }
               else if (not warned) {
                  svg_log(__FUNCTION__).warning("Malformed requiredParams @ line %d: %.60s", tag.LineNo,
                     attrib.Value.c_str());
                  warned = true;
               }
            }
            else svg_log(__FUNCTION__).trace("Ignoring '%s' outside a Kotuku namespace @ line %d.",
               attrib.Name.c_str(), tag.LineNo);
            continue;
         }

         if (is_xvg_expr_attrib(Self, tag, attrib.Name)) {
            if (is_xvg_if_attrib(attrib.Name)) {
               Self->HasXvgConditions = true;
               compile_xvg_query(Self, attrib.Value, tag.LineNo);
            }
            if (not svg_tag_is(tag, SVF_kotuku_let)) {
               for_each_xquery_param_name(attrib.Value, [&](std::string_view Name) {
                  Self->ParamNames.emplace_back(Name);
               }, nullptr, Self, attrib.Name);
            }
            continue;
         }

         if (is_xvg_avt(Self, tag, attrib, a)) {
            std::vector<XvgAvtSegment> segments;
            if (parse_xvg_avt(attrib.Value, segments)) {
               keep_raw = true;
               for (auto &part : segments) {
                  if (part.Expression) {
                     for_each_xquery_param_name(part.Text, [&](std::string_view Name) {
                        Self->ParamNames.emplace_back(Name);
                     }, nullptr, Self, (segments.size() IS 1) ? std::string_view(attrib.Name) : std::string_view());
                  }
               }
            }
            else {
               svg_log("XVG").warning("Malformed AVT in '%s' @ line %d: %.60s", attrib.Name.c_str(),
                  tag.LineNo, attrib.Value.c_str());
               erase(a);
               a--;
            }
            continue;
         }

         if (supports_inline_params(attrib.Name) and (not apply_inline_params(attrib.Value))) {
            svg_log(__FUNCTION__).warning("Malformed param() in '%s' @ line %d: %.60s", attrib.Name.c_str(),
               tag.LineNo, attrib.Value.c_str());
            erase(a);
            a--;
            continue;
         }

         if (can_substitute_param(attrib.Name) and is_param_value(attrib.Value)) {
            keep_raw = true;
            for_each_param_name(attrib.Value, [&](std::string_view Name) {
               Self->ParamNames.emplace_back(Name);
            }, Self, attrib.Name);
         }
      }

      if (keep_raw) {
         auto &raw = Self->ParamAttribs[tag.ID];
         raw = tag.Attribs;
         resolve_tag_params(Self, tag, raw, nullptr);
      }

      apply_document_params(Self, tag.Children);
   }
}

//********************************************************************************************************************
// Re-resolves the param() attributes of a tag and its descendants against a scope.  A tag renamed since the document
// pass (a <use> expanded to a <g>) keeps its current attributes.

// Rebind a copied tree and discard vector IDs from the source instance before processing it.

static void rescope_params(extSVG *Self, XTag &Tag, const ParamScope *Scope)
{
   if (auto it = Self->ParamAttribs.find(Tag.ID); it != Self->ParamAttribs.end()) {
      if (Tag.Attribs[0].Name IS it->second[0].Name) resolve_tag_params(Self, Tag, it->second, Scope);
   }

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      if (Tag.Attribs[a].Name IS "_id") {
         Tag.Attribs.erase(Tag.Attribs.begin() + a);
         break;
      }
   }

   for (auto &child : Tag.Children) {
      if (child.isTag()) rescope_params(Self, child, Scope);
   }
}

//********************************************************************************************************************
// Temporarily re-resolves a shared subtree (e.g. a <symbol>) against a scope, restoring the original attributes on
// destruction.  The children of <use> elements are not visited because proc_use() rewrites them, which would
// invalidate the saved tag pointers.  A tag that has been renamed during processing (<use> to <g>) is not restored.

class ParamGuard {
   struct Saved {
      XTag *Tag;
      kt::vector<XMLAttrib> Attribs;
   };

   std::vector<Saved> m_saved;

   void apply(extSVG *Self, XTag &Tag, const ParamScope *Scope) {
      if (auto it = Self->ParamAttribs.find(Tag.ID); it != Self->ParamAttribs.end()) {
         if (Tag.Attribs[0].Name IS it->second[0].Name) {
            m_saved.push_back({ &Tag, Tag.Attribs });
            resolve_tag_params(Self, Tag, it->second, Scope);
         }
      }

      if (svg_tag_is(Tag, SVF_use)) return;

      for (auto &child : Tag.Children) {
         if (child.isTag()) apply(Self, child, Scope);
      }
   }

public:
   ParamGuard(extSVG *Self, XTag &Tag, const ParamScope *Scope) {
      if (not Self->ParamAttribs.empty()) apply(Self, Tag, Scope);
   }

   ~ParamGuard() {
      for (auto &saved : m_saved) {
         if (saved.Tag->Attribs[0].Name IS saved.Attribs[0].Name) saved.Tag->Attribs = std::move(saved.Attribs);
      }
   }

   ParamGuard(const ParamGuard &) = delete;
   ParamGuard & operator=(const ParamGuard &) = delete;
};

//********************************************************************************************************************
// Expanding <use> elements mutates the tree. Keep the source available when later instances can use a different
// scope. Retain the private tree only when an animation can hold a pointer into it.

class TagInstance {
   extSVG *m_svg;
   std::list<XTag>::iterator m_copy;
   size_t m_animations = 0, m_targets = 0;
   bool m_copied = false;

public:
   XTag *tag;

   TagInstance(extSVG *Self, XTag &Tag, bool Copy) : m_svg(Self), tag(&Tag) {
      if (not Copy) return;
      m_copy = Self->TagInstances.emplace(Self->TagInstances.end(), Tag);
      tag = &*m_copy;
      m_animations = Self->Animations.size();
      m_targets = Self->AnimationTargets.size();
      m_copied = true;
   }

   TagInstance(extSVG *Self, XTag &Tag, const ParamScope *Scope, bool Copy = false) :
      TagInstance(Self, Tag, Copy or Self->HasXvgConditions or (not Self->ParamAttribs.empty()) or
         (not Self->ConditionParamNames.empty())) {
      if (m_copied) rescope_params(Self, *tag, Scope);
   }

   ~TagInstance() {
      if (m_copied and (m_svg->Animations.size() IS m_animations) and
          (m_svg->AnimationTargets.size() IS m_targets)) m_svg->TagInstances.erase(m_copy);
   }

   TagInstance(const TagInstance &) = delete;
   TagInstance & operator=(const TagInstance &) = delete;
};

//********************************************************************************************************************
// Paint servers and other referenced resources resolve custom properties from their own position in the document, so
// they are resolved against the parameter values of a scope without its instance custom properties.

static ParamScope param_values_only(const ParamScope &Scope)
{
   ParamScope result;
   result.Values = Scope.Values;
   return result;
}

//********************************************************************************************************************

static void collect_tag_ids(const XTag &Tag, ankerl::unordered_dense::set<int> &IDs)
{
   IDs.insert(Tag.ID);
   for (auto &child : Tag.Children) {
      if (child.isTag()) collect_tag_ids(child, IDs);
   }
}

// Resolve custom properties against the instance's parameters.  Skip properties inherited from outside an
// enclosing instance because its value is already in Scope.

static void apply_use_custom_props(extSVG *Self, const XTag &Use, const XTag &Content, const ParamScope *Enclosing,
   ParamScope &Scope)
{
   const bool nested = (Enclosing) and (Enclosing->Instance);
   const auto binding_scope = Scope; // Keep the enclosing custom properties stable while adding the instance's own.
   if (auto it = Self->UseCustomProps.find(Use.ID); it != Self->UseCustomProps.end()) {
      for (auto &prop : it->second) {
         if ((nested) and (not Enclosing->InstanceIDs.contains(prop.DeclID))) continue;
         std::string value;
         if ((prop.Valid) and (resolve_param_refs(Self, prop.Value, &binding_scope, value))) {
            Scope.CustomProps[prop.Name] = std::move(value);
         }
         else Scope.CustomProps.erase(prop.Name);
      }
   }

   Scope.InstanceIDs.clear();
   collect_tag_ids(Content, Scope.InstanceIDs);
   Scope.Instance = true;
}

//********************************************************************************************************************
// Collects the sorted names of all parameters referenced by a tag and its descendants.

static void collect_param_names(extSVG *Self, const XTag &Tag, SVGParamDependencies &Dependencies)
{
   auto raw = Self->ParamAttribs.find(Tag.ID);
   auto &attribs = (raw != Self->ParamAttribs.end()) ? raw->second : Tag.Attribs;
   for (size_t a=1; a < attribs.size(); ++a) {
      for_each_svg_param_name(Self, Tag, attribs[a], a, [&](std::string_view Name) {
         Dependencies.Names.emplace_back(Name);
      }, Dependencies.ReadsDynamicParams);
   }

   for (auto &child : Tag.Children) {
      if (child.isTag()) collect_param_names(Self, child, Dependencies);
   }
}

//********************************************************************************************************************
// Reads a <param> element from its raw attributes, resolving the value against Scope.  Returns false if the name or
// value is missing, in which case the element is ignored.  Value is nullopt if a param() value resolved to nothing.

static bool read_param_element(extSVG *Self, const XTag &Tag, const ParamScope *Scope, std::string &Name,
   std::optional<std::string> &Value)
{
   auto raw_it = Self->ParamAttribs.find(Tag.ID);
   auto &raw = (raw_it != Self->ParamAttribs.end()) ? raw_it->second : Tag.Attribs;

   const XMLAttrib *name = nullptr, *value = nullptr, *expr = nullptr;
   const bool xvg = svg_tag_is(Tag, SVF_kotuku_param);
   if (xvg and Self->GeneratedTags.contains(Tag.ID)) return false;
   for (int a=1; a < std::ssize(raw); a++) {
      switch (strhash(raw[a].Name)) {
         case SVF_name:      name = &raw[a]; break;
         case SVF_value:     value = &raw[a]; break;
         case strhash("expr"): expr = &raw[a]; break;
      }
   }

   if (name) {
      auto index = size_t(name - raw.data());
      auto resolved = is_xvg_avt(Self, Tag, *name, index) ?
         resolve_svg_attribute(Self, Tag, *name, index, Scope) : name->Value;
      if (resolved) Name = param_key(xvg ? trim_ws(*resolved) : std::string_view(*resolved));
   }
   if (Name.empty() or (not value and (not xvg or not expr))) {
      if (xvg) svg_log("XVG").warning("<xvg:param> requires name and expr or value @ line %d.", Tag.LineNo);
      return false;
   }
   if (xvg and expr) {
      bool empty;
      Value = eval_xquery_to_string(Self, expr->Value, Scope, Tag.LineNo, empty);
      if (not Value) return false;
      if (empty) Value.reset();
   }
   else Value = resolve_svg_attribute(Self, Tag, *value, size_t(value - raw.data()), Scope);
   return true;
}

//********************************************************************************************************************
// Splits a query string from an SVG path, e.g. "button.svg?color=red".  Because '?' is a legal file name character
// on some platforms, it is only treated as a separator when the text preceding it names an SVG file.

static bool split_svg_query(std::string_view Path, std::string_view &File, std::string_view &Query) noexcept
{
   for (auto q = Path.find('?'); q != std::string_view::npos; q = Path.find('?', q + 1)) {
      if (wildcmp("*.svg|*.svgz", Path.substr(0, q))) {
         File  = Path.substr(0, q);
         Query = Path.substr(q + 1);
         return true;
      }
   }
   return false;
}

static std::string percent_decode(std::string_view Value)
{
   auto hex = [](char Ch) -> int {
      if ((Ch >= '0') and (Ch <= '9')) return Ch - '0';
      if ((Ch >= 'a') and (Ch <= 'f')) return Ch - 'a' + 10;
      if ((Ch >= 'A') and (Ch <= 'F')) return Ch - 'A' + 10;
      return -1;
   };

   std::string result;
   result.reserve(Value.size());
   for (size_t i=0; i < Value.size(); i++) {
      if ((Value[i] IS '%') and (i + 2 < Value.size()) and (hex(Value[i+1]) >= 0) and (hex(Value[i+2]) >= 0)) {
         result.push_back(char((hex(Value[i+1])<<4) | hex(Value[i+2])));
         i += 2;
      }
      else result.push_back(Value[i]);
   }
   return result;
}

//********************************************************************************************************************

static std::string percent_encode(std::string_view Value)
{
   static constexpr char hex[] = "0123456789ABCDEF";
   std::string result;
   result.reserve(Value.size());
   for (auto ch : Value) {
      if (((ch >= 'a') and (ch <= 'z')) or ((ch >= 'A') and (ch <= 'Z')) or ((ch >= '0') and (ch <= '9')) or
          (ch IS '-') or (ch IS '.') or (ch IS '_') or (ch IS '~')) {
         result.push_back(ch);
      }
      else {
         result.push_back('%');
         result.push_back(hex[uint8_t(ch)>>4]);
         result.push_back(hex[uint8_t(ch) & 0xf]);
      }
   }
   return result;
}

//********************************************************************************************************************
// SVG Parameters: the <param> children of an <image> are appended to an SVG href as a query string, overriding values
// of the same name already present in the href.  The nested document then resolves them as query parameters.  Values
// are resolved against Scope, so a <use> or SetKey() value can be forwarded with <param name="a" value="param(a)"/>.

static std::string apply_image_params(extSVG *Self, const XTag &Tag, const std::string &Href, const ParamScope *Scope)
{
   SVGStringLookupMap<std::optional<std::string>> params;
   for (auto &child : Tag.Children) {
      if (not child.isTag()) continue;
      const bool xvg = svg_tag_is(child, SVF_kotuku_param);
      if (not xvg and not svg_tag_is(child, SVF_param)) continue;

      std::string name;
      std::optional<std::string> value;
      if (not read_param_element(Self, child, Scope, name, value)) continue;
      if (value or xvg) params.insert_or_assign(std::move(name), std::move(value));
   }

   if (params.empty()) return Href;

   std::string_view file, query;
   if (not split_svg_query(Href, file, query)) {
      if (not wildcmp("*.svg|*.svgz", Href)) {
         svg_log(__FUNCTION__).warning("<param> ignored for non-SVG image '%s' @ line %d", Href.c_str(), Tag.LineNo);
         return Href;
      }
      file = Href;
   }

   std::string result(file);
   char sep = '?';

   while (not query.empty()) { // Retain existing pairs that are not overridden
      auto end = query.find('&');
      auto pair = query.substr(0, end);
      query = (end IS std::string_view::npos) ? std::string_view{} : query.substr(end + 1);
      if (pair.empty()) continue;

      auto name = percent_decode(pair.substr(0, pair.find('=')));
      if (params.contains(name)) continue;

      result.push_back(sep);
      result.append(pair);
      sep = '&';
   }

   for (auto &[name, value] : params) {
      if (not value) continue;
      result.push_back(sep);
      result.append(percent_encode(name)).push_back('=');
      result.append(percent_encode(*value));
      sep = '&';
   }

   return result;
}

//********************************************************************************************************************
// Parses "name=value&name=value" into the QueryParams store.  Later duplicates overwrite earlier ones.

static void parse_query_params(extSVG *Self, std::string_view Query)
{
   while (not Query.empty()) {
      auto end = Query.find('&');
      auto pair = Query.substr(0, end);
      Query = (end IS std::string_view::npos) ? std::string_view{} : Query.substr(end + 1);

      auto eq = pair.find('=');
      auto name = percent_decode(pair.substr(0, eq));
      if (name.starts_with("--")) name.erase(0, 2);
      if (name.empty()) continue;
      Self->QueryParams[name] = (eq IS std::string_view::npos) ? std::string() : percent_decode(pair.substr(eq + 1));
   }
}

//********************************************************************************************************************

static void collect_document_lets(extSVG *Self, const objXML::TAGS &Tags, bool DocumentScope, bool Root = false)
{
   for (auto &tag : Tags) {
      if (not tag.isTag()) continue;
      const auto hash = svg_tag_hash(tag);
      if (hash IS SVF_kotuku_let) {
         const auto name = tag.attrib("name");
         const auto expr = tag.attrib("expr");
         const auto key = name ? param_key(trim_ws(*name)) : std::string_view();
         if (not DocumentScope) {
            svg_log("XVG").warning("<xvg:let> requires document scope @ line %d.", tag.LineNo);
         }
         else if (key.empty() or not expr or trim_ws(*expr).empty()) {
            svg_log("XVG").warning("<xvg:let> requires name and expr @ line %d.", tag.LineNo);
         }
         else Self->LetDecls.push_back({ std::string(key), *expr, tag.LineNo });
      }
      if ((hash != SVF_kotuku_query) and (hash != SVF_style)) {
         collect_document_lets(Self, tag.Children, ((hash IS SVF_svg) and Root) or (hash IS SVF_defs));
      }
   }
}

static void read_xvg_view_size(extSVG *Self, const objXML::TAGS &Tags)
{
   for (auto &tag : Tags) {
      if (not svg_tag_is(tag, SVF_svg)) continue;
      if (auto view_box = tag.attrib("viewBox")) {
         const auto dimensions = read_array(*view_box, 4);
         if ((dimensions.size() IS 4) and std::isfinite(dimensions[2]) and
             std::isfinite(dimensions[3]) and (dimensions[2] > 0) and (dimensions[3] > 0)) {
            Self->RootViewWidth = dimensions[2];
            Self->RootViewHeight = dimensions[3];
            return;
         }
      }

      if ((Self->Flags & SVF::AUTOSCALE) IS SVF::NIL) {
         auto fixed = [&](const char *Name) -> std::optional<double> {
            if (auto text = tag.attrib(Name)) {
               Unit value(*text);
               if ((not value.scaled()) and std::isfinite(value.Value) and (value.Value > 0)) return value.Value;
            }
            return std::nullopt;
         };
         Self->RootViewWidth = fixed("width");
         Self->RootViewHeight = fixed("height");
      }
      return;
   }
}

static void eval_document_lets(extSVG *Self)
{
   SVGDerivedParams param_values;
   for (auto &param : Self->ParamDecls) {
      if (not param.Declared) continue;

      const std::string *incoming = nullptr;
      if (auto it = Self->Params.find(param.Name); it != Self->Params.end()) incoming = &it->second;
      else if (auto it = Self->QueryParams.find(param.Name); it != Self->QueryParams.end()) incoming = &it->second;

      const bool is_string = (param.Type IS "string") or (param.Type IS "colour") or (param.Type IS "image") or
         (param.Type IS "paint");
      if (is_string) {
         if (incoming) param_values[param.Name].emplace(*incoming, XvgValueKind::STRING);
         else if (param.Default) param_values[param.Name].emplace(*param.Default, XvgValueKind::STRING);
      }
      else if ((param.Type IS "number") or (param.Type IS "int")) {
         double number = 0;
         bool valid = incoming and parse_param_number(*incoming, number);
         if (not valid) valid = param.Default and parse_param_number(*param.Default, number);

         if (valid) {
            if (param.Clamp) {
               if (param.Min and (number < *param.Min)) number = *param.Min;
               if (param.Max and (number > *param.Max)) number = *param.Max;
            }

            if (param.Type IS "int") number = std::floor(number + 0.5);

            if (auto text = format_xquery_number(number)) {
               const auto kind = (param.Type IS "int") ? XvgValueKind::INTEGER : XvgValueKind::AUTO;
               param_values[param.Name].emplace(std::move(*text), kind);
            }
            else param_values[param.Name].reset();
         }
         else param_values[param.Name].reset();
      }
      else if (param.Type IS "bool") {
         bool flag = false;
         bool valid = incoming and parse_param_bool(*incoming, flag);
         if (not valid) valid = param.Default and parse_param_bool(*param.Default, flag);

         if (valid) param_values[param.Name].emplace(flag ? "true" : "false", XvgValueKind::BOOLEAN);
         else param_values[param.Name].reset();
      }

      if (param.Expr) {
         bool empty;
         auto kind = XvgValueKind::AUTO;
         if (auto text = eval_xquery_to_string(Self, *param.Expr, nullptr, param.LineNo, empty, &param_values, &kind)) {
            auto &value = param_values[param.Name];
            if (not empty) {
               if (not is_string and (kind IS XvgValueKind::STRING)) kind = XvgValueKind::AUTO;
               if (kind IS XvgValueKind::AUTO) kind = declared_value_kind(Self, param.Name, *text);
               value.emplace(std::move(*text), kind);
            }
            else value.reset();
         }
      }
   }

   SVGDerivedParams derived = param_values;
   for (auto &decl : Self->LetDecls) {
      if (auto base = param_values.find(decl.Name); base != param_values.end()) derived[decl.Name] = base->second;
      else derived.erase(decl.Name); // A declaration reads its own incoming value, even if declared earlier.

      bool empty;
      auto kind = XvgValueKind::AUTO;

      if (auto text = eval_xquery_to_string(Self, decl.Expr, nullptr, decl.LineNo, empty, &derived, &kind)) {
         auto &value = derived[decl.Name];
         if (not empty) {
            if (kind IS XvgValueKind::STRING) kind = XvgValueKind::AUTO;
            value.emplace(std::move(*text), kind);
         }
         else value.reset();
      }
   }

   Self->DerivedParams = std::move(derived);
   Self->DerivedParamsDirty = false;
   Self->ParamsModified = true;
   Self->ParamEpoch++;
}

//********************************************************************************************************************

static void discover_document_params(extSVG *Self, objXML::TAGS &Tags)
{
   // A let name is an input only if one of its declarations reads the incoming value of its own name.  The
   // value of any other let name is computed by the document.  Explicit declarations are included separately.

   auto &names = Self->ParamNames;
   std::vector<std::string_view> computed, inputs;
   const auto declaration_count = Self->ParamDecls.size();

   for (size_t i = 0; i < declaration_count; ++i) {
      const auto &param = Self->ParamDecls[i];
      if (param.Declared and param.Expr) {
         // Discovery can append entries to ParamDecls, so keep the source text independent of the vector.
         const auto expr = *param.Expr;
         for_each_xquery_param_name(expr, [&](std::string_view Name) {
            names.emplace_back(Name);
         }, nullptr, Self);
      }
   }

   for (auto &decl : Self->LetDecls) {
      for_each_xquery_param_name(decl.Expr, [&](std::string_view Name) {
         names.emplace_back(Name);
         if (Name IS decl.Name) inputs.push_back(decl.Name);
      }, nullptr, Self);
      computed.push_back(decl.Name);
   }

   prepare_styles(Self, Tags);
   apply_document_params(Self, Tags);
   names.insert(names.end(), Self->ConditionParamNames.begin(), Self->ConditionParamNames.end());

   std::erase_if(names, [&](const std::string &Name) {
      return (std::ranges::find(computed, Name) != computed.end()) and
         (std::ranges::find(inputs, Name) IS inputs.end());
   });

   if (Self->XQuery) {
      const auto &context = *Self->XQuery;
      std::erase_if(names, [&](const std::string &Name) {
         return context.Datasets.contains(Name) or
            (std::ranges::find(context.PrologVariables, Name) != context.PrologVariables.end());
      });
   }

   for (auto &param : Self->ParamDecls) {
      if (param.Declared) names.push_back(param.Name);
   }

   std::ranges::sort(names);
   names.erase(std::unique(names.begin(), names.end()), names.end());
   build_param_schema(Self);
}
