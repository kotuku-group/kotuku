//********************************************************************************************************************
// XPath Node Set Functions

#include "func_common.h"

XPathVal XPathFunctionLibrary::function_last(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   return integer_result(double(Context.size));
}

XPathVal XPathFunctionLibrary::function_position(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   return integer_result(double(Context.position));
}

XPathVal XPathFunctionLibrary::function_count(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   return integer_result(double(for_sequence_length(Args[0])));
}

static std::string_view target_name(NodeTarget Target)
{
   if (Target.attribute) return Target.attribute->Name;
   if (not Target.node or Target.node->Attribs.empty() or is_xml_declaration(Target.node)) return {};
   std::string_view name = Target.node->Attribs.front().Name;
   if (name.starts_with('?')) name.remove_prefix(1);
   return name;
}

XPathVal XPathFunctionLibrary::function_local_name(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   auto name = target_name(node_target(Args, Context));
   if (auto colon = name.find(':'); colon != name.npos) name.remove_prefix(colon + 1);
   return XPathVal(std::string(name));
}

XPathVal XPathFunctionLibrary::function_namespace_uri(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   auto [target_node, target_attribute] = node_target(Args, Context);
   if (target_attribute) {
      std::string_view name = target_attribute->Name;
      auto colon = name.find(':');
      if (colon IS std::string::npos) return XPathVal(std::string());

      std::string prefix(name.substr(0, colon));
      XTag *scope_node = target_node ? target_node : Context.context_node;
      if (not scope_node) return XPathVal(std::string());

      return XPathVal(find_in_scope_namespace(scope_node, Context.xml, prefix));
   }

   if (not target_node) return XPathVal(std::string());

   std::string prefix;
   if (not target_node->Attribs.empty()) {
      std::string_view node_name = target_node->Attribs[0].Name;
      auto colon = node_name.find(':');
      if (colon != std::string::npos) prefix = std::string(node_name.substr(0, colon));
   }

   if ((target_node->NamespaceID != 0) and Context.xml) {
      if (auto uri = Context.xml->getNamespaceURI(target_node->NamespaceID)) return XPathVal(*uri);
   }

   return XPathVal(find_in_scope_namespace(target_node, Context.xml, prefix));
}

XPathVal XPathFunctionLibrary::function_name(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   return XPathVal(std::string(target_name(node_target(Args, Context))));
}
