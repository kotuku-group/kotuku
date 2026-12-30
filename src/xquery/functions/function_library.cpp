// Registration, argument conversion and dispatch for XPath built-ins.

#include "func_common.h"
#include <mutex>

//********************************************************************************************************************
// Constructs the function library and registers all core XPath functions.

XPathFunctionLibrary::XPathFunctionLibrary()
{
   using enum Parameter;

   // Only the shorter form of an accessor depends on the focus. An explicit () is still an argument.
   constexpr Arity focus_only { .minimum = 0, .focus_at_minimum = true };
   constexpr Arity optional_item { .minimum = 0, .maximum = 1, .focus_at_minimum = true };
   constexpr Arity optional_node { .minimum = 1, .maximum = 2, .focus_at_minimum = true };

   // Node Set Functions
   register_function("last", function_last, focus_only); // XP1.0
   register_function("position", function_position, focus_only); // XP1.0
   register_function("count", function_count, {1}); // XP1.0
   register_function("id", function_id, optional_node, {Any, Node}); // XP1.0
   register_function("idref", function_idref, optional_node, {Any, Node}); // XP2.0
   register_function("serialize", function_serialize, {1});
   register_function("generate-id", function_generate_id, optional_item, {NodeOpt});
   register_function("path", function_path, optional_item, {NodeOpt});
   register_function("innermost", function_innermost, {1});
   register_function("outermost", function_outermost, {1});
   register_function("root", function_root, optional_item, {NodeOpt}); // XP2.0

   // Document Functions
   register_function("local-name", function_local_name, optional_item, {NodeOpt}); // XP1.0
   register_function("namespace-uri", function_namespace_uri, optional_item, {NodeOpt}); // XP1.0
   register_function("name", function_name, optional_item, {NodeOpt}); // XP1.0
   register_function("doc", function_doc, {1}, {StringOpt}); // XQ1.0
   register_function("doc-available", function_doc_available, {1}, {StringOpt}); // XQ1.0
   register_function("collection", function_collection, {0, 1}, {StringOpt}); // XQ1.0
   register_function("unparsed-text", function_unparsed_text, {1, 2}, {StringOpt, String}); // XQ1.0
   register_function("unparsed-text-available", function_unparsed_text_available, {1, 2}, {StringOpt, String}); // XQ1.0
   register_function("unparsed-text-lines", function_unparsed_text_lines, {1, 2}, {StringOpt, String}); // XQ3.0
   register_function("uri-collection", function_uri_collection, {0, 1}, {StringOpt}); // XQ3.0

   // Accessor Functions
   register_function("base-uri", function_base_uri, optional_item, {NodeOpt}); // XP2.0
   register_function("data", function_data, optional_item); // XP2.0
   register_function("document-uri", function_document_uri, optional_item, {NodeOpt}); // XP2.0
   register_function("has-children", function_has_children, optional_item, {NodeOpt}); // XP3.0
   register_function("node-name", function_node_name, optional_item, {NodeOpt}); // XP2.0
   register_function("nilled", function_nilled, optional_item, {NodeOpt}); // XP2.0
   register_function("static-base-uri", function_static_base_uri, {0}); // XP2.0
   register_function("default-collation", function_default_collation, {0}); // XP2.0

   // QName Functions
   register_function("QName", function_QName, {2}, {StringOpt, String}); // XP2.0
   register_function("resolve-QName", function_resolve_QName, {2}, {StringOpt, Element}); // XP2.0
   register_function("prefix-from-QName", function_prefix_from_QName, {1}, {QNameOpt}); // XP2.0
   register_function("local-name-from-QName", function_local_name_from_QName, {1}, {QNameOpt}); // XP2.0
   register_function("namespace-uri-from-QName", function_namespace_uri_from_QName, {1}, {QNameOpt}); // XP2.0
   register_function("namespace-uri-for-prefix", function_namespace_uri_for_prefix, {2}, {StringOpt, Element}); // XP2.0
   register_function("in-scope-prefixes", function_in_scope_prefixes, {1}, {Element}); // XP2.0

   // String Functions
   register_function("string", function_string, optional_item, {ItemOpt}); // XP1.0
   register_function("concat", function_concat, {2, std::numeric_limits<size_t>::max()}, {AtomicOpt}); // XP1.0
   register_function("starts-with", function_starts_with, {2, 3}, {StringOpt, StringOpt, String}); // XP1.0
   register_function("contains", function_contains, {2, 3}, {StringOpt, StringOpt, String}); // XP1.0
   register_function("substring-before", function_substring_before, {2, 3}, {StringOpt, StringOpt, String}); // XP1.0
   register_function("substring-after", function_substring_after, {2, 3}, {StringOpt, StringOpt, String}); // XP1.0
   register_function("substring", function_substring, {2, 3}, {StringOpt, Number, Number}); // XP1.0
   register_function("string-length", function_string_length, optional_item, {StringOpt}); // XP1.0
   register_function("normalize-space", function_normalize_space, optional_item, {StringOpt}); // XP1.0
   register_function("translate", function_translate, {3}, {StringOpt, String, String}); // XP1.0
   register_function("codepoints-to-string", function_codepoints_to_string, {1}, {Integers}); // XP2.0
   register_function("string-to-codepoints", function_string_to_codepoints, {1}, {StringOpt}); // XP2.0
   register_function("compare", function_compare, {2, 3}, {StringOpt, StringOpt, String}); // XP2.0
   register_function("codepoint-equal", function_codepoint_equal, {2}, {StringOpt, StringOpt}); // XP2.0
   register_function("ends-with", function_ends_with, {2, 3}, {StringOpt, StringOpt, String}); // XP2.0
   register_function("normalize-unicode", function_normalize_unicode, {1, 2}, {StringOpt, String}); // XP2.0
   register_function("string-join", function_string_join, {1, 2}, {Any, String}); // XP2.0
   register_function("iri-to-uri", function_iri_to_uri, {1}, {StringOpt}); // XP2.0
   register_function("upper-case", function_upper_case, {1}, {StringOpt}); // XP2.0
   register_function("lower-case", function_lower_case, {1}, {StringOpt}); // XP2.0
   register_function("encode-for-uri", function_encode_for_uri, {1}, {StringOpt}); // XP2.0
   register_function("escape-html-uri", function_escape_html_uri, {1}, {StringOpt}); // XP2.0
   register_function("matches", function_matches, {2, 3}, {Any, String, String}); // XP2.0
   register_function("replace", function_replace, {3, 4}, {StringOpt, String, String, String}); // XP2.0
   register_function("tokenize", function_tokenize, {2, 3}, {StringOpt, String, String}); // XP2.0
   register_function("analyze-string", function_analyze_string, {2, 3}); // XP2.0
   register_function("resolve-uri", function_resolve_uri, {1, 2}, {StringOpt, String}); // XP2.0
   constexpr Arity date_format { .minimum = 2, .maximum = 5, .endpoints_only = true };
   register_function("format-date", function_format_date, date_format); // XP2.0
   register_function("format-time", function_format_time, date_format); // XP2.0
   register_function("format-dateTime", function_format_date_time, date_format); // XP2.0
   register_function("format-integer", function_format_integer, {2, 3}); // XP3.0

   // Diagnostics Functions
   register_function("error", function_error, {0, 3}, {QNameOpt, String, Any}); // XP2.0
   register_function("trace", function_trace, {1, 2}); // XP3.1

   // Boolean Functions
   register_function("boolean", function_boolean, {1}); // XP1.0
   register_function("not", function_not, {1}); // XP1.0
   register_function("true", function_true, {0}); // XP1.0
   register_function("false", function_false, {0}); // XP1.0
   register_function("lang", function_lang, optional_node, {StringOpt, Node}); // XP1.0
   register_function("exists", function_exists, {1}); // XP2.0

   // Sequence Functions
   register_function("index-of", function_index_of, {2, 3}, {Any, Atomic, String}); // XP2.0
   register_function("empty", function_empty, {1}); // XP2.0
   register_function("distinct-values", function_distinct_values, {1, 2}, {Any, String}); // XP2.0
   register_function("insert-before", function_insert_before, {3}, {Any, Integer}); // XP2.0
   register_function("remove", function_remove, {2}, {Any, Integer}); // XP2.0
   register_function("reverse", function_reverse, {1}); // XP2.0
   register_function("subsequence", function_subsequence, {2, 3}, {Any, Number, Number}); // XP2.0
   register_function("unordered", function_unordered, {1}); // XP2.0
   register_function("deep-equal", function_deep_equal, {2, 3}, {Any, Any, String}); // XP2.0
   register_function("zero-or-one", function_zero_or_one, {1}); // XP2.0
   register_function("one-or-more", function_one_or_more, {1}); // XP2.0
   register_function("exactly-one", function_exactly_one, {1}); // XP2.0

   // Map Functions
   register_function("map:entry", function_map_entry, {2}); // XQ3.1
   register_function("map:put", function_map_put, {3}); // XQ3.1
   register_function("map:get", function_map_get, {2}); // XQ3.1
   register_function("map:contains", function_map_contains, {2}); // XQ3.1
   register_function("map:size", function_map_size, {1}); // XQ3.1
   register_function("map:keys", function_map_keys, {1}); // XQ3.1
   register_function("map:merge", function_map_merge, {1, 2}); // XQ3.1

   // Array Functions
   register_function("array:size", function_array_size, {1}); // XQ3.1
   register_function("array:get", function_array_get, {2}); // XQ3.1
   register_function("array:append", function_array_append, {2}); // XQ3.1
   register_function("array:insert-before", function_array_insert_before, {3}); // XQ3.1
   register_function("array:remove", function_array_remove, {2}); // XQ3.1
   register_function("array:join", function_array_join, {1}); // XQ3.1
   register_function("array:flatten", function_array_flatten, {1}); // XQ3.1

   // Number Functions
   register_function("number", function_number, optional_item, {AtomicOpt}); // XP1.0
   register_function("sum", function_sum, {1, 2}, {Any, AtomicOpt}); // XP1.0
   register_function("floor", function_floor, {1}, {NumberOpt}); // XP1.0
   register_function("ceiling", function_ceiling, {1}, {NumberOpt}); // XP1.0
   register_function("round", function_round, {1, 2}, {NumberOpt, Integer}); // XP1.0
   register_function("round-half-to-even", function_round_half_to_even, {1, 2}, {NumberOpt, Integer}); // XP2.0
   register_function("abs", function_abs, {1}, {NumberOpt}); // XP2.0
   register_function("min", function_min, {1, 2}, {Any, String}); // XP2.0
   register_function("max", function_max, {1, 2}, {Any, String}); // XP2.0
   register_function("avg", function_avg, {1}); // XP2.0

   // Math Namespace Functions
   register_function("math:pi", function_math_pi, {0}); // XQ3.0
   register_function("math:sin", function_math_sin, {1}, {NumberOpt}); // XQ3.0
   register_function("math:cos", function_math_cos, {1}, {NumberOpt}); // XQ3.0
   register_function("math:tan", function_math_tan, {1}, {NumberOpt}); // XQ3.0
   register_function("math:asin", function_math_asin, {1}, {NumberOpt}); // XQ3.0
   register_function("math:acos", function_math_acos, {1}, {NumberOpt}); // XQ3.0
   register_function("math:atan", function_math_atan, {1}, {NumberOpt}); // XQ3.0
   register_function("math:atan2", function_math_atan2, {2}, {Number, Number}); // XQ3.0
   register_function("math:sqrt", function_math_sqrt, {1}, {NumberOpt}); // XQ3.0
   register_function("math:exp", function_math_exp, {1}, {NumberOpt}); // XQ3.0
   register_function("math:exp10", function_math_exp10, {1}, {NumberOpt}); // XQ3.0
   register_function("math:log", function_math_log, {1}, {NumberOpt}); // XQ3.0
   register_function("math:log10", function_math_log10, {1}, {NumberOpt}); // XQ3.0
   register_function("math:pow", function_math_pow, {2}, {NumberOpt, Number}); // XQ3.0

   // Date and Time Functions
   register_function("current-date", function_current_date, {0}); // XP2.0
   register_function("current-time", function_current_time, {0}); // XP2.0
   register_function("current-dateTime", function_current_date_time, {0}); // XP2.0
   register_function("dateTime", function_date_time, {2}); // XP2.0
   register_function("year-from-dateTime", function_year_from_date_time, {1}); // XP2.0
   register_function("month-from-dateTime", function_month_from_date_time, {1}); // XP2.0
   register_function("day-from-dateTime", function_day_from_date_time, {1}); // XP2.0
   register_function("hours-from-dateTime", function_hours_from_date_time, {1}); // XP2.0
   register_function("minutes-from-dateTime", function_minutes_from_date_time, {1}); // XP2.0
   register_function("seconds-from-dateTime", function_seconds_from_date_time, {1}); // XP2.0
   register_function("timezone-from-dateTime", function_timezone_from_date_time, {1}); // XP2.0
   register_function("year-from-date", function_year_from_date, {1}); // XP2.0
   register_function("month-from-date", function_month_from_date, {1}); // XP2.0
   register_function("day-from-date", function_day_from_date, {1}); // XP2.0
   register_function("timezone-from-date", function_timezone_from_date, {1}); // XP2.0
   register_function("hours-from-time", function_hours_from_time, {1}); // XP2.0
   register_function("minutes-from-time", function_minutes_from_time, {1}); // XP2.0
   register_function("seconds-from-time", function_seconds_from_time, {1}); // XP2.0
   register_function("timezone-from-time", function_timezone_from_time, {1}); // XP2.0
   register_function("adjust-dateTime-to-timezone", function_adjust_date_time_to_timezone, {1, 2}); // XP2.0
   register_function("adjust-date-to-timezone", function_adjust_date_to_timezone, {1, 2}); // XP2.0
   register_function("adjust-time-to-timezone", function_adjust_time_to_timezone, {1, 2}); // XP2.0
   register_function("implicit-timezone", function_implicit_timezone, {0}); // XP2.0
   register_function("years-from-duration", function_years_from_duration, {1}); // XP2.0
   register_function("months-from-duration", function_months_from_duration, {1}); // XP2.0
   register_function("days-from-duration", function_days_from_duration, {1}); // XP2.0
   register_function("hours-from-duration", function_hours_from_duration, {1}); // XP2.0
   register_function("minutes-from-duration", function_minutes_from_duration, {1}); // XP2.0
   register_function("seconds-from-duration", function_seconds_from_duration, {1}); // XP2.0
   register_function("years-from-yearMonthDuration", function_years_from_year_month_duration, {1}); // XP2.0
   register_function("months-from-yearMonthDuration", function_months_from_year_month_duration, {1}); // XP2.0
   register_function("days-from-dayTimeDuration", function_days_from_day_time_duration, {1}); // XP2.0
   register_function("hours-from-dayTimeDuration", function_hours_from_day_time_duration, {1}); // XP2.0
   register_function("minutes-from-dayTimeDuration", function_minutes_from_day_time_duration, {1}); // XP2.0
   register_function("seconds-from-dayTimeDuration", function_seconds_from_day_time_duration, {1}); // XP2.0
}

//********************************************************************************************************************
// Returns the singleton instance of the XPathFunctionLibrary, creating it on first call using call_once for
// thread-safe initialisation.

const XPathFunctionLibrary & XPathFunctionLibrary::instance()
{
   static std::once_flag initialise_flag;
   static std::unique_ptr<XPathFunctionLibrary> shared_library;

   std::call_once(initialise_flag, [&]() {
      shared_library = std::unique_ptr<XPathFunctionLibrary>(new XPathFunctionLibrary());
   });

   return *shared_library;
}

//********************************************************************************************************************
// Checks whether a function with the given name is registered in the library. Returns true if found; false
// otherwise.

bool XPathFunctionLibrary::has_function(std::string_view Name) const
{
   return find_function(Name) != nullptr;
}

//********************************************************************************************************************
// Validate singleton arguments before a built-in can discard extra items or coerce a value of the wrong type.
// Numeric parameters accept untyped XML input, with lexical failures reported separately from type errors.

bool XPathFunctionLibrary::accepts_argument(Parameter Expected, XPathVal &Value, std::string &Error)
{
   using enum Parameter;
   using Type = xml::schema::SchemaType;
   if (Expected IS Any) return true;
   size_t count = for_sequence_length(Value);
   if (Expected IS ItemOpt) return count <= 1;
   if (Expected IS Integers) {
      for (size_t i = 0; i < count; ++i) {
         auto item = atomise_sequence_item(Value, i);
         if (not accepts_argument(Integer, item, Error)) return false;
      }
      return true;
   }
   if (not count) {
      return (Expected IS AtomicOpt) or (Expected IS StringOpt) or (Expected IS NumberOpt) or
         (Expected IS NodeOpt) or (Expected IS QNameOpt);
   }
   if (count != 1) return false;

   if ((Expected IS Node) or (Expected IS NodeOpt) or (Expected IS Element)) {
      if (Value.Type != XPVT::NodeSet) return false;
      if (not Value.node_set_composite_values.empty() and Value.node_set_composite_values.front()) return false;
      if (not Value.node_set_attributes.empty() and Value.node_set_attributes.front()) return Expected != Element;
      auto node = Value.node_set.empty() ? nullptr : Value.node_set.front();
      if (Expected != Element) return node or Value.node_set_string_values.empty();
      return node and not node->Attribs.empty() and node->isTag() and (node->Attribs[0].Name != "#document") and
         ((node->Flags & (XTF::COMMENT | XTF::INSTRUCTION | XTF::NAMESPACE)) IS XTF::NIL);
   }

   if (Value.Type IS XPVT::NodeSet) Value = atomise_sequence_item(Value, 0);
   if ((Value.Type IS XPVT::Map) or (Value.Type IS XPVT::Array)) return false;
   if ((Expected IS Atomic) or (Expected IS AtomicOpt)) return true;
   if ((Expected IS QName) or (Expected IS QNameOpt)) return Value.get_schema_type() IS Type::XSQName;
   if ((Expected IS String) or (Expected IS StringOpt)) return xml::schema::is_string_like(Value.get_schema_type());

   if (Value.get_schema_type() IS Type::XSUntypedAtomic) {
      auto number = parse_ieee_lexical_double(Value.StringValue);
      if (not number) {
         Error = "FORG0001: Invalid numeric function argument.";
         return false;
      }
      Value = XPathVal(*number);
   }
   if (Value.Type != XPVT::Number) return false;
   if (Expected != Integer) return true;
   if (Value.has_schema_info() and not Value.schema_type_info->is_derived_from(Type::XSInteger)) return false;
   return std::isfinite(Value.NumberValue) and (std::trunc(Value.NumberValue) IS Value.NumberValue);
}

//********************************************************************************************************************
// Check the signature before dispatch so individual functions cannot turn an invalid call into a default value.

XPathVal XPathFunctionLibrary::call_function(std::string_view Name, std::vector<XPathVal> &Args,
   const XPathContext &Context, const XPathNode *FuncNode, uint32_t CurrentPrefix, bool CheckOnly) const
{
   auto signature = find_function(Name);
   auto arity = FuncNode ? FuncNode->child_count() : Args.size();
   std::string message;
   if (not signature or not signature->arity.accepts(arity)) {
      message = std::format("XPST0017: Unknown function signature '{}#{}'.", Name, arity);
   }
   else {
      if (CheckOnly) return XPathVal();
      if (FuncNode and not Context.eval->evaluate_arguments(FuncNode, CurrentPrefix, Args)) return XPathVal();
      const auto &parameters = signature->parameters;
      bool variadic = not parameters.empty() and (signature->arity.maximum IS std::numeric_limits<size_t>::max());
      bool uses_focus = signature->arity.focus_at_minimum and (arity IS signature->arity.minimum);
      if (uses_focus and not Context.has_focus()) {
         message = std::format("XPDY0002: {} requires a focus.", Name);
      }
      else if (uses_focus and Context.atomic_item and (Args.size() < parameters.size())) {
         auto implicit = parameters[Args.size()];
         if ((implicit IS Parameter::Node) or (implicit IS Parameter::NodeOpt)) {
            message = std::format("XPTY0004: {} requires a node as its context item.", Name);
         }
      }
      for (size_t i = 0; i < Args.size(); ++i) {
         if ((i >= parameters.size()) and not variadic) break;
         auto expected = variadic ? parameters.back() : parameters[i];
         // Only the overloads with a description allow an empty error code.
         if (not i and (Name IS "error")) {
            if (arity IS 1) expected = Parameter::QName;
            // Legacy XML queries also supply lexical codes, including codes selected from attributes.
            if (Context.eval and (Context.eval->language IS XQL::AUTO) and
                ((arity != 1) or for_sequence_length(Args[i]))) continue;
         }
         if (accepts_argument(expected, Args[i], message)) continue;
         if (message.empty()) {
            message = std::format("XPTY0004: Invalid type or count for argument {} of {}.", i + 1, Name);
         }
         break;
      }
      if (message.empty()) {
         if (Context.eval) Context.eval->calling_function = FuncNode;
         auto result = signature->invoke(Args, Context);
         if (Context.eval) Context.eval->calling_function = nullptr;
         if ((result.Type IS XPVT::String) and ((Name IS "static-base-uri") or (Name IS "resolve-uri") or
             (Name IS "base-uri") or (Name IS "document-uri") or (Name IS "namespace-uri") or
             (Name IS "namespace-uri-from-QName") or (Name IS "namespace-uri-for-prefix"))) {
            result.set_schema_type(xml::schema::registry().find_descriptor(xml::schema::SchemaType::XSAnyURI));
         }
         return result;
      }
   }

   record_function_error(Context, message);
   if ((not Context.eval) and Context.xml) Context.xml->ErrorMsg = message;
   return XPathVal();
}

//********************************************************************************************************************
// Registers a built-in implementation, its accepted argument counts and any parameter constraints.

void XPathFunctionLibrary::register_function(std::string_view Name, XPathFunction Func, Arity Counts,
   std::vector<Parameter> Parameters)
{
   functions.insert_or_assign(std::string(Name), Signature { std::move(Func), Counts, std::move(Parameters) });
}

//********************************************************************************************************************

const XPathFunctionLibrary::Signature * XPathFunctionLibrary::find_function(std::string_view Name) const
{
   auto iter = functions.find(Name);
   if (iter != functions.end()) return &iter->second;
   return nullptr;
}
