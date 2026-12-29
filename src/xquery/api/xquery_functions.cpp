// Shared result construction, sequence access and diagnostics for built-in XPath functions.

#include "../functions/func_common.h"

//********************************************************************************************************************
// Mark integer results before they are combined with other numeric types.

XPathVal integer_result(double Number)
{
   XPathVal result(Number);
   result.set_schema_type(xml::schema::registry().find_descriptor(xml::schema::SchemaType::XSInteger));
   return result;
}

//********************************************************************************************************************
// Retrieves the string representation of a sequence item at the specified index. For node sets, checks string
// values, override, attributes, and nodes in order. For scalars, returns string representation only if index is 0.

std::string sequence_item_string(const XPathVal &Value, size_t Index)
{
   if (Value.Type IS XPVT::NodeSet) {
      if (Index < Value.node_set_string_values.size()) return Value.node_set_string_values[Index];

      bool use_override = Value.node_set_string_override.has_value() and (Index IS 0) and
         Value.node_set_string_values.empty();
      if (use_override) return *Value.node_set_string_override;

      if (Index < Value.node_set_attributes.size()) {
         const XMLAttrib *attribute = Value.node_set_attributes[Index];
         if (attribute) return attribute->Value;
      }

      if (Index < Value.node_set.size()) {
         XTag *node = Value.node_set[Index];
         if (node) return XPathVal::node_string_value(node);
      }

      return std::string();
   }

   return Value.to_string();
}

//********************************************************************************************************************
// Appends a single sequence item (at the specified index) to the SequenceBuilder, accumulating nodes, attributes,
// and string values simultaneously to maintain parallel structures.

static void append_sequence_item(const XPathVal &Value, size_t Index, SequenceBuilder &Builder)
{
   XTag *node = nullptr;
   if (Index < Value.node_set.size()) node = Value.node_set[Index];
   Builder.nodes.push_back(node);

   const XMLAttrib *attribute = nullptr;
   if (Index < Value.node_set_attributes.size()) attribute = Value.node_set_attributes[Index];
   Builder.attributes.push_back(attribute);

   std::string entry = sequence_item_string(Value, Index);
   Builder.strings.push_back(entry);
   if ((Index < Value.node_set_composite_values.size()) and Value.node_set_composite_values[Index]) {
      Builder.typed_items.resize(Builder.nodes.size());
      Builder.typed_items.back() = Value.node_set_composite_values[Index];
      if (auto type = Value.item_type(Index)) {
         Builder.item_types.resize(Builder.nodes.size());
         Builder.item_types.back() = type;
      }
   }
}

//********************************************************************************************************************
// Append every item, including zero-length strings. Only an empty sequence contributes no items.

void append_value_to_sequence(const XPathVal &Value, SequenceBuilder &Builder)
{
   if (Value.Type IS XPVT::NodeSet) {
      size_t length = for_sequence_length(Value);
      for (size_t index = 0; index < length; ++index) append_sequence_item(Value, index, Builder);
      return;
   }

   Builder.nodes.push_back(nullptr);
   Builder.attributes.push_back(nullptr);
   Builder.strings.push_back(xpath_lexical_string(Value));
   Builder.typed_items.resize(Builder.nodes.size());
   Builder.typed_items.back() = std::make_shared<XPathValue>(Value);
   if (Value.has_schema_info()) {
      Builder.item_types.resize(Builder.nodes.size());
      Builder.item_types.back() = Value.schema_type_info;
   }
}

//********************************************************************************************************************
// Constructs an XPathVal node set from accumulated SequenceBuilder contents. Optimises single string values by
// setting the string override flag. Returns the finalised sequence value.

XPathVal make_sequence_value(SequenceBuilder &&Builder)
{
   XPathVal result;
   result.Type = XPVT::NodeSet;
   result.node_set = std::move(Builder.nodes);
   result.node_set_attributes = std::move(Builder.attributes);
   result.node_set_string_values = std::move(Builder.strings);
   if (not Builder.typed_items.empty()) {
      Builder.typed_items.resize(result.node_set.size());
      result.node_set_composite_values = std::move(Builder.typed_items);
      result.item_types = std::move(Builder.item_types);
   }

   if ((result.node_set_string_values.size() IS 1) and result.node_set.empty() and
       result.node_set_attributes.empty()) {
      result.node_set_string_override = result.node_set_string_values[0];
   }

   return result;
}

//********************************************************************************************************************
// Extracts a single item from an XPathVal sequence at the specified index. Returns empty if index is out of bounds
// (for node sets) or out of range (for scalars). Optimises single-item node set with string override flag.

XPathVal extract_sequence_item(const XPathVal &Value, size_t Index)
{
   if (Value.Type IS XPVT::NodeSet) {
      size_t length = for_sequence_length(Value);
      if (Index >= length) return XPathVal();

      XPathVal result;
      result.Type = XPVT::NodeSet;

      XTag *node = nullptr;
      if (Index < Value.node_set.size()) node = Value.node_set[Index];
      result.node_set.push_back(node);

      const XMLAttrib *attribute = nullptr;
      if (Index < Value.node_set_attributes.size()) attribute = Value.node_set_attributes[Index];
      result.node_set_attributes.push_back(attribute);

      std::string entry = sequence_item_string(Value, Index);
      result.node_set_string_values.push_back(entry);
      if ((Index < Value.node_set_composite_values.size()) and Value.node_set_composite_values[Index]) {
         result.node_set_composite_values.push_back(Value.node_set_composite_values[Index]);
         result.set_schema_type(Value.item_type(Index));
      }

      bool use_override = Value.node_set_string_override.has_value() and (Index IS 0) and
         Value.node_set_string_values.empty();
      if (use_override or (result.node_set_string_values.size() IS 1 and result.node_set.empty() and
         result.node_set_attributes.empty())) {
         result.node_set_string_override = entry;
      }

      return result;
   }

   if (not Index) return Value;
   return XPathVal();
}

//********************************************************************************************************************

void record_function_error(const XPathContext &Context, std::string_view Message)
{
   if (Context.eval) Context.eval->record_error(Message, nullptr, true);
   else if (Context.expression_unsupported) *Context.expression_unsupported = true;
}
