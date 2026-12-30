//********************************************************************************************************************
// XPath Diagnostics Functions

#include "func_common.h"
#include <format>

//********************************************************************************************************************
// Produces a concise string representation of an XPathVal for diagnostic output in trace() and error() functions.
// Node sets show summary statistics and first few entries; other types show their string representation.

static std::string describe_xpath_value(const XPathVal &Value)
{
   switch (Value.Type) {
      case XPVT::Boolean:
         return Value.to_boolean() ? "true" : "false";

      case XPVT::Number:
         return Value.to_string();

      case XPVT::Map:
         return std::format("map[{}]", Value.map_storage ? Value.map_storage->size() : 0);

      case XPVT::Array:
         return std::format("array[{}]", Value.array_storage ? Value.array_storage->size() : 0);

      case XPVT::String:
      case XPVT::Date:
      case XPVT::Time:
      case XPVT::DateTime:
         return Value.StringValue;

      case XPVT::NodeSet: {
         std::vector<std::string> entries;

         if (Value.node_set_string_override.has_value()) {
            entries.push_back(*Value.node_set_string_override);
         }
         else if (not Value.node_set_attributes.empty()) {
            for (const XMLAttrib *attribute : Value.node_set_attributes) {
               if (not attribute) continue;
               entries.push_back(attribute->Value);
            }
         }
         else if (not Value.node_set_string_values.empty()) {
            entries.insert(entries.end(), Value.node_set_string_values.begin(), Value.node_set_string_values.end());
         }
         else {
            for (XTag *node : Value.node_set) {
               if (not node) continue;
               entries.push_back(XPathVal::node_string_value(node));
            }
         }

         size_t total_count = for_sequence_length(Value);

         if (not total_count) return std::string("()");

         size_t summary_limit = entries.size();
         if (summary_limit > 3) summary_limit = 3;

         std::string summary;
         for (size_t index = 0; index < summary_limit; ++index) {
            if (index > 0) summary.append(", ");
            summary.append(entries[index]);
         }

         if (entries.size() > summary_limit) summary.append(", ...");

         if (total_count > 1) {
            if (not summary.empty()) return std::format("node-set[{}]: {}", total_count, summary);
            else return std::format("node-set[{}]", total_count);
         }

         if (not summary.empty()) return summary;

         return std::string("()");
      }
   }

   return std::string();
}

XPathVal XPathFunctionLibrary::function_error(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   std::string error_code = "err:FOER0000";
   std::string description = "User-defined error";
   std::string detail;

   if (not Args.empty()) {
      const XPathVal &code_value = Args[0];
      if (for_sequence_length(code_value)) error_code = code_value.to_string();
   }

   if (Args.size() > 1) {
      const XPathVal &description_value = Args[1];
      if (for_sequence_length(description_value)) description = description_value.to_string();
   }

   if (Args.size() > 2) {
      const XPathVal &detail_value = Args[2];
      if (for_sequence_length(detail_value)) detail = describe_xpath_value(detail_value);
   }

   kt::Log log(__FUNCTION__);

   if (detail.empty()) {
      log.warning("XPath error (%s): %s", error_code.c_str(), description.c_str());
   }
   else {
      log.warning("XPath error (%s): %s [%s]", error_code.c_str(), description.c_str(), detail.c_str());
   }

   std::string formatted = detail.empty()
      ? std::format("XPath error {}: {}", error_code, description)
      : std::format("XPath error {}: {} [{}]", error_code, description, detail);

   // Retain the actual items for a handler. The formatted diagnostic is only for external callers.
   if (Context.eval and Context.eval->error_target) {
      auto error = std::make_unique<XPathDynamicError>();
      error->code = error_code IS "err:FOER0000" ?
         canonicalise_qname_value(glErrorNamespace, "err", "FOER0000") : error_code;
      if (Args.size() > 1) error->description = description;
      if (Args.size() > 2) error->value = Args[2];
      if (Context.prolog) error->module = Context.prolog->module_location;
      if (auto call = Context.eval->calling_function) error->location = call->location;
      *Context.eval->error_target = std::move(error);
   }
   record_function_error(Context, formatted);

   if (Context.xml) {
      if (not Context.xml->ErrorMsg.empty()) Context.xml->ErrorMsg.append("\n");
      Context.xml->ErrorMsg.append(formatted);
   }

   return XPathVal();
}

XPathVal XPathFunctionLibrary::function_trace(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   const XPathVal &value = Args[0];
   std::string label = "trace";

   if (Args.size() > 1) {
      const XPathVal &label_value = Args[1];
      if (for_sequence_length(label_value)) label = label_value.to_string();
   }

   if (label.empty()) label = "trace";

   std::string summary = describe_xpath_value(value);
   if (summary.empty()) summary = std::string("()");

   kt::Log log(__FUNCTION__);
   log.msg("XPath trace [%s]: %s", label.c_str(), summary.c_str());

   (void)Context;

   return value;
}
