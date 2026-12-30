//********************************************************************************************************************
// XPath Axis Evaluation System Implementation
//
// The axis evaluator encapsulates the traversal rules needed to support XPath's location steps in Kotuku's XML
// engine.  XPath exposes a wide variety of axes—child, ancestor, following, namespace, and so forth—that each
// describe a different relationship between nodes.  Translating those abstract relationships into concrete
// navigation across the engine's tree representation requires a fair amount of bookkeeping: we need to preserve
// document order, honour namespace scoping, emulate axes that are not represented explicitly in the DOM (such as
// attributes or namespaces), and provide deterministic handling for synthetic nodes used by the evaluator.
//
// This file implements the traversal logic in a stand-alone helper so that the tokeniser, parser, and evaluator can
// remain focused on syntactic and semantic concerns.  The AxisEvaluator is responsible for translating an AxisType
// into a set of XTag pointers and providing utility operations that encode XPath's ordering semantics.
// The caller normalises nodes and attributes after applying predicates.

#include "../eval/eval_detail.h"

struct AxisNameMapping {
   AxisType Type;
   std::string_view Name;
};

constexpr static std::array axis_mappings {
   AxisNameMapping{ AxisType::CHILD, "child" },
   AxisNameMapping{ AxisType::DESCENDANT, "descendant" },
   AxisNameMapping{ AxisType::DESCENDANT_OR_SELF, "descendant-or-self" },
   AxisNameMapping{ AxisType::FOLLOWING, "following" },
   AxisNameMapping{ AxisType::FOLLOWING_SIBLING, "following-sibling" },
   AxisNameMapping{ AxisType::PARENT, "parent" },
   AxisNameMapping{ AxisType::ANCESTOR, "ancestor" },
   AxisNameMapping{ AxisType::ANCESTOR_OR_SELF, "ancestor-or-self" },
   AxisNameMapping{ AxisType::PRECEDING, "preceding" },
   AxisNameMapping{ AxisType::PRECEDING_SIBLING, "preceding-sibling" },
   AxisNameMapping{ AxisType::SELF, "self" },
   AxisNameMapping{ AxisType::ATTRIBUTE, "attribute" },
   AxisNameMapping{ AxisType::NAMESPACE, "namespace" }
};

//********************************************************************************************************************
// Dispatch helper that selects the concrete traversal routine for a requested axis.

void AxisEvaluator::evaluate_axis(AxisType Axis, XTag *ContextNode, NODES &Output) {
   Output.clear();
   if (not ContextNode) return;
   if (((Axis IS AxisType::FOLLOWING_SIBLING) or (Axis IS AxisType::PRECEDING_SIBLING)) and
       ((ContextNode->Flags & XTF::NAMESPACE) != XTF::NIL)) return;
   Output.reserve(estimate_result_size(Axis, ContextNode));

   switch (Axis) {
      case AxisType::CHILD:
         evaluate_child_axis(ContextNode, Output);
         break;
      case AxisType::DESCENDANT:
         evaluate_descendant_axis(ContextNode, Output);
         break;
      case AxisType::PARENT:
         evaluate_parent_axis(ContextNode, Output);
         break;
      case AxisType::ANCESTOR:
         evaluate_ancestor_axis(ContextNode, Output);
         break;
      case AxisType::FOLLOWING_SIBLING:
         evaluate_following_sibling_axis(ContextNode, Output);
         break;
      case AxisType::PRECEDING_SIBLING:
         evaluate_preceding_sibling_axis(ContextNode, Output);
         break;
      case AxisType::FOLLOWING:
      case AxisType::PRECEDING:
         evaluate_document_axis(Axis, ContextNode, Output);
         break;
      case AxisType::NAMESPACE:
         evaluate_namespace_axis(ContextNode, Output);
         break;
      case AxisType::SELF:
         evaluate_self_axis(ContextNode, Output);
         break;
      case AxisType::DESCENDANT_OR_SELF:
         evaluate_descendant_or_self_axis(ContextNode, Output);
         break;
      case AxisType::ANCESTOR_OR_SELF:
         evaluate_ancestor_or_self_axis(ContextNode, Output);
         break;
      default:
         break;
   }
}

//********************************************************************************************************************
// Clear any synthetic namespace nodes created by namespace axis evaluation.

void AxisEvaluator::reset_namespace_nodes() {
   namespace_node_storage.clear();
   namespaces_by_owner.clear();
   namespace_owners.clear();
}

void AxisEvaluator::retain_namespace_nodes(std::vector<std::unique_ptr<XTag>> &Storage)
{
   for (auto &node : namespace_node_storage) Storage.push_back(std::move(node));
   reset_namespace_nodes();
}

//********************************************************************************************************************
// Translate an axis identifier from the query text into the internal AxisType enumeration.

std::optional<AxisType> AxisEvaluator::lookup_axis_name(std::string_view AxisName)
{
   auto match = std::ranges::find_if(axis_mappings, [AxisName](const AxisNameMapping &Entry) {
      return AxisName IS Entry.Name;
   });

   if (match != axis_mappings.end()) return match->Type;
   return std::nullopt;
}

//********************************************************************************************************************
// Find the parent of a node in a constructed tree.  These trees are not in any document's tag map, but their negative
// IDs descend in document order, so a node can be reached from its root with a binary search at each level.
//
// IDs only guide the search; a match requires the address of the reference node.  An ID can be issued again after
// temporary trees are discarded, and a node from another query can have the same ID.  Nothing is cached, because trees
// can be freed and their addresses reused during a query.

XTag * AxisEvaluator::find_constructed_parent(XTag *ReferenceNode)
{
   if ((not constructed_nodes) or (constructed_nodes->empty())) return nullptr;

   const auto id = ReferenceNode->ID;

   // Each completed tree occupies a separate range of IDs, including trees kept for prolog variables.

   auto next_tree = std::partition_point(constructed_nodes->begin(), constructed_nodes->end(), [id](const auto &Root) {
      return Root->ID > id;
   });
   if (next_tree IS constructed_nodes->begin()) return nullptr;

   XTag *parent = std::prev(next_tree)->get();
   while (parent->ID > id) {
      // The branch to follow is the last child that does not come after the reference node.
      auto next = std::partition_point(parent->Children.begin(), parent->Children.end(), [id](const XTag &Child) {
         return Child.ID >= id;
      });
      if (next IS parent->Children.begin()) return nullptr;

      XTag *child = &(*std::prev(next));
      if (child IS ReferenceNode) return parent;
      parent = child;
   }

   return nullptr;
}

//********************************************************************************************************************
// Namespace nodes belong to an element without occupying a slot in its child array.

XTag * AxisEvaluator::namespace_owner(XTag *Node) const
{
   auto owner = namespace_owners.find(Node);
   return owner IS namespace_owners.end() ? nullptr : owner->second;
}

//********************************************************************************************************************
// Perform an ID-based lookup with caching to avoid repeated depth-first scans.

XTag * AxisEvaluator::find_parent(XTag *ReferenceNode)
{
   if (not ReferenceNode) return nullptr;

   if ((ReferenceNode->Flags & XTF::NAMESPACE) != XTF::NIL) return namespace_owner(ReferenceNode);
   auto parent_id = ReferenceNode->ParentID;
   if (parent_id IS 0) return nullptr;
   if (parent_id < 0) return find_constructed_parent(ReferenceNode);

   auto resolve_in_document = [ReferenceNode, parent_id](extXML *Document) -> XTag * {
      if (!Document) return nullptr;

      auto &map = Document->getMap();
      auto node_iter = map.find(ReferenceNode->ID);
      if (node_iter IS map.end()) return nullptr;
      if (!(node_iter->second IS ReferenceNode)) return nullptr;

      auto parent_iter = map.find(parent_id);
      if (parent_iter IS map.end()) return nullptr;
      return parent_iter->second;
   };

   if (auto *parent = resolve_in_document(xml)) return parent;

   if (state) {
      for (auto &[key, document] : state->XMLCache) {
         if (auto parent = resolve_in_document(document)) return parent;
      }
   }

   if (external_documents) {
      for (auto document : *external_documents) {
         if (auto parent = resolve_in_document(document)) return parent;
      }
   }

   return nullptr;
}

//********************************************************************************************************************
// Estimate the likely result size for an axis to enable optimal vector pre-sizing.

size_t AxisEvaluator::estimate_result_size(AxisType Axis, XTag *ContextNode)
{
   if (!ContextNode) return 0;

   switch (Axis) {
      case AxisType::CHILD:
         return ContextNode->Children.size();

      case AxisType::DESCENDANT:
      case AxisType::DESCENDANT_OR_SELF:
         // Conservative estimate: depth * average children per node
         return ContextNode->Children.size() * 4;

      case AxisType::PARENT:
      case AxisType::SELF:
         return 1;

      case AxisType::ANCESTOR:
      case AxisType::ANCESTOR_OR_SELF:
         // Typical XML depth estimate
         return 10;

      case AxisType::FOLLOWING_SIBLING:
      case AxisType::PRECEDING_SIBLING: {
         if ((ContextNode->Flags & XTF::NAMESPACE) != XTF::NIL) return 0;
         XTag *parent = find_parent(ContextNode);
         return parent ? parent->Children.size() : 0;
      }

      case AxisType::FOLLOWING:
      case AxisType::PRECEDING:
         // Conservative estimate for document-order traversal
         return 20;

      case AxisType::ATTRIBUTE:
         return ContextNode->Attribs.size();

      case AxisType::NAMESPACE:
         return 5; // Typical namespace count estimate

      default:
         return 4; // Conservative fallback
   }
}

//********************************************************************************************************************
// Standard child-axis traversal: collect direct children in document order.

void AxisEvaluator::evaluate_child_axis(XTag *Node, NODES &Output)
{
   Output.clear();
   if (!Node) return;

   Output.reserve(Node->Children.size());

   for (auto &child : Node->Children) {
      Output.push_back(&child);
   }
}

//********************************************************************************************************************
// Append a range of sibling subtrees in document order. The stack holds the unvisited siblings of each
// open branch as a pair of pointers, so its size is limited by the depth of the tree.

void AxisEvaluator::append_subtrees(std::span<XTag> Roots, NODES &Output)
{
   if (Roots.empty()) return;
   auto &stack = arena.acquire_node_vector();
   XTag *current = Roots.data();
   XTag *end = current + Roots.size();

   while (true) {
      Output.push_back(current);

      XTag *next = current + 1;
      if ((current->isTag()) and (!current->Children.empty())) {
         if (next != end) {
            stack.push_back(next);
            stack.push_back(end);
         }
         next = current->Children.data();
         end = next + current->Children.size();
      }
      else if (next IS end) {
         if (stack.empty()) break;
         end = stack.back();
         stack.pop_back();
         next = stack.back();
         stack.pop_back();
      }

      current = next;
   }

   arena.release_node_vector(stack);
}

//********************************************************************************************************************

void AxisEvaluator::evaluate_descendant_axis(XTag *Node, NODES &Output)
{
   append_subtrees(Node->Children, Output);
}

//********************************************************************************************************************
// Parent axis resolves a single parent node by ID reference.

void AxisEvaluator::evaluate_parent_axis(XTag *Node, NODES &Output)
{
   Output.clear();
   if ((Node) and (Node->ParentID != 0)) {
      if (auto *parent = find_parent(Node)) {
         Output.push_back(parent);
      }
   }
}

//********************************************************************************************************************
// Ascend towards the root, collecting each ancestor encountered along the way.

void AxisEvaluator::evaluate_ancestor_axis(XTag *Node, NODES &Output)
{
   Output.clear();
   if (!Node) return;

   Output.reserve(10);

   XTag *parent = find_parent(Node);
   while (parent) {
      Output.push_back(parent);
      parent = find_parent(parent);
   }
}

//********************************************************************************************************************
// Enumerate siblings that appear after the context node under the same parent.

void AxisEvaluator::evaluate_following_sibling_axis(XTag *Node, NODES &Output)
{
   Output.clear();
   if (!Node) return;

   XTag *parent = find_parent(Node);
   if (!parent) return;

   Output.reserve(parent->Children.size());

   bool found_self = false;
   for (auto &child : parent->Children) {
      if (found_self) {
         Output.push_back(&child);
      }

      if (&child IS Node) {
         found_self = true;
      }
   }
}

//********************************************************************************************************************
// Enumerate siblings that appear before the context node under the same parent.

void AxisEvaluator::evaluate_preceding_sibling_axis(XTag *Node, NODES &Output)
{
   Output.clear();
   if (!Node) return;

   XTag *parent = find_parent(Node);
   if (!parent) return;

   Output.reserve(parent->Children.size());

   for (auto &child : parent->Children) {
      if (&child IS Node) {
         break;
      }

      Output.push_back(&child);
   }
   std::reverse(Output.begin(), Output.end());
}

//********************************************************************************************************************
// Walk up the tree once, skipping the context subtree and its ancestors. Reverse only the range just
// appended for each preceding step so positional predicates see the nearest nodes first.

void AxisEvaluator::evaluate_document_axis(AxisType Axis, XTag *Node, NODES &Output)
{
   // A namespace precedes all the owner's children. Its preceding axis is the owner's preceding axis.
   if ((Node->Flags & XTF::NAMESPACE) != XTF::NIL) {
      Node = namespace_owner(Node);
      if (not Node) return;
      if (Axis IS AxisType::FOLLOWING) append_subtrees(Node->Children, Output);
   }

   while (Node) {
      // The implicit document parent can have comments and processing instructions around the root.
      auto *parent = find_parent(Node);
      if (not parent and (not xml or (Node->ID < 0) or (xml->Tags.size() < 2))) break;
      std::span<XTag> siblings(parent ? parent->Children : xml->Tags);
      auto self = std::ranges::find_if(siblings, [Node](XTag &Child) { return &Child IS Node; });
      if (self IS siblings.end()) break;

      auto index = size_t(self - siblings.begin());
      auto range = (Axis IS AxisType::FOLLOWING) ? siblings.subspan(index + 1) : siblings.first(index);
      auto start = Output.size();
      if (parent) append_subtrees(range, Output);
      else {
         for (auto &tag : range) {
            if (is_document_child(tag)) append_subtrees({ &tag, 1 }, Output);
         }
      }
      if (Axis IS AxisType::PRECEDING) std::reverse(Output.begin() + start, Output.end());
      Node = parent;
   }
}

//********************************************************************************************************************
// The returned bindings remain valid until the next namespace collection on this evaluator.

std::span<const AxisEvaluator::NamespaceDeclaration> AxisEvaluator::collect_namespace_declarations(XTag *Node)
{
   if (not Node) return {};

   // Reuse storage vectors to avoid allocations
   visited_node_ids.clear();
   visited_node_ids.reserve(10); // Typical tree depth

   auto &declarations = namespace_declarations;
   declarations.clear();
   declarations.reserve(8); // Typical namespace count

   // Add default xml namespace
   declarations.push_back({"xml", "http://www.w3.org/XML/1998/namespace"});

   for (auto current = Node; current; current = find_parent(current)) {
      if (std::ranges::find(visited_node_ids, current->ID) != visited_node_ids.end()) break;
      visited_node_ids.push_back(current->ID);

      // The innermost declaration wins. Keep undeclarations until all ancestors have been visited.
      for (size_t index = 1; index < current->Attribs.size(); ++index) {
         const auto &attrib = current->Attribs[index];
         std::string prefix;
         if (attrib.Name.starts_with("xmlns:") and (attrib.Name.size() > 6)) prefix = attrib.Name.substr(6);
         else if (attrib.Name != "xmlns") continue;

         if (std::ranges::find(declarations, prefix, &NamespaceDeclaration::prefix) IS declarations.end()) {
            declarations.push_back({std::move(prefix), attrib.Value, current != Node});
         }
      }
      if (not current->ParentID) break;
   }

   std::sort(declarations.begin(), declarations.end());
   return declarations;
}

//********************************************************************************************************************
// Namespace identity is the owning element and prefix, even for inherited bindings.

void AxisEvaluator::evaluate_namespace_axis(XTag *Node, NODES &Output)
{
   Output.clear();
   if (not Node or Node->Attribs.empty() or not Node->isTag() or (Node->Flags != XTF::NIL) or
       (Node->Attribs.front().Name IS "#document")) return;

   auto [it, fresh] = namespaces_by_owner.try_emplace(Node);
   auto &bindings = it->second;
   if (fresh) {
      auto declarations = collect_namespace_declarations(Node);
      bindings.reserve(declarations.size());
      for (const auto &entry : declarations) {
         // An undeclaration shadows an ancestor without producing a node.
         if (entry.uri.empty()) continue;
         auto id = std::numeric_limits<int>::min() + int(namespace_node_storage.size());
         auto node = std::make_unique<XTag>(id);
         node->Flags = XTF::NAMESPACE;
         node->ParentID = Node->ID;
         node->Attribs.emplace_back(entry.prefix, entry.uri);
         namespace_owners.emplace(node.get(), Node);
         bindings.push_back(node.get());
         namespace_node_storage.push_back(std::move(node));
      }
   }
   Output = bindings;
}

//********************************************************************************************************************
// Self axis returns the context node itself.

void AxisEvaluator::evaluate_self_axis(XTag *Node, NODES &Output)
{
   Output.clear();
   if (Node) Output.push_back(Node);
}

//********************************************************************************************************************
// Combine self and descendant traversal for the descendant-or-self axis.

void AxisEvaluator::evaluate_descendant_or_self_axis(XTag *Node, NODES &Output)
{
   Output.clear();
   if (!Node) return;

   Output.push_back(Node);

   append_subtrees(Node->Children, Output);
}

//********************************************************************************************************************
// Combine self and ancestor traversal for the ancestor-or-self axis.

void AxisEvaluator::evaluate_ancestor_or_self_axis(XTag *Node, NODES &Output)
{
   Output.clear();
   if (!Node) return;

   Output.push_back(Node);

   auto &ancestors = arena.acquire_node_vector();
   evaluate_ancestor_axis(Node, ancestors);
   Output.insert(Output.end(), ancestors.begin(), ancestors.end());
   arena.release_node_vector(ancestors);
}

//********************************************************************************************************************
// Construct the chain of ancestors from the root to the specified node.  The resulting path enables
// relative ordering checks for arbitrarily distant nodes.

AxisEvaluator::AncestorPathView AxisEvaluator::build_ancestor_path(XTag *Node)
{
   if (!Node) return {};

   bool cacheable = !(Node->ID IS 0);

   if (cacheable) {
      auto cached = ancestor_path_cache.find(Node);
      if (!(cached IS ancestor_path_cache.end())) {
         return { std::span<XTag *const>(*cached->second), cached->second, true };
      }
   }

   NODES *storage = nullptr;

   if (cacheable) {
      ancestor_path_storage.push_back(std::make_unique<NODES>());
      storage = ancestor_path_storage.back().get();
   }
   else storage = &arena.acquire_node_vector(10);

   storage->clear();

   XTag *current = Node;
   while (current) {
      storage->push_back(current);
      if (!current->ParentID) break;
      current = find_parent(current);
   }

   std::reverse(storage->begin(), storage->end());
   if (cacheable) ancestor_path_cache[Node] = storage;
   return { std::span<XTag *const>(*storage), storage, cacheable };
}

//********************************************************************************************************************
// Release storage acquired for an ancestor path view, returning pooled vectors when appropriate.

void AxisEvaluator::release_ancestor_path(AncestorPathView &View)
{
   if (!View.Storage) return;

   if (!View.Cached) arena.release_node_vector(*View.Storage);

   View.Storage = nullptr;
   View.Path = {};
   View.Cached = false;
}

//********************************************************************************************************************
// Evaluate whether Node1 precedes Node2 in document order, handling synthetic nodes gracefully.
//
// Constructed nodes have negative IDs, allocated in descending order as each tree is built in document order.  They do
// not appear in any document's tag map, so their ancestor paths cannot be resolved and the IDs are compared directly.
// The caches are avoided because they are keyed by address, and temporary constructed nodes can be freed and their
// addresses reused during a query.

bool AxisEvaluator::is_before_in_document_order(XTag *Node1, XTag *Node2, const XMLAttrib *Attribute1,
   const XMLAttrib *Attribute2)
{
   if (Node1 IS Node2) {
      if (not Attribute1 or not Attribute2) return not Attribute1 and Attribute2;
      return std::less<const XMLAttrib *>{}(Attribute1, Attribute2);
   }
   if (not Node1 or not Node2) return not Node1;

   // For a common owner the order is element, namespaces, attributes, then children.
   if (((Node1->Flags | Node2->Flags) & XTF::NAMESPACE) != XTF::NIL) {
      auto left = namespace_owner(Node1);
      auto right = namespace_owner(Node2);
      if (not left) left = Node1;
      if (not right) right = Node2;
      if ((left IS Node1) and (right IS Node2)) return Node1->ID < Node2->ID;
      if (left != right) return is_before_in_document_order(left, right);
      if (left IS Node1) return not Attribute1;
      if (right IS Node2) return Attribute2 != nullptr;
      return Node1->ID < Node2->ID;
   }

   if ((Node1->ID IS 0) or (Node2->ID IS 0)) {
      if (Node1->ID IS Node2->ID) return Node1 < Node2;
      return Node1->ID < Node2->ID;
   }

   if ((Node1->ID < 0) or (Node2->ID < 0)) {
      if (Node1->ID IS Node2->ID) return std::less<XTag *>{}(Node1, Node2); // Trees from separate queries
      if ((Node1->ID < 0) and (Node2->ID < 0)) return Node1->ID > Node2->ID;
      return Node1->ID < Node2->ID; // Constructed nodes precede document nodes
   }

   auto cache_key = std::pair(Node1, Node2);
   auto cached = document_order_cache.find(cache_key);
   if (!(cached IS document_order_cache.end())) return cached->second;

   auto path1_view = build_ancestor_path(Node1);
   auto path2_view = build_ancestor_path(Node2);

   auto path1 = path1_view.Path;
   auto path2 = path2_view.Path;

   bool result = false;

   if (path1.empty() or path2.empty()) {
      result = Node1 < Node2;
   } else {
      size_t max_common = std::min(path1.size(), path2.size());
      size_t index = 0;

      while ((index < max_common) and (path1[index] IS path2[index])) index++;

      if (index IS max_common) {
         result = path1.size() < path2.size();
      }
      else if (index IS 0) {
         auto left = path1[index], right = path2[index];
         if (left->ID IS right->ID) result = std::less<XTag *>{}(left, right);
         else result = left->ID < right->ID;
      }
      else {
         XTag *parent = path1[index - 1];
         XTag *branch1 = path1[index];
         XTag *branch2 = path2[index];

         // Siblings share a contiguous array, so their addresses give their order without a search.

         auto is_child = [parent](XTag *Branch) {
            auto first = parent->Children.data();
            return (not std::less<XTag *>{}(Branch, first)) and
               (std::less<XTag *>{}(Branch, first + parent->Children.size()));
         };

         if (is_child(branch1) and is_child(branch2)) result = std::less<XTag *>{}(branch1, branch2);
         else result = branch1->ID < branch2->ID;
      }
   }

   release_ancestor_path(path1_view);
   release_ancestor_path(path2_view);

   document_order_cache[cache_key] = result;
   document_order_cache[{Node2, Node1}] = not result;

   return result;
}
