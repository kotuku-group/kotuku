// XPath Accessor Functions
//
// Implements XPath 2.0 accessor helpers (base-uri, data, document-uri, node-name, nilled, static-base-uri and
// default-collation) by combining the shared document/schema utilities in accessor_support.cpp with the
// sequence-building helpers declared in func_common.h.

#include "func_map_array_common.h"
#include "accessor_support.h"

//********************************************************************************************************************
// base-uri() as xs:anyURI?
// Returns the base URI for the specified node, or the context node if no argument is provided

XPathVal XPathFunctionLibrary::function_base_uri(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not Args.empty() and not for_sequence_length(Args.front())) return XPathVal(NODES{});
   auto [target_node, target_attribute] = node_target(Args, Context);
   auto base = xpath::accessor::build_base_uri_chain(Context, target_node, target_attribute);
   if (!base.has_value()) return XPathVal(kt::vector<XTag *>());

   return XPathVal(*base);
}

//********************************************************************************************************************
// data($arg as item()*) as xs:anyAtomicType*
// Returns the typed value for each item in the specified sequence

XPathVal XPathFunctionLibrary::function_data(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   XPathVal focus(NODES{});
   const XPathVal *value = Args.empty() ? Context.atomic_item : &Args.front();
   if (not value) {
      if (Context.context_node) focus.node_set.push_back(Context.context_node);
      if (Context.attribute_node) focus.node_set_attributes.push_back(Context.attribute_node);
      value = &focus;
   }

   SequenceBuilder builder;
   auto append = [&](const XPathVal &Sequence, size_t Index) {
      auto *node = Index < Sequence.node_set.size() ? Sequence.node_set[Index] : nullptr;
      const auto &attributes = Sequence.node_set_attributes;
      const auto &items = Sequence.node_set_composite_values;
      bool attribute = (Index < attributes.size()) and attributes[Index];
      bool typed = (Index < items.size()) and items[Index];
      if (attribute or typed or (Sequence.Type != XPVT::NodeSet)) {
         append_value_to_sequence(atomise_sequence_item(Sequence, Index), builder);
      }
      else if (node) {
         auto type = xpath::accessor::infer_schema_type(Context, node, nullptr);
         if (type) {
            XPathVal text(XPathVal::node_string_value(node));
            append_value_to_sequence(type->coerce_value(text, type->schema_type), builder);
         }
         else append_value_to_sequence(atomise_sequence_item(Sequence, Index), builder);
      }
      else append_value_to_sequence(XPathVal(nodeset_item_string(Sequence, Index)), builder);
      return true;
   };

   if (not visit_expanded_items(*value, Context, append)) return XPathVal();
   return make_sequence_value(std::move(builder));
}

//********************************************************************************************************************
// document-uri($arg as node()?) as xs:anyURI?
// Returns the URI property for the specified node.

XPathVal XPathFunctionLibrary::function_document_uri(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   auto target_node = node_target(Args, Context).node;
   auto uri = xpath::accessor::resolve_document_uri(Context, target_node);
   if (!uri.has_value()) return XPathVal(kt::vector<XTag *>());

   return XPathVal(*uri);
}

//********************************************************************************************************************
// has-children($arg as node()?) as xs:boolean
// Check for a child of any kind, including text, comments and processing instructions.

XPathVal XPathFunctionLibrary::function_has_children(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   auto [node, attribute] = node_target(Args, Context);
   if (attribute) return XPathVal(false);
   if (node and not is_xml_declaration(node)) return XPathVal(not node->Children.empty());

   // A document node is represented by a null entry, whereas () has no entries.
   bool document = Args.empty() or not Args.front().node_set.empty();
   if (not document or not Context.xml) return XPathVal(false);
   return XPathVal(std::ranges::any_of(Context.xml->Tags, is_document_child));
}

//********************************************************************************************************************
// node-name($arg as node()?) as xs:QName?
// Returns the node name for the specified node.

XPathVal XPathFunctionLibrary::function_node_name(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   auto [target_node, target_attribute] = node_target(Args, Context);
   if (not target_attribute and (not target_node or target_node->Attribs.empty())) return XPathVal(NODES{});
   const auto &name = target_attribute ? target_attribute->Name : target_node->Attribs[0].Name;
   if (name.empty() or (name IS "#document")) return XPathVal(NODES{});

   std::string prefix, local;
   if (not parse_qname_lexical_value(name, prefix, local)) return XPathVal(NODES{});
   std::string uri;
   if (not prefix.empty() or not target_attribute) uri = find_in_scope_namespace(target_node, Context.xml, prefix);
   XPathVal result(canonicalise_qname_value(uri, prefix, local));
   result.set_schema_type(xml::schema::registry().find_descriptor(xml::schema::SchemaType::XSQName));
   return result;
}

//********************************************************************************************************************
// nilled($arg as node()?) as xs:boolean
// Returns true if the specified element node has an explicit xsi:nil="true" attribute.

XPathVal XPathFunctionLibrary::function_nilled(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   auto target_node = node_target(Args, Context).node;
   if ((!target_node) or target_node->Attribs.empty()) return XPathVal(kt::vector<XTag *>());
   if (target_node->Attribs[0].Name.empty()) return XPathVal(kt::vector<XTag *>());

   bool nilled = xpath::accessor::is_element_explicitly_nilled(Context, target_node);
   return XPathVal(nilled);
}

//********************************************************************************************************************
// static-base-uri() as xs:anyURI?
// Returns the static base URI from the XQuery prolog, or the document base URI if none is defined.

XPathVal XPathFunctionLibrary::function_static_base_uri(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Context.prolog and not Context.prolog->static_base_uri.empty()) {
      return XPathVal(Context.prolog->static_base_uri);
   }

   XTag *target_node = Context.context_node;

   if (!target_node and Context.xml) {
      for (auto &tag : Context.xml->Tags) {
         if ((tag.Flags & XTF::INSTRUCTION) != XTF::NIL) continue;
         target_node = &tag;
         break;
      }
   }

   auto base = xpath::accessor::build_base_uri_chain(Context, target_node, Context.attribute_node);
   if (not base.has_value()) {
      if (Context.prolog) return XPathVal(Context.prolog->static_base_uri);
      else if (Context.xml) {
         if (not Context.xml->Path.empty()) return XPathVal(Context.xml->Path);
      }
   }

   if (!base.has_value()) return XPathVal(kt::vector<XTag *>());

   return XPathVal(*base);
}

//********************************************************************************************************************
// default-collation() as xs:anyURI
// Returns the default collation URI from the XQuery prolog, or the codepoint collation if none is defined.

XPathVal XPathFunctionLibrary::function_default_collation(const std::vector<XPathVal> &, const XPathContext &Context)
{
   if (Context.prolog) {
      const std::string &collation = Context.prolog->default_collation;
      if (!collation.empty()) return XPathVal(collation);
   }

   return XPathVal(std::string("http://www.w3.org/2005/xpath-functions/collation/codepoint"));
}
