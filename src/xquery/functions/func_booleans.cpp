//********************************************************************************************************************
// XPath Boolean Functions

#include "func_common.h"

//********************************************************************************************************************
// Searches up the element tree for an xml:lang attribute. Returns the first discovered language tag or an empty
// string if no language declaration is found in the element or any ancestor.

static std::string find_language_for_node(XTag *Node, extXML *Document)
{
   XTag *current = Node;

   while (current) {
      for (size_t index = 1; index < current->Attribs.size(); ++index) {
         const auto &attrib = current->Attribs[index];
         if (kt::iequals(attrib.Name, "xml:lang")) return attrib.Value;
      }

      if (not Document) break;
      if (current->ParentID IS 0) break;
      current = Document->getTag(current->ParentID);
   }

   return std::string();
}

//********************************************************************************************************************
// Determines whether a candidate language tag matches a requested language according to RFC 4647 basic filtering.
// The candidate matches if it exactly equals the requested language or begins with it followed by a hyphen.
// Empty requested strings never match.

static bool language_matches(const std::string &Candidate, const std::string &Requested)
{
   if (Requested.empty()) return false;

   std::string candidate_lower = lowercase_copy(Candidate);
   std::string requested_lower = lowercase_copy(Requested);

   if (not candidate_lower.starts_with(requested_lower)) return false;
   return (candidate_lower.size() IS requested_lower.size()) or (candidate_lower[requested_lower.size()] IS '-');
}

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
   return XPathVal(effective_boolean_value(Args[0], Context));
}

XPathVal XPathFunctionLibrary::function_not(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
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
   return XPathVal(for_sequence_length(Args[0]) != 0);
}
