// Expand axes into node and attribute candidates and match node tests against them.

#include "eval_detail.h"
#include "../functions/accessor_support.h"
#include "../../xml/schema/schema_types.h"

//********************************************************************************************************************
// Axis Navigation Helpers
//
// Dispatches axis evaluation based on axis type, handling all XPath axis types (child, descendant, parent, ancestor,
// sibling, attribute, namespace, and their variants). Manages both element and attribute contexts, and returns a
// vector of axis matches containing node/attribute pairs. The function handles special cases like absolute paths
// (null context node) and attribute context restrictions on certain axes.

std::vector<XPathEvaluator::AxisMatch> XPathEvaluator::dispatch_axis(AxisType Axis,
   XTag *ContextNode, const XMLAttrib *ContextAttribute)
{
   std::vector<AxisMatch> matches;
   XTag *root_scope = absolute_root_node;
   bool scope_active = root_scope != nullptr;

   size_t estimated_capacity = axis_evaluator.estimate_result_size(Axis, ContextNode);
   matches.reserve(estimated_capacity);

   auto is_within_root_scope = [this, root_scope, scope_active](XTag *Node) -> bool {
      if (not scope_active) return true;
      if (not Node) return false;
      if (Node IS root_scope) return true;

      XTag *current = Node;
      while (current) {
         auto &parent_buffer = arena.acquire_node_vector(1);
         axis_evaluator.evaluate_axis(AxisType::PARENT, current, parent_buffer);
         XTag *parent = parent_buffer.empty() ? nullptr : parent_buffer[0];
         arena.release_node_vector(parent_buffer);

         if (parent IS root_scope) return true;
         current = parent;
      }

      return false;
   };

   auto append_axis = [&](AxisType Kind, XTag *Node) {
      auto &nodes = arena.acquire_node_vector();
      axis_evaluator.evaluate_axis(Kind, Node, nodes);
      matches.reserve(matches.size() + nodes.size());
      for (auto *node : nodes) {
         if (is_within_root_scope(node)) matches.push_back({ node, nullptr });
      }
      arena.release_node_vector(nodes);
   };

   bool attribute_context = ContextAttribute != nullptr;
   bool context_in_scope = is_within_root_scope(ContextNode);

   // A computed attribute has a storage tag until copied onto an element. It has no parent in the data model.
   bool detached = attribute_context and ContextNode and (ContextNode->ID < 0) and
      (ContextNode->Attribs[0].Name IS DetachedAttributeTag);

   switch (Axis) {
      case AxisType::CHILD:
      case AxisType::DESCENDANT:
      case AxisType::DESCENDANT_OR_SELF: {
         if (Axis IS AxisType::DESCENDANT_OR_SELF) {
            if (context_in_scope or (not ContextNode and not attribute_context)) {
               matches.push_back({ ContextNode, ContextAttribute });
            }
         }
         if (attribute_context) break;

         bool descend = Axis != AxisType::CHILD;
         if (ContextNode and not is_xml_declaration(ContextNode)) {
            append_axis(descend ? AxisType::DESCENDANT : AxisType::CHILD, ContextNode);
            break;
         }

         auto append_root = [&](XTag *Root) {
            matches.push_back({ Root, nullptr });
            if (descend) append_axis(AxisType::DESCENDANT, Root);
         };
         if (root_scope) append_root(root_scope);
         else if (xml) {
            for (auto &tag : xml->Tags) {
               if (is_document_child(tag)) append_root(&tag);
            }
         }
         break;
      }

      case AxisType::SELF:
         if (context_in_scope) matches.push_back({ ContextNode, ContextAttribute });
         break;

      case AxisType::PARENT:
         if (attribute_context) {
            if (ContextNode and context_in_scope and not detached) matches.push_back({ ContextNode, nullptr });
         }
         else if (ContextNode) append_axis(Axis, ContextNode);
         break;

      case AxisType::ANCESTOR:
      case AxisType::ANCESTOR_OR_SELF:
         if (Axis IS AxisType::ANCESTOR_OR_SELF) {
            if (not context_in_scope) {
               matches.push_back({ nullptr, nullptr });
               break;
            }
            matches.push_back({ ContextNode, ContextAttribute });
         }
         if (not ContextNode or detached or (attribute_context and not context_in_scope)) break;
         if (attribute_context) matches.push_back({ ContextNode, nullptr });
         append_axis(AxisType::ANCESTOR, ContextNode);
         if (not scope_active and ((ContextNode->Flags & XTF::NAMESPACE) != XTF::NIL) and
             xml and (resolve_document_for_node(ContextNode) IS xml)) matches.push_back({ nullptr, nullptr });
         break;

      case AxisType::FOLLOWING_SIBLING:
      case AxisType::PRECEDING_SIBLING:
      case AxisType::FOLLOWING:
      case AxisType::PRECEDING:
         if (ContextNode and not attribute_context) append_axis(Axis, ContextNode);
         break;

      case AxisType::ATTRIBUTE: {
         if (attribute_context or is_xml_declaration(ContextNode)) break;
         if (ContextNode and ContextNode->isTag()) {
            for (size_t index = 1; index < ContextNode->Attribs.size(); ++index) {
               auto &attribute = ContextNode->Attribs[index];
               if ((ContextNode->ID < 0) and ((attribute.Name IS "xmlns") or attribute.Name.starts_with("xmlns:"))) {
                  continue;
               }
               matches.push_back({ ContextNode, &attribute });
            }
         }
         break;
      }

      case AxisType::NAMESPACE: {
         if (not attribute_context and context_in_scope) append_axis(Axis, ContextNode);
         break;
      }
   }

   return matches;
}

//********************************************************************************************************************
// Matches a candidate node or attribute against a node test expression. Handles wildcards, name tests (including
// namespace-aware matching with prefix resolution), node type tests (node(), text(), comment()), and processing
// instruction tests. Supports both attribute and element matching based on the axis type, with full wildcard
// support for both prefixes and local names.

bool XPathEvaluator::match_node_test(const XPathNode *NodeTest, AxisType Axis, XTag *Candidate,
   const XMLAttrib *Attribute)
{
   bool attribute_axis = (Axis IS AxisType::ATTRIBUTE) or ((Axis IS AxisType::SELF) and (Attribute != nullptr));

   auto resolve_namespace = [&](std::string_view Prefix, XTag *Scope) -> std::optional<uint32_t> {
      if (Scope and (Scope->ID < 0)) {
         if (auto uri = extXML::resolvePrefix(Prefix, *Scope, true)) return kt::strhash(*uri);
         if (auto uri = resolve_namespace_uri(context, Prefix)) return kt::strhash(*uri);
      }
      if (not xml) return std::nullopt;

      std::string prefix_string(Prefix);
      uint32_t namespace_hash = 0;
      XTag *lookup_scope = Scope ? Scope : context.context_node;
      int tag_id = lookup_scope ? lookup_scope->ID : 0;

      if (!xml->resolvePrefix(prefix_string, tag_id, namespace_hash)) {
         return namespace_hash;
      }

      if (lookup_scope and context.context_node and (lookup_scope != context.context_node)) {
         if (!xml->resolvePrefix(prefix_string, context.context_node->ID, namespace_hash)) {
            return namespace_hash;
         }
      }

      if (not prefix_string.empty()) {
         auto it = xml->Prefixes.find(prefix_string);
         if (it != xml->Prefixes.end()) return it->second;
      }

      return std::nullopt;
   };

   // A name test uses the query's binding even when a constructed node reuses the prefix for another URI.
   auto test_namespace = [&](std::string_view Prefix) -> std::optional<uint32_t> {
      if (constructor_scope) {
         if (auto binding = constructor_scope->find(Prefix)) return binding->id;
      }
      if (Candidate and (Candidate->ID < 0)) {
         if (Prefix.empty()) {
            auto uri = resolve_default_element_namespace(context);
            return uri and not uri->empty() ? kt::strhash(*uri) : 0u;
         }
         if (auto uri = resolve_namespace_uri(context, Prefix)) return kt::strhash(*uri);
      }
      return resolve_namespace(Prefix, Candidate);
   };

   if (not NodeTest) {
      if (attribute_axis) return Attribute != nullptr;
      return Candidate != nullptr;
   }

   if (Candidate and ((Candidate->Flags & XTF::NAMESPACE) != XTF::NIL)) {
      if (NodeTest->type IS XQueryNodeType::NODE_TYPE_TEST) {
         return (NodeTest->value IS "node") or (NodeTest->value IS "namespace-node");
      }
      if (Axis != AxisType::NAMESPACE) return false;
      return (NodeTest->type IS XQueryNodeType::WILDCARD) or
         ((NodeTest->type IS XQueryNodeType::NAME_TEST) and (NodeTest->value IS Candidate->Attribs.front().Name));
   }

   // Match the declaration as the document node without losing the storage tag from the axis result.
   if (is_xml_declaration(Candidate)) Candidate = nullptr;
   if ((NodeTest->type != XQueryNodeType::NODE_TYPE_TEST) and is_document_wrapper(Candidate)) return false;

   if (NodeTest->type IS XQueryNodeType::NODE_TYPE_TEST) {
      std::string_view test = NodeTest->value;
      constexpr std::string_view document_test = "document-node(";
      if (test.starts_with(document_test) and test.ends_with(')')) {
         if (attribute_axis) return false;
         if (Candidate and not is_document_wrapper(Candidate)) return false;
         if (test IS "document-node()") return true;
         if (not Candidate and not xml) return false;
         auto &children = Candidate ? Candidate->Children : xml->Tags;
         XTag *element = nullptr;
         for (auto &child : children) {
            if ((child.Flags & (XTF::INSTRUCTION | XTF::COMMENT)) != XTF::NIL) continue;
            if (element or child.Attribs.empty() or not child.isTag()) return false;
            element = &child;
         }
         if (not element) return false;
         Candidate = element;
         test.remove_prefix(document_test.size());
         test.remove_suffix(1);
      }

      if (test.starts_with("element(") or test.starts_with("attribute(")) {
         if (attribute_axis != test.starts_with("attribute(")) return false;
         if (not test.ends_with(')') or not Candidate or Candidate->Attribs.empty()) return false;
         if (attribute_axis and not Attribute) return false;
         if (not attribute_axis and (not Candidate->isTag() or is_document_wrapper(Candidate) or
             ((Candidate->Flags & (XTF::INSTRUCTION | XTF::COMMENT)) != XTF::NIL))) return false;

         test.remove_prefix(test.find('(') + 1);
         test.remove_suffix(1);
         auto comma = test.find(',');
         auto name = test.substr(0, comma);
         if (not name.empty() and (name != "*")) {
            std::string_view actual = attribute_axis ? Attribute->Name : Candidate->Attribs.front().Name;
            auto colon = name.find(':');
            auto actual_colon = actual.find(':');
            if (name.substr(colon + 1) != actual.substr(actual_colon + 1)) return false;

            std::optional<std::string> uri;
            if (colon != name.npos) uri = resolve_namespace_uri(context, name.substr(0, colon));
            else if (not attribute_axis) uri = resolve_default_element_namespace(context);
            auto expected_id = uri and not uri->empty() ? kt::strhash(*uri) : 0;
            auto actual_id = Candidate->NamespaceID;
            if (attribute_axis) {
               actual_id = 0;
               if (actual_colon != actual.npos) {
                  auto prefix = actual.substr(0, actual_colon);
                  if (auto id = resolve_namespace(prefix, Candidate)) actual_id = *id;
                  else if (auto ns = resolve_namespace_uri(context, prefix)) actual_id = kt::strhash(*ns);
                  else return false;
               }
            }
            if (actual_id != expected_id) return false;
         }
         if (comma IS test.npos) return true;

         auto annotation = test.substr(comma + 1);
         if (annotation.ends_with('?')) annotation.remove_suffix(1);
         else if (not attribute_axis and xpath::accessor::is_element_explicitly_nilled(context, Candidate)) {
            return false;
         }

         using Type = xml::schema::SchemaType;
         auto &registry = xml::schema::registry();
         auto expected = registry.find_descriptor(annotation);
         auto actual = xpath::accessor::infer_schema_type(context, Candidate, Attribute);
         if (not actual) actual = registry.find_descriptor(attribute_axis ? Type::XSUntypedAtomic : Type::XSUntyped);
         return expected and actual and actual->is_derived_from(expected->schema_type);
      }
   }

   if (NodeTest->type IS XQueryNodeType::NAME_TEST) {
      if (attribute_axis ? not Attribute : not Candidate) return false;
      std::string_view test = NodeTest->value;
      if (test.empty()) return false;
      std::string_view actual = attribute_axis ? std::string_view(Attribute->Name) : Candidate->name();
      if (xml and ((xml->Flags & XMF::NAMESPACE_AWARE) IS XMF::NIL)) {
         if (not attribute_axis and (test.find('*') != test.npos)) return kt::wildcmp(test, actual);
         return kt::iequals(test, actual);
      }

      auto split = [](std::string_view Name) {
         auto colon = Name.find(':');
         if (colon IS Name.npos) return std::pair(std::string_view(), Name);
         return std::pair(Name.substr(0, colon), Name.substr(colon + 1));
      };
      auto [prefix, local] = split(test);
      auto [actual_prefix, actual_local] = split(actual);
      bool wildcard = local.find('*') != local.npos;
      if (wildcard ? not kt::wildcmp(local, actual_local) : not kt::iequals(local, actual_local)) return false;
      if (prefix IS "*") return attribute_axis or Candidate->isTag();
      if (prefix.empty()) {
         if (attribute_axis) return actual_prefix.empty();
         return Candidate->NamespaceID IS test_namespace({}).value_or(0);
      }
      auto expected = test_namespace(prefix);
      if (not expected) return false;
      if (not attribute_axis) return Candidate->NamespaceID IS *expected;
      return not actual_prefix.empty() and (resolve_namespace(actual_prefix, Candidate) IS expected);
   }

   if (attribute_axis) {
      if (not Attribute) return false;
      if (NodeTest->type IS XQueryNodeType::NODE_TYPE_TEST) return NodeTest->value IS "node";
      return NodeTest->type IS XQueryNodeType::WILDCARD;
   }

   if (NodeTest->type IS XQueryNodeType::NODE_TYPE_TEST) {
      if (NodeTest->value IS "node") return true;
      if (not Candidate) return false;

      if (NodeTest->value IS "text") {
         if (not Candidate->isContent()) return false;
         return ((Candidate->Flags & (XTF::COMMENT | XTF::INSTRUCTION | XTF::NOTATION)) IS XTF::NIL);
      }

      if (NodeTest->value IS "comment") return (Candidate->Flags & XTF::COMMENT) != XTF::NIL;
      if (NodeTest->value IS "processing-instruction") return (Candidate->Flags & XTF::INSTRUCTION) != XTF::NIL;

      return false;
   }

   if (NodeTest->type IS XQueryNodeType::PROCESSING_INSTRUCTION_TEST) {
      if (not Candidate) return false;
      if ((Candidate->Flags & XTF::INSTRUCTION) IS XTF::NIL) return false;

      if (NodeTest->value.empty()) return true;

      std::string_view candidate_name;
      if (not Candidate->Attribs.empty()) candidate_name = Candidate->Attribs[0].Name;

      if (not candidate_name.empty() and (candidate_name.front() IS '?')) candidate_name.remove_prefix(1);
      if (candidate_name.empty()) return false;

      if (language != XQL::AUTO) return candidate_name IS NodeTest->value;
      return kt::iequals(candidate_name, NodeTest->value);
   }

   if (not Candidate) return false;

   if (NodeTest->type IS XQueryNodeType::WILDCARD) {
      return Candidate->isTag() and ((Candidate->Flags & (XTF::INSTRUCTION | XTF::COMMENT)) IS XTF::NIL);
   }

   return false;
}
