// XPath Evaluator Detail - Shared Utilities

#pragma once

#include "../../xml/xpath_value.h"
#include "checked_arith.h"

#include <compare>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

struct XPathContext;
struct XPathNode;
class XPathEvaluator;
class extXML;
enum class BinaryOperationKind;

std::shared_ptr<xml::schema::SchemaTypeDescriptor> schema_descriptor_for_value(const XPathVal &Value);
bool should_compare_as_boolean(const XPathVal &Left, const XPathVal &Right);
bool should_compare_as_numeric(const XPathVal &Left, const XPathVal &Right);

XPathVal decimal_product(XPathEvaluator &Evaluator, const XPathVal &Left, const XPathVal &Right);
XPathVal decimal_sum(const XPathVal &Left, const XPathVal &Right, bool Subtract);
XPathVal decimal_quotient(XPathInteger Dividend, XPathInteger Divisor);
XPathVal decimal_average(const XPathVal &Sum, size_t Count);
XPathVal integer_result(double Number);
XPathVal integer_result(XPathInteger Number);
std::optional<XPathInteger> exact_integer(const XPathVal &Value);
bool numeric_equal(double Left, double Right);
std::strong_ordering compare_base64_binary(std::string_view Left, std::string_view Right);

inline int base64_digit(char Ch)
{
   if ((Ch >= 'A') and (Ch <= 'Z')) return Ch - 'A';
   if ((Ch >= 'a') and (Ch <= 'z')) return Ch - 'a' + 26;
   if ((Ch >= '0') and (Ch <= '9')) return Ch - '0' + 52;
   if (Ch IS '+') return 62;
   if (Ch IS '/') return 63;
   return -1;
}

void store_value_in_sequence(const XPathVal &Value, XPathValueSequence &Sequence, const XPathVal *NumericKey = nullptr);
XPathVal restore_sequence_item(const XPathValueSequence &Sequence);
XPathVal map_entry_key(const XPathMapEntry &Entry);
XPathMapEntry * find_map_entry(XPathMapStorage &Storage, const XPathVal &Key);
void put_map_entry(XPathMapStorage &Storage, const XPathVal &Key, const XPathVal &Value);

struct XPathOrderComparatorOptions {
   bool descending = false;
   bool has_empty_mode = false;
   bool empty_is_greatest = false;
   bool has_collation = false;
   std::string collation_uri;
};

bool xpath_collation_supported(const std::string &Uri);
bool xpath_order_key_is_empty(const XPathVal &Value);
int xpath_compare_order_keys(const XPathVal &LeftValue, bool LeftEmpty, const XPathVal &RightValue,
   bool RightEmpty, const XPathOrderComparatorOptions &Options);

// The first XML declaration represents the document when the host supplies a document without a tag index.
inline bool is_xml_declaration(const XTag *Node)
{
   return Node and ((Node->Flags & XTF::INSTRUCTION) != XTF::NIL) and not Node->ParentID and
      not Node->Attribs.empty() and (Node->Attribs.front().Name IS "?xml");
}

// Mapped and constructed documents have an explicit root that owns their children.
inline bool is_document_wrapper(const XTag *Node)
{
   return Node and not Node->ParentID and not Node->Attribs.empty() and (Node->Attribs.front().Name IS "#document");
}

// Retained comments and text have no tag name but are still children of the document.
inline bool is_document_child(const XTag &Node)
{
   return ((Node.Flags & XTF::NOTATION) IS XTF::NIL) and not is_xml_declaration(&Node);
}

// String and whitespace utilities
std::optional<double> parse_ieee_lexical_double(std::string_view Value);
bool is_space_character(char Ch) noexcept;
std::string_view trim_view(std::string_view Text);

// QName construction and namespace resolution
std::string xpath_lexical_string(const XPathVal &Value);
std::string find_in_scope_namespace(const XTag *Node, extXML *Document, std::string_view Prefix);
[[nodiscard]] std::optional<std::string> resolve_namespace_uri(const XPathContext &Context, std::string_view Prefix);
std::optional<std::string> resolve_default_element_namespace(const XPathContext &Context);
bool is_valid_ncname(std::string_view Value);

struct ParsedQName {
   bool valid = false;
   std::string prefix;
   std::string local;
   std::string namespace_uri;
};

ParsedQName parse_qname(std::string_view Value, bool IsQName = false);
bool parse_qname_lexical_value(std::string_view Value, std::string &Prefix, std::string &Local);
std::string canonicalise_qname_value(std::string_view NamespaceURI, std::string_view Prefix, std::string_view Local);

// Function conversion and operator argument handling
bool convert_function_value(XPathEvaluator &Evaluator, XPathVal &Value, std::string_view Declaration,
   const XPathNode *Node);
std::string document_string_value(extXML *Document, XTag *Root);
std::string nodeset_item_string(const XPathVal &Value, size_t Index);
std::string node_set_string_value(const XPathVal &Value, size_t Index);
xml::schema::SchemaType promoted_numeric_type(xml::schema::SchemaType Left, xml::schema::SchemaType Right);
xml::schema::SchemaType atomic_type(const XPathVal &Value);
std::pair<int64_t, double> duration_magnitude(const std::string &Text);
XPathVal temporal_arithmetic(const XPathVal &Left, const XPathVal &Right, BinaryOperationKind OpKind,
   const XPathContext &Context);
XPathVal atomise_sequence_item(const XPathVal &Value, size_t Index);
std::optional<std::partial_ordering> compare_atomic_values(const XPathVal &Left, const XPathVal &Right,
   bool Equality, int ImplicitOffset);
bool effective_boolean_value(const XPathVal &Value, const XPathContext &Context);
bool compare_xpath_values(const XPathVal &LeftValue, const XPathVal &RightValue);

bool is_node_item(const XPathVal &Value, size_t Index);
size_t for_sequence_length(const XPathVal &Value);
void apply_host_type(const XPathValue &Source, XPathVal &Value);
bool is_single_integer(const XPathVal &Value);
XPathVal for_sequence_item(const XPathVal &Value, size_t Index);
void append_for_result(XPathVal &Result, const XPathVal &Value);
XPathVal finish_for_result(XPathVal Result);
