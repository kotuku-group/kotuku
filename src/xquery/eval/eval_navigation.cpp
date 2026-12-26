// XPath Evaluator Navigation and Location Path Processing
//
// This translation unit implements location path evaluation for XPath, including axis navigation, node test
// matching, predicate application, and step sequencing.  It bridges the abstract syntax tree representation
// of location paths with the concrete traversal operations provided by the axis evaluator.
//
// Key functionality:
//   - Location path evaluation (evaluate_location_path, evaluate_step_ast)
//   - Axis dispatch and candidate filtering (dispatch_axis, expand_axis_candidates)
//   - Node test matching against tag names, wildcards, and node types (match_node_test)
//   - Predicate application to candidate node sets (apply_predicates_to_candidates)
//   - Step sequencing for multi-step location paths (evaluate_step_sequence)
//   - Integration with the callback mechanism for query results (invoke_callback, process_step_matches)
//
// The navigation system maintains document order semantics, applies predicates in the correct context,
// and handles both relative and absolute location paths.  By separating navigation concerns from
// expression evaluation, the code remains modular and testable.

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

   auto append_nodes = [this, &matches, &is_within_root_scope](NODES &nodes) {
      matches.reserve(matches.size() + nodes.size());
      for (auto *node : nodes) {
         if (not is_within_root_scope(node)) continue;
         matches.push_back({ node, nullptr });
      }
      arena.release_node_vector(nodes);
   };

   bool attribute_context = ContextAttribute != nullptr;
   bool context_in_scope = (not scope_active) or is_within_root_scope(ContextNode);

   switch (Axis) {
      case AxisType::CHILD: {
         if (attribute_context) break;

         if (not ContextNode) {
            if (root_scope) {
               matches.push_back({ root_scope, nullptr });
            }
            else if (xml) {
               for (auto &tag : xml->Tags) {
                  if (not tag.isTag()) continue;
                  matches.push_back({ &tag, nullptr });
               }
            }
         }
         else {
            auto &child_buffer = arena.acquire_node_vector();
            axis_evaluator.evaluate_axis(AxisType::CHILD, ContextNode, child_buffer);
            append_nodes(child_buffer);
         }
         break;
      }

      case AxisType::DESCENDANT: {
         if (attribute_context) break;

         if (not ContextNode) {
            if (root_scope) {
               matches.push_back({ root_scope, nullptr });
               auto &desc_buffer = arena.acquire_node_vector();
               axis_evaluator.evaluate_axis(AxisType::DESCENDANT, root_scope, desc_buffer);
               append_nodes(desc_buffer);
            }
            else if (xml) {
               for (auto &tag : xml->Tags) {
                  if (not tag.isTag()) continue;
                  matches.push_back({ &tag, nullptr });
                  auto &desc_buffer = arena.acquire_node_vector();
                  axis_evaluator.evaluate_axis(AxisType::DESCENDANT, &tag, desc_buffer);
                  append_nodes(desc_buffer);
               }
            }
         }
         else {
            auto &desc_buffer = arena.acquire_node_vector();
            axis_evaluator.evaluate_axis(AxisType::DESCENDANT, ContextNode, desc_buffer);
            append_nodes(desc_buffer);
         }
         break;
      }

      case AxisType::DESCENDANT_OR_SELF: {
         if (attribute_context) {
            if (context_in_scope) matches.push_back({ ContextNode, ContextAttribute });
            break;
         }

         if (not ContextNode) {
            matches.push_back({ nullptr, nullptr });
            if (root_scope) {
               matches.push_back({ root_scope, nullptr });
               auto &desc_buffer = arena.acquire_node_vector();
               axis_evaluator.evaluate_axis(AxisType::DESCENDANT, root_scope, desc_buffer);
               append_nodes(desc_buffer);
            }
            else if (xml) {
               for (auto &tag : xml->Tags) {
                  if (not tag.isTag()) continue;
                  matches.push_back({ &tag, nullptr });
                  auto &desc_buffer = arena.acquire_node_vector();
                  axis_evaluator.evaluate_axis(AxisType::DESCENDANT, &tag, desc_buffer);
                  append_nodes(desc_buffer);
               }
            }
         }
         else {
            if (context_in_scope) matches.push_back({ ContextNode, nullptr });
            auto &desc_buffer = arena.acquire_node_vector();
            axis_evaluator.evaluate_axis(AxisType::DESCENDANT, ContextNode, desc_buffer);
            append_nodes(desc_buffer);
         }
         break;
      }

      case AxisType::SELF: {
         if (attribute_context) {
            if (context_in_scope) matches.push_back({ ContextNode, ContextAttribute });
         }
         else if (context_in_scope) matches.push_back({ ContextNode, nullptr });
         break;
      }

      case AxisType::PARENT: {
         if (attribute_context) {
            if (ContextNode and context_in_scope) matches.push_back({ ContextNode, nullptr });
         }
         else if (ContextNode) {
            auto &parent_buffer = arena.acquire_node_vector();
            axis_evaluator.evaluate_axis(AxisType::PARENT, ContextNode, parent_buffer);
            append_nodes(parent_buffer);
         }
         break;
      }

      case AxisType::ANCESTOR: {
         if (attribute_context) {
            if (ContextNode and context_in_scope) {
               matches.push_back({ ContextNode, nullptr });
               auto &ancestor_buffer = arena.acquire_node_vector();
               axis_evaluator.evaluate_axis(AxisType::ANCESTOR, ContextNode, ancestor_buffer);
               append_nodes(ancestor_buffer);
            }
         }
         else if (ContextNode) {
            auto &ancestor_buffer = arena.acquire_node_vector();
            axis_evaluator.evaluate_axis(AxisType::ANCESTOR, ContextNode, ancestor_buffer);
            append_nodes(ancestor_buffer);
         }
         break;
      }

      case AxisType::ANCESTOR_OR_SELF: {
         if (attribute_context and context_in_scope) {
            matches.push_back({ ContextNode, ContextAttribute });
            if (ContextNode) {
               matches.push_back({ ContextNode, nullptr });
               auto &ancestor_buffer = arena.acquire_node_vector();
               axis_evaluator.evaluate_axis(AxisType::ANCESTOR, ContextNode, ancestor_buffer);
               append_nodes(ancestor_buffer);
            }
         }
         else if (ContextNode and context_in_scope) {
            matches.push_back({ ContextNode, nullptr });
            auto &ancestor_buffer = arena.acquire_node_vector();
            axis_evaluator.evaluate_axis(AxisType::ANCESTOR, ContextNode, ancestor_buffer);
            append_nodes(ancestor_buffer);
         }
         else matches.push_back({ nullptr, nullptr });
         break;
      }

      case AxisType::FOLLOWING_SIBLING: {
         if (attribute_context) break;
         if (ContextNode) {
            auto &sibling_buffer = arena.acquire_node_vector();
            axis_evaluator.evaluate_axis(AxisType::FOLLOWING_SIBLING, ContextNode, sibling_buffer);
            append_nodes(sibling_buffer);
         }
         break;
      }

      case AxisType::PRECEDING_SIBLING: {
         if (attribute_context) break;
         if (ContextNode) {
            auto &sibling_buffer = arena.acquire_node_vector();
            axis_evaluator.evaluate_axis(AxisType::PRECEDING_SIBLING, ContextNode, sibling_buffer);
            append_nodes(sibling_buffer);
         }
         break;
      }

      case AxisType::FOLLOWING: {
         if (attribute_context) break;
         if (ContextNode) {
            auto &following_buffer = arena.acquire_node_vector();
            axis_evaluator.evaluate_axis(AxisType::FOLLOWING, ContextNode, following_buffer);
            append_nodes(following_buffer);
         }
         break;
      }

      case AxisType::PRECEDING: {
         if (attribute_context) break;
         if (ContextNode) {
            auto &preceding_buffer = arena.acquire_node_vector();
            axis_evaluator.evaluate_axis(AxisType::PRECEDING, ContextNode, preceding_buffer);
            append_nodes(preceding_buffer);
         }
         break;
      }

      case AxisType::ATTRIBUTE: {
         if (attribute_context) break;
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
         // Namespace axis is not supported. Record an error and return no matches.
         // See XPST0134: The namespace axis is not supported.
         record_error("XPST0134: The namespace axis is not supported.", true);

         // Former code:
         //if (attribute_context) break;
         //if (ContextNode) {
         //   auto &namespace_buffer = arena.acquire_node_vector();
         //   axis_evaluator.evaluate_axis(AxisType::NAMESPACE, ContextNode, namespace_buffer);
         //   append_nodes(namespace_buffer);
         //}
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

bool XPathEvaluator::match_node_test(const XPathNode *NodeTest, AxisType Axis, XTag *Candidate, const XMLAttrib *Attribute, uint32_t CurrentPrefix)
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

   if (NodeTest->type IS XQueryNodeType::NODE_TYPE_TEST) {
      std::string_view test = NodeTest->value;
      constexpr std::string_view document_test = "document-node(";
      if (test.starts_with(document_test) and test.ends_with(')')) {
         if (attribute_axis) return false;
         if (Candidate and (Candidate->Attribs.empty() or (Candidate->Attribs.front().Name != "#document"))) {
            return false;
         }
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
         if (not attribute_axis and (not Candidate->isTag() or (Candidate->Attribs[0].Name IS "#document") or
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

   if (attribute_axis) {
      if (not Attribute) return false;
      if (NodeTest->type IS XQueryNodeType::NODE_TYPE_TEST) return NodeTest->value IS "node";
      if (NodeTest->type IS XQueryNodeType::WILDCARD) return true;

      if (NodeTest->type IS XQueryNodeType::NAME_TEST) {
         std::string_view test_name = NodeTest->value;
         if (test_name.empty()) return false;

         std::string_view attribute_name = Attribute->Name;

         std::string_view expected_prefix;
         std::string_view expected_local = test_name;

         if (auto colon = test_name.find(':'); colon != std::string::npos) {
            expected_prefix = test_name.substr(0, colon);
            expected_local = test_name.substr(colon + 1);
         }

         std::string_view candidate_prefix;
         std::string_view candidate_local = attribute_name;

         if (auto colon = attribute_name.find(':'); colon != std::string::npos) {
            candidate_prefix = attribute_name.substr(0, colon);
            candidate_local = attribute_name.substr(colon + 1);
         }

         bool wildcard_local = expected_local.find('*') != std::string::npos;
         bool local_matches = wildcard_local ? kt::wildcmp(expected_local, candidate_local) : kt::iequals(expected_local, candidate_local);
         if (not local_matches) return false;

         if ((not xml) or ((xml->Flags & XMF::NAMESPACE_AWARE) != XMF::NIL)) {
            bool wildcard_prefix = (not expected_prefix.empty()) and (expected_prefix IS "*");
            if (wildcard_prefix) return true;

            if (not expected_prefix.empty()) {
               auto expected_hash = test_namespace(expected_prefix);
               if (not expected_hash) return false;
               if (candidate_prefix.empty()) return false;
               auto candidate_hash = resolve_namespace(candidate_prefix, Candidate);
               if (not candidate_hash) return false;
               return *candidate_hash IS *expected_hash;
            }

            return candidate_prefix.empty();
         }

         return kt::iequals(test_name, attribute_name);
      }

      return false;
   }

   if (NodeTest->type IS XQueryNodeType::NODE_TYPE_TEST) {
      if (NodeTest->value IS "node") return true;
      if (not Candidate) return false;

      if (NodeTest->value IS "text") {
         if (not Candidate->isContent()) return false;
         return ((Candidate->Flags & (XTF::COMMENT | XTF::INSTRUCTION | XTF::NOTATION)) IS XTF::NIL);
      }

      if (NodeTest->value IS "comment") {
         bool has_comment_flag = Candidate ? (((Candidate->Flags & XTF::COMMENT) IS XTF::NIL) ? false : true) : false;
         return Candidate and has_comment_flag;
      }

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

      std::string candidate_target(candidate_name);
      return kt::iequals(candidate_target, NodeTest->value);
   }

   if (not Candidate) return false;

   if (NodeTest->type IS XQueryNodeType::WILDCARD) {
      return Candidate->isTag() and ((Candidate->Flags & (XTF::INSTRUCTION | XTF::COMMENT)) IS XTF::NIL);
   }

   if (NodeTest->type IS XQueryNodeType::NAME_TEST) {
      std::string_view test_name = NodeTest->value;
      if (test_name.empty()) return false;

      std::string_view candidate_name = Candidate->name();

      if ((not xml) or ((xml->Flags & XMF::NAMESPACE_AWARE) != XMF::NIL)) {
         std::string_view expected_prefix;
         std::string_view expected_local = test_name;

         if (auto colon = test_name.find(':'); colon != std::string::npos) {
            expected_prefix = test_name.substr(0, colon);
            expected_local = test_name.substr(colon + 1);
         }

         std::string_view candidate_prefix;
         std::string_view candidate_local = candidate_name;

         if (auto colon = candidate_name.find(':'); colon != std::string::npos) {
            candidate_prefix = candidate_name.substr(0, colon);
            candidate_local = candidate_name.substr(colon + 1);
         }

         bool wildcard_local = expected_local.find('*') != std::string::npos;
         bool name_matches = wildcard_local ? kt::wildcmp(expected_local, candidate_local) : kt::iequals(expected_local, candidate_local);
         if (not name_matches) return false;

         if (not expected_prefix.empty()) {
            bool wildcard_prefix = expected_prefix IS "*";
            if (wildcard_prefix) return Candidate->isTag();

            auto expected_hash = test_namespace(expected_prefix);
            if (not expected_hash) return false;
            return Candidate->NamespaceID IS *expected_hash;
         }

         auto default_hash = test_namespace({});
         uint32_t expected_namespace = default_hash ? *default_hash : 0u;
         return Candidate->NamespaceID IS expected_namespace;
      }

      if (test_name.find('*') != std::string::npos) return kt::wildcmp(test_name, candidate_name);

      return kt::iequals(test_name, candidate_name);
   }

   return false;
}
