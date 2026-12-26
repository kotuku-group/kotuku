//********************************************************************************************************************
// XPath Node Set Functions

XPathVal XPathFunctionLibrary::function_last(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   return integer_result(double(Context.size));
}

XPathVal XPathFunctionLibrary::function_position(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   return integer_result(double(Context.position));
}

XPathVal XPathFunctionLibrary::function_count(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   return integer_result(Args.empty() ? 0 : double(for_sequence_length(Args[0])));
}

XPathVal XPathFunctionLibrary::function_id(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   kt::vector<XTag *> results;

   if (Args.empty()) return XPathVal(results);

   auto requested_ids = collect_requested_ids(Args);
   if (requested_ids.empty()) return XPathVal(results);
   if (not Context.xml) return XPathVal(results);

   std::unordered_set<int> seen_tags;

   std::function<void(XTag &)> visit = [&](XTag &Tag) {
      if (Tag.isTag()) {
         for (size_t index = 1; index < Tag.Attribs.size(); ++index) {
            const auto &attrib = Tag.Attribs[index];
            if (not (kt::iequals(attrib.Name, "id") or kt::iequals(attrib.Name, "xml:id"))) continue;

            if (matches_requested_id(requested_ids, attrib.Value)) {
               if (seen_tags.insert(Tag.ID).second) results.push_back(&Tag);
               break;
            }
         }
      }

      for (auto &child : Tag.Children) visit(child);
   };

   for (auto &root : Context.xml->Tags) visit(root);

   return XPathVal(results);
}

XPathVal XPathFunctionLibrary::function_local_name(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   XTag *target_node = nullptr;
   const XMLAttrib *target_attribute = nullptr;

   if (Args.empty()) {
      target_node = Context.context_node;
      target_attribute = Context.attribute_node;
   }
   else if (Args[0].Type IS XPVT::NodeSet) target_node = Args[0].node_set.empty() ? nullptr : Args[0].node_set[0];
   else return XPathVal(std::string());

   if (target_attribute) {
      std::string_view name = target_attribute->Name;
      if (!name.empty() and name.front() IS '?') return XPathVal(std::string(name.substr(1)));
      auto colon = name.find(':');
      if (colon IS std::string::npos) return XPathVal(std::string(name));
      return XPathVal(std::string(name.substr(colon + 1)));
   }

   if (not target_node) return XPathVal(std::string());
   if (target_node->Attribs.empty()) return XPathVal(std::string());

   std::string_view node_name = target_node->Attribs[0].Name;
   if (!node_name.empty() and node_name.front() IS '?') return XPathVal(std::string(node_name.substr(1)));
   if (node_name.empty()) return XPathVal(std::string());

   auto colon = node_name.find(':');
   if (colon IS std::string::npos) return XPathVal(std::string(node_name));
   return XPathVal(std::string(node_name.substr(colon + 1)));
}

XPathVal XPathFunctionLibrary::function_namespace_uri(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   XTag *target_node = nullptr;
   const XMLAttrib *target_attribute = nullptr;

   if (Args.empty()) {
      target_node = Context.context_node;
      target_attribute = Context.attribute_node;
   }
   else if (Args[0].Type IS XPVT::NodeSet) {
      if (not Args[0].node_set.empty()) target_node = Args[0].node_set.front();
      if (not Args[0].node_set_attributes.empty()) target_attribute = Args[0].node_set_attributes.front();
   }
   else return XPathVal(std::string());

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
   XTag *target_node = nullptr;
   const XMLAttrib *target_attribute = nullptr;

   if (Args.empty()) {
      target_node = Context.context_node;
      target_attribute = Context.attribute_node;
   }
   else if (Args[0].Type IS XPVT::NodeSet) target_node = Args[0].node_set.empty() ? nullptr : Args[0].node_set[0];
   else return XPathVal(std::string());

   if (target_attribute) return XPathVal(target_attribute->Name);

   if (not target_node) return XPathVal(std::string());
   if (target_node->Attribs.empty()) return XPathVal(std::string());

   std::string name = target_node->Attribs[0].Name;
   if (!name.empty() and name.front() IS '?') name.erase(0, 1);
   return XPathVal(std::move(name));
}
