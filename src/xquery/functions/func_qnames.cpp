//********************************************************************************************************************
// XPath QName Functions

namespace {

struct CanonicalQName
{
   bool valid = false;
   std::string prefix;
   std::string local_name;
   std::string namespace_uri;
};

static CanonicalQName decode_qname_string(std::string_view Value)
{
   CanonicalQName result;
   if (Value.starts_with("Q{")) {
      size_t closing = Value.find('}');
      if (closing IS std::string_view::npos) return result;
      result.namespace_uri = Value.substr(2, closing - 2);
      Value.remove_prefix(closing + 1);
   }

   result.valid = parse_qname_lexical_value(Value, result.prefix, result.local_name);
   return result;
}

static std::vector<std::string> collect_in_scope_prefixes(XTag *Node, extXML *Document)
{
   std::vector<std::string> prefixes;
   std::unordered_set<std::string> seen;

   XTag *current = Node;
   while (current) {
      for (size_t index = 1; index < current->Attribs.size(); ++index) {
         const auto &attrib = current->Attribs[index];
         if (attrib.Name.compare(0, 6, "xmlns:") IS 0) {
            std::string declared = attrib.Name.substr(6);
            if (seen.insert(declared).second) prefixes.push_back(declared);
         }
         else if (attrib.Name.compare("xmlns") IS 0) {
            if (seen.insert(std::string()).second and not attrib.Value.empty()) prefixes.emplace_back();
         }
      }

      if (not Document or (current->ParentID IS 0)) break;
      current = Document->getTag(current->ParentID);
   }

   if (seen.insert("xml").second) prefixes.push_back("xml");

   return prefixes;
}

} // namespace

XPathVal XPathFunctionLibrary::function_QName(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.size() < 2) return XPathVal(kt::vector<XTag *>());

   std::string namespace_uri;
   if (not Args[0].is_empty()) namespace_uri = trim_view(Args[0].to_string());

   if (Args[1].is_empty()) return XPathVal(kt::vector<XTag *>());
   std::string prefix;
   std::string local;
   if (not parse_qname_lexical_value(Args[1].to_string(), prefix, local)) {
      record_function_error(Context, "FOCA0002: Invalid lexical QName.");
      return XPathVal(kt::vector<XTag *>());
   }

   if ((not prefix.empty()) and namespace_uri.empty()) {
      record_function_error(Context, "FOCA0002: QName with prefix requires a non-empty namespace URI.");
      return XPathVal(kt::vector<XTag *>());
   }

   std::string encoded = canonicalise_qname_value(namespace_uri, prefix, local);
   XPathVal result(std::move(encoded));
   result.set_schema_type(xml::schema::registry().find_descriptor(xml::schema::SchemaType::XSQName));
   return result;
}

XPathVal XPathFunctionLibrary::function_resolve_QName(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.size() < 2) return XPathVal(kt::vector<XTag *>());
   if (Args[0].is_empty()) return XPathVal(kt::vector<XTag *>());

   std::string prefix;
   std::string local;
   if (not parse_qname_lexical_value(Args[0].to_string(), prefix, local) or (prefix IS "xmlns")) {
      record_function_error(Context, "FOCA0002: Invalid lexical QName.");
      return XPathVal(kt::vector<XTag *>());
   }

   XTag *element_node = nullptr;
   if (Args[1].Type IS XPVT::NodeSet) {
      if (not Args[1].node_set.empty()) element_node = Args[1].node_set[0];
   }

   if (not element_node) element_node = Context.context_node;
   if ((not element_node) or (not element_node->isTag())) return XPathVal(kt::vector<XTag *>());

   auto namespace_uri = find_in_scope_namespace(element_node, Context.xml, prefix);

   if ((not prefix.empty()) and namespace_uri.empty()) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal(kt::vector<XTag *>());
   }

   std::string encoded = canonicalise_qname_value(namespace_uri, prefix, local);
   XPathVal result(std::move(encoded));
   result.set_schema_type(xml::schema::registry().find_descriptor(xml::schema::SchemaType::XSQName));
   return result;
}

XPathVal XPathFunctionLibrary::function_prefix_from_QName(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.empty()) return XPathVal(kt::vector<XTag *>());
   if (Args[0].is_empty()) return XPathVal(kt::vector<XTag *>());

   CanonicalQName qname = decode_qname_string(Args[0].to_string());
   if (not qname.valid) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal(kt::vector<XTag *>());
   }

   if (qname.prefix.empty()) return XPathVal(kt::vector<XTag *>());
   return XPathVal(qname.prefix);
}

XPathVal XPathFunctionLibrary::function_local_name_from_QName(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.empty()) return XPathVal(kt::vector<XTag *>());
   if (Args[0].is_empty()) return XPathVal(kt::vector<XTag *>());

   CanonicalQName qname = decode_qname_string(Args[0].to_string());
   if (not qname.valid) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal(kt::vector<XTag *>());
   }

   if (qname.local_name.empty()) return XPathVal(kt::vector<XTag *>());
   return XPathVal(qname.local_name);
}

XPathVal XPathFunctionLibrary::function_namespace_uri_from_QName(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.empty()) return XPathVal(kt::vector<XTag *>());
   if (Args[0].is_empty()) return XPathVal(kt::vector<XTag *>());

   CanonicalQName qname = decode_qname_string(Args[0].to_string());
   if (not qname.valid) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
      return XPathVal(kt::vector<XTag *>());
   }

   if (qname.namespace_uri.empty()) return XPathVal(std::string());
   return XPathVal(qname.namespace_uri);
}

XPathVal XPathFunctionLibrary::function_namespace_uri_for_prefix(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.size() < 2) return XPathVal(kt::vector<XTag *>());

   std::string prefix;
   if (not Args[0].is_empty()) prefix = trim_view(Args[0].to_string());

   XTag *element_node = nullptr;
   if (Args[1].Type IS XPVT::NodeSet) {
      if (not Args[1].node_set.empty()) element_node = Args[1].node_set[0];
   }

   if (not element_node) element_node = Context.context_node;
   if ((not element_node) or (not element_node->isTag())) return XPathVal(kt::vector<XTag *>());

   auto namespace_uri = find_in_scope_namespace(element_node, Context.xml, prefix);

   if (namespace_uri.empty()) return XPathVal(kt::vector<XTag *>());
   return XPathVal(namespace_uri);
}

XPathVal XPathFunctionLibrary::function_in_scope_prefixes(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   XTag *element_node = nullptr;
   if (not Args.empty() and (Args[0].Type IS XPVT::NodeSet)) {
      if (not Args[0].node_set.empty()) element_node = Args[0].node_set[0];
   }

   if (not element_node) element_node = Context.context_node;
   if ((not element_node) or (not element_node->isTag())) {
      SequenceBuilder builder;
      append_value_to_sequence(XPathVal("xml"), builder);
      return make_sequence_value(std::move(builder));
   }

   std::vector<std::string> prefixes = collect_in_scope_prefixes(element_node, Context.xml);
   SequenceBuilder builder;
   for (const auto &prefix : prefixes) {
      append_value_to_sequence(XPathVal(prefix), builder);
   }

   return make_sequence_value(std::move(builder));
}
