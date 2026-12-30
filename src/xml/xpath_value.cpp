//********************************************************************************************************************
// XPath Value System Implementation
//
// Implements the XPathVal class and value conversion functions for XPath evaluation.  This file provides the core
// value model used throughout XPath processing, handling conversions between node-sets, strings, numbers, and
// booleans according to XPath 2.0 specifications.
//
// Key functionality:
//   - Type conversion methods (to_boolean, to_number, to_string, to_node_set)
//   - Node-set string value extraction
//   - Numeric conversion with NaN and infinity handling
//   - Schema type integration
//   - String normalisation and formatting for XPath numeric output
//
// The implementation ensures consistent type coercion semantics across all XPath operations, integrating with
// the schema type system for enhanced type awareness in XPath 2.0 expressions.

#include "xpath_value.h"

#include <kotuku/modules/xml.h>

#include "schema/schema_types.h"

#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <charconv>
#include <string>
#include <string_view>

namespace
{
   std::string_view trim_view(std::string_view Value) noexcept
   {
      auto start = Value.find_first_not_of(" \t\r\n");
      if (start IS std::string_view::npos) return std::string_view();

      auto end = Value.find_last_not_of(" \t\r\n");
      return Value.substr(start, end - start + 1);
   }

   void append_node_text(XTag *Node, std::string &Output)
   {
      if (!Node) return;

      if (Node->isContent()) {
         if ((!Node->Attribs.empty()) and Node->Attribs[0].isContent()) {
            Output.append(Node->Attribs[0].Value);
         }

         for (auto &child : Node->Children) {
            append_node_text(&child, Output);
         }

         return;
      }

      for (auto &child : Node->Children) {
         if (child.Attribs.empty() or ((child.Flags & (XTF::COMMENT | XTF::INSTRUCTION)) != XTF::NIL)) continue;

         if (child.Attribs[0].isContent()) {
            Output.append(child.Attribs[0].Value);
         }
         else append_node_text(&child, Output);
      }
   }
}

// The public double is also the fallback for host integers. Only use retained digits that
// describe that double, including UINT64_MAX which rounds up to 2^64.

std::optional<uint64_t> xpath_integer_magnitude(double Value, std::string_view Magnitude)
{
   auto number = std::abs(Value);
   if ((number >= 0x1p53) and not Magnitude.empty()) {
      uint64_t digits;
      auto end = Magnitude.data() + Magnitude.size();
      auto parsed = std::from_chars(Magnitude.data(), end, digits);
      if ((parsed.ec IS std::errc()) and (parsed.ptr IS end) and (double(digits) IS number)) return digits;
   }
   if ((number < 0x1p64) and (std::trunc(number) IS number)) return uint64_t(number);
   return std::nullopt;
}

// Decimal literals retain their unsigned digits. Arithmetic clears these when it replaces the value.

std::string format_xpath_number(double Value, xml::schema::SchemaType Family, std::string_view Magnitude)
{
   using Type = xml::schema::SchemaType;
   bool decimal = Family IS Type::XSDecimal;
   bool integer = Family IS Type::XSInteger;
   if (integer) {
      if (auto digits = xpath_integer_magnitude(Value, Magnitude)) {
         return (Value < 0 ? "-" : "") + std::to_string(*digits);
      }
   }
   if (Family IS Type::XSFloat) Value = float(Value);
   if (decimal and not Magnitude.empty()) {
      while (Magnitude.starts_with('0')) Magnitude.remove_prefix(1);
      if (Magnitude.find('.') != Magnitude.npos) {
         while (Magnitude.ends_with('0')) Magnitude.remove_suffix(1);
         if (Magnitude.ends_with('.')) Magnitude.remove_suffix(1);
      }
      if (Magnitude.empty()) return "0";
      std::string result = std::signbit(Value) ? "-" : "";
      if (Magnitude.starts_with('.')) result += '0';
      return result.append(Magnitude);
   }

   if (std::isnan(Value)) return "NaN";
   if (std::isinf(Value)) return Value > 0 ? "INF" : "-INF";
   if (Value IS 0) return not (integer or decimal) and std::signbit(Value) ? "-0" : "0";

   // Select the shortest round-tripping significand at the original precision. Keep the exponent
   // separate so that neither its sign nor its trailing zeroes can be mistaken for fractional digits.
   char buffer[32];
   auto write = [&](auto Number) {
      return std::to_chars(buffer, buffer + sizeof(buffer), Number, std::chars_format::scientific).ptr;
   };
   auto end = Family IS Type::XSFloat ? write(float(std::abs(Value))) : write(std::abs(Value));
   auto marker = std::find(buffer, end, 'e');
   int exponent = 0;
   std::from_chars(marker + 2, end, exponent);
   if (marker[1] IS '-') exponent = -exponent;

   std::string result = Value < 0 ? "-" : "";
   if (not (decimal or integer) and ((exponent < -6) or (exponent >= 6))) {
      result.append(buffer, marker);
      if (marker IS buffer + 1) result += ".0";
      return result + 'E' + std::to_string(exponent);
   }

   std::string digits(buffer, marker);
   if (digits.size() > 1) digits.erase(1, 1);
   if (exponent < 0) return result + "0." + std::string(-exponent - 1, '0') + digits;
   size_t point = size_t(exponent) + 1;
   if (point < digits.size()) digits.insert(point, 1, '.');
   else digits.resize(point, '0');
   return result + digits;
}

std::optional<bool> parse_schema_boolean(std::string_view Value, bool Trim)
{
   if (Trim) Value = trim_view(Value);
   if ((Value IS "1") or kt::iequals(Value, "true")) return true;
   if ((Value IS "0") or kt::iequals(Value, "false")) return false;
   return std::nullopt;
}

bool XPathVal::to_boolean() const
{
   auto schema_type = get_schema_type();
   if ((schema_type IS xml::schema::SchemaType::XPathBoolean) or (schema_type IS xml::schema::SchemaType::XSBoolean)) {
      if (Type IS XPVT::String) {
         auto parsed = parse_schema_boolean(StringValue);
         if (parsed.has_value()) return *parsed;
      }
   }

   switch (Type) {
      case XPVT::Boolean: return NumberValue != 0.0 and !std::isnan(NumberValue);
      case XPVT::Number: return NumberValue != 0.0 and !std::isnan(NumberValue);
      case XPVT::String:
      case XPVT::Date:
      case XPVT::Time:
      case XPVT::DateTime:
         return !StringValue.empty();
      case XPVT::NodeSet: return !node_set.empty();
      case XPVT::Map: return map_storage and !map_storage->empty();
      case XPVT::Array: return array_storage and !array_storage->empty();
   }
   return false;
}

double XPathVal::string_to_number(const std::string &Value) {
   auto trimmed = trim_view(Value);
   if (trimmed.empty()) return std::numeric_limits<double>::quiet_NaN();

   if ((trimmed IS std::string_view("INF")) or (trimmed IS std::string_view("+INF"))) {
      return std::numeric_limits<double>::infinity();
   }

   if (trimmed IS std::string_view("-INF")) {
      return -std::numeric_limits<double>::infinity();
   }

   if (trimmed IS std::string_view("NaN")) {
      return std::numeric_limits<double>::quiet_NaN();
   }

   std::string lexical(trimmed);
   char *end_ptr = nullptr;
   double result = std::strtod(lexical.c_str(), &end_ptr);
   if ((end_ptr IS lexical.c_str()) or (*end_ptr != '\0')) {
      return std::numeric_limits<double>::quiet_NaN();
   }

   return result;
}

std::string XPathVal::node_string_value(XTag *Node)
{
   if (not Node) return {};
   // Namespace nodes and processing instructions have a string value but no text children.
   if (((Node->Flags & (XTF::INSTRUCTION | XTF::NAMESPACE)) != XTF::NIL) and not Node->Attribs.empty()) {
      return Node->Attribs.front().Value;
   }

   std::string value;
   append_node_text(Node, value);
   return value;
}

double XPathVal::node_set_number(const XPathValue &Value)
{
   if (Value.node_set.empty()) return std::numeric_limits<double>::quiet_NaN();

   // A numeric sequence item retains the original double alongside its rounded display string.
   if (not Value.node_set_composite_values.empty()) {
      const auto &item = Value.node_set_composite_values.front();
      if (item and (item->Type IS XPVT::Number)) return item->NumberValue;
   }

   if (Value.node_set_string_override.has_value()) return string_to_number(*Value.node_set_string_override);
   if (not Value.node_set_attributes.empty()) {
      if (auto attribute = Value.node_set_attributes[0]) return string_to_number(attribute->Value);
   }
   if (not Value.node_set_string_values.empty()) return string_to_number(Value.node_set_string_values[0]);
   return string_to_number(node_string_value(Value.node_set[0]));
}

double XPathVal::to_number() const
{
   auto schema_type = get_schema_type();
   if ((schema_type IS xml::schema::SchemaType::XPathBoolean) or (schema_type IS xml::schema::SchemaType::XSBoolean)) {
      if (Type IS XPVT::String) {
         auto parsed = parse_schema_boolean(StringValue);
         if (parsed.has_value()) return *parsed ? 1.0 : 0.0;
      }
   }

   switch (Type)
   {
      case XPVT::Boolean: return NumberValue;
      case XPVT::Number: return NumberValue;
      case XPVT::String:
      case XPVT::Date:
      case XPVT::Time:
      case XPVT::DateTime: {
         return string_to_number(StringValue);
      }
      case XPVT::NodeSet: return node_set_number(*this);
      case XPVT::Map:
      case XPVT::Array:
         return std::numeric_limits<double>::quiet_NaN();
   }
   return 0.0;
}

std::string XPathVal::to_string() const
{
   auto schema_type = get_schema_type();
   using Family = xml::schema::SchemaType;
   if (((schema_type IS Family::XPathNumber) and is_integer) or
       (schema_type_info and schema_type_info->is_derived_from(Family::XSInteger))) schema_type = Family::XSInteger;

   if (xml::schema::is_numeric(schema_type) and (Type != XPVT::Number) and (Type != XPVT::NodeSet)
      and (Type != XPVT::Map) and (Type != XPVT::Array)) {
      double numeric_value = to_number();
      if (!std::isnan(numeric_value)) return format_xpath_number(numeric_value, schema_type);
   }

   if ((schema_type IS xml::schema::SchemaType::XPathBoolean) or (schema_type IS xml::schema::SchemaType::XSBoolean)) {
      if (Type IS XPVT::String) {
         auto parsed = parse_schema_boolean(StringValue);
         if (parsed.has_value()) return *parsed ? std::string("true") : std::string("false");
      }
   }

   switch (Type) {
      case XPVT::Boolean: return (NumberValue != 0.0 and !std::isnan(NumberValue)) ? "true" : "false";
      case XPVT::Number: return format_xpath_number(NumberValue, schema_type, StringValue);

      case XPVT::String:
      case XPVT::Date:
      case XPVT::Time:
      case XPVT::DateTime:
         return StringValue;

      case XPVT::NodeSet: {
         if (node_set_string_override.has_value()) return *node_set_string_override;

         if (not node_set_string_values.empty()) {
            if (node_set_string_values.size() IS 1) return node_set_string_values[0];

            std::string joined;
            for (size_t i = 0; i < node_set_string_values.size(); ++i) {
               if (i > 0) joined.push_back(':');
               joined += node_set_string_values[i];
            }
            return joined;
         }

         if (not node_set_attributes.empty()) {
            const XMLAttrib *attribute = node_set_attributes[0];
            if (attribute) return attribute->Value;
         }

         if (node_set.empty()) return std::string();
         return node_string_value(node_set[0]);
      }
      case XPVT::Map: {
         size_t entry_count = (map_storage) ? map_storage->size() : 0u;
         std::string summary("[map entries=");
         summary += std::to_string(entry_count);
         summary.push_back(']');
         return summary;
      }
      case XPVT::Array: {
         size_t member_count = (array_storage) ? array_storage->size() : 0u;
         std::string summary("[array members=");
         summary += std::to_string(member_count);
         summary.push_back(']');
         return summary;
      }
   }
   return "";
}

NODES XPathVal::to_node_set() const
{
   if (Type IS XPVT::NodeSet) return node_set;
   return {};
}

bool XPathVal::is_empty() const
{
   switch (Type) {
      case XPVT::Boolean: return false;
      case XPVT::Number: return false;
      case XPVT::String:
      case XPVT::Date:
      case XPVT::Time:
      case XPVT::DateTime:
         return StringValue.empty();
      case XPVT::NodeSet: return node_set.empty();
      case XPVT::Map: return (!map_storage) or map_storage->empty();
      case XPVT::Array: return (!array_storage) or array_storage->empty();
   }
   return true;
}

size_t XPathVal::size() const
{
   switch (Type)
   {
      case XPVT::NodeSet: return node_set.size();
      case XPVT::Map: return (map_storage) ? map_storage->size() : 0;
      case XPVT::Array: return (array_storage) ? array_storage->size() : 0;
      case XPVT::String:
      case XPVT::Date:
      case XPVT::Time:
      case XPVT::DateTime:
         return is_empty() ? 0 : 1;
      default: return is_empty() ? 0 : 1;
   }
}

bool XPathVal::has_schema_info() const
{
   return schema_type_info != nullptr;
}

void XPathVal::set_schema_type(std::shared_ptr<xml::schema::SchemaTypeDescriptor> TypeInfo)
{
   schema_type_info = std::move(TypeInfo);
   if ((Type IS XPVT::Number) and (get_schema_type() IS xml::schema::SchemaType::XSFloat)) {
      NumberValue = float(NumberValue);
   }
}

xml::schema::SchemaType XPathVal::get_schema_type() const
{
   if (schema_type_info) return schema_type_info->schema_type;
   return xml::schema::schema_type_for_xpath(Type);
}

XPathVal xpath_nodeset_from_components(kt::vector<XTag *> Nodes,
   std::vector<const XMLAttrib *> Attributes,
   std::vector<std::string> Strings,
   std::optional<std::string> Override)
{
   XPathVal value;
   value.Type = XPVT::NodeSet;
   value.node_set = std::move(Nodes);
   value.node_set_attributes = std::move(Attributes);
   value.node_set_string_values = std::move(Strings);
   value.node_set_string_override = std::move(Override);
   return value;
}

XPathVal xpath_nodeset_singleton(XTag *Node, const XMLAttrib *Attribute,
   std::string StringValue)
{
   kt::vector<XTag *> nodes;
   nodes.push_back(Node);

   std::vector<const XMLAttrib *> attributes;
   attributes.push_back(Attribute);

   std::vector<std::string> strings;
   strings.push_back(StringValue);

   std::optional<std::string> override_value(StringValue);
   return xpath_nodeset_from_components(std::move(nodes), std::move(attributes), std::move(strings), std::move(override_value));
}
