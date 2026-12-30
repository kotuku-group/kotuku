// XPath Accessor Functions
//
// Implements XPath 2.0 accessor helpers (base-uri, data, document-uri, node-name, nilled, static-base-uri and
// default-collation) by combining the shared document/schema utilities in accessor_support.cpp with the
// sequence-building helpers declared in func_common.h.

#include "func_map_array_common.h"
#include "accessor_support.h"
#include "../../link/unicode.h"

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
      else if (Context.eval and Context.has_focus()) focus = Context.eval->path_node_value({{ nullptr, nullptr }});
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
   // An empty argument has no node. A single null entry denotes the host document.
   if (not Args.empty() and not for_sequence_length(Args.front())) return XPathVal(NODES{});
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
   if ((not prefix.empty() or not target_attribute) and
       (not target_node or ((target_node->Flags & XTF::NAMESPACE) IS XTF::NIL))) {
      uri = find_in_scope_namespace(target_node, Context.xml, prefix);
   }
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
   if (target_node->Attribs[0].Name.empty() or (target_node->Attribs[0].Name IS "#document")) {
      return XPathVal(NODES{});
   }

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

//********************************************************************************************************************
// XML output for fn:serialize($arg). Protect characters that would change during XML input normalisation.

static void append_xml_text(std::string &Output, std::string_view Text, bool Attribute = false)
{
   while (not Text.empty()) {
      int width = 1;
      uint32_t c = uint8_t(Text.front());
      if (c >= 128) c = UTF8ReadValue(Text, &width);
      if ((width < 1) or (size_t(width) > Text.size())) width = 1;
      if (c IS '&') Output += "&amp;";
      else if (c IS '<') Output += "&lt;";
      else if (c IS '>') Output += "&gt;";
      else if (Attribute and (c IS '"')) Output += "&quot;";
      else if ((c IS '\r') or ((c >= 127) and (c <= 159)) or (c IS 0x2028) or
               (Attribute and ((c IS '\t') or (c IS '\n')))) Output += std::format("&#{};", c);
      else Output += Text.substr(0, width);
      Text.remove_prefix(width);
   }
}

static void append_xml_node(std::string &Output, XTag &Node, AxisEvaluator *Axis = nullptr)
{
   if (Node.Attribs.empty()) return;
   const auto &first = Node.Attribs.front();
   if (first.Name IS "#document") {
      for (auto &child : Node.Children) append_xml_node(Output, child);
   }
   else if ((Node.Flags & XTF::COMMENT) != XTF::NIL) Output += "<!--" + first.Value + "-->";
   else if ((Node.Flags & XTF::INSTRUCTION) != XTF::NIL) {
      Output += "<" + first.Name;
      if (not first.Value.empty()) Output += " " + first.Value;
      Output += "?>";
   }
   else if (Node.isContent()) append_xml_text(Output, first.Value);
   else {
      Output += "<" + first.Name;
      // Only the selected subtree root loses its ancestors. Descendants inherit from the serialised tree.
      if (Axis and Node.ParentID) {
         for (const auto &binding : Axis->collect_namespace_declarations(&Node)) {
            if (not binding.inherited or binding.uri.empty()) continue;
            Output += " xmlns";
            if (not binding.prefix.empty()) Output += ":" + binding.prefix;
            Output += "=\"";
            append_xml_text(Output, binding.uri, true);
            Output += '"';
         }
      }
      for (size_t i = 1; i < Node.Attribs.size(); ++i) {
         const auto &attribute = Node.Attribs[i];
         Output += " " + attribute.Name + "=\"";
         append_xml_text(Output, attribute.Value, true);
         Output += '"';
      }
      if (Node.Children.empty()) Output += "/>";
      else {
         Output += '>';
         for (auto &child : Node.Children) append_xml_node(Output, child);
         Output += "</" + first.Name + ">";
      }
   }
}

XPathVal XPathFunctionLibrary::function_serialize(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   const auto &value = Args.front();
   std::string output;
   bool atomic = false;
   for (size_t i = 0; i < for_sequence_length(value); ++i) {
      if (not is_node_item(value, i)) {
         auto item = extract_sequence_item(value, i);
         if ((item.Type IS XPVT::Array) or (item.Type IS XPVT::Map)) {
            Context.eval->record_error("SENR0001: Cannot serialise a function item", true);
            return XPathVal();
         }
         if (atomic) output += ' ';
         append_xml_text(output, xpath_lexical_string(item));
         atomic = true;
         continue;
      }
      atomic = false;
      auto node = value.node_set[i];
      if (((i < value.node_set_attributes.size()) and value.node_set_attributes[i]) or
          (node and ((node->Flags & XTF::NAMESPACE) != XTF::NIL))) {
         Context.eval->record_error("SENR0001: Cannot serialise a standalone attribute or namespace", true);
         return XPathVal();
      }
      if (node and not is_xml_declaration(node)) append_xml_node(output, *node, &Context.eval->axis_evaluator);
      else if (Context.eval->absolute_root_node) append_xml_node(output, *Context.eval->absolute_root_node);
      else if (Context.xml) {
         for (auto &tag : Context.xml->Tags) {
            if (is_document_child(tag)) append_xml_node(output, tag);
         }
      }
   }
   return XPathVal(output);
}
