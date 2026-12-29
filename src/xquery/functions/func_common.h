// Private helpers shared by the built-in XPath functions.

#pragma once

#include "../api/xquery_functions.h"
#include "../eval/eval_detail.h"

//********************************************************************************************************************
// Accumulates nodes, attributes, string values and typed items during sequence construction.

struct SequenceBuilder
{
   NODES nodes;
   std::vector<const XMLAttrib *> attributes;
   std::vector<std::string> strings;
   std::vector<std::shared_ptr<XPathValue>> typed_items;
   std::vector<XPathVal::Descriptor> item_types;
};

XPathVal integer_result(double Number);
std::string sequence_item_string(const XPathVal &Value, size_t Index);
void append_value_to_sequence(const XPathVal &Value, SequenceBuilder &Builder);
XPathVal make_sequence_value(SequenceBuilder &&Builder);
XPathVal extract_sequence_item(const XPathVal &Value, size_t Index);
void record_function_error(const XPathContext &Context, std::string_view Message);
XPathVal duration_result(double Amount, bool YearMonth, const XPathContext &Context);

//********************************************************************************************************************
// An omitted argument uses the focus. An explicit empty sequence supplies neither a node nor an attribute.

struct NodeTarget {
   XTag *node;
   const XMLAttrib *attribute;
};

inline NodeTarget node_target(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.empty()) return { Context.context_node, Context.attribute_node };
   const auto &value = Args.front();
   return { value.node_set.empty() ? nullptr : value.node_set.front(),
      value.node_set_attributes.empty() ? nullptr : value.node_set_attributes.front() };
}

inline std::string context_string(const XPathContext &Context)
{
   if (Context.attribute_node) return Context.attribute_node->Value;
   if (Context.atomic_item) return Context.atomic_item->to_string();
   if (not Context.context_node or is_xml_declaration(Context.context_node)) {
      return document_string_value(Context.xml, Context.eval ? Context.eval->absolute_root_node : nullptr);
   }
   return XPathVal::node_string_value(Context.context_node);
}

// Clamp the one-based position before converting it to a zero-based sequence or array index.

inline size_t compute_insert_index(const XPathVal &IndexArg, size_t Length)
{
   if (not for_sequence_length(IndexArg)) return 0;
   double position = extract_sequence_item(IndexArg, 0).to_number();
   if (std::isnan(position) or (position <= 1)) return 0;
   if (position > double(Length)) return Length;
   return size_t(position) - 1;
}
