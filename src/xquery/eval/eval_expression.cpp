
#include <cassert>
#include <charconv>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

#include "eval_detail.h"
#include "date_time_utils.h"
#include "../api/xquery_errors.h"
#include "../api/xquery_functions.h"
#include "../../xml/schema/schema_types.h"
#include "../../xml/schema/type_checker.h"
#include "../../xml/unescape.h"
#include "checked_arith.h"
#include "../../link/base64.h"

//********************************************************************************************************************
// Helpers for parsing sequence type literals that include nested parentheses and comma-separated arguments.

static bool starts_with_keyword(std::string_view Text, std::string_view Keyword)
{
   if (Text.size() < Keyword.size()) return false;
   if (Text.substr(0, Keyword.size()) != Keyword) return false;

   if (Text.size() IS Keyword.size()) return true;
   char next = Text[Keyword.size()];
   if (next IS '(') return true;
   return is_space_character(next);
}

static std::optional<std::pair<std::string_view, size_t>> extract_parenthesized_segment(
   std::string_view Text, size_t StartIndex)
{
   size_t index = StartIndex;
   while ((index < Text.size()) and is_space_character(Text[index])) index++;
   if ((index >= Text.size()) or (Text[index] != '(')) return std::nullopt;

   size_t begin = index + 1;
   int depth = 1;
   for (size_t cursor = begin; cursor < Text.size(); ++cursor) {
      char ch = Text[cursor];
      if (ch IS '(') depth++;
      else if (ch IS ')') {
         depth--;
         if (depth IS 0) {
            std::string_view inner = Text.substr(begin, cursor - begin);
            return std::make_pair(inner, cursor + 1);
         }
      }
   }

   return std::nullopt;
}

static std::optional<size_t> find_top_level_comma(std::string_view Text)
{
   int depth = 0;
   for (size_t index = 0; index < Text.size(); ++index) {
      char ch = Text[index];
      if (ch IS '(') depth++;
      else if (ch IS ')') {
         if (depth > 0) depth--;
      }
      else if ((ch IS ',') and (depth IS 0)) {
         return index;
      }
   }
   return std::nullopt;
}

//********************************************************************************************************************
// Parses a cast target type specification, extracting the type name and optional empty sequence indicator.

static CastTargetInfo parse_cast_target_literal(std::string_view Literal)
{
   CastTargetInfo info;

   size_t start = 0;
   while ((start < Literal.size()) and is_space_character(Literal[start])) start++;
   if (start >= Literal.size()) return info;

   size_t end = Literal.size();
   while (end > start and is_space_character(Literal[end - 1])) end--;

   std::string_view trimmed = Literal.substr(start, end - start);

   if (trimmed.ends_with('?')) {
      info.allows_empty = true;
      trimmed.remove_suffix(1);
      while ((!trimmed.empty()) and is_space_character(trimmed.back())) trimmed.remove_suffix(1);
   }

   info.type_name.assign(trimmed);
   return info;
}

//********************************************************************************************************************
// Parses a sequence type literal string, extracting cardinality markers and the item kind or atomic type.

std::optional<SequenceTypeInfo> parse_sequence_type_literal(std::string_view Literal)
{
   SequenceTypeInfo info;
   auto trimmed = trim_view(Literal);
   if (trimmed.empty()) return std::nullopt;

   size_t end = trimmed.size();
   char occurrence_marker = '\0';

   if (end > 0) {
      char marker = trimmed[end - 1];
      if ((marker IS '?') or (marker IS '+') or (marker IS '*')) {
         occurrence_marker = marker;
         end--;
         while ((end > 0) and is_space_character(trimmed[end - 1])) end--;
      }
   }

   switch (occurrence_marker) {
      case '?': info.occurrence = SequenceCardinality::ZeroOrOne; break;
      case '+': info.occurrence = SequenceCardinality::OneOrMore; break;
      case '*': info.occurrence = SequenceCardinality::ZeroOrMore; break;
      default: break;
   }

   std::string_view core = trimmed.substr(0, end);
   core = trim_view(core);
   if (core.empty()) return std::nullopt;

   // Normalise away internal whitespace for node-test tokens like "element()" which may appear as "element ( )"
   std::string core_compact;
   core_compact.reserve(core.size());
   for (char ch : core) { if ((ch != ' ') and (ch != '\t') and (ch != '\r') and (ch != '\n')) core_compact.push_back(ch); }

   if (starts_with_keyword(core, "map")) {
      auto segment = extract_parenthesized_segment(core, 3);
      if (!segment.has_value()) return std::nullopt;
      auto inner = trim_view(segment->first);
      auto remainder = trim_view(core.substr(segment->second));
      if (!remainder.empty()) return std::nullopt;

      info.kind = SequenceItemKind::Map;
      if (inner IS "*") {
         info.map_allows_any = true;
         return info;
      }

      auto comma_position = find_top_level_comma(inner);
      if (!comma_position.has_value()) return std::nullopt;

      auto key_literal = trim_view(inner.substr(0, *comma_position));
      auto value_literal = trim_view(inner.substr(*comma_position + 1));
      if (key_literal.empty() or value_literal.empty()) return std::nullopt;

      info.map_key_type.assign(key_literal);
      auto value_info = parse_sequence_type_literal(value_literal);
      if (!value_info.has_value()) return std::nullopt;
      info.map_value_type = std::make_shared<SequenceTypeInfo>(*value_info);
      return info;
   }

   if (starts_with_keyword(core, "array")) {
      auto segment = extract_parenthesized_segment(core, 5);
      if (!segment.has_value()) return std::nullopt;
      auto inner = trim_view(segment->first);
      auto remainder = trim_view(core.substr(segment->second));
      if (!remainder.empty()) return std::nullopt;

      info.kind = SequenceItemKind::Array;
      if (inner IS "*") {
       info.array_allows_any = true;
       return info;
      }

      auto member_info = parse_sequence_type_literal(inner);
      if (!member_info.has_value()) return std::nullopt;
      info.array_member_type = std::make_shared<SequenceTypeInfo>(*member_info);
      return info;
   }

   if (starts_with_keyword(core, "function")) {
      auto segment = extract_parenthesized_segment(core, 8);
      if (!segment.has_value()) return std::nullopt;
      auto remainder = trim_view(core.substr(segment->second));
      if (!remainder.empty()) {
         if (!starts_with_keyword(remainder, "as")) return std::nullopt;
         auto return_literal = trim_view(remainder.substr(2));
         if (return_literal.empty()) return std::nullopt;
         auto return_info = parse_sequence_type_literal(return_literal);
         if (!return_info.has_value()) return std::nullopt;
      }

      info.kind = SequenceItemKind::Function;
      return info;
   }

   if (core_compact IS "item()") info.kind = SequenceItemKind::Item;
   else if (core_compact IS "node()") info.kind = SequenceItemKind::Node;
   else if (core_compact.starts_with("element(") or core_compact.starts_with("attribute(") or
            core_compact.starts_with("document-node(")) {
      if (not core_compact.ends_with(')')) return std::nullopt;
      if (core_compact.starts_with("element(")) info.kind = SequenceItemKind::Element;
      else if (core_compact.starts_with("attribute(")) info.kind = SequenceItemKind::Attribute;
      else info.kind = SequenceItemKind::Node;
      info.type_name = std::move(core_compact);
   }
   else if (core_compact.starts_with("processing-instruction(") and core_compact.ends_with(')')) {
      info.kind = SequenceItemKind::ProcessingInstruction;
      auto start = core_compact.find('(') + 1;
      info.type_name = core_compact.substr(start, core_compact.size() - start - 1);
   }
   else if ((core_compact IS "namespace-node()") or (core_compact IS "comment()")) {
      info.kind = SequenceItemKind::Node;
      info.type_name = core_compact.substr(0, core_compact.size() - 2);
   }
   else if (core_compact IS "text()") info.kind = SequenceItemKind::Text;
   else if (core_compact IS "empty-sequence()") {
      if (occurrence_marker) return std::nullopt;
      info.kind = SequenceItemKind::EmptySequence;
   }
   else {
      info.kind = SequenceItemKind::Atomic;
      info.type_name.assign(core);
   }

   return info;
}

//********************************************************************************************************************
// Scalar values, maps and arrays each count as one item even when their contents are empty.

size_t for_sequence_length(const XPathVal &Value)
{
   if (Value.Type != XPVT::NodeSet) return 1;
   auto length = std::max({Value.node_set.size(), Value.node_set_attributes.size(),
      Value.node_set_string_values.size(), Value.node_set_composite_values.size()});
   if ((length IS 0) and Value.node_set_string_override) return 1;
   return length;
}

//********************************************************************************************************************
// Public values carry xs:integer as a flag.  Convert it to and from the evaluator's schema annotations.

void apply_host_type(const XPathValue &Source, XPathVal &Value)
{
   if (not Source.is_integer) return;

   // A callback may forward a singleton range or filtered sequence without unpacking its numeric item.
   const auto &items = Source.node_set_composite_values;
   if ((Source.Type IS XPVT::Number) or ((Source.Type IS XPVT::NodeSet) and (for_sequence_length(Value) IS 1) and
       (not items.empty()) and items.front() and (items.front()->Type IS XPVT::Number))) {
      Value.set_schema_type(xml::schema::registry().find_descriptor(xml::schema::SchemaType::XSInteger));
   }
}

bool is_single_integer(const XPathVal &Value)
{
   if (for_sequence_length(Value) != 1) return false;

   auto type = (Value.Type IS XPVT::NodeSet) ? Value.item_type(0) : Value.schema_type_info;
   return type and ((type->schema_type IS xml::schema::SchemaType::XSInteger) or
      type->is_derived_from(xml::schema::SchemaType::XSInteger));
}

XPathVal for_sequence_item(const XPathVal &Value, size_t Index)
{
   if (Value.Type != XPVT::NodeSet) return Value;
   const auto item = Index < Value.node_set_composite_values.size() ? Value.node_set_composite_values[Index] : nullptr;
   if (item and ((item->Type IS XPVT::Map) or (item->Type IS XPVT::Array))) {
      return XPathVal(*item);
   }
   auto node = Index < Value.node_set.size() ? Value.node_set[Index] : nullptr;
   auto attribute = Index < Value.node_set_attributes.size() ? Value.node_set_attributes[Index] : nullptr;
   auto result = xpath_nodeset_singleton(node, attribute, node_set_string_value(Value, Index));
   if (item) result.node_set_composite_values.push_back(item);
   result.set_schema_type(Value.item_type(Index));
   return result;
}


//********************************************************************************************************************
// Invokes the late-bound variable resolver callback and caches both hit and miss outcomes for the current evaluation.

static ERR resolve_variable_callback(XPathEvaluator &Evaluator, std::string_view Name,
   XPathVal &OutValue, const XPathNode *ReferenceNode)
{
   if (not Evaluator.query->ResolveVariable.defined()) return ERR::Search;
   if (Evaluator.query->ResolveVariable.releaseIfStale()) return ERR::Search;

   std::string cache_key(Name);

   if (auto cached = Evaluator.resolved_callback_variables.find(cache_key);
      cached != Evaluator.resolved_callback_variables.end()) {
      OutValue = cached->second;
      return ERR::Okay;
   }

   if (Evaluator.missing_callback_variables.find(cache_key) != Evaluator.missing_callback_variables.end()) {
      return ERR::Search;
   }

   auto routine = (ERR (*)(objXQuery *, std::string_view, XPathValue *, APTR))Evaluator.query->ResolveVariable.Routine;

   XPathValue resolved_public(XPVT::Boolean);
   resolved_public.reset();

   {
      kt::SwitchContext ctx(Evaluator.query->ResolveVariable.Context);
      auto error = routine(Evaluator.query, Name, &resolved_public, Evaluator.query->ResolveVariable.Meta);
      if (error IS ERR::Search) {
         Evaluator.missing_callback_variables.insert(std::move(cache_key));
         return ERR::Search;
      }
      else if (error != ERR::Okay) {
         std::string message = "ResolveVariable callback failed for $" + std::string(Name) + ": " + GetErrorMsg(error);
         Evaluator.record_error(message, ReferenceNode, true);
         return error;
      }
   }

   XPathVal resolved_value(resolved_public);
   resolved_value.host_parameter = true;
   apply_host_type(resolved_public, resolved_value);
   auto inserted = Evaluator.resolved_callback_variables.insert_or_assign(cache_key, std::move(resolved_value));
   OutValue = inserted.first->second;
   return ERR::Okay;
}

//********************************************************************************************************************
// An evaluator-created map entry or array member stores one XPathValue, which may itself represent a sequence.
// Keep its schema annotations alongside the public value so copying a member preserves the types of all its items.

struct XPathSequenceTypes {
   XPathVal::Descriptor value_type;
   std::vector<XPathVal::Descriptor> item_types;
   std::optional<xml::schema::SchemaType> numeric_key_type;
   double key_number = 0;
};

void store_value_in_sequence(const XPathVal &Value, XPathValueSequence &Sequence, const XPathVal *NumericKey)
{
   Sequence.reset();
   if (for_sequence_length(Value)) Sequence.items.push_back(Value);
   if (NumericKey or Value.has_schema_info() or not Value.item_types.empty()) {
      auto types = std::make_shared<XPathSequenceTypes>();
      types->value_type = Value.schema_type_info;
      types->item_types = Value.item_types;
      if (NumericKey) {
         types->numeric_key_type = NumericKey->get_schema_type();
         types->key_number = NumericKey->NumberValue;
      }
      Sequence.types = std::move(types);
   }
}

//********************************************************************************************************************
// Numeric keys use fixed decimal notation and a single zero. Keep the original type and binary value
// for map:keys(), and distinguish numeric keys from host string keys with the same spelling.

static std::string map_key_text(const XPathVal &Key)
{
   using Type = xml::schema::SchemaType;
   auto type = Key.get_schema_type();
   if ((type IS Type::XSFloat) or (type IS Type::XSDouble) or (type IS Type::XPathNumber)) {
      auto family = std::trunc(Key.NumberValue) IS Key.NumberValue ? Type::XSInteger : Type::XSDecimal;
      return format_xpath_number(Key.NumberValue, family);
   }
   return Key.to_string();
}

XPathVal map_entry_key(const XPathMapEntry &Entry)
{
   auto &types = Entry.value.types;
   if (not types or not types->numeric_key_type) return XPathVal(Entry.key);

   XPathVal key(types->key_number);
   key.set_schema_type(xml::schema::registry().find_descriptor(*types->numeric_key_type));
   if ((key.get_schema_type() IS xml::schema::SchemaType::XSDecimal) or is_single_integer(key)) {
      key.StringValue = Entry.key.substr(Entry.key.starts_with('-') ? 1 : 0);
   }
   return key;
}

static XPathMapEntry * find_map_entry(XPathMapStorage &Storage, std::string_view Text, bool Numeric)
{
   for (auto &entry : Storage.entries) {
      if (entry.key != Text) continue;
      auto &types = entry.value.types;
      if (Numeric IS (types and types->numeric_key_type.has_value())) return &entry;
   }
   return nullptr;
}

XPathMapEntry * find_map_entry(XPathMapStorage &Storage, const XPathVal &Key)
{
   return find_map_entry(Storage, map_key_text(Key), Key.Type IS XPVT::Number);
}

void put_map_entry(XPathMapStorage &Storage, const XPathVal &Key, const XPathVal &Value)
{
   auto text = map_key_text(Key);
   bool numeric = Key.Type IS XPVT::Number;
   auto entry = find_map_entry(Storage, text, numeric);
   if (not entry) entry = &Storage.entries.emplace_back();
   entry->key = std::move(text);
   store_value_in_sequence(Value, entry->value, numeric ? &Key : nullptr);
}

//********************************************************************************************************************

XPathVal restore_sequence_item(const XPathValueSequence &Sequence)
{
   if (Sequence.empty()) return XPathVal(NODES{});

   XPathVal value(Sequence.items.front());
   if (Sequence.types) {
      value.set_schema_type(Sequence.types->value_type);
      value.item_types = Sequence.types->item_types;
   }
   return value;
}

//********************************************************************************************************************
// Renders a human-readable description of a runtime value type for diagnostics.

static std::string describe_value_type(const XPathVal &Value)
{
   switch (Value.Type) {
      case XPVT::Boolean: return std::string("boolean");
      case XPVT::Number: return std::string("numeric");
      case XPVT::String: return std::string("string");
      case XPVT::Date: return std::string("date");
      case XPVT::Time: return std::string("time");
      case XPVT::DateTime: return std::string("dateTime");
      case XPVT::NodeSet: return std::string("node sequence");
      case XPVT::Map: return std::string("map");
      case XPVT::Array: return std::string("array");
   }
   return std::string("value");
}

//********************************************************************************************************************
// Gathers composite items of a given type from a runtime value, supporting node-set backed sequences.

static bool gather_items_of_type(const XPathVal &Value, XPVT ExpectedType, std::vector<XPathVal> &Items)
{
   if (Value.Type IS ExpectedType) {
      Items.push_back(Value);
      return true;
   }

   if (Value.Type IS XPVT::NodeSet) {
      if (Value.node_set_composite_values.empty()) return false;
      bool saw_any = false;
      for (const auto &stored : Value.node_set_composite_values) {
         if (!stored) return false;
         XPathVal clone(*stored);
         if (clone.Type != ExpectedType) return false;
         Items.push_back(std::move(clone));
         saw_any = true;
      }
      return saw_any;
   }

   return false;
}

static bool gather_function_items(const XPathVal &Value, std::vector<XPathVal> &Items)
{
   if ((Value.Type IS XPVT::Map) or (Value.Type IS XPVT::Array)) {
      Items.push_back(Value);
      return true;
   }

   if (Value.Type IS XPVT::NodeSet) {
      if (Value.node_set_composite_values.empty()) return false;
      bool saw_any = false;
      for (const auto &stored : Value.node_set_composite_values) {
         if (!stored) return false;
         XPathVal clone(*stored);
         if ((clone.Type != XPVT::Map) and (clone.Type != XPVT::Array)) return false;
         Items.push_back(std::move(clone));
         saw_any = true;
      }
      return saw_any;
   }

   return false;
}

static std::optional<bool> map_sequence_matches_type(const XPathVal &Value, const SequenceTypeInfo &SequenceInfo,
   XPathEvaluator &Evaluator, const XPathNode *ContextNode)
{
   std::vector<XPathVal> maps;
   if (!gather_items_of_type(Value, XPVT::Map, maps)) return false;
   if (maps.empty()) return false;

   bool check_keys = !SequenceInfo.map_key_type.empty();
   bool check_values = SequenceInfo.map_value_type != nullptr;

   if (SequenceInfo.map_allows_any and (!check_keys) and (!check_values)) return true;

   SequenceTypeInfo key_requirements;
   if (check_keys) {
      key_requirements.kind = SequenceItemKind::Atomic;
      key_requirements.type_name = SequenceInfo.map_key_type;
      key_requirements.occurrence = SequenceCardinality::ExactlyOne;
   }

   for (const auto &map_value : maps) {
      const XPathMapStorage *storage = (map_value.Type IS XPVT::Map) ? map_value.map_storage.get() : nullptr;
      if (!storage) continue;

      if (check_keys) {
         for (const auto &entry : storage->entries) {
            auto key_candidate = map_entry_key(entry);
            auto key_match = Evaluator.matches_sequence_type(key_candidate, key_requirements, ContextNode);
            if (!key_match.has_value()) return std::nullopt;
            if (!key_match.value()) return false;
         }
      }

      if (check_values and SequenceInfo.map_value_type) {
         for (const auto &entry : storage->entries) {
            XPathVal entry_value = Evaluator.materialise_sequence_value(entry.value);
            auto value_match = Evaluator.matches_sequence_type(entry_value, *SequenceInfo.map_value_type, ContextNode);
            if (!value_match.has_value()) return std::nullopt;
            if (!value_match.value()) return false;
         }
      }
   }

   return true;
}

static std::optional<bool> array_sequence_matches_type(const XPathVal &Value, const SequenceTypeInfo &SequenceInfo,
   XPathEvaluator &Evaluator, const XPathNode *ContextNode)
{
   std::vector<XPathVal> arrays;
   if (!gather_items_of_type(Value, XPVT::Array, arrays)) return false;
   if (arrays.empty()) return false;

   if (SequenceInfo.array_allows_any or (!SequenceInfo.array_member_type)) return true;

   for (const auto &array_value : arrays) {
      const XPathArrayStorage *storage = (array_value.Type IS XPVT::Array) ? array_value.array_storage.get() : nullptr;
      if (!storage) continue;
      for (const auto &member : storage->members) {
         XPathVal member_value = Evaluator.materialise_sequence_value(member);
         auto member_match = Evaluator.matches_sequence_type(member_value, *SequenceInfo.array_member_type, ContextNode);
         if (!member_match.has_value()) return std::nullopt;
         if (!member_match.value()) return false;
      }
   }

   return true;
}

static bool function_sequence_matches_type(const XPathVal &Value)
{
   std::vector<XPathVal> functions;
   if (!gather_function_items(Value, functions)) return false;
   return !functions.empty();
}

//********************************************************************************************************************
// Extracts the string value of a node-set item at the specified index, with fallback to node string conversion.

std::string nodeset_item_string(const XPathVal &Value, size_t Index)
{
   if (Index < Value.node_set_string_values.size()) return Value.node_set_string_values[Index];

   if ((Index < Value.node_set_attributes.size()) and Value.node_set_attributes[Index]) {
      return Value.node_set_attributes[Index]->Value;
   }

   bool use_override = Value.node_set_string_override.has_value() and Value.node_set_string_values.empty();
   if (use_override and (Index IS 0)) return *Value.node_set_string_override;

   if (Index < Value.node_set.size() and Value.node_set[Index]) {
      return XPathVal::node_string_value(Value.node_set[Index]);
   }

   return std::string();
}

//********************************************************************************************************************
// Recover atomic sequence members. Comments and processing instructions atomise to xs:string.

XPathVal atomise_sequence_item(const XPathVal &Value, size_t Index)
{
   if (Value.Type != XPVT::NodeSet) return Value;
   if ((Index < Value.node_set_composite_values.size()) and Value.node_set_composite_values[Index]) {
      XPathVal result(*Value.node_set_composite_values[Index]);
      if (auto type = Value.item_type(Index); type and (type->schema_type != xml::schema::SchemaType::XPathNodeSet)) {
         result.set_schema_type(type);
      }
      return result;
   }

   using Type = xml::schema::SchemaType;
   XPathVal result(nodeset_item_string(Value, Index));
   auto node = Index < Value.node_set.size() ? Value.node_set[Index] : nullptr;
   bool string_node = node and ((node->Flags & (XTF::COMMENT | XTF::INSTRUCTION)) != XTF::NIL) and
      not is_xml_declaration(node);
   auto type = string_node ? Type::XSString : Type::XSUntypedAtomic;
   result.set_schema_type(xml::schema::registry().find_descriptor(type));
   return result;
}

//********************************************************************************************************************
// Atomises a runtime value and enforces single-item cardinality for lookup keys.

static std::optional<XPathVal> atomize_singleton(XPathEvaluator &Evaluator, const XPathVal &Value,
   const XPathNode *ContextNode, std::string_view Description)
{
   size_t item_count = for_sequence_length(Value);

   if (item_count IS 0) {
      auto message = std::format("XPTY0004: {} requires a single item, but the operand was empty.", Description);
      Evaluator.record_error(message, ContextNode, true);
      Evaluator.expression_unsupported = true;
      return std::nullopt;
   }

   if (item_count > 1) {
      auto message = std::format("XPTY0004: {} requires a single item, but the operand had {} items.", Description, item_count);
      Evaluator.record_error(message, ContextNode, true);
      Evaluator.expression_unsupported = true;
      return std::nullopt;
   }

   auto item = atomise_sequence_item(Value, 0);
   if ((item.Type IS XPVT::Map) or (item.Type IS XPVT::Array)) {
      auto message = std::format("XPTY0004: {} requires an atomic value, but encountered a {}.",
         Description, describe_value_type(item));
      Evaluator.record_error(message, ContextNode, true);
      return std::nullopt;
   }

   return item;
}

//********************************************************************************************************************
// A sequence may store an atomic item alongside a temporary text node. Conversely the implicit document
// node has a null pointer, so keep its node type when it is combined with other items and given a string value.

bool is_node_item(const XPathVal &Value, size_t Index)
{
   if ((Value.Type != XPVT::NodeSet) or (Index >= Value.node_set.size())) return false;
   if ((Index < Value.node_set_composite_values.size()) and Value.node_set_composite_values[Index]) return false;
   if (Value.node_set[Index] or (Index >= Value.node_set_string_values.size())) return true;
   auto type = Value.item_type(Index);
   return type and (type->schema_type IS xml::schema::SchemaType::XPathNodeSet);
}

//********************************************************************************************************************
// Parses IEEE 754 lexical representations including INF/-INF/NaN tokens into double precision values.

std::optional<double> parse_ieee_lexical_double(std::string_view Value)
{
   auto trimmed = trim_view(Value);
   if (trimmed.empty()) return std::nullopt;

   if ((trimmed IS std::string_view("INF")) or (trimmed IS std::string_view("+INF"))) {
      return std::numeric_limits<double>::infinity();
   }

   if (trimmed IS std::string_view("-INF")) {
      return -std::numeric_limits<double>::infinity();
   }

   if (trimmed IS std::string_view("NaN")) {
      return std::numeric_limits<double>::quiet_NaN();
   }

   // strtod also accepts C hexadecimal literals and case-insensitive infinity and NaN spellings.
   if (trimmed.find_first_not_of("0123456789.eE+-") != std::string_view::npos) return std::nullopt;
   std::string lexical(trimmed);
   char *end_ptr = nullptr;
   double result = std::strtod(lexical.c_str(), &end_ptr);
   if ((!end_ptr) or (*end_ptr != '\0')) return std::nullopt;
   return result;
}

// Callers handle the sign and subtype limits separately.

static std::optional<uint64_t> parse_integer_magnitude(std::string_view Digits)
{
   uint64_t value;
   auto end = Digits.data() + Digits.size();
   auto parsed = std::from_chars(Digits.data(), end, value);
   if ((parsed.ec != std::errc()) or (parsed.ptr != end)) return std::nullopt;
   return value;
}

static bool is_valid_hex_binary(std::string_view Value, std::string &Canonical)
{
   auto trimmed = trim_view(Value);
   if ((trimmed.size() % 2U) != 0U) return false;
   Canonical.clear();
   Canonical.reserve(trimmed.size());
   for (char ch : trimmed) {
      if ((ch >= '0') and (ch <= '9')) Canonical.push_back(ch);
      else if ((ch >= 'A') and (ch <= 'F')) Canonical.push_back(ch);
      else if ((ch >= 'a') and (ch <= 'f')) Canonical.push_back(char(ch - 'a' + 'A'));
      else return false;
   }
   return true;
}

static bool is_valid_base64_binary(std::string_view Value, std::string &Canonical)
{
   Canonical.clear();
   Canonical.reserve(Value.size());
   size_t pad_count = 0;
   for (char ch : Value) {
      if ((ch IS ' ') or (ch IS '\t') or (ch IS '\r') or (ch IS '\n')) continue;
      if (ch IS '=') {
         pad_count++;
         Canonical.push_back(ch);
         continue;
      }
      if (pad_count or (base64_digit(ch) < 0)) return false;
      Canonical.push_back(ch);
   }
   if ((Canonical.size() % 4U) != 0U) return false;
   if (pad_count > 2U) return false;

   // With padding, the unused low bits of the final data character must be zero.
   if (pad_count) {
      auto last = base64_digit(Canonical[Canonical.size() - pad_count - 1]);
      if (last & ((pad_count IS 1) ? 3u : 15u)) return false;
   }
   return true;
}

static std::string normalise_xs_string(std::string_view Value)
{
   std::string out(Value);
   for (char &ch : out) {
      if ((ch IS '\t') or (ch IS '\r') or (ch IS '\n')) ch = ' ';
   }
   return out;
}

static std::string collapse_xs_token(std::string_view Value)
{
   std::string out;
   out.reserve(Value.size());
   bool in_space = true;
   for (char ch : Value) {
      if ((ch IS ' ') or (ch IS '\t') or (ch IS '\r') or (ch IS '\n')) {
         if (not in_space) {
            out.push_back(' ');
            in_space = true;
         }
      }
      else {
         out.push_back(ch);
         in_space = false;
      }
   }
   if (not out.empty() and (out.back() IS ' ')) out.pop_back();
   return out;
}

// xs:language accepts a primary alphabetic subtag and optional alphanumeric subtags, each one to eight bytes.

static bool is_valid_xs_language(std::string_view Value)
{
   bool primary = true;
   size_t length = 0;
   for (char ch : Value) {
      if (ch IS '-') {
         if (not length) return false;
         primary = false;
         length = 0;
         continue;
      }
      if (++length > 8) return false;
      if ((ch >= 'a') and (ch <= 'z')) continue;
      if ((ch >= 'A') and (ch <= 'Z')) continue;
      if (primary or (ch < '0') or (ch > '9')) return false;
   }
   return length != 0;
}

static bool parse_fixed_digits_u(std::string_view Text, int &Out)
{
   if (Text.empty()) return false;
   int val = 0;
   for (char ch : Text) {
      if ((ch < '0') or (ch > '9')) return false;
      val = val * 10 + (ch - '0');
   }
   Out = val;
   return true;
}

static bool is_valid_xs_gregorian(xml::schema::SchemaType Type, std::string_view Value)
{
   auto s = trim_view(Value);
   if (s.empty()) return false;

   auto check_tz = [](std::string_view Tail) -> bool {
      return Tail.empty() or is_valid_timezone(Tail);
   };

   switch (Type) {
      case xml::schema::SchemaType::XSGYear: {
         size_t pos = (s[0] IS '-') ? 1U : 0U;
         size_t start = pos;
         while ((pos < s.size()) and (s[pos] >= '0') and (s[pos] <= '9')) pos++;
         size_t digits = pos - start;
         if (digits < 4U) return false;
         if ((digits > 4U) and (s[start] IS '0')) return false;
         if ((digits IS 4U) and (s.substr(start, 4) IS std::string_view("0000"))) return false;
         return check_tz(s.substr(pos));
      }
      case xml::schema::SchemaType::XSGYearMonth: {
         size_t pos = (s[0] IS '-') ? 1U : 0U;
         size_t start = pos;
         while ((pos < s.size()) and (s[pos] >= '0') and (s[pos] <= '9')) pos++;
         size_t digits = pos - start;
         if (digits < 4U) return false;
         if ((digits > 4U) and (s[start] IS '0')) return false;
         if ((digits IS 4U) and (s.substr(start, 4) IS std::string_view("0000"))) return false;
         if ((pos + 3U > s.size()) or (s[pos] != '-')) return false;
         int month = 0;
         if (not parse_fixed_digits_u(s.substr(pos + 1U, 2U), month) or (month < 1) or (month > 12)) return false;
         return check_tz(s.substr(pos + 3U));
      }
      case xml::schema::SchemaType::XSGMonth: {
         if ((s.size() < 4U) or (s.substr(0, 2) != std::string_view("--"))) return false;
         int month = 0;
         if (not parse_fixed_digits_u(s.substr(2, 2), month) or (month < 1) or (month > 12)) return false;
         return check_tz(s.substr(4));
      }
      case xml::schema::SchemaType::XSGMonthDay: {
         if ((s.size() < 7U) or (s.substr(0, 2) != std::string_view("--")) or (s[4] != '-')) return false;
         int month = 0, day = 0;
         if (not parse_fixed_digits_u(s.substr(2, 2), month) or (month < 1) or (month > 12)) return false;
         if (not parse_fixed_digits_u(s.substr(5, 2), day) or (day < 1) or (day > 31)) return false;
         static constexpr int max_days[13] = {0, 31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
         if (day > max_days[month]) return false;
         return check_tz(s.substr(7));
      }
      case xml::schema::SchemaType::XSGDay: {
         if ((s.size() < 5U) or (s.substr(0, 3) != std::string_view("---"))) return false;
         int day = 0;
         if (not parse_fixed_digits_u(s.substr(3, 2), day) or (day < 1) or (day > 31)) return false;
         return check_tz(s.substr(5));
      }
      default:
         return false;
   }
}

//********************************************************************************************************************
// Parses an integer lexical string within the supplied inclusive range.

static std::optional<long long> parse_integer_lexical(std::string_view Value, long long Minimum, long long Maximum)
{
   auto trimmed = trim_view(Value);
   if (trimmed.empty()) return std::nullopt;
   if (trimmed.front() IS '+') {
      trimmed.remove_prefix(1);
      if (trimmed.empty() or (trimmed.front() IS '-')) return std::nullopt;
   }

   long long parsed_value = 0;
   auto result = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), parsed_value);
   if ((result.ec != std::errc()) or (result.ptr != trimmed.data() + trimmed.size())) return std::nullopt;

   if (parsed_value < Minimum) return std::nullopt;
   if (parsed_value > Maximum) return std::nullopt;
   return parsed_value;
}

//********************************************************************************************************************
// Parses a lookup index from lexical form, enforcing the array index constraints.

static std::optional<long long> resolve_lookup_integer(std::string_view Lexical, XPathEvaluator &Evaluator,
   const XPathNode *ContextNode, std::string_view Description)
{
   auto parsed = parse_integer_lexical(Lexical, 1, std::numeric_limits<long long>::max());
   if (parsed.has_value()) return parsed;

   auto detail = std::format("{} must be a positive integer.", Description);
   auto message = xquery::errors::array_index_out_of_bounds(detail);
   Evaluator.record_error(message, ContextNode, true);
   Evaluator.expression_unsupported = true;
   return std::nullopt;
}

//********************************************************************************************************************
// Appends a value to a sequence, decomposing node-sets into individual nodes or wrapping scalars as text nodes.

static void append_value_to_sequence(const XPathVal &Value, std::vector<SequenceEntry> &Entries,
   int &NextConstructedNodeId, std::vector<std::unique_ptr<XTag>> &ConstructedNodes)
{
   if (Value.Type IS XPVT::NodeSet) {
      const auto length = for_sequence_length(Value);
      for (size_t index = 0; index < length; ++index) {
         SequenceEntry entry;
         entry.node = index < Value.node_set.size() ? Value.node_set[index] : nullptr;
         entry.attribute = index < Value.node_set_attributes.size() ? Value.node_set_attributes[index] : nullptr;
         entry.string_value = nodeset_item_string(Value, index);
         if (index < Value.node_set_composite_values.size()) {
            entry.composite_value = Value.node_set_composite_values[index];
         }
         entry.item_type = Value.item_type(index);
         Entries.push_back(std::move(entry));
      }
      return;
   }

   std::string text = xpath_lexical_string(Value);
   kt::vector<XMLAttrib> text_attribs;
   text_attribs.emplace_back("", text);

   XTag text_node(NextConstructedNodeId--, 0, text_attribs);
   text_node.ParentID = 0;

   auto stored = std::make_unique<XTag>(std::move(text_node));
   XTag *root = stored.get();
   ConstructedNodes.push_back(std::move(stored));

   SequenceEntry entry;
   entry.node = root;
   entry.attribute = nullptr;
   entry.string_value = std::move(text);
   // Keep the original item type alongside its text representation.
   entry.composite_value = std::make_shared<XPathValue>(Value);
   entry.item_type = Value.schema_type_info;
   Entries.push_back(std::move(entry));
}

//********************************************************************************************************************
// Reuse parsed operator kinds when walking a chain, including its left-hand subexpressions.

static BinaryOperationKind binary_kind(const XPathNode *Node)
{
   if (auto kind = Node->get_cached_binary_kind()) return *kind;
   return lookup_binary_operator_kind(Node->get_value_view()).value_or(BinaryOperationKind::UNKNOWN);
}

static constexpr int64_t RANGE_ITEM_LIMIT = 100000;

//********************************************************************************************************************
// Keep the parallel sequence fields aligned across both simple for expressions and FLWOR pipelines.

void append_for_result(XPathVal &Result, const XPathVal &Value)
{
   const auto length = for_sequence_length(Value);
   if (not length) return;

   // A singleton atomic result still needs its type when used as an arithmetic operand.
   if (Result.node_set.empty() and (length IS 1)) {
      if (Value.has_schema_info()) Result.set_schema_type(Value.schema_type_info);
      else if (Value.Type != XPVT::NodeSet) {
         Result.set_schema_type(xml::schema::registry().find_descriptor(Value.get_schema_type()));
      }
   }
   else if (Result.has_schema_info()) Result.set_schema_type(nullptr);

   for (size_t i = 0; i < length; ++i) {
      Result.node_set.push_back(i < Value.node_set.size() ? Value.node_set[i] : nullptr);
      auto attribute = i < Value.node_set_attributes.size() ? Value.node_set_attributes[i] : nullptr;
      Result.node_set_attributes.push_back(attribute);

      std::shared_ptr<XPathValue> composite;
      if (Value.Type != XPVT::NodeSet) composite = std::make_shared<XPathValue>(Value);
      else if (i < Value.node_set_composite_values.size()) composite = Value.node_set_composite_values[i];

      const bool function_item = composite and ((composite->Type IS XPVT::Map) or (composite->Type IS XPVT::Array));
      if (composite) {
         Result.node_set_composite_values.resize(Result.node_set.size());
         Result.node_set_composite_values.back() = std::move(composite);
      }
      Result.set_item_type(Result.node_set.size() - 1, Value.item_type(i));
      if (function_item) Result.node_set_string_values.emplace_back();
      else if (Value.Type IS XPVT::NodeSet) Result.node_set_string_values.push_back(nodeset_item_string(Value, i));
      else Result.node_set_string_values.push_back(xpath_lexical_string(Value));
   }
}

//********************************************************************************************************************
// Return a single map or array in its native form so it can be passed directly to map:* and array:* functions.

XPathVal finish_for_result(XPathVal Result)
{
   auto &composites = Result.node_set_composite_values;
   if (not composites.empty()) {
      if (Result.node_set.size() IS 1) {
         const auto &item = *composites.front();
         if ((item.Type IS XPVT::Map) or (item.Type IS XPVT::Array)) return XPathVal(item);
      }
      composites.resize(Result.node_set.size());
   }
   if (not Result.node_set.empty()) Result.node_set_string_override = Result.node_set_string_values.front();
   return Result;
}

//********************************************************************************************************************
// Recursively evaluates nested for-loop bindings, iterating through sequence items and accumulating results.

static bool evaluate_for_bindings_recursive(XPathEvaluator &Self, XPathContext &Context,
   const std::vector<ForBindingDefinition> &Bindings, size_t BindingIndex,
   const XPathNode *ReturnNode, uint32_t CurrentPrefix, XPathVal &Result, bool &ExpressionUnsupported)
{
   if (BindingIndex >= Bindings.size()) {
      auto iteration_value = Self.evaluate_expression(ReturnNode, CurrentPrefix);
      if (ExpressionUnsupported) return false;
      append_for_result(Result, iteration_value);
      return true;
   }

   const auto &binding = Bindings[BindingIndex];
   if (not binding.sequence) {
      ExpressionUnsupported = true;
      return false;
   }

   const std::string variable_name = binding.name;

   auto sequence_value = Self.evaluate_expression(binding.sequence, CurrentPrefix);
   if (ExpressionUnsupported) return false;

   auto sequence_size = for_sequence_length(sequence_value);
   if (not Self.charge_sandbox_steps(sequence_size)) return false;

   for (size_t index = 0; index < sequence_size; ++index) {
      auto bound_value = for_sequence_item(sequence_value, index);
      VariableBindingGuard iteration_guard(Context, variable_name, std::move(bound_value));

      std::optional<VariableBindingGuard> position_guard;
      if (not binding.positional_name.empty()) {
         position_guard.emplace(Context, binding.positional_name, integer_result(double(index + 1)));
      }

      bool iteration_ok = evaluate_for_bindings_recursive(Self, Context, Bindings, BindingIndex + 1,
         ReturnNode, CurrentPrefix, Result, ExpressionUnsupported);

      if (not iteration_ok) return false;
      if (ExpressionUnsupported) return false;
   }

   return true;
}

//********************************************************************************************************************
// Recursively evaluates nested quantified expression bindings for 'some' and 'every' expressions.

static bool evaluate_quantified_binding_recursive(XPathEvaluator &Self, const XPathNode &Expression,
   size_t BindingIndex, bool IsSome, uint32_t CurrentPrefix)
{
   auto binding = Expression.get_child(BindingIndex);
   if (BindingIndex + 1 IS Expression.child_count()) {
      auto condition = Self.evaluate_expression(binding, CurrentPrefix);
      if (Self.expression_unsupported) return false;
      return effective_boolean_value(condition, Self.context);
   }

   auto sequence = Self.evaluate_expression(binding->get_child(0), CurrentPrefix);
   if (Self.expression_unsupported) return false;

   size_t count = for_sequence_length(sequence);
   for (size_t index = 0; index < count; ++index) {
      auto item = for_sequence_item(sequence, index);
      if (binding->binding_type and
          not Self.matches_sequence_type(item, *binding->binding_type, binding).value_or(false)) {
         Self.record_error("XPTY0004: Quantified binding does not match its declared type", binding, true);
         return false;
      }

      VariableBindingGuard guard(Self.context, binding->value, std::move(item));
      bool result = evaluate_quantified_binding_recursive(Self, Expression, BindingIndex + 1, IsSome, CurrentPrefix);
      if (Self.expression_unsupported) return false;
      if (result IS IsSome) return result;
   }

   return not IsSome;
}

//********************************************************************************************************************
// Resolves a variable reference by consulting the dynamic context, document bindings, and finally the prolog.

ERR XPathEvaluator::resolve_variable_value(std::string_view QName, uint32_t CurrentPrefix,
   XPathVal &OutValue, const XPathNode *ReferenceNode)
{
   std::string name(QName);

   if (context.variables) {
      auto local_variable = context.variables->find(name);
      if (local_variable != context.variables->end()) {
         OutValue = local_variable->second;
         return ERR::Okay;
      }
   }

   if (auto var = query->Variables.find(name); var != query->Variables.end()) {
      OutValue = XPathVal(var->second);
      OutValue.host_parameter = true;
      OutValue.set_schema_type(xml::schema::registry().find_descriptor(xml::schema::SchemaType::XSUntypedAtomic));
      if (context.prolog) {
         auto variable = context.prolog->find_variable(name);
         if (variable and variable->is_external and variable->declared_type and
             not convert_function_value(*this, OutValue, *variable->declared_type, ReferenceNode)) {
            return ERR::InvalidType;
         }
      }
      return ERR::Okay;
   }

   auto prolog = context.prolog;
   if (not prolog) {
      return resolve_variable_callback(*this, QName, OutValue, ReferenceNode);
   }

   const XQueryVariable *variable = prolog->find_variable(QName);
   std::shared_ptr<XQueryProlog> owner_prolog = prolog;
   auto active_module_cache = context.module_cache;
   std::string_view imported_local_name;

   if (not variable) {
      uint32_t namespace_hash = 0;

      if (auto expanded = split_expanded_name(name)) {
         if (not expanded->uri.empty()) namespace_hash = kt::strhash(expanded->uri);
         imported_local_name = expanded->lexical;
      }

      if (not namespace_hash) {
         auto separator = name.find(':');
         if (separator != std::string::npos) {
            imported_local_name = std::string_view(name).substr(separator + 1);
            namespace_hash = prolog->resolve_prefix(std::string_view(name).substr(0, separator), context.xml);
         }
      }

      if (auto import = prolog->find_import(namespace_hash)) {
         auto module_cache = context.module_cache;
         if (not module_cache) {
            record_error("Module variable '" + name + "' requires a module cache.", ReferenceNode, true);
            return ERR::Syntax;
         }

         for (const auto &library : module_cache->libraries_for(*import)) {
            variable = library->exported_variable(imported_local_name);
            if (variable) {
               owner_prolog = library;
               break;
            }
         }
         if (not variable) {
            record_error(std::format("XPST0008: Module '{}' does not declare ${}.",
               import->target_namespace, name), ReferenceNode, true);
            return ERR::Syntax;
         }
      }

      if (not variable) {
         return resolve_variable_callback(*this, QName, OutValue, ReferenceNode);
      }
   }

   // A lazy global belongs to the module, outside any try target that happens to read it first.
   auto caller_target = std::exchange(error_target, nullptr);
   auto restore_target = kt::Defer([&] { error_target = caller_target; });

   // A host can supply typed parameters in its shared prolog. Resolve the initialiser in that scope and
   // check the local external declaration's type without changing the cached value of the shared variable.
   const XQueryVariable *external = nullptr;
   if (variable->shared_parameter and variable->shared_parameter->initializer and
       ((eval_flags & XEF::PROLOG_PARAMETERS) != XEF::NIL) and query->SharedProlog and
       (owner_prolog->parent_prolog IS query->SharedProlog) and owner_prolog->variables.contains(name)) {
      external = variable;
      variable = external->shared_parameter;
      owner_prolog = query->SharedProlog;
   }

   auto bind_value = [&](const XPathVal &Value) {
      OutValue = Value;
      if (external and external->declared_type and
          not convert_function_value(*this, OutValue, *external->declared_type, ReferenceNode)) {
         return ERR::InvalidType;
      }
      return ERR::Okay;
   };

   // Aliases resolve to the same declaration. Private globals in sibling libraries may have identical QNames.
   auto cached_value = prolog_variable_cache.find(variable);
   if (cached_value != prolog_variable_cache.end()) return bind_value(cached_value->second);

   if (variable->is_external and not variable->initializer) {
      auto message = std::format("XPDY0002: No value was supplied for external variable ${}.", name);
      record_error(message, ReferenceNode, true);
      return ERR::Syntax;
   }

   if (not variable->initializer) {
      std::string message = "Variable '" + name + "' is missing an initialiser.";
      record_error(message, ReferenceNode, true);
      return ERR::Syntax;
   }

   if (variables_in_evaluation.contains(variable)) {
      std::string message = "XQDY0054: Variable '" + name + "' has a circular dependency.";
      record_error(message, ReferenceNode, true);
      return ERR::Syntax;
   }

   auto previous_prolog = context.prolog;
   auto previous_cache = context.module_cache;

   bool switched_context = false;
   if (owner_prolog and (owner_prolog.get() != previous_prolog.get())) {
      context.prolog = owner_prolog;
      if (active_module_cache) context.module_cache = active_module_cache;
      switched_context = true;
   }

   variables_in_evaluation.insert(variable);
   // A global initialiser cannot see local bindings from its first use.
   auto caller_language = std::exchange(language, variable->language);
   auto restore_language = kt::Defer([&] { language = caller_language; });
   decltype(variable_storage) locals;
   auto caller = std::exchange(context.variables, &locals);
   auto caller_scope = std::exchange(constructor_scope, nullptr);
   XPathVal computed_value;
   {
      // Lazy initialisation uses the query's initial focus, even when first referenced inside a predicate or function.
      size_t position = (initial_focus and not resolving_context) ? 1 : 0;
      ContextGuard focus(*this, position ? initial_context_node : nullptr, position, position, initial_attribute);
      if (position and initial_atomic) context.atomic_item = &*initial_atomic;
      computed_value = evaluate_expression(variable->initializer.get(), CurrentPrefix);
   }
   constructor_scope = caller_scope;
   context.variables = caller;
   variables_in_evaluation.erase(variable);

   if (switched_context) {
      context.prolog = previous_prolog;
      context.module_cache = previous_cache;
   }

   if (expression_unsupported) {
      std::string message = "Failed to evaluate initialiser for variable '" + name + "'.";
      record_error(message, ReferenceNode);
      return ERR::Syntax;
   }

   if (variable->declared_type and
       not convert_function_value(*this, computed_value, *variable->declared_type, ReferenceNode)) {
      return ERR::InvalidType;
   }

   // The first use can be inside a constructor that discards its temporary nodes, so keep those in the cached value.
   retained_constructed_nodes = constructed_nodes.size();

   return bind_value(prolog_variable_cache.emplace(variable, std::move(computed_value)).first->second);
}

//********************************************************************************************************************
// Map unannotated XPath values to their XQuery types before checking declarations.

static xml::schema::SchemaType declared_value_type(const XPathVal &Value)
{
   using Type = xml::schema::SchemaType;
   auto type = Value.get_schema_type();
   if (type IS Type::XPathNumber) return Value.is_integer ? Type::XSInteger : Type::XSDouble;
   if (type IS Type::XPathBoolean) return Type::XSBoolean;
   if (type IS Type::XPathString) return Type::XSString;
   return type;
}

//********************************************************************************************************************
// Apply the same dynamic type check to scalar results and atomic items stored in a sequence.

static bool matches_atomic_type(const XPathVal &Value, const xml::schema::SchemaTypeDescriptor &Target,
   const xml::schema::TypeChecker &Checker, bool IsBinding)
{
   if ((Value.Type IS XPVT::Array) or (Value.Type IS XPVT::Map)) return false;
   auto target_schema = Target.schema_type;
   if (target_schema IS xml::schema::SchemaType::XSAnyAtomicType) return true;
   if (IsBinding) {
      // Binding declarations require a subtype match without casts or numeric promotion.
      auto type = xml::schema::registry().find_descriptor(declared_value_type(Value));
      return type and type->is_derived_from(target_schema);
   }
   auto value_schema = Value.get_schema_type();
   if (value_schema IS xml::schema::SchemaType::XPathString) value_schema = xml::schema::SchemaType::XSString;
   auto value_descriptor = xml::schema::registry().find_descriptor(value_schema);

   auto is_boolean_schema = [](xml::schema::SchemaType Type) noexcept {
      return (Type IS xml::schema::SchemaType::XPathBoolean) or (Type IS xml::schema::SchemaType::XSBoolean);
   };

   if (xml::schema::is_numeric(target_schema)) {
      if (not xml::schema::is_numeric(value_schema)) return false;
      // A whole-valued decimal or float is still distinct from an integer in a typeswitch.
      if (value_descriptor and (value_schema != xml::schema::SchemaType::XPathNumber)) {
         return value_descriptor->is_derived_from(target_schema);
      }
   }
   else if (is_boolean_schema(target_schema)) {
      if (not is_boolean_schema(value_schema)) return false;
   }
   else if (xml::schema::is_string_like(target_schema)) {
      // Preserve the XML data() compatibility rule outside declared bindings.
      if ((target_schema IS xml::schema::SchemaType::XSString) and
          (value_schema IS xml::schema::SchemaType::XSUntypedAtomic)) return true;
      return value_descriptor and value_descriptor->is_derived_from(target_schema);
   }
   else if (value_descriptor) {
      if (not value_descriptor->is_derived_from(target_schema) and not Target.is_derived_from(value_schema)) {
         return false;
      }
   }

   return Checker.validate_value(Value, Target);
}

//********************************************************************************************************************
std::optional<bool> XPathEvaluator::matches_sequence_type(const XPathVal &Value, const SequenceTypeInfo &SequenceInfo,
   const XPathNode *ContextNode)
{
   size_t item_count = for_sequence_length(Value);

   if (SequenceInfo.kind IS SequenceItemKind::EmptySequence) return item_count IS 0;

   if ((item_count IS 0) and (not SequenceInfo.allows_empty())) return false;
   if ((item_count > 1) and (not SequenceInfo.allows_multiple())) return false;
   if ((SequenceInfo.occurrence IS SequenceCardinality::ExactlyOne) and (item_count != 1)) return false;

   if (item_count IS 0) return true;

   if (SequenceInfo.kind IS SequenceItemKind::Item) return true;

   if (SequenceInfo.kind IS SequenceItemKind::Map) {
      auto map_match = map_sequence_matches_type(Value, SequenceInfo, *this, ContextNode);
      if (!map_match.has_value()) return std::nullopt;
      return *map_match;
   }

   if (SequenceInfo.kind IS SequenceItemKind::Array) {
      auto array_match = array_sequence_matches_type(Value, SequenceInfo, *this, ContextNode);
      if (!array_match.has_value()) return std::nullopt;
      return *array_match;
   }

   if (SequenceInfo.kind IS SequenceItemKind::Function) {
      return function_sequence_matches_type(Value);
   }

   bool pi = SequenceInfo.kind IS SequenceItemKind::ProcessingInstruction;
   if (pi or (SequenceInfo.kind IS SequenceItemKind::Node) or (SequenceInfo.kind IS SequenceItemKind::Element) or
       (SequenceInfo.kind IS SequenceItemKind::Attribute) or (SequenceInfo.kind IS SequenceItemKind::Text)) {
      XPathNode test(pi ? XQueryNodeType::PROCESSING_INSTRUCTION_TEST : XQueryNodeType::NODE_TYPE_TEST,
         SequenceInfo.kind IS SequenceItemKind::Text ? "text" : SequenceInfo.type_name);
      for (size_t i = 0; i < item_count; ++i) {
         if (not is_node_item(Value, i)) return false;
         if (not pi and test.value.empty()) continue;
         auto attribute = i < Value.node_set_attributes.size() ? Value.node_set_attributes[i] : nullptr;
         if (not match_node_test(&test, AxisType::SELF, Value.node_set[i], attribute)) return false;
      }
      return true;
   }

   auto &registry = xml::schema::registry();
   auto target_descriptor = registry.find_descriptor(SequenceInfo.type_name);
   if (!target_descriptor) {
      auto message = std::format("XPST0052: Sequence type '{}' is not defined.", SequenceInfo.type_name);
      record_error(message, ContextNode, true);
      return std::nullopt;
   }

   xml::schema::TypeChecker checker(registry);
   bool binding = ContextNode and ContextNode->binding_type;

   if (Value.Type IS XPVT::NodeSet) {
      for (size_t index = 0; index < item_count; ++index) {
         if ((index < Value.node_set_composite_values.size()) and Value.node_set_composite_values[index]) {
            auto item = atomise_sequence_item(Value, index);
            if (not matches_atomic_type(item, *target_descriptor, checker, binding)) return false;
            continue;
         }

         if (is_node_item(Value, index)) return false;

         std::string lexical = nodeset_item_string(Value, index);
         XPathVal item_value(lexical);
         if (binding) {
            if (not matches_atomic_type(item_value, *target_descriptor, checker, true)) return false;
         }
         else if (not checker.validate_value(item_value, *target_descriptor)) return false;
      }
      return true;
   }

   return matches_atomic_type(Value, *target_descriptor, checker, binding);
}

//********************************************************************************************************************
// Evaluates an EMPTY_SEQUENCE node and returns the computed value.
//
// The EMPTY_SEQUENCE node represents the literal empty sequence `()` defined by the XQuery grammar.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::EMPTY_SEQUENCE.
//
// **Behaviour**:
// - Produces an empty node-set value that models the absence of items.
// - Leaves `expression_unsupported` untouched because the node is always valid.
//
// **Returns**:
// - On success: XPathVal containing an empty node-set.
// - On failure: Empty XPathVal with `expression_unsupported` set (not expected for this node).
//
// **Examples**:
// - `()` → empty sequence.
//
// **Related**:
// - XQuery spec section 3.3.1.
// - Called from: evaluate_expression().
// - May recursively call: n/a.

XPathVal XPathEvaluator::handle_empty_sequence(const XPathNode *Node, uint32_t CurrentPrefix)
{
   (void)Node;
   (void)CurrentPrefix;
   return XPathVal(kt::vector<XTag *>{});
}

//********************************************************************************************************************
// Evaluates a NUMBER node and returns the computed value.
//
// Integer literals are checked before conversion to the public double. A decimal point selects
// xs:decimal and an exponent selects xs:double. Out-of-range integers report FOAR0002.
//
// **Related**:
// - XQuery spec section 3.1.7.
// - Called from: evaluate_expression().
// - May recursively call: n/a.

XPathVal XPathEvaluator::handle_number(const XPathNode *Node, uint32_t CurrentPrefix)
{
   (void)CurrentPrefix;
   auto literal = Node->get_value_view();
   if (literal.find_first_of(".eE") IS literal.npos) {
      auto magnitude = parse_integer_magnitude(literal);
      if (magnitude) return integer_result(XPathInteger(*magnitude));
      record_error("FOAR0002: Integer literal exceeds the supported magnitude.", Node, true);
      return XPathVal();
   }

   char *end_ptr = nullptr;
   double value = std::strtod(literal.data(), &end_ptr);
   if (end_ptr and (*end_ptr IS '\0')) {
      using Type = xml::schema::SchemaType;
      auto type = literal.find_first_of("eE") IS literal.npos ? Type::XSDecimal : Type::XSDouble;
      XPathVal result(value);
      // Keep the decimal magnitude for rounding. Unary signs are carried by NumberValue.
      if (type IS Type::XSDecimal) result.StringValue = literal;
      result.set_schema_type(xml::schema::registry().find_descriptor(type));
      return result;
   }
   return XPathVal(std::numeric_limits<double>::quiet_NaN());
}

//********************************************************************************************************************
// Evaluates a LITERAL node and returns the computed value.
//
// Literal nodes represent xs:string values written directly in the query using quotes.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::LITERAL.
//
// **Behaviour**:
// - Copies the stored lexical value into a result string.
// - Preserves existing whitespace and escapes supplied by the parser.
//
// **Returns**:
// - On success: XPathVal containing the literal string value.
// - On failure: Empty XPathVal with `expression_unsupported` set (not expected for this node).
//
// **Examples**:
// - `'books'` → "books".
//
// **Related**:
// - XQuery spec section 3.1.1.
// - Called from: evaluate_expression().
// - May recursively call: n/a.

XPathVal XPathEvaluator::handle_literal(const XPathNode *Node, uint32_t CurrentPrefix)
{
   (void)CurrentPrefix;
   return XPathVal(std::string(Node->get_value_view()));
}

//********************************************************************************************************************
// Evaluates a map constructor node by materialising each key/value pair into runtime storage.

XPathVal XPathEvaluator::handle_map_constructor(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (!Node) {
      expression_unsupported = true;
      return XPathVal();
   }

   auto storage = std::make_shared<XPathMapStorage>();
   storage->entries.reserve(Node->map_entry_count());

   for (size_t index = 0; index < Node->map_entry_count(); ++index) {
      const auto *entry = Node->get_map_entry(index);
      if (!entry or !entry->key_expression or !entry->value_expression) {
         expression_unsupported = true;
         return XPathVal();
      }

      auto key_value = evaluate_expression(entry->key_expression.get(), CurrentPrefix);
      if (expression_unsupported) return XPathVal();

      auto atomised_key = atomize_singleton(*this, key_value, entry->key_expression.get(), "Map constructor key");
      if (!atomised_key.has_value()) return XPathVal();

      auto value_result = evaluate_expression(entry->value_expression.get(), CurrentPrefix);
      if (expression_unsupported) return XPathVal();
      put_map_entry(*storage, *atomised_key, value_result);
   }

   XPathVal result;
   result.Type = XPVT::Map;
   result.map_storage = std::move(storage);
   return result;
}

//********************************************************************************************************************
// Evaluates an array constructor node and materialises each member expression.

XPathVal XPathEvaluator::handle_array_constructor(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (!Node) {
      expression_unsupported = true;
      return XPathVal();
   }

   auto storage = std::make_shared<XPathArrayStorage>();
   storage->members.reserve(Node->array_member_count());

   for (size_t index = 0; index < Node->array_member_count(); ++index) {
      auto *member = Node->get_array_member(index);
      if (!member) {
         expression_unsupported = true;
         return XPathVal();
      }

      auto member_value = evaluate_expression(member, CurrentPrefix);
      if (expression_unsupported) return XPathVal();

      XPathValueSequence stored;
      store_value_in_sequence(member_value, stored);
      storage->members.push_back(std::move(stored));
   }

   XPathVal result;
   result.Type = XPVT::Array;
   result.array_storage = std::move(storage);
   return result;
}

//********************************************************************************************************************
// XQuery Functions and Operators section 19.1.  Check the source type before parsing its lexical form.
// In particular, xs:anyURI uses string storage but does not permit the conversions available to xs:string.

static bool supports_atomic_cast(xml::schema::SchemaType Source, xml::schema::SchemaType Target)
{
   using Type = xml::schema::SchemaType;

   auto is_text = [](Type Value) {
      return xml::schema::is_string_like(Value) and (Value != Type::XSAnyURI);
   };
   auto is_number_or_boolean = [](Type Value) {
      return xml::schema::is_numeric(Value) or (Value IS Type::XPathBoolean) or (Value IS Type::XSBoolean);
   };

   if ((Source IS Target) or is_text(Source) or is_text(Target)) return true;
   if (is_number_or_boolean(Source)) return is_number_or_boolean(Target);
   if (xml::schema::is_duration(Source)) return xml::schema::is_duration(Target);
   if (Source IS Type::XSDateTime) return xml::schema::is_date_or_time(Target);
   if (Source IS Type::XSDate) return xml::schema::is_date_or_time(Target) and (Target != Type::XSTime);
   if ((Source IS Type::XSHexBinary) or (Source IS Type::XSBase64Binary)) {
      return (Target IS Type::XSHexBinary) or (Target IS Type::XSBase64Binary);
   }
   return false;
}

//********************************************************************************************************************
// Extract the requested calendar fields from a validated date, retaining its timezone and signed year.

static std::string project_date(std::string_view Date, xml::schema::SchemaType Target)
{
   using Type = xml::schema::SchemaType;
   auto year_end = Date.find('-', 1);
   if ((year_end IS std::string_view::npos) or (Date.size() < year_end + 6)) return {};

   auto zone = Date.substr(year_end + 6);
   switch (Target) {
      case Type::XSDateTime:   return std::format("{}T00:00:00{}", Date.substr(0, year_end + 6), zone);
      case Type::XSGYearMonth: return std::format("{}{}", Date.substr(0, year_end + 3), zone);
      case Type::XSGYear:      return std::format("{}{}", Date.substr(0, year_end), zone);
      case Type::XSGMonthDay:  return std::format("-{}", Date.substr(year_end));
      case Type::XSGDay:       return std::format("--{}", Date.substr(year_end + 3));
      case Type::XSGMonth:     return std::format("-{}{}", Date.substr(year_end, 3), zone);
      default:                 return {};
   }
}

//********************************************************************************************************************
// Project only after validation, retaining both components for xs:duration.

static std::string project_duration(const DurationComponents &Parts, xml::schema::SchemaType Target)
{
   using Type = xml::schema::SchemaType;
   auto months = Parts.total_months();
   if (Target IS Type::XSYearMonthDuration) return format_duration(Parts.negative, months, 0, {}, true);
   if (Target IS Type::XSDayTimeDuration) months = 0;
   return format_duration(Parts.negative, months, Parts.total_seconds(), Parts.fraction, false);
}

//********************************************************************************************************************
// Convert the bytes represented by a binary value, without treating one encoding as the lexical form of the other.

static std::optional<std::string> convert_binary(std::string_view Value, bool ToHex)
{
   if (Value.empty()) return std::string();
   if (ToHex) {
      kt::BASE64DECODE state;
      std::vector<int8_t> bytes(Value.size());
      int64_t count = 0;
      if (kt::Base64Decode(&state, Value, bytes, &count) != ERR::Okay) return std::nullopt;
      std::string result;
      result.reserve(count * 2);
      constexpr std::string_view digits = "0123456789ABCDEF";
      for (int64_t i = 0; i < count; ++i) {
         result.push_back(digits[uint8_t(bytes[i]) >> 4]);
         result.push_back(digits[uint8_t(bytes[i]) & 15]);
      }
      return result;
   }

   if (Value.size() % 2) return std::nullopt;
   std::string bytes;
   bytes.reserve(Value.size() / 2);
   for (size_t i = 0; i + 1 < Value.size(); i += 2) {
      unsigned byte;
      auto start = Value.data() + i;
      auto parsed = std::from_chars(start, start + 2, byte, 16);
      if ((parsed.ec != std::errc()) or (parsed.ptr != start + 2)) return std::nullopt;
      bytes.push_back(char(byte));
   }

   kt::BASE64ENCODE state;
   std::string result(bytes.size() * 2 + 6, '\0');
   auto count = kt::Base64Encode(&state, bytes, result);
   if (count <= 0) return std::nullopt;
   auto tail = kt::Base64Encode(&state, {}, std::span<char>(result).subspan(count));
   if (tail < 2) return std::nullopt;
   result.resize(count + tail - 2); // The encoder terminates the final line with a newline and a null byte.
   std::erase(result, '\n');
   return result;
}

//********************************************************************************************************************
// Project a dateTime onto its date or time component while retaining the timezone.

static std::optional<XPathVal> cast_calendar_value(std::string_view Source, XPVT From, xml::schema::SchemaType To)
{
   using Type = xml::schema::SchemaType;
   if (To IS Type::XSDate) {
      auto date = From IS XPVT::DateTime ? extract_date_from_datetime(Source) : canonicalise_xs_date(Source);
      if (date) return XPathVal(XPVT::Date, std::move(*date));
   }
   else if (To IS Type::XSTime) {
      auto time = From IS XPVT::DateTime ? extract_time_from_datetime(Source) : canonicalise_xs_time(Source);
      if (time) return XPathVal(XPVT::Time, std::move(*time));
   }
   else if (auto value = canonicalise_xs_datetime(Source)) return XPathVal(XPVT::DateTime, std::move(*value));
   return std::nullopt;
}

//********************************************************************************************************************
// Share atomisation, type checks and lexical validation between constructors, cast and castable.  Return a diagnostic
// to the caller so a failed conversion in a castable expression cannot set the evaluator's error state.

static std::optional<XPathVal> cast_atomic_value(const XPathVal &Operand,
   const std::shared_ptr<xml::schema::SchemaTypeDescriptor> &TargetDescriptor, const XPathContext &Context,
   bool AllowsEmpty, std::string &Error)
{
   using Type = xml::schema::SchemaType;

   XPathVal atomised;
   if (Operand.Type IS XPVT::NodeSet) {
      size_t count = for_sequence_length(Operand);
      if ((count IS 0) and AllowsEmpty) return XPathVal(NODES{});
      if (count != 1) {
         Error = std::format("XPTY0004: Cast to '{}' requires one item, received {}.",
            TargetDescriptor->type_name, count);
         return std::nullopt;
      }
      atomised = atomise_sequence_item(Operand, 0);
   }
   else atomised = Operand;

   auto source_type = atomised.get_schema_type();
   auto target_type = TargetDescriptor->schema_type;

   if (not supports_atomic_cast(source_type, target_type)) {
      auto source = xml::schema::registry().find_descriptor(source_type);
      Error = std::format("XPTY0004: Cannot cast '{}' to '{}'.", source ? source->type_name : "item()",
         TargetDescriptor->type_name);
      return std::nullopt;
   }

   if (xml::schema::is_numeric(target_type)) {
      if (atomised.Type IS XPVT::Boolean) atomised = XPathVal(atomised.to_number());
      if ((atomised.Type IS XPVT::Number) and (target_type != Type::XSFloat) and (target_type != Type::XSDouble) and
          (target_type != Type::XPathNumber) and (not std::isfinite(atomised.NumberValue))) {
         Error = std::format("FOCA0002: Cannot cast a non-finite number to '{}'.", TargetDescriptor->type_name);
         return std::nullopt;
      }
   }

   auto invalid_lexical = [&](std::string_view Lexical) -> std::optional<XPathVal> {
      Error = std::format("FORG0001: Value '{}' is not valid for '{}'.", Lexical, TargetDescriptor->type_name);
      return std::nullopt;
   };

   auto assign_schema = [&](XPathVal Value) {
      Value.set_schema_type(TargetDescriptor);
      return Value;
   };

   std::string lexical_string = xpath_lexical_string(atomised);
   if ((source_type IS Type::XSDate) and (target_type IS Type::XSDateTime)) {
      lexical_string = project_date(lexical_string, target_type);
   }
   if (((source_type IS Type::XSHexBinary) and (target_type IS Type::XSBase64Binary)) or
       ((source_type IS Type::XSBase64Binary) and (target_type IS Type::XSHexBinary))) {
      auto converted = convert_binary(lexical_string, target_type IS Type::XSHexBinary);
      if (not converted) return invalid_lexical(lexical_string);
      return assign_schema(XPathVal(std::move(*converted)));
   }
   std::string_view lexical_view = trim_view(lexical_string);

   // Separate magnitude limits express the asymmetric bounds of signed types without signed overflow.
   auto integer_with_range = [&](uint64_t NegativeLimit, uint64_t Maximum) -> std::optional<XPathVal> {
      std::optional<XPathInteger> number;
      if ((atomised.Type IS XPVT::Number) and (source_type != Type::XSDecimal)) {
         atomised.NumberValue = std::trunc(atomised.NumberValue);
         number = exact_integer(atomised);
      }
      else {
         auto digits = lexical_view;
         if (source_type IS Type::XSDecimal) digits = digits.substr(0, digits.find('.'));
         bool negative = digits.starts_with('-');
         if (negative or digits.starts_with('+')) digits.remove_prefix(1);
         if (digits.empty() or (digits.find_first_not_of("0123456789") != digits.npos)) {
            return invalid_lexical(lexical_view);
         }
         if (auto magnitude = parse_integer_magnitude(digits)) {
            number = XPathInteger(*magnitude, negative);
         }
      }

      if (not number) {
         if (target_type != Type::XSInteger) return invalid_lexical(lexical_view);
         Error = "FOCA0003: Value exceeds the supported integer magnitude.";
         return std::nullopt;
      }
      if (number->magnitude > (number->negative ? NegativeLimit : Maximum)) return invalid_lexical(lexical_view);
      if (not number->magnitude and ((target_type IS Type::XSNegativeInteger) or
          (target_type IS Type::XSPositiveInteger))) return invalid_lexical(lexical_view);
      return assign_schema(integer_result(*number));
   };

   switch (target_type) {
      case xml::schema::SchemaType::XPathString:
      case xml::schema::SchemaType::XSString:
      case xml::schema::SchemaType::XSUntypedAtomic:
         return assign_schema(XPathVal(lexical_string));

      case xml::schema::SchemaType::XSAnyURI:
         return assign_schema(XPathVal(collapse_xs_token(lexical_string)));

      case xml::schema::SchemaType::XSNormalizedString:
         return assign_schema(XPathVal(normalise_xs_string(lexical_string)));

      case xml::schema::SchemaType::XSToken:
         return assign_schema(XPathVal(collapse_xs_token(lexical_string)));

      case xml::schema::SchemaType::XSNMTOKEN:
      case xml::schema::SchemaType::XSName: {
         auto remaining = lexical_view;
         auto name = read_xml_name(remaining, target_type IS Type::XSNMTOKEN);
         if (name.empty() or not remaining.empty()) return invalid_lexical(lexical_view);
         return assign_schema(XPathVal(std::string(name)));
      }

      case xml::schema::SchemaType::XSLanguage:
         if (not is_valid_xs_language(lexical_view)) return invalid_lexical(lexical_view);
         return assign_schema(XPathVal(std::string(lexical_view)));

      case xml::schema::SchemaType::XSNCName:
      case xml::schema::SchemaType::XSID:
      case xml::schema::SchemaType::XSIDREF:
      case xml::schema::SchemaType::XSENTITY: {
         std::string collapsed = collapse_xs_token(lexical_string);
         if (not is_valid_ncname(collapsed)) return invalid_lexical(lexical_view);
         return assign_schema(XPathVal(std::move(collapsed)));
      }

      case xml::schema::SchemaType::XSHexBinary: {
         std::string canonical;
         if (not is_valid_hex_binary(lexical_view, canonical)) return invalid_lexical(lexical_view);
         return assign_schema(XPathVal(std::move(canonical)));
      }

      case xml::schema::SchemaType::XSBase64Binary: {
         std::string canonical;
         if (not is_valid_base64_binary(lexical_view, canonical)) return invalid_lexical(lexical_view);
         return assign_schema(XPathVal(std::move(canonical)));
      }

      case xml::schema::SchemaType::XPathBoolean:
      case xml::schema::SchemaType::XSBoolean: {
         if (atomised.Type IS XPVT::Number) return assign_schema(XPathVal(atomised.to_boolean()));
         auto parsed = parse_schema_boolean(lexical_view);
         if (not parsed.has_value()) return invalid_lexical(lexical_view);
         return assign_schema(XPathVal(*parsed));
      }

      case xml::schema::SchemaType::XSDecimal: {
         if (atomised.Type IS XPVT::Number) return assign_schema(atomised);
         if (lexical_view.find_first_of("eE") != std::string_view::npos) return invalid_lexical(lexical_view);
         auto parsed = parse_ieee_lexical_double(lexical_view);
         if (not parsed.has_value() or not std::isfinite(*parsed)) return invalid_lexical(lexical_view);
         XPathVal decimal(*parsed);
         if (lexical_view.starts_with('-') or lexical_view.starts_with('+')) lexical_view.remove_prefix(1);
         decimal.StringValue = lexical_view;
         return assign_schema(std::move(decimal));
      }

      case xml::schema::SchemaType::XPathNumber:
      case xml::schema::SchemaType::XSFloat:
      case xml::schema::SchemaType::XSDouble: {
         if (atomised.Type IS XPVT::Number) {
            auto value = atomised.NumberValue;
            if ((value IS 0) and atomised.schema_type_info and
                atomised.schema_type_info->is_derived_from(Type::XSDecimal)) value = 0;
            return assign_schema(XPathVal(value));
         }
         auto parsed = parse_ieee_lexical_double(lexical_view);
         if (not parsed.has_value()) return invalid_lexical(lexical_view);
         return assign_schema(XPathVal(*parsed));
      }

      case Type::XSInteger:            return integer_with_range(UINT64_MAX, UINT64_MAX);
      case Type::XSLong:               return integer_with_range(uint64_t(1) << 63, INT64_MAX);
      case Type::XSNonPositiveInteger:
      case Type::XSNegativeInteger:    return integer_with_range(UINT64_MAX, 0);
      case Type::XSNonNegativeInteger:
      case Type::XSPositiveInteger:
      case Type::XSUnsignedLong:       return integer_with_range(0, UINT64_MAX);
      case Type::XSUnsignedInt:        return integer_with_range(0, UINT32_MAX);
      case Type::XSUnsignedShort:      return integer_with_range(0, UINT16_MAX);
      case Type::XSUnsignedByte:       return integer_with_range(0, UINT8_MAX);
      case Type::XSInt:                return integer_with_range(uint64_t(1) << 31, INT32_MAX);
      case Type::XSShort:              return integer_with_range(32768, INT16_MAX);
      case Type::XSByte:               return integer_with_range(128, INT8_MAX);

      case Type::XSDate:
      case Type::XSTime:
      case Type::XSDateTime: {
         auto source = lexical_view;
         if ((atomised.Type IS XPVT::DateTime) and not atomised.StringValue.empty()) source = atomised.StringValue;
         auto value = cast_calendar_value(source, atomised.Type, target_type);
         if (not value) return invalid_lexical(source);
         return assign_schema(std::move(*value));
      }

      case xml::schema::SchemaType::XSDuration:
      case xml::schema::SchemaType::XSYearMonthDuration:
      case xml::schema::SchemaType::XSDayTimeDuration: {
         DurationComponents components;
         if (not parse_xs_duration(lexical_view, components)) return invalid_lexical(lexical_view);

         bool year_month = target_type IS Type::XSYearMonthDuration;
         if ((target_type != Type::XSDuration) and not xml::schema::is_duration(source_type)) {
            bool has_months = components.has_year or components.has_month;
            bool has_days = components.has_day or components.has_hour or components.has_minute or components.has_second;
            if (year_month ? has_days : has_months) return invalid_lexical(lexical_view);
         }
         auto result = project_duration(components, target_type);
         return assign_schema(XPathVal(std::move(result)));
      }

      case xml::schema::SchemaType::XSGYear:
      case xml::schema::SchemaType::XSGYearMonth:
      case xml::schema::SchemaType::XSGMonth:
      case xml::schema::SchemaType::XSGMonthDay:
      case xml::schema::SchemaType::XSGDay: {
         if (source_type IS Type::XSDateTime) {
            auto date = extract_date_from_datetime(lexical_view);
            if (not date) return invalid_lexical(lexical_view);
            return assign_schema(XPathVal(project_date(*date, target_type)));
         }
         if (source_type IS Type::XSDate) return assign_schema(XPathVal(project_date(lexical_view, target_type)));
         if (not is_valid_xs_gregorian(target_type, lexical_view)) return invalid_lexical(lexical_view);
         if (lexical_view.ends_with("+00:00") or lexical_view.ends_with("-00:00")) {
            return assign_schema(XPathVal(std::string(lexical_view.substr(0, lexical_view.size() - 6)) + 'Z'));
         }
         return assign_schema(XPathVal(std::string(lexical_view)));
      }

      case xml::schema::SchemaType::XSQName: {
         if (atomised.has_schema_info() and (atomised.get_schema_type() IS xml::schema::SchemaType::XSQName)) {
            XPathVal typed_value = atomised;
            typed_value.set_schema_type(TargetDescriptor);
            return typed_value;
         }

         std::string prefix;
         std::string local;
         if (not parse_qname_lexical_value(lexical_view, prefix, local) or (prefix IS "xmlns")) {
            return invalid_lexical(lexical_view);
         }

         std::string namespace_uri;
         if (prefix.empty()) {
            auto default_ns = resolve_default_element_namespace(Context);
            if (default_ns.has_value()) namespace_uri = *default_ns;
         }
         else {
            auto resolved = resolve_namespace_uri(Context, prefix);
            if (!resolved.has_value()) {
               Error = std::format("FONS0004: QName prefix '{}' is not in scope.", prefix);
               return std::nullopt;
            }
            namespace_uri = *resolved;
         }

         auto canonical = canonicalise_qname_value(namespace_uri, prefix, local);
         return assign_schema(XPathVal(std::move(canonical)));
      }

      default:
         break;
   }

   Error = std::format("XPST0051: Unsupported cast target '{}'.", TargetDescriptor->type_name);
   return std::nullopt;
}

//********************************************************************************************************************
// Apply cardinality and function conversion rules to declared parameters and results.  Unlike a cast, a
// function call can promote numeric types and URIs but cannot reinterpret an arbitrary string as a number.

bool convert_function_value(XPathEvaluator &Evaluator, XPathVal &Value, std::string_view Declaration,
   const XPathNode *Node)
{
   using Type = xml::schema::SchemaType;
   if (Declaration.empty()) return true;
   auto info = parse_sequence_type_literal(Declaration);
   if (not info) {
      Evaluator.record_error(std::format("XPST0003: Invalid sequence type '{}'.", Declaration), Node, true);
      return false;
   }
   auto mismatch = [&]() {
      auto message = std::format("XPTY0004: Value does not match declared type '{}'.", Declaration);
      Evaluator.record_error(message, Node, true);
      return false;
   };

   size_t count = for_sequence_length(Value);
   if (info->kind IS SequenceItemKind::EmptySequence) return not count or mismatch();
   if (not count) return info->allows_empty() or mismatch();
   if ((count > 1) and not info->allows_multiple()) return mismatch();
   if (info->kind IS SequenceItemKind::Item) return true;
   if (info->kind != SequenceItemKind::Atomic) {
      auto matches = Evaluator.matches_sequence_type(Value, *info, Node);
      return matches and (*matches or mismatch());
   }

   auto &registry = xml::schema::registry();
   auto target = registry.find_descriptor(info->type_name);
   if (not target) {
      Evaluator.record_error(std::format("XPST0051: Unknown declared type '{}'.", info->type_name), Node, true);
      return false;
   }
   Type required = target->schema_type;
   XPathVal sequence(NODES{});
   for (size_t i = 0; i < count; ++i) {
      auto item = atomise_sequence_item(Value, i);
      if ((item.Type IS XPVT::Map) or (item.Type IS XPVT::Array)) return mismatch();
      auto source = declared_value_type(item);
      auto descriptor = registry.find_descriptor(source);
      if ((required != Type::XSAnyAtomicType) and (source != required) and
          (not descriptor or not descriptor->is_derived_from(required))) {
         bool promote = ((required IS Type::XSDouble) and xml::schema::is_numeric(source)) or
            ((required IS Type::XSFloat) and descriptor and descriptor->is_derived_from(Type::XSDecimal)) or
            ((required IS Type::XSString) and (source IS Type::XSAnyURI));
         if (not promote and (source != Type::XSUntypedAtomic)) return mismatch();
         std::string error;
         auto converted = cast_atomic_value(item, target, Evaluator.context, false, error);
         if (not converted) {
            Evaluator.record_error(error, Node, true);
            return false;
         }
         item = std::move(*converted);
      }
      if (count IS 1) {
         Value = std::move(item);
         return true;
      }
      append_for_result(sequence, item);
   }
   Value = std::move(sequence);
   return true;
}

//********************************************************************************************************************
// Evaluates an XML Schema constructor once its function name has been resolved.

XPathVal XPathEvaluator::evaluate_type_constructor(
   const std::shared_ptr<xml::schema::SchemaTypeDescriptor> &TargetDescriptor,
   const XPathNode *CallSite, uint32_t CurrentPrefix)
{
   if (CallSite->child_count() != 1) {
      auto message = std::format("XPST0017: Constructor '{}' requires one argument.", TargetDescriptor->type_name);
      record_error(message, CallSite, true);
      return XPathVal();
   }

   auto argument = evaluate_expression(CallSite->get_child(0), CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   std::string error;
   auto result = cast_atomic_value(argument, TargetDescriptor, context, true, error);
   if (result) return std::move(*result);
   record_error(error, CallSite, true);
   return XPathVal();
}

//********************************************************************************************************************
// Cast and castable share target resolution and operand evaluation.  Only conversion errors become false for castable.

XPathVal XPathEvaluator::handle_cast_expression(const XPathNode *Node, uint32_t CurrentPrefix)
{
   auto target_info = parse_cast_target_literal(Node->get_value_view());
   auto &name = target_info.type_name;
   if (name.empty()) {
      record_error("XPST0003: Cast expression is missing its target type.", Node, true);
      return XPathVal();
   }

   if ((name IS "xs:NOTATION") or (name IS "xs:anyAtomicType") or (name IS "xs:anySimpleType")) {
      record_error(std::format("XPST0080: Cannot cast to '{}'.", name), Node, true);
      return XPathVal();
   }

   auto target = xml::schema::registry().find_descriptor(name);
   if (not target) {
      record_error(std::format("XPST0051: Cast target type '{}' is not defined.", name), Node, true);
      return XPathVal();
   }

   auto operand = Node->get_child(0);
   if (not operand) {
      record_error("Cast expression requires an operand.", Node, true);
      return XPathVal();
   }

   auto value = evaluate_expression(operand, CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   std::string error;
   auto result = cast_atomic_value(value, target, context, target_info.allows_empty, error);
   if (Node->type IS XQueryNodeType::CASTABLE_EXPRESSION) return XPathVal(result.has_value());
   if (result) return std::move(*result);
   record_error(error, Node, true);
   return XPathVal();
}

//********************************************************************************************************************
// Evaluates a CONDITIONAL node and returns the computed value.
//
// Conditional nodes implement the XQuery `if (Cond) then A else B` expression form.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::CONDITIONAL.
// - Node must provide exactly three children: condition, then-branch, else-branch.
//
// **Behaviour**:
// - Evaluates the condition child and converts it to effective boolean value.
// - Evaluates either the then or else branch based on the EBV result.
// - Propagates `expression_unsupported` from child evaluations.
//
// **Returns**:
// - On success: XPathVal produced by the selected branch.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `if ($flag) then "yes" else "no"` → "yes" or "no".
//
// **Related**:
// - XQuery spec section 3.8.3.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() for child nodes.

XPathVal XPathEvaluator::handle_conditional(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (Node->child_count() < 3) {
      expression_unsupported = true;
      return XPathVal();
   }

   auto *condition_node = Node->get_child(0);
   auto *then_node = Node->get_child(1);
   auto *else_node = Node->get_child(2);

   if ((not condition_node) or (not then_node) or (not else_node)) {
      expression_unsupported = true;
      return XPathVal();
   }

   auto condition_value = evaluate_expression(condition_node, CurrentPrefix);
   if (expression_unsupported) return XPathVal();
   bool condition_boolean = effective_boolean_value(condition_value, context);
   if (expression_unsupported) return XPathVal();
   auto *selected_node = condition_boolean ? then_node : else_node;
   return evaluate_expression(selected_node, CurrentPrefix);
}

//********************************************************************************************************************
// Evaluates a TREAT_AS_EXPRESSION node and returns the computed value.
//
// Treat-as expressions assert that a sequence conforms to a requested type at runtime.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::TREAT_AS_EXPRESSION.
// - Node must provide one child expression supplying the operand.
//
// **Behaviour**:
// - Evaluates the operand expression.
// - Applies sequence type validation via parse_sequence_type_literal() and schema descriptors.
// - Raises dynamic errors when the operand violates the asserted type constraints.
//
// **Returns**:
// - On success: XPathVal identical to the operand result.
// - On failure: Empty XPathVal with `expression_unsupported` set after recording the type mismatch.
//
// **Examples**:
// - `$value treat as element()?` ensures optional element result.
//
// **Related**:
// - XQuery spec section 3.12.4.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() for the operand.

XPathVal XPathEvaluator::handle_treat_as_expression(const XPathNode *Node, uint32_t CurrentPrefix)
{
   auto node_value = Node->get_value_view();
   auto sequence_info = parse_sequence_type_literal(node_value);
   if (not sequence_info.has_value()) {
      record_error("XPST0003: Treat as expression is missing its sequence type.", Node, true);
      return XPathVal();
   }

   const XPathNode *operand_node = Node->get_child(0);
   if (!operand_node) {
      record_error("Treat as expression requires an operand.", Node, true);
      return XPathVal();
   }

   XPathVal operand_value = evaluate_expression(operand_node, CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   auto matches = matches_sequence_type(operand_value, *sequence_info, Node);
   if (not matches) return XPathVal();
   if (not *matches) {
      auto code = language IS XQL::AUTO ? "XPTY0004" : "XPDY0050";
      auto message = std::format("{}: Treat as '{}' failed for {} ({} items).",
         code, node_value, describe_value_type(operand_value), for_sequence_length(operand_value));
      record_error(message, Node, true);
      return XPathVal();
   }

   if ((sequence_info->kind IS SequenceItemKind::Atomic) and (operand_value.Type != XPVT::NodeSet) and
       (not operand_value.has_schema_info())) {
      operand_value.set_schema_type(xml::schema::registry().find_descriptor(sequence_info->type_name));
   }
   return operand_value;
}

//********************************************************************************************************************
// Evaluates an INSTANCE_OF_EXPRESSION node and returns the computed value.
//
// Instance-of expressions test whether a value matches a supplied sequence type literal.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::INSTANCE_OF_EXPRESSION.
// - Node must expose one child expression providing the value under test.
//
// **Behaviour**:
// - Evaluates the operand expression.
// - Interprets the sequence type literal using parse_sequence_type_literal().
// - Performs cardinality and item type checks against the computed value.
//
// **Returns**:
// - On success: XPathVal containing boolean true or false depending on the match.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `$item instance of xs:string` → true if operand is a string.
//
// **Related**:
// - XQuery spec section 3.12.5.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() for the operand.

XPathVal XPathEvaluator::handle_instance_of_expression(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (Node->child_count() IS 0) {
      record_error("Instance of expression requires an operand.", Node, true);
      return XPathVal();
   }

   auto sequence_info = parse_sequence_type_literal(Node->get_value_view());
   if (not sequence_info.has_value()) {
      record_error("XPST0003: Instance of expression is missing its sequence type.", Node, true);
      return XPathVal();
   }

   const XPathNode *operand_node = Node->get_child(0);
   if (!operand_node) {
      record_error("Instance of expression requires an operand.", Node, true);
      return XPathVal();
   }

   XPathVal operand_value = evaluate_expression(operand_node, CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   auto match_result = matches_sequence_type(operand_value, *sequence_info, Node);
   if (not match_result.has_value()) return XPathVal();
   return XPathVal(*match_result);
}

//********************************************************************************************************************
// A wildcard may replace the entire name, the namespace or the local part.

static bool matches_error(const XPathNode &Clause, const ParsedQName &Code)
{
   for (size_t i = 1; i < Clause.child_count(); ++i) {
      auto test = Clause.get_child(i)->get_value_view();
      if (test IS "*") return true;
      if (test.starts_with("*:") and (test.substr(2) IS Code.local)) return true;
      auto name = split_expanded_name(test);
      if (name and (name->uri IS Code.namespace_uri) and
          ((name->lexical IS "*") or (name->lexical IS Code.local))) return true;
   }
   return false;
}

//********************************************************************************************************************
// Evaluate the complete target before exposing any results. Restore the enclosing handler before running the
// selected body so a second error can only propagate outwards.

XPathVal XPathEvaluator::handle_try_catch(const XPathNode *Node, uint32_t CurrentPrefix)
{
   auto xml_error = xml ? xml->ErrorMsg : std::string();
   std::unique_ptr<XPathDynamicError> error;
   auto outer = std::exchange(error_target, &error);
   auto result = evaluate_expression(Node->get_child(0), CurrentPrefix);
   error_target = outer;
   if (not expression_unsupported) return result;
   if (not error or sandbox_error) return XPathVal();

   auto code = parse_qname(error->code, true);
   for (size_t i = 1; i < Node->child_count(); ++i) {
      auto clause = Node->get_child(i);
      if (not matches_error(*clause, code)) continue;

      expression_unsupported = false;
      parse_context->error_msg.clear();
      if (xml) xml->ErrorMsg = std::move(xml_error);

      XPathVal name(std::move(error->code));
      name.set_schema_type(xml::schema::registry().find_descriptor(xml::schema::SchemaType::XSQName));
      auto number = [](uint32_t N) { return N ? integer_result(double(N)) : XPathVal(NODES{}); };
      auto description = error->description ? XPathVal(*error->description) : XPathVal(NODES{});
      auto module = error->module.empty() ? XPathVal(NODES{}) : XPathVal(error->module);
      std::array values = { std::move(name), std::move(description), std::move(error->value), std::move(module),
         number(error->location.line), number(error->location.column), std::move(error->additional) };
      std::array<std::optional<VariableBindingGuard>, glErrorVariables.size()> bindings;
      for (size_t j = 0; j < bindings.size(); ++j) {
         bindings[j].emplace(context, std::string(glErrorVariables[j]), std::move(values[j]));
      }
      return evaluate_expression(clause->get_child(0), CurrentPrefix);
   }
   if (outer) *outer = std::move(error);
   return XPathVal();
}

//********************************************************************************************************************
// Evaluates a TYPESWITCH_EXPRESSION node and returns the computed value.
//
// Typeswitch expressions provide multi-branch type pattern matching akin to switch statements.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::TYPESWITCH_EXPRESSION.
// - Node must contain at least two children: switch operand and one case/default clause.
//
// **Behaviour**:
// - Evaluates the operand once and caches the resulting value.
// - Iterates case clauses, checking sequence type matches and binding variables as required.
// - Evaluates the first matching branch or the default when no case succeeds.
// - Propagates `expression_unsupported` and errors from nested evaluations.
//
// **Returns**:
// - On success: XPathVal produced by the selected branch.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `typeswitch ($n) case xs:string return string-length($n) default return 0`.
//
// **Related**:
// - XQuery spec section 3.12.3.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() for branch bodies.

XPathVal XPathEvaluator::handle_typeswitch_expression(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (Node->child_count() < 2) {
      record_error("Typeswitch expression requires at least one clause.", Node, true);
      return XPathVal();
   }

   const XPathNode *operand_node = Node->get_child(0);
   if (!operand_node) {
      record_error("Typeswitch expression is missing its operand.", Node, true);
      return XPathVal();
   }

   XPathVal operand_value = evaluate_expression(operand_node, CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   const XPathNode *default_clause = nullptr;

   for (size_t index = 1; index < Node->child_count(); ++index) {
      const XPathNode *clause_node = Node->get_child(index);
      if (!clause_node) continue;

      if (clause_node->type IS XQueryNodeType::TYPESWITCH_CASE) {
         const auto *info = clause_node->get_typeswitch_case_info();
         if ((not info) or (not info->has_sequence_type())) {
            record_error("Typeswitch case clause is missing its sequence type.", clause_node, true);
            return XPathVal();
         }

         auto sequence_info = parse_sequence_type_literal(info->sequence_type);
         if (not sequence_info.has_value()) {
            record_error("XPST0003: Typeswitch case sequence type could not be parsed.", clause_node, true);
            return XPathVal();
         }

         auto match_result = matches_sequence_type(operand_value, *sequence_info, clause_node);
         if (not match_result.has_value()) return XPathVal();
         if (*match_result) {
            if (clause_node->child_count() IS 0) {
               record_error("Typeswitch case clause requires a return expression.", clause_node, true);
               return XPathVal();
            }

            const XPathNode *branch_expr = clause_node->get_child(0);
            if (!branch_expr) {
               record_error("Typeswitch case clause requires a return expression.", clause_node, true);
               return XPathVal();
            }

            std::optional<VariableBindingGuard> binding_guard;
            if (info->has_variable()) binding_guard.emplace(context, info->variable_name, operand_value);

            auto branch_value = evaluate_expression(branch_expr, CurrentPrefix);
            if (expression_unsupported) return XPathVal();
            return branch_value;
         }

         continue;
      }

      if (clause_node->type IS XQueryNodeType::TYPESWITCH_DEFAULT_CASE) {
         default_clause = clause_node;
         continue;
      }

      record_error("Typeswitch expression encountered an unknown clause.", clause_node, true);
      return XPathVal();
   }

   if (!default_clause) {
      record_error("Typeswitch expression requires a default clause.", Node, true);
      return XPathVal();
   }

   if (default_clause->child_count() IS 0) {
      record_error("Typeswitch default clause requires a return expression.", default_clause, true);
      return XPathVal();
   }

   const XPathNode *default_expr = default_clause->get_child(0);
   if (!default_expr) {
      record_error("Typeswitch default clause requires a return expression.", default_clause, true);
      return XPathVal();
   }

   std::optional<VariableBindingGuard> default_guard;
   const auto *default_info = default_clause->get_typeswitch_case_info();
   if (default_info and default_info->has_variable()) {
      default_guard.emplace(context, default_info->variable_name, operand_value);
   }

   auto default_value = evaluate_expression(default_expr, CurrentPrefix);
   if (expression_unsupported) return XPathVal();
   return default_value;
}

//********************************************************************************************************************
// Evaluates a UNION node and returns the computed value.
//
// Union nodes represent set-combining operators (union/intersect/except) normalised by the parser.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::UNION.
// - Node must have at least one child describing the operand sequence.
//
// **Behaviour**:
// - Delegates to evaluate_set_value() which applies the correct set semantics.
// - Propagates `expression_unsupported` when the delegated call fails.
//
// **Returns**:
// - On success: XPathVal containing the combined node-set.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `($a | $b)`.
//
// **Related**:
// - XQuery spec section 3.3.3.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() via evaluate_set_value().
XPathVal XPathEvaluator::handle_union_node(const XPathNode *Node, uint32_t CurrentPrefix)
{
   std::vector<const XPathNode *> branches;
   branches.reserve(Node->child_count());
   for (size_t index = 0; index < Node->child_count(); ++index) {
      auto *branch = Node->get_child(index);
      if (branch) branches.push_back(branch);
   }
   return evaluate_set_value(branches, BinaryOperationKind::UNION, CurrentPrefix);
}

//********************************************************************************************************************
// Evaluates a LET_EXPRESSION node and returns the computed value.
//
// Let expressions bind variables to sequence values before evaluating a return clause.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::LET_EXPRESSION.
// - Node children must alternate between binding clauses and the return expression.
//
// **Behaviour**:
// - Iterates binding clauses, evaluating each initializer and installing the variable in scope.
// - Restores previous variable state after evaluation using scoped bindings.
// - Evaluates the final return expression in the extended context.
//
// **Returns**:
// - On success: XPathVal returned by the final expression.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `let $x := 5 return $x + 1`.
//
// **Related**:
// - XQuery spec section 3.8.4.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() for bindings and return body.

XPathVal XPathEvaluator::handle_let_expression(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (Node->child_count() < 2) {
      record_error("LET expression requires at least one binding and a return clause.", Node, true);
      return XPathVal();
   }

   const XPathNode *return_node = Node->get_child(Node->child_count() - 1);
   if (not return_node) {
      record_error("LET expression is missing its return clause.", Node, true);
      return XPathVal();
   }

   std::vector<VariableBindingGuard> binding_guards;
   binding_guards.reserve(Node->child_count() - 1);
   // Successive let bindings can shadow the same name. Restore the innermost binding first on every exit.
   auto restore = kt::Defer([&] {
      while (not binding_guards.empty()) binding_guards.pop_back();
   });

   for (size_t index = 0; index + 1 < Node->child_count(); ++index) {
      const XPathNode *binding_node = Node->get_child(index);
      if ((not binding_node) or !(binding_node->type IS XQueryNodeType::LET_BINDING)) {
         record_error("LET expression contains an invalid binding clause.", binding_node ? binding_node : Node, true);
         return XPathVal();
      }

      if ((binding_node->get_value_view().empty()) or (binding_node->child_count() IS 0)) {
         record_error("Let binding requires a variable name and expression.", binding_node, true);
         return XPathVal();
      }

      const XPathNode *binding_expr = binding_node->get_child(0);
      if (not binding_expr) {
         record_error("Let binding requires an expression node.", binding_node, true);
         return XPathVal();
      }

      XPathVal bound_value = evaluate_expression(binding_expr, CurrentPrefix);
      if (expression_unsupported) {
         record_error("Let binding expression could not be evaluated.", binding_expr);
         return XPathVal();
      }

      binding_guards.emplace_back(context, std::string(binding_node->get_value_view()), std::move(bound_value));
   }

   auto result_value = evaluate_expression(return_node, CurrentPrefix);
   if (expression_unsupported) {
      record_error("Let return expression could not be evaluated.", return_node);
      return XPathVal();
   }
   return result_value;
}

//********************************************************************************************************************
// Evaluates a FOR_EXPRESSION node and returns the computed value.
//
// For expressions iterate over input sequences, binding variables before computing the result.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::FOR_EXPRESSION.
// - Node must provide binding clauses followed by a return expression.
//
// **Behaviour**:
// - Processes each binding, evaluating the source sequence.
// - Iterates through the sequence, updating position/size context and variable bindings.
// - Accumulates results from evaluating the return clause for each tuple.
//
// **Returns**:
// - On success: XPathVal representing the concatenated results of each iteration.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `for $x in /book return $x/title`.
//
// **Related**:
// - XQuery spec section 3.8.4.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() for bindings and return clause.

XPathVal XPathEvaluator::handle_for_expression(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (Node->child_count() < 2) {
      expression_unsupported = true;
      return XPathVal();
   }

   const XPathNode *return_node = Node->get_child(Node->child_count() - 1);
   if (not return_node) {
      expression_unsupported = true;
      return XPathVal();
   }

   std::vector<ForBindingDefinition> bindings;
   bindings.reserve(Node->child_count());

   for (size_t index = 0; index + 1 < Node->child_count(); ++index) {
      auto binding = Node->get_child(index);
      if (not binding or (binding->type != XQueryNodeType::FOR_BINDING) or
          binding->get_value_view().empty() or not binding->get_child(0)) {
         expression_unsupported = true;
         return XPathVal();
      }
      bindings.push_back({ std::string(binding->get_value_view()), binding->get_child(0),
         binding->positional_variable });
   }

   XPathVal result(NODES{});
   result.preserve_node_order = false;
   if (not evaluate_for_bindings_recursive(*this, context, bindings, 0, return_node, CurrentPrefix, result,
         expression_unsupported)) return XPathVal();
   return finish_for_result(std::move(result));
}

//********************************************************************************************************************
// Evaluates a QUANTIFIED_EXPRESSION node and returns the computed value.
//
// Quantified expressions implement the `some` and `every` constructs that test predicates across bindings.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::QUANTIFIED_EXPRESSION.
// - Node must offer binding sequences and a predicate expression.
//
// **Behaviour**:
// - Iterates binding combinations using evaluate_quantified_binding_recursive().
// - Evaluates the predicate for each combination and applies the some/every semantics.
// - Aborts early when the quantifier condition is satisfied.
//
// **Returns**:
// - On success: XPathVal containing boolean true or false.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `some $x in $items satisfies $x gt 0`.
//
// **Related**:
// - XQuery spec section 3.13.4.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() for binding sources and predicate.

XPathVal XPathEvaluator::handle_quantified_expression(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (Node->child_count() < 2) {
      expression_unsupported = true;
      return XPathVal();
   }

   auto quantifier = Node->get_value_view();
   bool is_some = quantifier IS "some";
   bool is_every = quantifier IS "every";

   if ((not is_some) and (not is_every)) {
      expression_unsupported = true;
      return XPathVal();
   }

   const XPathNode *condition_node = Node->get_child(Node->child_count() - 1);
   if (!condition_node) {
      expression_unsupported = true;
      return XPathVal();
   }

   for (size_t index = 0; index + 1 < Node->child_count(); ++index) {
      auto binding = Node->get_child(index);
      if (not binding or (binding->type != XQueryNodeType::QUANTIFIED_BINDING) or
          binding->value.empty() or not binding->get_child(0)) {
         record_error("Quantified binding requires a variable name and sequence.", Node, true);
         return XPathVal();
      }
   }

   bool quant_result = evaluate_quantified_binding_recursive(*this, *Node, 0, is_some, CurrentPrefix);
   if (expression_unsupported) return XPathVal();
   return XPathVal(quant_result);
}

//********************************************************************************************************************
// Evaluates a FILTER node and returns the computed value.
//
// Filter nodes apply predicate expressions to the result of an input sequence.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::FILTER.
// - Node must provide two children: the input sequence and the predicate expression.
//
// **Behaviour**:
// - Evaluates the input sequence.
// - Applies evaluate_predicate() to retain items whose predicate yields true.
// - Propagates context position/size while iterating.
//
// **Returns**:
// - On success: XPathVal representing the filtered sequence.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `/books/book[price lt 20]`.
//
// **Related**:
// - XQuery spec section 3.3.1.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() for input and predicate.

XPathVal XPathEvaluator::handle_filter(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (Node->child_count() IS 0) {
      expression_unsupported = true;
      return XPathVal();
   }

   auto *base_node = Node->get_child(0);
   if (not base_node) {
      expression_unsupported = true;
      return XPathVal();
   }

   // Only a direct recursive call has an already resolved signature. Other calls must go through normal
   // dispatch even if a numeric predicate is false, so unknown names and invalid arities are diagnosed.
   size_t first_predicate = 1;
   if (active_function and (base_node->type IS XQueryNodeType::FUNCTION_CALL) and
       (Node->child_count() > 1) and context.variables and context.prolog and
       (context.prolog->find_function(base_node->value, base_node->child_count()) IS active_function)) {
      auto predicate = Node->get_child(1);
      auto test = predicate->get_child(0);
      auto numeric = [&](const XPathNode *Operand) {
         if (Operand->type IS XQueryNodeType::NUMBER) return true;
         if (Operand->type != XQueryNodeType::VARIABLE_REFERENCE) return false;
         auto binding = context.variables->find(Operand->value);
         return (binding != context.variables->end()) and (binding->second.Type IS XPVT::Number);
      };
      if (test and (test->type IS XQueryNodeType::BINARY_OP) and (test->child_count() IS 2)) {
         auto kind = binary_kind(test);
         if ((kind >= BinaryOperationKind::GENERAL_EQ) and (kind <= BinaryOperationKind::VALUE_GE) and
             numeric(test->get_child(0)) and numeric(test->get_child(1))) {
            auto result = evaluate_expression(test, CurrentPrefix);
            if (expression_unsupported) return XPathVal();
            if (not result.to_boolean()) {
               // Stop before re-entering the body, but still resolve calls nested in the arguments.
               std::vector<XPathVal> args;
               if (not evaluate_arguments(base_node, CurrentPrefix, args)) return XPathVal();
               return XPathVal(NODES{});
            }
            ++first_predicate;
         }
      }
   }

   auto base_value = evaluate_expression(base_node, CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   if (base_value.Type != XPVT::NodeSet) {
      XPathVal singleton(NODES{});
      append_for_result(singleton, base_value);
      base_value = std::move(singleton);
   }

   std::vector<size_t> working_indices(base_value.node_set.size());
   for (size_t index = 0; index < working_indices.size(); ++index) {
      working_indices[index] = index;
   }

   for (size_t predicate_index = first_predicate; predicate_index < Node->child_count(); ++predicate_index) {
      auto *predicate_node = Node->get_child(predicate_index);
      if (not predicate_node) continue;

      std::vector<size_t> passed;
      passed.reserve(working_indices.size());

      for (size_t position = 0; position < working_indices.size(); ++position) {
         size_t base_index = working_indices[position];
         XTag *candidate = base_value.node_set[base_index];
         const XMLAttrib *attribute = nullptr;
         if (base_index < base_value.node_set_attributes.size()) {
            attribute = base_value.node_set_attributes[base_index];
         }

         std::optional<XPathVal> atomic;
         ContextGuard guard(*this, candidate, position + 1, working_indices.size(), attribute);
         if (not is_node_item(base_value, base_index)) {
            atomic = atomise_sequence_item(base_value, base_index);
            context.atomic_item = &*atomic;
         }
         auto predicate_result = evaluate_predicate(predicate_node, CurrentPrefix);

         if (predicate_result IS PredicateResult::UNSUPPORTED) {
            expression_unsupported = true;
            return XPathVal();
         }

         if (predicate_result IS PredicateResult::MATCH) passed.push_back(base_index);
      }

      working_indices.swap(passed);
      if (working_indices.empty()) break;
   }

   NODES filtered_nodes;
   filtered_nodes.reserve(working_indices.size());

   std::vector<std::string> filtered_strings;
   filtered_strings.reserve(working_indices.size());

   std::vector<const XMLAttrib *> filtered_attributes;
   filtered_attributes.reserve(working_indices.size());

   XPathVal result;
   std::vector<std::shared_ptr<XPathValue>> filtered_items;
   if (not base_value.node_set_composite_values.empty()) filtered_items.reserve(working_indices.size());

   for (size_t index : working_indices) {
      filtered_nodes.push_back(base_value.node_set[index]);
      if (index < base_value.node_set_string_values.size()) {
         filtered_strings.push_back(base_value.node_set_string_values[index]);
      }
      const XMLAttrib *attribute = nullptr;
      if (index < base_value.node_set_attributes.size()) {
         attribute = base_value.node_set_attributes[index];
      }
      filtered_attributes.push_back(attribute);
      if (not base_value.node_set_composite_values.empty()) {
         const auto &items = base_value.node_set_composite_values;
         filtered_items.push_back(index < items.size() ? items[index] : nullptr);
      }
      result.set_item_type(filtered_nodes.size() - 1, base_value.item_type(index));
   }

   std::optional<std::string> first_value;
   if (not working_indices.empty()) {
      size_t first_index = working_indices[0];
      if (base_value.node_set_string_override.has_value() and (first_index IS 0)) {
         first_value = base_value.node_set_string_override;
      }
      else if (first_index < base_value.node_set_string_values.size()) {
         first_value = base_value.node_set_string_values[first_index];
      }
   }

   result.Type = XPVT::NodeSet;
   result.node_set = std::move(filtered_nodes);
   result.node_set_string_override = std::move(first_value);
   result.node_set_string_values = std::move(filtered_strings);
   result.node_set_attributes = std::move(filtered_attributes);
   result.node_set_composite_values = std::move(filtered_items);
   if (base_value.has_schema_info()) result.set_schema_type(base_value.schema_type_info);
   return result;
}

//********************************************************************************************************************
// Both / and ! establish a one-based focus. Keep a non-node item alive until the guard restores the caller.

XPathVal XPathEvaluator::evaluate_focus_step(const XPathNode *Step, const XPathVal &Input, size_t Index,
   size_t Size, uint32_t CurrentPrefix)
{
   if (is_node_item(Input, Index)) {
      auto *attribute = Index < Input.node_set_attributes.size() ? Input.node_set_attributes[Index] : nullptr;
      ContextGuard guard(*this, Input.node_set[Index], Index + 1, Size, attribute);
      return evaluate_expression(Step, CurrentPrefix);
   }

   auto item = for_sequence_item(Input, Index);
   if (item.Type IS XPVT::NodeSet) item = atomise_sequence_item(item, 0);
   ContextGuard guard(*this, nullptr, Index + 1, Size);
   context.atomic_item = &item;
   return evaluate_expression(Step, CurrentPrefix);
}

//********************************************************************************************************************
// Complete each left-associated map before numbering the next input. Parenthesised right operands own their focus.

XPathVal XPathEvaluator::handle_simple_map(const XPathNode *Node, uint32_t CurrentPrefix)
{
   auto operands = collect_operation_chain(Node, BinaryOperationKind::SIMPLE_MAP);
   if (sandboxed() and not charge_sandbox_steps(operands.size() - 2)) return XPathVal();
   auto input = evaluate_expression(operands.front(), CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   for (size_t step = 1; step < operands.size(); ++step) {
      auto size = for_sequence_length(input);
      if (not size) return input;
      if (not charge_sandbox_steps(size)) return XPathVal();

      XPathVal output(NODES{});
      for (size_t i = 0; i < size; ++i) {
         auto result = evaluate_focus_step(operands[step], input, i, size, CurrentPrefix);
         if (expression_unsupported) return XPathVal();
         append_for_result(output, result);
      }
      input = finish_for_result(std::move(output));
   }
   return input;
}

//********************************************************************************************************************
// Evaluate each slash against the entire preceding sequence. Only node results have set semantics.

XPathVal XPathEvaluator::handle_path(const XPathNode *Node, uint32_t CurrentPrefix)
{
   auto input = evaluate_expression(Node->get_child(0), CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   for (size_t step = 1; step < Node->child_count(); ++step) {
      auto *right = Node->get_child(step);
      auto size = for_sequence_length(input);
      if (not size) return input;
      if (not charge_sandbox_steps(size)) return XPathVal();
      if (step IS 1) {
         for (size_t i = 0; i < size; ++i) {
            if (not is_node_item(input, i)) {
               record_error("XPTY0019: Path operand must contain only nodes.", right, true);
               return XPathVal();
            }
         }
      }

      std::vector<AxisMatch> nodes;
      XPathVal values(NODES{});
      std::optional<bool> node_result;
      for (size_t i = 0; i < size; ++i) {
         auto result = evaluate_focus_step(right, input, i, size, CurrentPrefix);
         if (expression_unsupported) return XPathVal();

         auto count = for_sequence_length(result);
         if (not count) continue;
         for (size_t j = 0; j < count; ++j) {
            bool is_node = is_node_item(result, j);
            // An intermediate result is the next slash's input. Only a final step can return atomic items.
            if (not is_node and (step + 1 < Node->child_count())) {
               record_error("XPTY0019: Path operand must contain only nodes.", Node->get_child(step + 1), true);
               return XPathVal();
            }
            if (not node_result) node_result = is_node;
            if (is_node != *node_result) {
               record_error("XPTY0018: Path step mixes nodes and non-nodes.", right, true);
               return XPathVal();
            }
            if (is_node) {
               auto &attributes = result.node_set_attributes;
               nodes.push_back({ result.node_set[j], j < attributes.size() ? attributes[j] : nullptr });
            }
         }
         if (not *node_result) append_for_result(values, result);
      }

      if (nodes.empty()) input = finish_for_result(std::move(values));
      else {
         normalise_path_nodes(nodes);
         input = path_node_value(nodes);
      }
   }
   return input;
}

//********************************************************************************************************************
// Determines whether the provided binary operation kind supports chain flattening.

bool XPathEvaluator::is_arithmetic_chain_candidate(BinaryOperationKind OpKind) const
{
   return (OpKind IS BinaryOperationKind::ADD) or (OpKind IS BinaryOperationKind::MUL);
}

//********************************************************************************************************************
// Only flatten the left branch. A matching operator on the right was grouped explicitly and must be evaluated
// first, since adding months can clamp the day and scaling a yearMonthDuration rounds to whole months.

std::vector<const XPathNode *> XPathEvaluator::collect_operation_chain(const XPathNode *Node,
   BinaryOperationKind OpKind) const
{
   std::vector<const XPathNode *> operands;
   if (not Node) return operands;

   while ((Node->type IS XQueryNodeType::BINARY_OP) and (binary_kind(Node) IS OpKind)) {
      auto left = Node->get_child(0);
      auto right = Node->get_child(1);
      if (not left or not right) break;
      operands.push_back(right);
      Node = left;
   }
   operands.push_back(Node);
   std::ranges::reverse(operands);
   return operands;
}

//********************************************************************************************************************
// Arithmetic atomises singleton operands and promotes untyped values to double before operator dispatch.

static bool prepare_arithmetic_operand(XPathEvaluator &Evaluator, XPathVal &Value, const XPathNode *Node)
{
   if (Value.Type IS XPVT::NodeSet) {
      if (for_sequence_length(Value) != 1) {
         Evaluator.record_error("XPTY0004: Arithmetic requires singleton operands.", Node, true);
         return false;
      }
      Value = atomise_sequence_item(Value, 0);
   }
   if (Value.get_schema_type() IS xml::schema::SchemaType::XSUntypedAtomic) {
      auto number = parse_ieee_lexical_double(Value.StringValue);
      if (not number) {
         Evaluator.record_error("FORG0001: Cannot convert untyped arithmetic operand to double.", Node, true);
         return false;
      }
      Value = XPathVal(*number);
   }
   return true;
}

//********************************************************************************************************************
// Both binary expressions and flattened chains must promote operands before calculating the result.

static XPathVal numeric_arithmetic(XPathEvaluator &Evaluator, const XPathVal &Left, const XPathVal &Right,
   BinaryOperationKind Operation, const XPathNode *Node)
{
   using Op = BinaryOperationKind;
   using Type = xml::schema::SchemaType;
   auto type = promoted_numeric_type(Left.get_schema_type(), Right.get_schema_type());
   auto overflow = [&]() {
      Evaluator.record_error("FOAR0002: Integer arithmetic exceeds the supported magnitude.", Node, true);
      return XPathVal();
   };
   // Automatic XML expressions historically use IEEE division even with integer literals.
   bool exact = (type IS Type::XSInteger) or (type IS Type::XSDecimal);
   bool zero_error = (Operation IS Op::IDIV) or ((Operation IS Op::MOD) and (type IS Type::XSInteger));
   if (exact and (Evaluator.language != XQL::AUTO) and ((Operation IS Op::DIV) or (Operation IS Op::MOD))) {
      zero_error = true;
   }
   if (zero_error and (Right.NumberValue IS 0)) {
      Evaluator.record_error("FOAR0001: Division by zero.", Node, true);
      return XPathVal();
   }

   if (type IS Type::XSInteger) {
      auto a = exact_integer(Left);
      auto b = exact_integer(Right);
      if (not a or not b) return overflow();
      if (Operation IS Op::DIV) {
         type = Type::XSDecimal;
         if (b->magnitude) return decimal_quotient(*a, *b);
      }
      else {
         std::optional<XPathInteger> number;
         switch (Operation) {
            case Op::ADD:  number = a->add(*b); break;
            case Op::SUB:  number = a->add(XPathInteger(b->magnitude, not b->negative)); break;
            case Op::MUL:  number = a->multiply(*b); break;
            case Op::IDIV: number = XPathInteger(a->magnitude / b->magnitude, a->negative != b->negative); break;
            case Op::MOD:  number = XPathInteger(a->magnitude % b->magnitude, a->negative); break;
            default: break;
         }
         return number ? integer_result(*number) : overflow();
      }
   }

   if ((type IS Type::XSDecimal) and std::isfinite(Left.NumberValue) and std::isfinite(Right.NumberValue)) {
      if (Operation IS Op::MUL) return decimal_product(Evaluator, Left, Right);
      if ((Operation IS Op::ADD) or (Operation IS Op::SUB)) return decimal_sum(Left, Right, Operation IS Op::SUB);
   }

   auto calculate = [Operation](auto A, auto B) {
      switch (Operation) {
         case Op::ADD: return A + B;
         case Op::SUB: return A - B;
         case Op::MUL: return A * B;
         case Op::MOD: return std::fmod(A, B);
         default:      return A / B;
      }
   };
   double value = type IS Type::XSFloat ? calculate(float(Left.NumberValue), float(Right.NumberValue)) :
      calculate(Left.NumberValue, Right.NumberValue);
   if (Operation IS Op::IDIV) {
      auto integer = exact_integer(XPathVal(std::trunc(value)));
      return integer ? integer_result(*integer) : overflow();
   }

   XPathVal result(value);
   result.set_schema_type(xml::schema::registry().find_descriptor(type));
   return result;
}

//********************************************************************************************************************
// Iteratively evaluates a flattened arithmetic chain and combines the results.

XPathVal XPathEvaluator::evaluate_arithmetic_chain(const std::vector<const XPathNode *> &Operands,
   BinaryOperationKind OpKind, uint32_t CurrentPrefix)
{
   assert(not Operands.empty());
   assert(is_arithmetic_chain_candidate(OpKind));

   auto first_value = evaluate_expression(Operands[0], CurrentPrefix);
   if (expression_unsupported) return XPathVal();
   if (not for_sequence_length(first_value)) return XPathVal(NODES{});

   if (not prepare_arithmetic_operand(*this, first_value, Operands[0])) return XPathVal();

   for (size_t index = 1; index < Operands.size(); ++index) {
      auto operand = evaluate_expression(Operands[index], CurrentPrefix);
      if (expression_unsupported) return XPathVal();
      if (not for_sequence_length(operand)) return XPathVal(NODES{});
      if (not prepare_arithmetic_operand(*this, operand, Operands[index])) return XPathVal();

      if ((first_value.Type IS XPVT::Number) and (operand.Type IS XPVT::Number)) {
         first_value = numeric_arithmetic(*this, first_value, operand, OpKind, Operands[index]);
         if (expression_unsupported) return XPathVal();
      }
      else {
         first_value = temporal_arithmetic(first_value, operand, OpKind, context);
         if (expression_unsupported) return XPathVal();
      }
   }
   return first_value;
}

//********************************************************************************************************************
// Evaluates a BINARY_OP node and returns the computed value.
//
// Binary operator nodes cover logical, arithmetic, comparison, sequence, and set operations.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::BINARY_OP.
// - Node must provide exactly two child operands.  Cached operator metadata is preferred but the evaluator
//   falls back to string-based mapping when absent.
//
// **Behaviour**:
// - Dispatches to specialised helpers based on BinaryOperationKind.
// - Ensures short-circuit semantics for logical operators via dedicated handlers.
// - Propagates evaluation errors and maintains constructed node ownership.
//
// **Returns**:
// - On success: XPathVal containing the combined result as defined by the operator semantics.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `$a + $b`, `$left and $right`, `$seq1 union $seq2`.
//
// **Related**:
// - XQuery spec sections 3.3.1, 3.4, 3.5, 3.6.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() for operand nodes.

XPathVal XPathEvaluator::handle_binary_op(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (Node->child_count() < 2) {
      expression_unsupported = true;
      return XPathVal();
   }

   const XPathNode *left_node = Node->get_child(0);
   const XPathNode *right_node = Node->get_child(1);
   if ((not left_node) or (not right_node)) {
      expression_unsupported = true;
      return XPathVal();
   }

   auto operation = Node->get_value_view();
   auto op_kind = binary_kind(Node);
   if (is_trace_enabled() and not Node->has_cached_binary_kind()) {
      kt::Log log("XPath");
      log.msg(VLF::TRACE, "Binary operator cache miss for '%.*s'", int(operation.size()), operation.data());
   }

   if (is_arithmetic_chain_candidate(op_kind) and (left_node->type IS XQueryNodeType::BINARY_OP) and
       (left_node->get_value_view() IS operation)) {
      auto operands = collect_operation_chain(Node, op_kind);
      if (operands.size() >= 3) {
         return evaluate_arithmetic_chain(operands, op_kind, CurrentPrefix);
      }
   }

   switch (op_kind) {
      case BinaryOperationKind::AND:
      case BinaryOperationKind::OR:
         return handle_binary_logical(Node, left_node, right_node, CurrentPrefix, op_kind);

      case BinaryOperationKind::UNION:
      case BinaryOperationKind::INTERSECT:
      case BinaryOperationKind::EXCEPT:
         return handle_binary_set_ops(Node, left_node, right_node, CurrentPrefix, op_kind);

      case BinaryOperationKind::SIMPLE_MAP:
         return handle_simple_map(Node, CurrentPrefix);

      case BinaryOperationKind::CONCAT: {
         // Resolve fn:concat directly, independent of the default function namespace.
         auto &library = XPathFunctionLibrary::instance();
         std::vector<XPathVal> args;
         if (left_node->get_cached_binary_kind() != BinaryOperationKind::CONCAT) {
            return library.call_function("concat", args, context, Node, CurrentPrefix);
         }

         // Join the left chain once, avoiding repeated copies of the growing prefix.
         auto operands = collect_operation_chain(Node, op_kind);
         if (sandboxed() and not charge_sandbox_steps(operands.size() - 2)) return XPathVal();
         args.reserve(operands.size());
         for (auto operand : operands) {
            args.push_back(evaluate_expression(operand, CurrentPrefix));
            if (expression_unsupported) return XPathVal();
         }
         return library.call_function("concat", args, context);
      }

      case BinaryOperationKind::COMMA:
      case BinaryOperationKind::RANGE:
         return handle_binary_sequence(Node, left_node, right_node, CurrentPrefix, op_kind);

      case BinaryOperationKind::GENERAL_EQ:
      case BinaryOperationKind::GENERAL_NE:
      case BinaryOperationKind::GENERAL_LT:
      case BinaryOperationKind::GENERAL_LE:
      case BinaryOperationKind::GENERAL_GT:
      case BinaryOperationKind::GENERAL_GE:
      case BinaryOperationKind::VALUE_EQ:
      case BinaryOperationKind::VALUE_NE:
      case BinaryOperationKind::VALUE_LT:
      case BinaryOperationKind::VALUE_LE:
      case BinaryOperationKind::VALUE_GT:
      case BinaryOperationKind::VALUE_GE:
      case BinaryOperationKind::NODE_IS:
      case BinaryOperationKind::NODE_BEFORE:
      case BinaryOperationKind::NODE_AFTER:
         return handle_binary_comparison(Node, left_node, right_node, CurrentPrefix, op_kind);

      case BinaryOperationKind::ADD:
      case BinaryOperationKind::SUB:
      case BinaryOperationKind::MUL:
      case BinaryOperationKind::DIV:
      case BinaryOperationKind::IDIV:
      case BinaryOperationKind::MOD:
         return handle_binary_arithmetic(Node, left_node, right_node, CurrentPrefix, op_kind);

      default:
         expression_unsupported = true;
         return XPathVal();
   }
}

//********************************************************************************************************************
// Evaluates logical binary operators (and/or) and returns the computed value.
//
// **Preconditions**:
// - Node and operands must be non-null.
// - OpKind must be BinaryOperationKind::AND or BinaryOperationKind::OR.
//
// **Behaviour**:
// - Evaluates operands lazily to respect short-circuit semantics.
// - Converts each operand to effective boolean value before combining results.
//
// **Returns**:
// - On success: XPathVal containing boolean true/false.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `$a and $b`, `$a or $b`.
//
// **Related**:
// - XQuery spec section 3.5.1.
// - Called from: handle_binary_op().
// - May recursively call: evaluate_expression() for operand nodes.

XPathVal XPathEvaluator::handle_binary_logical(const XPathNode *Node, const XPathNode *Left, const XPathNode *Right,
   uint32_t CurrentPrefix, BinaryOperationKind OpKind)
{
   (void)Node;

   auto left_value = evaluate_expression(Left, CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   bool left_boolean = effective_boolean_value(left_value, context);
   if (expression_unsupported) return XPathVal();
   if ((OpKind IS BinaryOperationKind::AND) and not left_boolean) return XPathVal(false);
   if ((OpKind IS BinaryOperationKind::OR) and left_boolean) return XPathVal(true);

   auto right_value = evaluate_expression(Right, CurrentPrefix);
   if (expression_unsupported) return XPathVal();
   return XPathVal(effective_boolean_value(right_value, context));
}

//********************************************************************************************************************
// Evaluates set-combining binary operators and returns the computed value.
//
// **Preconditions**:
// - Node and operands must be non-null.
// - OpKind must be BinaryOperationKind::UNION, ::INTERSECT, or ::EXCEPT.
//
// **Behaviour**:
// - Evaluates both operands to obtain node sequences.
// - Delegates to evaluate_set_value().
// - Preserves document order where mandated by the specification.
//
// **Returns**:
// - On success: XPathVal with the resulting node-set.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `$a union $b`, `$a intersect $b`, `$a except $b`.
//
// **Related**:
// - XQuery spec section 3.3.1.
// - Called from: handle_binary_op().
// - May recursively call: evaluate_expression() for operands.

XPathVal XPathEvaluator::handle_binary_set_ops(const XPathNode *Node, const XPathNode *Left, const XPathNode *Right,
   uint32_t CurrentPrefix, BinaryOperationKind OpKind)
{
   const XPathNode *branches[] = { Left, Right };
   return evaluate_set_value(branches, OpKind, CurrentPrefix);
}

//********************************************************************************************************************
// Evaluates sequence-concatenation and range binary operators and returns the computed value.
//
// **Preconditions**:
// - Node and operands must be non-null.
// - OpKind must be BinaryOperationKind::COMMA or BinaryOperationKind::RANGE.
//
// **Behaviour**:
// - Evaluates both operands, appending their contents in document order.
// - Expands range expressions by generating numeric sequences where required.
//
// **Returns**:
// - On success: XPathVal representing the concatenated or expanded sequence.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `(1, 2, 3)` via comma chaining, `1 to 5` via range expansion.
//
// **Related**:
// - XQuery spec section 3.3.1.
// - Called from: handle_binary_op().
// - May recursively call: evaluate_expression() for operands.

XPathVal XPathEvaluator::handle_binary_sequence(const XPathNode *Node, const XPathNode *Left, const XPathNode *Right,
   uint32_t CurrentPrefix, BinaryOperationKind OpKind)
{
   if (OpKind IS BinaryOperationKind::COMMA) {
      auto left_value = evaluate_expression(Left, CurrentPrefix);
      if (expression_unsupported) return XPathVal();
      auto right_value = evaluate_expression(Right, CurrentPrefix);
      if (expression_unsupported) return XPathVal();

      std::vector<SequenceEntry> entries;
      entries.reserve(left_value.node_set.size() + right_value.node_set.size());

      append_value_to_sequence(left_value, entries, next_constructed_node_id, constructed_nodes);
      append_value_to_sequence(right_value, entries, next_constructed_node_id, constructed_nodes);

      XPathVal result = nodeset_from_sequence_entries(entries);
      if (not prolog_ordering_is_ordered()) result.preserve_node_order = true;
      return result;
   }

   auto left_value = evaluate_expression(Left, CurrentPrefix);
   if (expression_unsupported) return XPathVal();
   auto right_value = evaluate_expression(Right, CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   size_t start_count = for_sequence_length(left_value);
   if (start_count IS 0) return XPathVal(NODES{});
   if (start_count > 1) {
      auto message = std::format(
         "XPTY0004: Range start requires a single numeric value, but the operand had {} items.", start_count);
      record_error(message, Node, true);
      return XPathVal();
   }

   size_t end_count = for_sequence_length(right_value);
   if (end_count IS 0) return XPathVal(NODES{});
   if (end_count > 1) {
      auto message = std::format(
         "XPTY0004: Range end requires a single numeric value, but the operand had {} items.", end_count);
      record_error(message, Node, true);
      return XPathVal();
   }

   if (not convert_function_value(*this, left_value, "xs:integer", Left) or
       not convert_function_value(*this, right_value, "xs:integer", Right)) return XPathVal();

   auto start = exact_integer(left_value);
   auto end = exact_integer(right_value);
   if (not start or not end) {
      record_error("FOAR0002: Range boundaries fall outside supported integer limits.", Node, true);
      return XPathVal();
   }
   if (*start > *end) return XPathVal(NODES{});

   auto distance = end->add(XPathInteger(start->magnitude, not start->negative));
   uint64_t length_u64;
   if (not distance or not checked_add_u64(distance->magnitude, 1, length_u64)) {
      record_error("FOAR0002: Range length exceeds supported integer limits.", Node, true);
      return XPathVal();
   }
   if (sandboxed()) {
      if (length_u64 > 4096) {
         fail_sandbox("Range sequence size limit exceeded in sandbox mode.");
         return XPathVal();
      }
      if (not charge_sandbox_steps(size_t(length_u64))) return XPathVal();
   }

   if (length_u64 > uint64_t(RANGE_ITEM_LIMIT)) {
      auto start_lexical = left_value.to_string();
      auto end_lexical = right_value.to_string();
      auto length_string = std::to_string(length_u64);
      auto message = std::format(
         "FOAR0002: Range from {} to {} produces {} items which exceeds the supported limit of {}.",
         start_lexical, end_lexical, length_string, RANGE_ITEM_LIMIT);
      record_error(message, Node, true);
      return XPathVal();
   }

   const size_t length = size_t(length_u64);

   XPathVal range_result;
   range_result.Type = XPVT::NodeSet;
   range_result.preserve_node_order = true;
   range_result.set_schema_type(xml::schema::registry().find_descriptor(xml::schema::SchemaType::XSInteger));
   range_result.node_set.reserve(length);
   range_result.node_set_string_values.reserve(length);
   range_result.node_set_composite_values.reserve(length);

   // Preserve the number alongside its text, as for comma-separated sequences.
   for (size_t index = 0; index < length; ++index) {
      // The checked distance above guarantees that every intermediate value is representable.
      auto value = integer_result(*start->add(XPathInteger(index)));
      range_result.node_set.push_back(nullptr);
      range_result.node_set_string_values.push_back(value.to_string());
      range_result.node_set_composite_values.push_back(std::make_shared<XPathValue>(std::move(value)));
   }

   return range_result;
}

//********************************************************************************************************************
// Materialises a vector of sequence entries into a runtime node-set value.

XPathVal XPathEvaluator::nodeset_from_sequence_entries(const std::vector<SequenceEntry> &Entries)
{
   if (Entries.empty()) {
      return XPathVal(kt::vector<XTag *>{});
   }

   NODES combined_nodes;
   combined_nodes.reserve(Entries.size());
   std::vector<const XMLAttrib *> combined_attributes;
   combined_attributes.reserve(Entries.size());
   std::vector<std::string> combined_strings;
   combined_strings.reserve(Entries.size());
   std::vector<std::shared_ptr<XPathValue>> combined_composites;
   combined_composites.reserve(Entries.size());

   for (const auto &entry : Entries) {
      combined_nodes.push_back(entry.node);
      combined_attributes.push_back(entry.attribute);
      combined_strings.push_back(entry.string_value);
      combined_composites.push_back(entry.composite_value);
   }

   auto result = XPathVal(combined_nodes, std::nullopt, std::move(combined_strings), std::move(combined_attributes));
   result.node_set_composite_values = std::move(combined_composites);
   for (size_t i = 0; i < Entries.size(); ++i) result.set_item_type(i, Entries[i].item_type);
   result.preserve_node_order = false;
   return result;
}

//********************************************************************************************************************
// Converts a stored XPathValueSequence back into a runtime value, preserving sequence semantics.

XPathVal XPathEvaluator::materialise_sequence_value(const XPathValueSequence &Sequence)
{
   if (Sequence.size() <= 1) return restore_sequence_item(Sequence);

   std::vector<SequenceEntry> entries;
   entries.reserve(Sequence.items.size());
   for (const auto &stored : Sequence.items) {
      XPathVal restored(stored);
      append_value_to_sequence(restored, entries, next_constructed_node_id, constructed_nodes);
   }

   return nodeset_from_sequence_entries(entries);
}

//********************************************************************************************************************
// Concatenates multiple XPath values into a single sequence, used for lookup wildcards.

XPathVal XPathEvaluator::concatenate_sequence_values(const std::vector<XPathVal> &Values)
{
   if (Values.empty()) {
      return XPathVal(kt::vector<XTag *>{});
   }

   if (Values.size() IS 1) {
      return Values.front();
   }

   std::vector<SequenceEntry> entries;
   for (const auto &value : Values) {
      append_value_to_sequence(value, entries, next_constructed_node_id, constructed_nodes);
   }

   return nodeset_from_sequence_entries(entries);
}

//********************************************************************************************************************
// Evaluates chained lookup operators against the supplied base expression.

XPathVal XPathEvaluator::handle_lookup_expression(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (!Node) {
      expression_unsupported = true;
      return XPathVal();
   }

   auto *base = Node->get_child(0);
   if (!base) {
      expression_unsupported = true;
      return XPathVal();
   }

   auto current_value = evaluate_expression(base, CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   for (size_t index = 0; index < Node->lookup_specifier_count(); ++index) {
      const auto *specifier = Node->get_lookup_specifier(index);
      if (!specifier) {
         expression_unsupported = true;
         return XPathVal();
      }

      current_value = apply_lookup_to_value(current_value, *specifier, CurrentPrefix, Node);
      if (expression_unsupported) return XPathVal();
   }

   return current_value;
}

//********************************************************************************************************************
// Applies a single lookup specifier to the provided value, dispatching by runtime type.

XPathVal XPathEvaluator::apply_lookup_to_value(const XPathVal &BaseValue, const XPathLookupSpecifier &Specifier,
   uint32_t CurrentPrefix, const XPathNode *ContextNode)
{
   switch (BaseValue.Type) {
      case XPVT::Map:
         return lookup_map_value(BaseValue, Specifier, CurrentPrefix, ContextNode);

      case XPVT::Array:
         return lookup_array_value(BaseValue, Specifier, CurrentPrefix, ContextNode);

      case XPVT::NodeSet:
         return lookup_nodeset_value(BaseValue, Specifier, CurrentPrefix, ContextNode);

      default: {
         auto detail = std::format("Lookup operator cannot be applied to {} values.",
            describe_value_type(BaseValue));
         auto message = xquery::errors::json_not_schema_aware(detail);
         record_error(message, ContextNode, true);
         expression_unsupported = true;
         return XPathVal();
      }
   }
}

//********************************************************************************************************************
// Performs lookup semantics for map values, supporting literal, expression, and wildcard keys.

XPathVal XPathEvaluator::lookup_map_value(const XPathVal &BaseValue, const XPathLookupSpecifier &Specifier,
   uint32_t CurrentPrefix, const XPathNode *ContextNode)
{
   auto storage = BaseValue.map_storage;
   if (!storage) return XPathVal(kt::vector<XTag *>{});

   if (Specifier.kind IS XPathLookupSpecifierKind::Wildcard) {
      std::vector<XPathVal> concatenated;
      concatenated.reserve(storage->entries.size());
      for (const auto &entry : storage->entries) {
         concatenated.push_back(materialise_sequence_value(entry.value));
      }
      return concatenate_sequence_values(concatenated);
   }

   XPathVal lookup_key;
   if (Specifier.kind IS XPathLookupSpecifierKind::NCName) {
      lookup_key = XPathVal(Specifier.literal_value);
   }
   else if (Specifier.kind IS XPathLookupSpecifierKind::IntegerLiteral) {
      auto magnitude = parse_integer_magnitude(Specifier.literal_value);
      if (not magnitude) {
         record_error("FOAR0002: Map key exceeds the supported integer magnitude.", ContextNode, true);
         return XPathVal();
      }
      lookup_key = integer_result(XPathInteger(*magnitude));
   }
   else if (Specifier.kind IS XPathLookupSpecifierKind::Expression) {
      if (!Specifier.expression) {
         expression_unsupported = true;
         return XPathVal();
      }

      auto key_value = evaluate_expression(Specifier.expression.get(), CurrentPrefix);
      if (expression_unsupported) return XPathVal();

      auto atomised_key = atomize_singleton(*this, key_value, Specifier.expression.get(), "Lookup expression");
      if (!atomised_key.has_value()) return XPathVal();
      lookup_key = std::move(*atomised_key);
   }
   else {
      record_error("XPTY0004: Map lookup requires an NCName, integer, or expression key.", ContextNode, true);
      expression_unsupported = true;
      return XPathVal();
   }

   if (auto entry = find_map_entry(*storage, lookup_key)) return materialise_sequence_value(entry->value);

   return XPathVal(kt::vector<XTag *>{});
}

//********************************************************************************************************************
// Performs lookup semantics for array values including wildcard expansion.

XPathVal XPathEvaluator::lookup_array_value(const XPathVal &BaseValue, const XPathLookupSpecifier &Specifier,
   uint32_t CurrentPrefix, const XPathNode *ContextNode)
{
   auto storage = BaseValue.array_storage;
   if (!storage) return XPathVal(kt::vector<XTag *>{});

   if (Specifier.kind IS XPathLookupSpecifierKind::Wildcard) {
      std::vector<XPathVal> concatenated;
      concatenated.reserve(storage->members.size());
      for (const auto &member : storage->members) {
         concatenated.push_back(materialise_sequence_value(member));
      }
      return concatenate_sequence_values(concatenated);
   }

   std::optional<long long> resolved_index;
   if (Specifier.kind IS XPathLookupSpecifierKind::IntegerLiteral) {
      resolved_index = resolve_lookup_integer(Specifier.literal_value, *this, ContextNode, "Array lookup index");
   }
   else if (Specifier.kind IS XPathLookupSpecifierKind::Expression) {
      if (!Specifier.expression) {
         expression_unsupported = true;
         return XPathVal();
      }

      auto key_value = evaluate_expression(Specifier.expression.get(), CurrentPrefix);
      if (expression_unsupported) return XPathVal();

      auto atomised = atomize_singleton(*this, key_value, Specifier.expression.get(), "Array lookup index");
      if (!atomised.has_value()) return XPathVal();
      resolved_index = resolve_lookup_integer(atomised->to_string(), *this, Specifier.expression.get(), "Array lookup index");
   }
   else {
      record_error("XPTY0004: Array lookup requires an integer key or '*'.", ContextNode, true);
      expression_unsupported = true;
      return XPathVal();
   }

   if (!resolved_index.has_value()) return XPathVal();

   long long index_one_based = *resolved_index;
   if ((index_one_based < 1) or ((size_t)index_one_based > storage->members.size())) {
      auto detail = std::format("Array index {} is out of range.", index_one_based);
      auto message = xquery::errors::array_index_out_of_bounds(detail);
      record_error(message, ContextNode, true);
      expression_unsupported = true;
      return XPathVal();
   }

   size_t zero_based = (size_t)(index_one_based - 1);
   return materialise_sequence_value(storage->members[zero_based]);
}

//********************************************************************************************************************
// Performs lookup semantics for node sequences by selecting matching attributes or child elements.

XPathVal XPathEvaluator::lookup_nodeset_value(const XPathVal &BaseValue, const XPathLookupSpecifier &Specifier,
   uint32_t CurrentPrefix, const XPathNode *ContextNode)
{
   bool wildcard = (Specifier.kind IS XPathLookupSpecifierKind::Wildcard);
   std::string target = wildcard ? std::string() : Specifier.literal_value;

   std::vector<SequenceEntry> matched_entries;
   matched_entries.reserve(BaseValue.node_set.size());

   size_t item_count = for_sequence_length(BaseValue);
   for (size_t index = 0; index < item_count; ++index) {
      std::shared_ptr<XPathValue> composite;
      if (index < BaseValue.node_set_composite_values.size()) {
         composite = BaseValue.node_set_composite_values[index];
      }

      if (composite) {
         XPathVal composite_value(*composite);
         XPathVal composite_result;
         if (composite_value.Type IS XPVT::Map) {
            composite_result = lookup_map_value(composite_value, Specifier, CurrentPrefix, ContextNode);
         }
         else if (composite_value.Type IS XPVT::Array) {
            composite_result = lookup_array_value(composite_value, Specifier, CurrentPrefix, ContextNode);
         }
         else {
            continue;
         }

         if (expression_unsupported) return XPathVal();
         append_value_to_sequence(composite_result, matched_entries, next_constructed_node_id, constructed_nodes);
         continue;
      }

      if (not wildcard and (Specifier.kind != XPathLookupSpecifierKind::NCName)) {
         record_error("XPTY0004: Node lookup supports only NCName or '*' keys.", ContextNode, true);
         return XPathVal();
      }

      const XMLAttrib *attribute = (index < BaseValue.node_set_attributes.size()) ?
         BaseValue.node_set_attributes[index] : nullptr;
      XTag *node = (index < BaseValue.node_set.size()) ? BaseValue.node_set[index] : nullptr;
      if (attribute) continue; // Attribute nodes do not support lookup on their own
      if (!node) continue;

      auto collect_attribute = [&](XMLAttrib &Attrib) {
         SequenceEntry entry;
         entry.node = node;
         entry.attribute = &Attrib;
         entry.string_value = Attrib.Value;
         matched_entries.push_back(std::move(entry));
      };

      auto collect_child = [&](XTag &Child) {
         SequenceEntry entry;
         entry.node = &Child;
         entry.attribute = nullptr;
         entry.string_value = XPathVal::node_string_value(&Child);
         matched_entries.push_back(std::move(entry));
      };

      for (size_t attr_index = 1; attr_index < node->Attribs.size(); ++attr_index) {
         auto &attrib = node->Attribs[attr_index];
         if (!wildcard and (attrib.Name != target)) continue;
         collect_attribute(attrib);
      }

      for (auto &child : node->Children) {
         if (!child.isTag()) continue;
         if (!wildcard) {
            if (child.Attribs.empty()) continue;
            if (child.Attribs[0].Name != target) continue;
         }
         collect_child(child);
      }
   }

   if (matched_entries.empty()) return XPathVal(kt::vector<XTag *>{});

   return nodeset_from_sequence_entries(matched_entries);
}

//********************************************************************************************************************
// Atomise both operands, then dispatch temporal arithmetic or promote the numeric result type.

XPathVal XPathEvaluator::handle_binary_arithmetic(const XPathNode *Node, const XPathNode *Left, const XPathNode *Right,
   uint32_t CurrentPrefix, BinaryOperationKind OpKind)
{
   auto left_value = evaluate_expression(Left, CurrentPrefix);
   if (expression_unsupported) return XPathVal();
   auto right_value = evaluate_expression(Right, CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   if (not for_sequence_length(left_value) or not for_sequence_length(right_value)) return XPathVal(NODES{});

   if (not prepare_arithmetic_operand(*this, left_value, Left) or
       not prepare_arithmetic_operand(*this, right_value, Right)) return XPathVal();
   if ((left_value.Type != XPVT::Number) or (right_value.Type != XPVT::Number)) {
      return temporal_arithmetic(left_value, right_value, OpKind, context);
   }

   return numeric_arithmetic(*this, left_value, right_value, OpKind, Node);
}

//********************************************************************************************************************
// General comparisons convert an untyped operand according to its partner.  Value comparisons treat explicit
// xs:untypedAtomic values as strings.  Retain numeric coercion for XML attribute predicates such as @price gt 5.

static bool promote_comparison_item(XPathVal &Item, const XPathVal &Other, bool General, bool Attribute,
   const XPathContext &Context, std::string &Error)
{
   using Type = xml::schema::SchemaType;
   // Host resolvers may infer numbers from text, while XML callers also compare canonical QName strings.
   if (General and Item.host_parameter and (Item.Type IS XPVT::Number) and
       (Other.get_schema_type() IS Type::XPathString)) {
      Item = XPathVal(Item.to_string());
      return true;
   }
   if (General and (Item.get_schema_type() IS Type::XSQName) and (Other.Type IS XPVT::String) and
       (Other.get_schema_type() IS Type::XPathString) and Other.StringValue.starts_with("Q{")) {
      Item.set_schema_type(nullptr);
      return true;
   }
   if (Item.get_schema_type() != Type::XSUntypedAtomic) return true;
   auto target = atomic_type(Other);
   if ((target IS Type::XSUntypedAtomic) or (target IS Type::XSString) or
       (not General and not ((Attribute or Item.host_parameter) and (target IS Type::XSDouble)))) {
      Item.set_schema_type(nullptr);
      return true;
   }

   auto descriptor = xml::schema::registry().find_descriptor(target);
   if (not descriptor) return false;
   auto result = cast_atomic_value(Item, descriptor, Context, false, Error);
   if (not result) return false;
   Item = std::move(*result);
   return true;
}

//********************************************************************************************************************
// General comparisons are existential, including !=. Value and node comparisons accept at most one item per side.

XPathVal XPathEvaluator::handle_binary_comparison(const XPathNode *Node, const XPathNode *Left, const XPathNode *Right,
   uint32_t CurrentPrefix, BinaryOperationKind OpKind)
{
   using Op = BinaryOperationKind;
   auto left_value = evaluate_expression(Left, CurrentPrefix);
   if (expression_unsupported) return XPathVal();
   auto right_value = evaluate_expression(Right, CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   const bool general = (OpKind >= Op::GENERAL_EQ) and (OpKind <= Op::GENERAL_GE);
   const bool equality = (OpKind IS Op::GENERAL_EQ) or (OpKind IS Op::GENERAL_NE) or
      (OpKind IS Op::VALUE_EQ) or (OpKind IS Op::VALUE_NE);
   const size_t left_count = for_sequence_length(left_value);
   const size_t right_count = for_sequence_length(right_value);
   if (not left_count or not right_count) return general ? XPathVal(false) : XPathVal(NODES{});
   if (not general and ((left_count > 1) or (right_count > 1))) {
      record_error("XPTY0004: Comparison requires singleton operands.", Node, true);
      return XPathVal();
   }

   if ((OpKind IS Op::NODE_IS) or (OpKind IS Op::NODE_BEFORE) or (OpKind IS Op::NODE_AFTER)) {
      if (not is_node_item(left_value, 0) or not is_node_item(right_value, 0)) {
         record_error("XPTY0004: Node comparison requires node operands.", Node, true);
         return XPathVal();
      }

      auto *left = left_value.node_set.front();
      auto *right = right_value.node_set.front();
      auto *a = left_value.node_set_attributes.empty() ? nullptr : left_value.node_set_attributes.front();
      auto *b = right_value.node_set_attributes.empty() ? nullptr : right_value.node_set_attributes.front();
      if (OpKind IS Op::NODE_IS) return XPathVal((left IS right) and (a IS b));

      if (OpKind IS Op::NODE_AFTER) {
         std::swap(left, right);
         std::swap(a, b);
      }
      return XPathVal(axis_evaluator.is_before_in_document_order(left, right, a, b));
   }

   auto is_attribute = [](const XPathVal &Value, size_t Index) {
      return (Index < Value.node_set_attributes.size()) and Value.node_set_attributes[Index];
   };
   auto matches = [OpKind](std::partial_ordering Order) {
      switch (OpKind) {
         case Op::GENERAL_EQ: case Op::VALUE_EQ: return Order IS 0;
         case Op::GENERAL_NE: case Op::VALUE_NE: return Order != 0;
         case Op::GENERAL_LT: case Op::VALUE_LT: return Order < 0;
         case Op::GENERAL_LE: case Op::VALUE_LE: return Order <= 0;
         case Op::GENERAL_GT: case Op::VALUE_GT: return Order > 0;
         case Op::GENERAL_GE: case Op::VALUE_GE: return Order >= 0;
         default: return false;
      }
   };

   for (size_t i = 0; i < left_count; ++i) {
      for (size_t j = 0; j < right_count; ++j) {
         if (sandboxed() and not charge_sandbox_steps(1)) return XPathVal();
         auto left = atomise_sequence_item(left_value, i);
         auto right = atomise_sequence_item(right_value, j);
         std::string error;
         if ((left.Type IS XPVT::Map) or (right.Type IS XPVT::Map)) {
            record_error("FOTY0013: Maps cannot be atomised for comparison.", Node, true);
            return XPathVal();
         }
         if (not promote_comparison_item(left, right, general, is_attribute(left_value, i), context, error) or
             not promote_comparison_item(right, left, general, is_attribute(right_value, j), context, error)) {
            record_error(error, Node, true);
            return XPathVal();
         }
         int offset = xml::schema::is_date_or_time(left.get_schema_type()) ?
            current_date_time().timezone_offset_minutes : 0;
         auto order = compare_atomic_values(left, right, equality, offset);
         if (not order) {
            record_error("XPTY0004: Incompatible operand types for comparison.", Node, true);
            return XPathVal();
         }
         if (matches(*order)) return XPathVal(true);
      }
   }
   return XPathVal(false);
}

//********************************************************************************************************************
// Evaluates a UNARY_OP node and returns the computed value.
//
// Unary operators support numeric negation and logical not.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::UNARY_OP.
// - Node must provide one operand child.
//
// **Behaviour**:
// - Evaluates the operand before applying the requested unary operator.
// - Uses cached operator metadata when available before falling back to runtime string mapping.
// - Promotes integer subtypes to xs:integer for unary arithmetic and uses the effective boolean value for not.
//
// **Returns**:
// - On success: XPathVal containing the transformed value.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `- $value`, `not($predicate)`.
//
// **Related**:
// - XQuery spec section 3.4.1.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() for the operand.

XPathVal XPathEvaluator::handle_unary_op(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (Node->child_count() IS 0) {
      expression_unsupported = true;
      return XPathVal();
   }

   auto *operand_node = Node->get_child(0);
   if (not operand_node) {
      expression_unsupported = true;
      return XPathVal();
   }

   auto operand = evaluate_expression(operand_node, CurrentPrefix);
   if (expression_unsupported) return XPathVal();

   auto operation = Node->get_value_view();
   UnaryOperationKind op_kind;

   if (auto cached_kind = Node->get_cached_unary_kind(); cached_kind.has_value()) {
      op_kind = *cached_kind;
   }
   else {
      op_kind = lookup_unary_operator_kind(operation).value_or(UnaryOperationKind::UNKNOWN);
      if (is_trace_enabled()) {
         kt::Log log("XPath");
         log.msg(VLF::TRACE, "Unary operator cache miss for '%.*s'", (int)operation.size(), operation.data());
      }
   }

   switch (op_kind) {
      case UnaryOperationKind::PLUS:
      case UnaryOperationKind::NEGATE: {
         using Type = xml::schema::SchemaType;
         if (not for_sequence_length(operand)) return XPathVal(NODES{});
         if (not prepare_arithmetic_operand(*this, operand, Node)) return XPathVal();
         if (operand.Type != XPVT::Number) {
            record_error("XPTY0004: Unary arithmetic requires a number.", Node, true);
            return XPathVal();
         }
         if (operand.schema_type_info and (operand.get_schema_type() != Type::XSInteger) and
             operand.schema_type_info->is_derived_from(Type::XSInteger)) {
            operand.set_schema_type(xml::schema::registry().find_descriptor(Type::XSInteger));
         }
         if (op_kind IS UnaryOperationKind::NEGATE) operand.NumberValue = -operand.NumberValue;
         return operand;
      }
      case UnaryOperationKind::LOGICAL_NOT:
         return XPathVal(not effective_boolean_value(operand, context));
      default:
         expression_unsupported = true;
         return XPathVal();
   }
}

//********************************************************************************************************************
// Evaluates an EXPRESSION wrapper node and returns the computed value.
//
// Wrapper nodes encapsulate a single child expression introduced during parsing.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::EXPRESSION.
// - Node must supply at least one child expression.
//
// **Behaviour**:
// - Evaluates the first child expression directly.
// - Propagates `expression_unsupported` when the child evaluation fails.
//
// **Returns**:
// - On success: XPathVal produced by the child expression.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - Parenthesised sub-expressions such as `(1 + 2)`.
//
// **Related**:
// - XQuery spec section 3.3.1.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() for the child node.

XPathVal XPathEvaluator::handle_expression_wrapper(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (auto *child = Node->get_child(0)) return evaluate_expression(child, CurrentPrefix);
   expression_unsupported = true;
   return XPathVal();
}

//********************************************************************************************************************
// Evaluates a VARIABLE_REFERENCE node and returns the computed value.
//
// Variable reference nodes resolve variables declared in the static or dynamic context.
//
// **Preconditions**:
// - Node must be non-null.
// - Node type must match XQueryNodeType::VARIABLE_REFERENCE.
// - Node value must contain the QName of the referenced variable.
//
// **Behaviour**:
// - Resolves the variable via resolve_variable_value().
// - Evaluates deferred initialisers when a variable has an inline expression.
// - Records dynamic errors if the variable is not defined.
//
// **Returns**:
// - On success: XPathVal bound to the variable.
// - On failure: Empty XPathVal with `expression_unsupported` set.
//
// **Examples**:
// - `$price` inside FLWOR expressions.
//
// **Related**:
// - XQuery spec section 2.1.1.
// - Called from: evaluate_expression().
// - May recursively call: evaluate_expression() for deferred initialisers.

XPathVal XPathEvaluator::handle_variable_reference(const XPathNode *Node, uint32_t CurrentPrefix)
{
   XPathVal resolved_value;
   auto variable_name = Node->get_value_view();
   auto error = resolve_variable_value(variable_name, CurrentPrefix, resolved_value, Node);
   if (!error) {
      return resolved_value;
   }
   else if (error != ERR::Search) return XPathVal();

   kt::Log log("XPath");

   if (is_trace_enabled()) {
      log.msg(VLF::TRACE, "Variable lookup failed for '%s'", Node->value.c_str());
      if (context.variables and context.variables->empty() IS false) {
         std::string binding_list;
         auto it = context.variables->begin();
         if (it != context.variables->end()) {
            binding_list = it->first;
            ++it;
            for (; it != context.variables->end(); ++it) {
               binding_list.append(", ");
               binding_list.append(it->first);
            }
         }
         log.msg(VLF::TRACE, "Context bindings available: [%s]", binding_list.c_str());
      }
   }

   if (xml and query_root and (query_root->type IS XQueryNodeType::LOCATION_PATH)) expression_unsupported = true;
   else record_error(std::format("XPST0008: Variable ${} is not in scope.", variable_name), Node, true);
   return XPathVal();
}

//********************************************************************************************************************
// Dispatch one expression after checking the sandbox budget and recursion depth.

XPathVal XPathEvaluator::evaluate_expression(const XPathNode *ExprNode, uint32_t CurrentPrefix)
{
   const bool limited = sandboxed();
   if (limited) {
      if (expression_unsupported or not charge_sandbox_steps(1)) return XPathVal();
      if (eval_depth >= 64U) {
         fail_sandbox("Evaluation depth limit exceeded in sandbox mode.");
         return XPathVal();
      }
   }
   else if (eval_depth >= 512U) {
      record_error("XQDY0054: Maximum evaluation depth exceeded.", ExprNode, true);
      return XPathVal();
   }
   ++eval_depth;
   auto leave = kt::Defer([&] { --eval_depth; });

   if (not ExprNode) {
      record_error("Unsupported XPath expression: empty node", (const XPathNode *)nullptr, true);
      return XPathVal();
   }

   switch (ExprNode->type) {
      case XQueryNodeType::EMPTY_SEQUENCE:
         return handle_empty_sequence(ExprNode, CurrentPrefix);
      case XQueryNodeType::NUMBER:
         return handle_number(ExprNode, CurrentPrefix);
      case XQueryNodeType::LITERAL:
         return handle_literal(ExprNode, CurrentPrefix);
      case XQueryNodeType::MAP_CONSTRUCTOR:
         return handle_map_constructor(ExprNode, CurrentPrefix);
      case XQueryNodeType::ARRAY_CONSTRUCTOR:
         return handle_array_constructor(ExprNode, CurrentPrefix);
      case XQueryNodeType::LOOKUP_EXPRESSION:
         return handle_lookup_expression(ExprNode, CurrentPrefix);
      case XQueryNodeType::CASTABLE_EXPRESSION:
      case XQueryNodeType::CAST_EXPRESSION:
         return handle_cast_expression(ExprNode, CurrentPrefix);
      case XQueryNodeType::TREAT_AS_EXPRESSION:
         return handle_treat_as_expression(ExprNode, CurrentPrefix);
      case XQueryNodeType::INSTANCE_OF_EXPRESSION:
         return handle_instance_of_expression(ExprNode, CurrentPrefix);
      case XQueryNodeType::TRY_CATCH_EXPRESSION:
         return handle_try_catch(ExprNode, CurrentPrefix);
      case XQueryNodeType::TYPESWITCH_EXPRESSION:
         return handle_typeswitch_expression(ExprNode, CurrentPrefix);
      case XQueryNodeType::DIRECT_ELEMENT_CONSTRUCTOR:
         return evaluate_direct_element_constructor(ExprNode, CurrentPrefix);
      case XQueryNodeType::COMPUTED_ELEMENT_CONSTRUCTOR:
         return evaluate_computed_element_constructor(ExprNode, CurrentPrefix);
      case XQueryNodeType::COMPUTED_ATTRIBUTE_CONSTRUCTOR:
         return evaluate_computed_attribute_constructor(ExprNode, CurrentPrefix);
      case XQueryNodeType::TEXT_CONSTRUCTOR:
         return evaluate_text_constructor(ExprNode, CurrentPrefix);
      case XQueryNodeType::COMMENT_CONSTRUCTOR:
         return evaluate_comment_constructor(ExprNode, CurrentPrefix);
      case XQueryNodeType::PI_CONSTRUCTOR:
         return evaluate_pi_constructor(ExprNode, CurrentPrefix);
      case XQueryNodeType::DOCUMENT_CONSTRUCTOR:
         return evaluate_document_constructor(ExprNode, CurrentPrefix);
      case XQueryNodeType::STEP:
      case XQueryNodeType::LOCATION_PATH:
         return evaluate_path_expression_value(ExprNode, CurrentPrefix);
      case XQueryNodeType::PATH:
         return handle_path(ExprNode, CurrentPrefix);
      case XQueryNodeType::UNION:
         return handle_union_node(ExprNode, CurrentPrefix);
      case XQueryNodeType::FUNCTION_CALL:
         return evaluate_function_call(ExprNode, CurrentPrefix);
      case XQueryNodeType::CONDITIONAL:
         return handle_conditional(ExprNode, CurrentPrefix);
      case XQueryNodeType::LET_EXPRESSION:
         return handle_let_expression(ExprNode, CurrentPrefix);
      case XQueryNodeType::FOR_EXPRESSION:
         return handle_for_expression(ExprNode, CurrentPrefix);
      case XQueryNodeType::QUANTIFIED_EXPRESSION:
         return handle_quantified_expression(ExprNode, CurrentPrefix);
      case XQueryNodeType::FILTER:
         return handle_filter(ExprNode, CurrentPrefix);
      case XQueryNodeType::UNARY_OP:
         return handle_unary_op(ExprNode, CurrentPrefix);
      case XQueryNodeType::BINARY_OP:
         return handle_binary_op(ExprNode, CurrentPrefix);
      case XQueryNodeType::EXPRESSION:
         return handle_expression_wrapper(ExprNode, CurrentPrefix);
      case XQueryNodeType::VARIABLE_REFERENCE:
         return handle_variable_reference(ExprNode, CurrentPrefix);
      case XQueryNodeType::FLWOR_EXPRESSION:
         return evaluate_flwor_pipeline(ExprNode, CurrentPrefix);
      default:
         break;
   }

   if (is_trace_enabled()) {
      kt::Log log("XPath");
      log.msg(VLF::TRACE, "Unsupported expression node type: %d", int(ExprNode->type));
   }

   expression_unsupported = true;
   return XPathVal();
}
