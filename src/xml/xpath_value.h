// XPath Value System Interface
//
// Defines the XPathVal class, which represents typed values in XPath evaluation.  XPathVal extends the public
// XPathValue interface with implementation-specific functionality for type conversions, node-set operations,
// and schema integration.
//
// This class provides:
//   - Type conversion methods for XPath's four basic types (node-set, string, number, boolean)
//   - Schema-aware type information
//   - Node-set string and numeric value extraction
//   - Format functions for XPath numeric output
//
// The value system ensures consistent type coercion semantics across XPath operations whilst integrating with
// XML Schema type descriptors for enhanced type awareness in XPath 2.0 expressions.

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <kotuku/main.h>
#include <kotuku/modules/xml.h>
#include <kotuku/modules/xquery.h>

using NODES = kt::vector<XTag *>;

namespace xml::schema {

enum class SchemaType;
class SchemaTypeDescriptor;
class SchemaTypeRegistry;
[[nodiscard]] SchemaType schema_type_for_xpath(XPVT) noexcept;
[[nodiscard]] bool is_numeric(SchemaType) noexcept;
SchemaTypeRegistry & registry();

} // namespace

class XPathVal : public XPathValue
{
   public:
   std::shared_ptr<xml::schema::SchemaTypeDescriptor> schema_type_info;
   bool host_parameter = false; // Host variables can carry lexical numbers without an XQuery type annotation.

   // Public XPathValue items retain their storage kind only.  Keep schema annotations alongside them internally.
   using Descriptor = std::shared_ptr<xml::schema::SchemaTypeDescriptor>;
   std::vector<Descriptor> item_types;

   Descriptor item_type(size_t Index) const {
      return Index < item_types.size() ? item_types[Index] : schema_type_info;
   }

   void set_item_type(size_t Index, const Descriptor &TypeInfo) {
      if (not TypeInfo) return;
      if (item_types.size() <= Index) item_types.resize(Index + 1);
      item_types[Index] = TypeInfo;
   }

   // Constructors

   XPathVal() : XPathValue(XPVT::Boolean) {}
   explicit XPathVal(const XPathValue &Source) : XPathValue(Source) {}
   explicit XPathVal(bool value) : XPathValue(XPVT::Boolean) { NumberValue = value ? 1.0 : 0.0; }
   explicit XPathVal(double value) : XPathValue(XPVT::Number) { NumberValue = value; }
   explicit XPathVal(std::string value) : XPathValue(XPVT::String) { StringValue = std::move(value); }
   explicit XPathVal(XPVT ValueType, std::string value) : XPathValue(ValueType) { StringValue = std::move(value); }

   explicit XPathVal(const kt::vector<XTag *> &Nodes, std::optional<std::string> NodeSetString = std::nullopt,
      std::vector<std::string> NodeSetStrings = {}, std::vector<const XMLAttrib *> NodeSetAttributes = {})
      : XPathValue(Nodes, NodeSetString, NodeSetStrings, NodeSetAttributes) {}

   // Methods

   bool to_boolean() const;
   double to_number() const;
   std::string to_string() const;
   NODES to_node_set() const;
   bool is_empty() const;
   size_t size() const;
   bool has_schema_info() const;
   void set_schema_type(std::shared_ptr<xml::schema::SchemaTypeDescriptor> TypeInfo);
   xml::schema::SchemaType get_schema_type() const;

   static double node_set_number(const XPathValue &Value);
   static std::string node_string_value(XTag *Node);
   static double string_to_number(const std::string &Value);
};

std::optional<uint64_t> xpath_integer_magnitude(double Value, std::string_view Magnitude);
std::string format_xpath_number(double Value, xml::schema::SchemaType Family, std::string_view Magnitude = {});
std::optional<bool> parse_schema_boolean(std::string_view Value, bool Trim = true);
XPathVal xpath_nodeset_from_components(kt::vector<XTag *>, std::vector<const XMLAttrib *> Attributes = {},
   std::vector<std::string> Strings = {}, std::optional<std::string> Override = std::nullopt);
XPathVal xpath_nodeset_singleton(XTag *, const XMLAttrib *, std::string);
