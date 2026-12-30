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
   if (not Target.node or Target.node->Attribs.empty() or is_xml_declaration(Target.node) or
       is_document_wrapper(Target.node)) return {};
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

   if (not target_node or ((target_node->Flags & XTF::NAMESPACE) != XTF::NIL)) return XPathVal(std::string());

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

//********************************************************************************************************************
// Identity is local to the evaluation. Attributes use their owner and slot, namespace nodes are interned by owner.

XPathVal XPathFunctionLibrary::function_generate_id(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not Args.empty() and Args.front().node_set.empty()) return XPathVal(std::string());
   auto [node, attribute] = node_target(Args, Context);
   if (is_xml_declaration(node)) node = nullptr;
   auto &ids = Context.eval->generated_ids;
   auto entry = ids.try_emplace(std::pair(node, attribute), ids.size());
   return XPathVal(std::format("n{}", entry.first->second));
}

//********************************************************************************************************************

static std::string path_name(const XPathContext &Context, XTag *Node, const XMLAttrib *Attribute = nullptr)
{
   std::string_view name = Attribute ? Attribute->Name : Node->Attribs.front().Name;
   auto colon = name.find(':');
   if (Attribute and (colon IS name.npos)) return "@" + std::string(name);
   auto prefix = colon IS name.npos ? std::string_view() : name.substr(0, colon);
   auto uri = find_in_scope_namespace(Node, Context.eval->resolve_document_for_node(Node), prefix);
   return std::format("{}Q{{{}}}{}", Attribute ? "@" : "", uri, name.substr(colon + 1));
}

static std::string path_step(const XPathContext &Context, XTag *Node)
{
   if ((Node->Flags & XTF::COMMENT) != XTF::NIL) return "comment()";
   if ((Node->Flags & XTF::INSTRUCTION) != XTF::NIL) {
      return std::format("processing-instruction({})", target_name({ Node, nullptr }));
   }
   if (Node->isContent()) return "text()";
   return path_name(Context, Node);
}

XPathVal XPathFunctionLibrary::function_path(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not Args.empty() and Args.front().node_set.empty()) return XPathVal(NODES{});
   auto [node, attribute] = node_target(Args, Context);
   std::string path;
   if (attribute and node and (node->Attribs.front().Name != XPathEvaluator::DetachedAttributeTag)) {
      path = "/" + path_name(Context, node, attribute);
   }
   auto &axis = Context.eval->axis_evaluator;
   while (node and not is_xml_declaration(node) and not is_document_wrapper(node)) {
      auto parent = axis.find_parent(node);
      if ((node->Flags & XTF::NAMESPACE) != XTF::NIL) {
         const auto &prefix = node->Attribs.front().Name;
         path = "/namespace::" + (prefix.empty() ?
            "*[Q{http://www.w3.org/2005/xpath-functions}local-name()=\"\"]" : prefix) + path;
      }
      else {
         auto document = Context.eval->resolve_document_for_node(node);
         if (not parent and not document) {
            return XPathVal("Q{http://www.w3.org/2005/xpath-functions}root()" + path);
         }
         auto step = path_step(Context, node);
         size_t position = 1;
         for (auto &sibling : parent ? parent->Children : document->Tags) {
            if (&sibling IS node) break;
            if (not is_xml_declaration(&sibling) and (path_step(Context, &sibling) IS step)) ++position;
         }
         path = std::format("/{}[{}]{}", step, position, path);
      }
      node = parent;
   }
   if (path.empty()) path = "/";
   return XPathVal(path);
}

//********************************************************************************************************************
// Only element and document nodes can be ancestors. Attributes and namespace nodes still participate as leaves.

static XPathVal select_extreme_nodes(const XPathVal &Input, const XPathContext &Context, bool Inner)
{
   auto &eval = *Context.eval;
   std::vector<XPathEvaluator::AxisMatch> matches;
   std::unordered_set<XTag *> elements;
   for (size_t i = 0; i < for_sequence_length(Input); ++i) {
      if ((i >= Input.node_set.size()) or
          ((i < Input.node_set_composite_values.size()) and Input.node_set_composite_values[i])) {
         eval.record_error("XPTY0004: Expected a sequence of nodes", true);
         return XPathVal();
      }
      auto node = Input.node_set[i];
      auto attribute = i < Input.node_set_attributes.size() ? Input.node_set_attributes[i] : nullptr;
      matches.push_back({ node, attribute });
      if (not attribute) elements.insert(node);
   }

   std::unordered_set<XTag *> ancestors;
   auto has_ancestor = [&](const XPathEvaluator::AxisMatch &Match) {
      if (not Match.node) return false;
      auto parent = Match.attribute ? Match.node : eval.axis_evaluator.find_parent(Match.node);
      while (parent) {
         if (elements.contains(parent)) {
            if (not Inner) return true;
            ancestors.insert(parent);
         }
         parent = eval.axis_evaluator.find_parent(parent);
      }
      if (not elements.contains(nullptr) or not eval.resolve_document_for_node(Match.node)) return false;
      ancestors.insert(nullptr);
      return true;
   };

   if (Inner) {
      for (auto &match : matches) has_ancestor(match);
      std::erase_if(matches, [&](const auto &Match) { return not Match.attribute and ancestors.contains(Match.node); });
   }
   else std::erase_if(matches, has_ancestor);

   eval.normalise_path_nodes(matches);
   return eval.path_node_value(matches);
}

XPathVal XPathFunctionLibrary::function_innermost(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return select_extreme_nodes(Args.front(), Context, true);
}

XPathVal XPathFunctionLibrary::function_outermost(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return select_extreme_nodes(Args.front(), Context, false);
}
