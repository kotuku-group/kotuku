//********************************************************************************************************************
// XPath Boolean Functions

//********************************************************************************************************************
// A node at the start of a sequence always matches.  An atomic first item must be the only item, even if
// the evaluator stored it in a node-set wrapper for a filter or variable binding.

bool effective_boolean_value(const XPathVal &Value, const XPathContext &Context)
{
   using Type = xml::schema::SchemaType;
   if (Value.Type IS XPVT::NodeSet) {
      auto count = for_sequence_length(Value);
      if (not count) return false;
      // The document node can be represented by a null node pointer.
      if (Value.node_set_composite_values.empty() or not Value.node_set_composite_values.front()) return true;
      if (count IS 1) return effective_boolean_value(atomise_sequence_item(Value, 0), Context);
   }
   else if ((Value.Type != XPVT::Map) and (Value.Type != XPVT::Array)) {
      auto type = atomic_type(Value);
      if ((type IS Type::XSBoolean) or (type IS Type::XSDouble) or (type IS Type::XSString) or
          (type IS Type::XSUntypedAtomic)) return Value.to_boolean();
   }

   record_function_error(Context, "FORG0006: This sequence has no effective boolean value.");
   return false;
}

//********************************************************************************************************************

XPathVal XPathFunctionLibrary::function_boolean(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.size() != 1) return XPathVal(false);
   return XPathVal(effective_boolean_value(Args[0], Context));
}

XPathVal XPathFunctionLibrary::function_not(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.size() != 1) return XPathVal(true);
   return XPathVal(!effective_boolean_value(Args[0], Context));
}

XPathVal XPathFunctionLibrary::function_true(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return XPathVal(true);
}

XPathVal XPathFunctionLibrary::function_false(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return XPathVal(false);
}

XPathVal XPathFunctionLibrary::function_lang(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.empty()) return XPathVal(false);

   std::string requested = Args[0].to_string();
   if (requested.empty()) return XPathVal(false);

   XTag *node = Context.context_node;
   if (Args.size() > 1) node = Args[1].node_set.empty() ? nullptr : Args[1].node_set.front();
   if (not node) return XPathVal(false);

   std::string language = find_language_for_node(node, Context.xml);
   if (language.empty()) return XPathVal(false);

   return XPathVal(language_matches(language, requested));
}

XPathVal XPathFunctionLibrary::function_exists(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.empty()) return XPathVal(false);

   const XPathVal &value = Args[0];

   if (value.Type IS XPVT::NodeSet) {
      if (not value.node_set.empty()) return XPathVal(true);
      if (value.node_set_string_override.has_value()) return XPathVal(true);
      if (not value.node_set_string_values.empty()) return XPathVal(true);
      if (not value.node_set_attributes.empty()) return XPathVal(true);
      return XPathVal(false);
   }

   return XPathVal(true);
}
