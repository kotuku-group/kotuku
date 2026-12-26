// Evaluate paths, sets, calls and constructors, then deliver top-level results to search callbacks.

#include "eval_detail.h"
#include "../../xml/unescape.h"
#include "../functions/func_map_array_common.h"
#include "../../xml/schema/schema_types.h"

//********************************************************************************************************************
// NCNames use the XML name character sets with the namespace separator excluded.

bool is_valid_ncname(std::string_view Value)
{
   if (Value.empty() or not is_name_start(Value.front())) return false;
   for (char ch : Value) {
      if ((ch IS ':') or not is_name_char(ch)) return false;
   }
   return true;
}

//********************************************************************************************************************
// Removes leading and trailing XML whitespace characters from constructor data so that lexical comparisons can be
// performed using the normalised string.

static std::string trim_constructor_whitespace(std::string_view Value)
{
   size_t start = 0;
   size_t end = Value.length();

   while ((start < end) and (uint8_t(Value[start]) <= 0x20)) ++start;
   while ((end > start) and (uint8_t(Value[end - 1]) <= 0x20)) --end;

   return std::string(Value.substr(start, end - start));
}

static bool is_xml_whitespace_only(std::string_view Value)
{
   for (char ch : Value) {
      if (uint8_t(ch) > 0x20) return false;
   }
   return true;
}

//********************************************************************************************************************
static std::string format_qname(const std::string &Prefix, const std::string &Local)
{
   return Prefix.empty() ? Local : Prefix + ':' + Local;
}

//********************************************************************************************************************
// Parses a QName or expanded QName literal used by computed constructors.  The function recognises the "Q{uri}local"
// form as well as prefixed names and produces a structured representation that downstream evaluators can inspect.

ParsedQName parse_qname(std::string_view Value, bool IsQName)
{
   ParsedQName result;
   auto name = trim_view(Value);
   if (name.starts_with("Q{")) {
      auto expanded = split_expanded_name(name);
      if (not expanded) return result;
      result.namespace_uri = expanded->uri;
      name = expanded->lexical;
      // Only the internal encoding of an xs:QName can include a prefix after the URI.
      if (not IsQName and not is_valid_ncname(name)) return result;
   }

   result.valid = parse_qname_lexical_value(name, result.prefix, result.local);
   return result;
}

namespace {

static constexpr std::string_view xml_schema_namespace_uri("http://www.w3.org/2001/XMLSchema");
static constexpr std::string_view xpath_functions_namespace_uri("http://www.w3.org/2005/xpath-functions");
static constexpr std::string_view xquery_local_namespace_uri("http://www.w3.org/2005/xquery-local-functions");
static constexpr std::string_view xml_namespace_uri("http://www.w3.org/XML/1998/namespace");
static constexpr std::string_view xmlns_namespace_uri("http://www.w3.org/2000/xmlns/");

static constexpr std::string_view math_namespace_uri("http://www.w3.org/2005/xpath-functions/math");
static constexpr std::string_view map_namespace_uri("http://www.w3.org/2005/xpath-functions/map");
static constexpr std::string_view array_namespace_uri("http://www.w3.org/2005/xpath-functions/array");
static constexpr std::string_view error_namespace_uri("http://www.w3.org/2005/xqt-errors");

enum class ConstructorLookupStatus
{
   NotConstructor,
   Resolved,
   UnknownNamespace,
   UnknownType
};

struct ConstructorLookupResult
{
   ConstructorLookupStatus status = ConstructorLookupStatus::NotConstructor;
   std::shared_ptr<xml::schema::SchemaTypeDescriptor> descriptor;
   std::string display_name;
};

[[nodiscard]] static bool descriptor_supports_constructor(const std::shared_ptr<xml::schema::SchemaTypeDescriptor> &Descriptor)
{
   if (!Descriptor) return false;

   switch (Descriptor->schema_type) {
      case xml::schema::SchemaType::XPathNodeSet:
      case xml::schema::SchemaType::XSAnySimpleType:
      case xml::schema::SchemaType::XSAnyAtomicType:
      case xml::schema::SchemaType::XSUntyped:
      case xml::schema::SchemaType::XSAnyType:
         return false;
      default:
         break;
   }

   if (Descriptor->type_name.rfind("xpath:", 0) IS 0) return false;
   return true;
}

[[nodiscard]] static ConstructorLookupResult resolve_constructor_descriptor(
   std::string_view FunctionName, const XPathContext &Context)
{
   ConstructorLookupResult result;
   result.display_name.assign(FunctionName);

   auto *registry = Context.schema_registry ? Context.schema_registry : &xml::schema::registry();
   if (!registry) return result;

   auto descriptor = registry->find_descriptor(FunctionName);
   if (descriptor_supports_constructor(descriptor)) {
      result.status = ConstructorLookupStatus::Resolved;
      result.descriptor = descriptor;
      return result;
   }

   auto parsed = parse_qname(FunctionName);
   if ((not parsed.valid) or parsed.local.empty()) return result;

   bool prefix_unresolved = false;
   std::string namespace_uri = parsed.namespace_uri;

   if (namespace_uri.empty() and (not parsed.prefix.empty())) {
      auto resolved = resolve_namespace_uri(Context, parsed.prefix);
      if (resolved.has_value()) namespace_uri = *resolved;
      else prefix_unresolved = true;
   }

   bool namespace_is_schema = (!namespace_uri.empty()) and (namespace_uri IS xml_schema_namespace_uri);
   bool namespace_is_reserved = (!namespace_uri.empty()) and
      ((namespace_uri IS xpath_functions_namespace_uri) or
       (namespace_uri IS math_namespace_uri) or
       (namespace_uri IS map_namespace_uri) or
       (namespace_uri IS array_namespace_uri) or
       (namespace_uri IS error_namespace_uri) or
       (namespace_uri IS xquery_local_namespace_uri) or
       (namespace_uri IS xml_namespace_uri) or
       (namespace_uri IS xmlns_namespace_uri));
   bool namespace_supports_types = namespace_is_schema;

   if ((!namespace_supports_types) and (!namespace_is_reserved) and (!namespace_uri.empty())) {
      namespace_supports_types = registry->namespace_contains_types(namespace_uri);
   }

   if (!namespace_uri.empty()) {
      descriptor = registry->find_descriptor(namespace_uri, parsed.local);
      if (descriptor_supports_constructor(descriptor)) {
         result.status = ConstructorLookupStatus::Resolved;
         result.descriptor = descriptor;
         return result;
      }
   }

   if (!parsed.prefix.empty()) {
      auto lexical_name = std::format("{}:{}", parsed.prefix, parsed.local);
      descriptor = registry->find_descriptor(lexical_name);
      if (descriptor_supports_constructor(descriptor)) {
         result.status = ConstructorLookupStatus::Resolved;
         result.descriptor = descriptor;
         return result;
      }
   }

   if (prefix_unresolved) {
      result.status = ConstructorLookupStatus::UnknownNamespace;
      return result;
   }

   if (namespace_is_schema or namespace_supports_types) {
      result.status = ConstructorLookupStatus::UnknownType;
   }

   return result;
}

[[nodiscard]] static std::string canonicalise_registered_function_qname(std::string_view FunctionName,
   const XPathContext &Context)
{
   if (split_expanded_name(FunctionName)) return std::string(FunctionName);

   if (auto prolog = Context.prolog) {
      return prolog->normalise_function_qname(FunctionName);
   }

   return std::string(FunctionName);
}

} // namespace

std::optional<std::string> resolve_namespace_uri(const XPathContext &Context, std::string_view Prefix)
{
   if (Prefix.empty()) return std::nullopt;

   if (Context.eval and Context.eval->constructor_scope) {
      if (auto binding = Context.eval->constructor_scope->find(Prefix)) return binding->uri;
   }

   if (Context.prolog) {
      if (auto uri = Context.prolog->find_namespace_uri(Prefix)) return *uri;
   }

   if (Prefix IS std::string_view("xs")) return std::string(xml_schema_namespace_uri);
   if (Prefix IS std::string_view("fn")) return std::string(xpath_functions_namespace_uri);
   if (Prefix IS "math") return std::string(math_namespace_uri);
   if (Prefix IS "map") return std::string(map_namespace_uri);
   if (Prefix IS "array") return std::string(array_namespace_uri);
   if (Prefix IS "err") return std::string(error_namespace_uri);
   if (Prefix IS std::string_view("local")) return std::string(xquery_local_namespace_uri);
   if (Prefix IS std::string_view("xml")) return std::string(xml_namespace_uri);
   if (Prefix IS std::string_view("xmlns")) return std::string(xmlns_namespace_uri);
   return std::nullopt;
}

// A detached constructor has its own declarations even when there is no document to supply ancestors.

std::string find_in_scope_namespace(const XTag *Node, extXML *Document, std::string_view Prefix)
{
   if (Prefix IS "xml") return std::string(xml_namespace_uri);
   if (Prefix IS "xmlns") return std::string(xmlns_namespace_uri);
   while (Node) {
      if (auto binding = extXML::resolvePrefix(Prefix, *Node, true)) return *binding;
      if (not Document or (Node->ParentID IS 0)) break;
      Node = Document->getTag(Node->ParentID);
   }
   return {};
}

// Reserved prefixes are valid in QName values.  The caller checks the rules for the intended use.

bool parse_qname_lexical_value(std::string_view Value, std::string &Prefix, std::string &Local)
{
   auto trimmed = trim_view(Value);
   if (trimmed.empty()) return false;

   size_t colon = trimmed.find(':');
   if (colon IS std::string_view::npos) {
      if (not is_valid_ncname(trimmed)) return false;
      Prefix.clear();
      Local.assign(trimmed);
      return true;
   }

   std::string_view prefix_view = trimmed.substr(0, colon);
   std::string_view local_view = trimmed.substr(colon + 1);
   if (prefix_view.empty() or local_view.empty()) return false;
   if (not is_valid_ncname(prefix_view) or not is_valid_ncname(local_view)) return false;

   Prefix.assign(prefix_view);
   Local.assign(local_view);
   return true;
}

// Keep the expanded name for namespace-aware operations, exposing only the lexical QName to string consumers.

std::string xpath_lexical_string(const XPathVal &Value)
{
   if (Value.get_schema_type() IS xml::schema::SchemaType::XSQName) {
      if (auto name = split_expanded_name(Value.StringValue)) return std::string(name->lexical);
   }
   return Value.to_string();
}

std::string canonicalise_qname_value(std::string_view NamespaceURI, std::string_view Prefix,
   std::string_view Local)
{
   std::string result("Q{");
   result.append(NamespaceURI);
   result.push_back('}');
   if (!Prefix.empty()) {
      result.append(Prefix);
      result.push_back(':');
   }
   result.append(Local);
   return result;
}

std::optional<std::string> resolve_default_element_namespace(const XPathContext &Context)
{
   if (Context.eval and Context.eval->constructor_scope) {
      if (auto binding = Context.eval->constructor_scope->find({})) return binding->uri;
   }

   for (auto prolog = Context.prolog.get(); prolog; prolog = prolog->parent_prolog.get()) {
      if (prolog->default_element_namespace_uri) return prolog->default_element_namespace_uri;
   }
   return std::nullopt;
}

//********************************************************************************************************************

std::optional<std::string> XPathEvaluator::prepare_constructor_text(std::string_view Text, bool IsLiteral) const
{
   if (Text.empty()) {
      if (IsLiteral) return std::string();
      if (prolog_has_boundary_space_preserve()) return std::string();
      return std::nullopt;
   }

   bool whitespace_only = is_xml_whitespace_only(Text);

   if (IsLiteral) {
      if (whitespace_only and (not prolog_has_boundary_space_preserve())) return std::nullopt;
      return std::string(Text);
   }

   if (prolog_construction_preserve()) return std::string(Text);

   if (whitespace_only) {
      if (prolog_has_boundary_space_preserve()) return std::string(Text);
      return std::nullopt;
   }

   if (prolog_has_boundary_space_preserve()) return std::string(Text);

   std::string trimmed = trim_constructor_whitespace(Text);
   if (trimmed.empty()) return std::nullopt;
   return trimmed;
}

//********************************************************************************************************************
// Resolve the signature before evaluating arguments, which can raise dynamic errors or read resources.

bool XPathEvaluator::evaluate_arguments(const XPathNode *FuncNode, uint32_t CurrentPrefix, std::vector<XPathVal> &Args)
{
   Args.clear();
   Args.reserve(FuncNode->child_count());
   for (size_t index = 0; index < FuncNode->child_count(); ++index) {
      Args.push_back(evaluate_expression(FuncNode->get_child(index), CurrentPrefix));
      if (expression_unsupported) return false;
   }
   return true;
}

//********************************************************************************************************************
// Attempts to resolve a function call against the prolog before consulting the built-in library.

std::optional<XPathVal> XPathEvaluator::resolve_user_defined_function(std::string_view FunctionName,
   uint32_t CurrentPrefix, const XPathNode *FuncNode)
{
   auto prolog = context.prolog;
   if (not prolog) return std::nullopt;

   auto arity = FuncNode->child_count();
   const XQueryFunction *function = prolog->find_function(FunctionName, arity);
   if (function) {
      if (function->is_external) {
         auto message = std::format("External function '{}' is not supported.", function->qname);
         record_error(message, FuncNode, true);
         return XPathVal();
      }

      std::vector<XPathVal> args;
      if (not evaluate_arguments(FuncNode, CurrentPrefix, args)) return XPathVal();
      return evaluate_user_defined_function(*function, args, CurrentPrefix, FuncNode);
   }

   bool arity_mismatch = false;
   for (auto current = prolog.get(); current and not arity_mismatch; current = current->parent_prolog.get()) {
      arity_mismatch = std::ranges::any_of(current->functions, [&](const auto &Entry) {
         return Entry.second.qname IS FunctionName;
      });
   }

   if (arity_mismatch) {
      auto message = std::format("XPST0017: Function '{}' does not accept {} {}.",
         FunctionName, arity, arity IS 1 ? "argument" : "arguments");
      record_error(message, FuncNode, true);
      return XPathVal();
   }

   uint32_t namespace_hash = 0;
   if (auto name = split_expanded_name(FunctionName)) {
      if (not name->uri.empty()) namespace_hash = kt::strhash(name->uri);
   }
   else {
      auto separator = FunctionName.find(':');
      if (separator != std::string_view::npos) {
         namespace_hash = prolog->resolve_prefix(FunctionName.substr(0, separator), context.xml);
      }
   }

   std::string module_uri;
   auto import_owner = prolog->find_import_owner(namespace_hash, module_uri);
   if (not import_owner) return std::nullopt;

   auto module_cache = context.module_cache;
   if (!module_cache) {
      auto message = std::format("Module function '{}' requires a module cache.", FunctionName);
      record_error(message, FuncNode, true);
      return XPathVal();
   }

   (void)module_cache->fetch_or_load(module_uri, *import_owner, *this);

   auto module_info = module_cache->find_module(module_uri);
   if (!module_info) {
      auto message = std::format("Module '{}' could not be loaded for function '{}'.", module_uri, FunctionName);
      // Do not force override; preserve earlier, more specific loader diagnostics
      record_error(message, FuncNode, false);
      return XPathVal();
   }

   auto module_prolog = module_info->prolog;
   if (!module_prolog) {
      auto message = std::format("Module '{}' does not expose a prolog.", module_uri);
      record_error(message, FuncNode, true);
      return XPathVal();
   }

   auto module_function = module_prolog->find_function(FunctionName, arity);
   if (!module_function) {
      auto alternative_name = module_prolog->normalise_function_qname(FunctionName);
      if (alternative_name != FunctionName) {
         module_function = module_prolog->find_function(alternative_name, arity);
      }
   }

   if (!module_function) {
      auto message = std::format("XPST0017: Module function '{}' is not exported by namespace '{}'.",
         FunctionName, module_uri);
      record_error(message, FuncNode, true);
      return XPathVal();
   }

   // Arguments belong to the caller's prolog, even when the function lives in an imported module.
   std::vector<XPathVal> args;
   if (not evaluate_arguments(FuncNode, CurrentPrefix, args)) return XPathVal();

   auto previous_prolog = context.prolog;
   auto previous_cache = context.module_cache;

   context.prolog = module_prolog;
   context.module_cache = module_cache;

   XPathVal resolved_value = evaluate_user_defined_function(*module_function, args, CurrentPrefix, FuncNode);

   context.prolog = previous_prolog;
   context.module_cache = previous_cache;

   return resolved_value;
}

//********************************************************************************************************************
// Invokes a function registered directly on the XQuery object instance.

static std::optional<XPathVal> resolve_registered_function(XPathEvaluator &Evaluator,
   std::string_view FunctionName, uint32_t CurrentPrefix, const XPathNode *FuncNode)
{
   if ((not Evaluator.query) or (Evaluator.query->RegisteredFunctions.empty())) return std::nullopt;

   auto canonical_name = canonicalise_registered_function_qname(FunctionName, Evaluator.context);

   auto callback = Evaluator.query->RegisteredFunctions.find(canonical_name);
   if (callback IS Evaluator.query->RegisteredFunctions.end()) {
      std::string_view canonical_view(canonical_name);

      auto &functions = Evaluator.query->RegisteredFunctions;
      for (auto iter = functions.begin(); iter != functions.end(); ++iter) {
         auto registered_name = canonicalise_registered_function_qname(iter->first, Evaluator.context);
         if (std::string_view(registered_name) IS canonical_view) {
            callback = iter;
            break;
         }
      }
   }

   if (callback IS Evaluator.query->RegisteredFunctions.end()) return std::nullopt;
   if (callback->second.stale()) {
      callback->second.unpin();
      Evaluator.query->RegisteredFunctions.erase(callback);
      return std::nullopt;
   }

   // A callback in an argument may change the registration table and invalidate the iterator.
   auto key = callback->first;
   std::vector<XPathVal> args;
   if (not Evaluator.evaluate_arguments(FuncNode, CurrentPrefix, args)) return XPathVal();
   callback = Evaluator.query->RegisteredFunctions.find(key);
   if ((callback IS Evaluator.query->RegisteredFunctions.end()) or callback->second.stale()) {
      Evaluator.record_error("Registered function is no longer available.", FuncNode, true);
      return XPathVal();
   }

   std::vector<XPathValue> public_args;
   public_args.reserve(args.size());
   for (const auto &arg : args) {
      auto &value = public_args.emplace_back((const XPathValue &)arg);
      value.is_integer = is_single_integer(arg);
   }

   XPathValue public_result(XPVT::Boolean);
   public_result.reset();

   if (callback->second.isC()) {
      kt::SwitchContext ctx(callback->second.Context);
      auto routine = (ERR (*)(objXQuery *, std::string_view, const std::vector<XPathValue> &, XPathValue &, APTR))
         callback->second.Routine;
      auto error = routine(Evaluator.query, FunctionName, public_args, public_result, callback->second.Meta);
      if (error != ERR::Okay) {
         auto message = std::format("Registered function '{}' failed: {}.", FunctionName, GetErrorMsg(error));
         Evaluator.record_error(message, FuncNode, true);
         return XPathVal();
      }
   }

   XPathVal result(public_result);
   apply_host_type(public_result, result);
   return result;
}

//********************************************************************************************************************
// Evaluates a prolog-defined function by binding arguments and executing the stored body expression.

XPathVal XPathEvaluator::evaluate_user_defined_function(const XQueryFunction &Function,
   const std::vector<XPathVal> &Args, uint32_t CurrentPrefix, const XPathNode *FuncNode)
{
   if (Function.is_external) {
      auto message = std::format("External function '{}' is not supported.", Function.qname);
      record_error(message, FuncNode, true);
      return XPathVal();
   }

   if (!Function.body) {
      auto message = std::format("Function '{}' is missing a body.", Function.qname);
      record_error(message, FuncNode, true);
      return XPathVal();
   }

   if (Function.parameter_names.size() != Args.size()) {
      auto message = std::format("Function '{}' parameter mismatch.", Function.qname);
      record_error(message, FuncNode, true);
      return XPathVal();
   }

   // Named functions see their own parameters and the prolog, independently of the caller's local bindings.
   decltype(variable_storage) parameters;
   parameters.reserve(Function.parameter_names.size());
   auto caller = std::exchange(context.variables, &parameters);
   auto caller_scope = std::exchange(constructor_scope, nullptr);
   auto restore = kt::Defer([&] {
      context.variables = caller;
      constructor_scope = caller_scope;
   });

   for (size_t index = 0; index < Function.parameter_names.size(); ++index) {
      auto value = Args[index];
      if ((index < Function.parameter_types.size()) and
          not convert_function_value(*this, value, Function.parameter_types[index], FuncNode)) return XPathVal();
      parameters.emplace(Function.parameter_names[index], std::move(value));
   }

   auto result = evaluate_expression(Function.body.get(), CurrentPrefix);
   if (expression_unsupported) {
      auto message = std::format("Function '{}' evaluation failed.", Function.qname);
      record_error(message, FuncNode);
   }
   else if (Function.return_type and not convert_function_value(*this, result, *Function.return_type, FuncNode)) {
      return XPathVal();
   }

   return result;
}

//********************************************************************************************************************
// Evaluates a path expression node and returns the resulting node set as an XPathVal.

XPathVal XPathEvaluator::evaluate_path_expression_value(const XPathNode *PathNode, uint32_t CurrentPrefix)
{
   if (not PathNode) {
      expression_unsupported = true;
      return XPathVal();
   }

   const XPathNode *location = PathNode;
   if (PathNode->type IS XQueryNodeType::PATH) {
      if (PathNode->child_count() IS 0) return XPathVal();
      location = PathNode->get_child(0);
   }

   if ((not location) or (location->type != XQueryNodeType::LOCATION_PATH)) {
      expression_unsupported = true;
      return XPathVal();
   }

   std::vector<const XPathNode *> steps;
   std::vector<std::unique_ptr<XPathNode>> synthetic_steps;

   bool has_root = false;
   bool root_descendant = false;

   for (size_t index = 0; index < location->child_count(); ++index) {
      auto *child = location->get_child(index);
      if (not child) continue;

      if ((index IS 0) and (child->type IS XQueryNodeType::ROOT)) {
         has_root = true;
         root_descendant = child->value IS "//";
         continue;
      }

      if (child->type IS XQueryNodeType::STEP) steps.push_back(child);
   }

   if (root_descendant) {
      auto descendant_step = std::make_unique<XPathNode>(XQueryNodeType::STEP);
      descendant_step->add_child(std::make_unique<XPathNode>(XQueryNodeType::AXIS_SPECIFIER, "descendant-or-self"));
      descendant_step->add_child(std::make_unique<XPathNode>(XQueryNodeType::NODE_TYPE_TEST, "node"));
      steps.insert(steps.begin(), descendant_step.get());
      synthetic_steps.push_back(std::move(descendant_step));
   }

   // The document context is represented by the XML declaration when it is the first top-level entry.
   if (not has_root and (steps.size() > 1) and context.context_node and not context.context_node->Attribs.empty() and
       (context.context_node->Attribs.front().Name IS "?xml") and (steps.front()->child_count() IS 2) and
       (steps.front()->get_child(0)->value IS "self") and (steps.front()->get_child(1)->value IS "node")) {
      has_root = true;
      steps.erase(steps.begin());
   }

   NODES initial_context;

   if (has_root) initial_context.push_back(nullptr);
   else {
      if (context.context_node) initial_context.push_back(context.context_node);
      else initial_context.push_back(nullptr);
   }

   if (steps.empty()) {
      if (has_root and context.context_node and not context.context_node->Attribs.empty() and
          (context.context_node->Attribs[0].Name IS "#document")) return XPathVal(NODES{context.context_node});
      if (has_root and not context.xml and not context.context_node) {
         record_error("XPDY0002: Root path requires a context item.", PathNode, true);
         return XPathVal();
      }
      return XPathVal(initial_context);
   }

   const XPathNode *attribute_step = nullptr;
   const XPathNode *attribute_test = nullptr;

   auto last_step = steps.back();
   if (last_step) {
      const XPathNode *axis_node = nullptr;
      const XPathNode *node_test = nullptr;

      for (size_t index = 0; index < last_step->child_count(); ++index) {
         auto *child = last_step->get_child(index);
         if (not child) continue;

         if (child->type IS XQueryNodeType::AXIS_SPECIFIER) axis_node = child;
         else if ((not node_test) and ((child->type IS XQueryNodeType::NAME_TEST) or
            (child->type IS XQueryNodeType::WILDCARD) or
            (child->type IS XQueryNodeType::NODE_TYPE_TEST))) node_test = child;
      }

      AxisType axis = axis_node ? AxisEvaluator::parse_axis_name(axis_node->value) : AxisType::CHILD;
      if (context.atomic_item and not has_root and (steps.size() IS 1) and (axis IS AxisType::SELF) and
          node_test and (node_test->value IS "node")) return *context.atomic_item;
      if (axis IS AxisType::ATTRIBUTE) {
         attribute_step = last_step;
         attribute_test = node_test;
      }
   }

   std::vector<const XPathNode *> work_steps = steps;
   if (attribute_step) work_steps.pop_back();

   bool unsupported = false;
   NODES node_results;

   if (work_steps.empty()) {
      for (auto *candidate : initial_context) {
         if (candidate) node_results.push_back(candidate);
      }
   }
   else {
      std::vector<AxisMatch> initial_matches;
      initial_matches.reserve(initial_context.size());

      for (auto *candidate : initial_context) {
         const XMLAttrib *attribute = nullptr;
         if ((candidate) and context.attribute_node and (candidate IS context.context_node)) attribute = context.attribute_node;
         initial_matches.push_back({ candidate, attribute });
      }

      node_results = collect_step_results(initial_matches, work_steps, 0, CurrentPrefix, unsupported);
   }

   if (unsupported) {
      expression_unsupported = true;
      return XPathVal();
   }

   axis_evaluator.normalise_node_set(node_results);

   if (context.attribute_node and (steps.size() IS 1)) {
      const XPathNode *step = steps[0];
      const XPathNode *axis_node = nullptr;
      const XPathNode *node_test = nullptr;

      for (size_t index = 0; index < step->child_count(); ++index) {
         auto *child = step->get_child(index);
         if (not child) continue;

         if (child->type IS XQueryNodeType::AXIS_SPECIFIER) axis_node = child;
         else if ((not node_test) and ((child->type IS XQueryNodeType::NAME_TEST) or
            (child->type IS XQueryNodeType::WILDCARD) or
            (child->type IS XQueryNodeType::NODE_TYPE_TEST))) node_test = child;
      }

      AxisType axis = axis_node ? AxisEvaluator::parse_axis_name(axis_node->value) : AxisType::CHILD;

      if ((axis IS AxisType::SELF) and !node_results.empty()) {
         bool accepts_attribute = false;

         if (not node_test) accepts_attribute = true;
         else if (node_test->type IS XQueryNodeType::WILDCARD) accepts_attribute = true;
         else if (node_test->type IS XQueryNodeType::NODE_TYPE_TEST) accepts_attribute = node_test->value IS "node";

         if (accepts_attribute) {
            std::vector<const XMLAttrib *> attribute_refs(node_results.size(), context.attribute_node);
            return XPathVal(node_results, context.attribute_node->Value, {}, std::move(attribute_refs));
         }
      }
   }

   if (attribute_step) return evaluate_attribute_step(node_results, attribute_step, attribute_test, CurrentPrefix);
   return XPathVal(node_results);
}

//********************************************************************************************************************

XPathVal XPathEvaluator::evaluate_path_from_nodes(const NODES &InitialContext,
   const std::vector<const XMLAttrib *> &InitialAttributes, const std::vector<const XPathNode *> &Steps,
   const XPathNode *AttributeStep, const XPathNode *AttributeTest, uint32_t CurrentPrefix)
{
   std::vector<const XPathNode *> work_steps = Steps;

   if (AttributeStep and !work_steps.empty()) work_steps.pop_back();

   NODES node_results;

   if (work_steps.empty()) {
      node_results = InitialContext;
   }
   else {
      std::vector<AxisMatch> initial_matches;
      initial_matches.reserve(InitialContext.size());

      for (size_t index = 0; index < InitialContext.size(); ++index) {
         auto *candidate = InitialContext[index];
         const XMLAttrib *attribute = nullptr;
         if (index < InitialAttributes.size()) attribute = InitialAttributes[index];
         initial_matches.push_back({ candidate, attribute });
      }

      bool unsupported = false;
      node_results = collect_step_results(initial_matches, work_steps, 0, CurrentPrefix, unsupported);

      if (unsupported) {
         expression_unsupported = true;
         return XPathVal();
      }
   }

   axis_evaluator.normalise_node_set(node_results);

   if (AttributeStep) return evaluate_attribute_step(node_results, AttributeStep, AttributeTest, CurrentPrefix);
   return XPathVal(node_results);
}

//********************************************************************************************************************

XPathVal XPathEvaluator::evaluate_attribute_step(const NODES &Nodes, const XPathNode *AttributeStep,
   const XPathNode *AttributeTest, uint32_t CurrentPrefix)
{
   std::vector<std::string> attribute_values;
   NODES attribute_nodes;
   std::vector<const XMLAttrib *> attribute_refs;
   std::vector<const XPathNode *> attribute_predicates;

   for (size_t index = 0; index < AttributeStep->child_count(); ++index) {
      auto *child = AttributeStep->get_child(index);
      if (child and (child->type IS XQueryNodeType::PREDICATE)) attribute_predicates.push_back(child);
   }

   for (auto *candidate : Nodes) {
      if (not candidate) continue;

      auto filtered = dispatch_axis(AxisType::ATTRIBUTE, candidate);
      std::erase_if(filtered, [&](const AxisMatch &Match) {
         return not Match.attribute or
            not match_node_test(AttributeTest, AxisType::ATTRIBUTE, Match.node, Match.attribute);
      });

      // Each predicate sees the positions and size of the preceding predicate's result.
      for (auto *predicate : attribute_predicates) {
         if (filtered.empty()) break;
         size_t kept = 0;
         for (size_t index = 0; index < filtered.size(); ++index) {
            auto &match = filtered[index];
            ContextGuard guard(*this, match.node, index + 1, filtered.size(), match.attribute);
            auto result = evaluate_predicate(predicate, CurrentPrefix);

            if (result IS PredicateResult::UNSUPPORTED) {
               expression_unsupported = true;
               return XPathVal();
            }

            if (result IS PredicateResult::MATCH) filtered[kept++] = match;
         }
         filtered.resize(kept);
      }

      for (auto &match : filtered) {
         attribute_values.push_back(match.attribute->Value);
         attribute_nodes.push_back(match.node);
         attribute_refs.push_back(match.attribute);
      }
   }

   if (attribute_nodes.empty()) return XPathVal(NODES{});

   auto first_value = attribute_values.front();
   return xpath_nodeset_from_components(std::move(attribute_nodes), std::move(attribute_refs),
      std::move(attribute_values), std::move(first_value));
}

//********************************************************************************************************************

XPathVal XPathEvaluator::evaluate_set_value(std::span<const XPathNode *const> Branches, BinaryOperationKind Operation,
   uint32_t CurrentPrefix)
{
   struct NodeIdentity {
      XTag *node;
      const XMLAttrib *attribute;

      bool operator==(const NodeIdentity &) const = default;
   };

   struct NodeIdentityHash {
      size_t operator()(const NodeIdentity &Value) const {
         return std::hash<XTag *>{}(Value.node) ^ (std::hash<const XMLAttrib *>{}(Value.attribute) << 1);
      }
   };

   struct SetEntry {
      NodeIdentity identity;
      std::string text;
   };

   // Union accepts an arbitrary branch list.  The other set operations have exactly two operands.
   if ((Operation != BinaryOperationKind::UNION) and (Branches.size() != 2)) {
      expression_unsupported = true;
      return XPathVal();
   }

   auto saved_context = context;
   auto saved_stack = context_stack;
   auto evaluate_branch = [&](const XPathNode *Branch) {
      auto value = evaluate_expression(Branch, CurrentPrefix);
      context = saved_context;
      context_stack = saved_stack;
      if (value.Type != XPVT::NodeSet) expression_unsupported = true;
      return value;
   };

   auto identity_at = [](const XPathVal &Value, size_t Index) {
      const auto &attributes = Value.node_set_attributes;
      return NodeIdentity{ Value.node_set[Index], Index < attributes.size() ? attributes[Index] : nullptr };
   };

   std::unordered_set<NodeIdentity, NodeIdentityHash> seen;
   std::unordered_set<NodeIdentity, NodeIdentityHash> right_entries;
   std::vector<SetEntry> entries;

   auto append = [&](const XPathVal &Value) {
      for (size_t index = 0; index < Value.node_set.size(); ++index) {
         auto identity = identity_at(Value, index);
         if (Operation != BinaryOperationKind::UNION) {
            if (right_entries.contains(identity) != (Operation IS BinaryOperationKind::INTERSECT)) continue;
         }
         if (not seen.insert(identity).second) continue;

         entries.push_back({ identity, nodeset_item_string(Value, index) });
      }
   };

   if (Operation IS BinaryOperationKind::UNION) {
      for (auto *branch : Branches) {
         auto value = evaluate_branch(branch);
         if (expression_unsupported) return XPathVal();
         append(value);
      }
   }
   else {
      auto left = evaluate_branch(Branches[0]);
      if (expression_unsupported) return XPathVal();
      auto right = evaluate_branch(Branches[1]);
      if (expression_unsupported) return XPathVal();

      right_entries.reserve(right.node_set.size());
      for (size_t i = 0; i < right.node_set.size(); ++i) right_entries.insert(identity_at(right, i));
      seen.reserve(left.node_set.size());
      entries.reserve(left.node_set.size());
      append(left);
   }

   if (entries.empty()) return XPathVal(NODES{});
   bool ordered = prolog_ordering_is_ordered();
   if (ordered) {
      std::stable_sort(entries.begin(), entries.end(), [this](const SetEntry &Left, const SetEntry &Right) {
         if (Left.identity.node IS Right.identity.node) return false;
         return axis_evaluator.is_before_in_document_order(Left.identity.node, Right.identity.node);
      });
   }

   XPathVal result(NODES{});
   result.preserve_node_order = not ordered;
   result.node_set_string_override = entries.front().text;
   result.node_set.reserve(entries.size());
   result.node_set_attributes.reserve(entries.size());
   result.node_set_string_values.reserve(entries.size());
   for (auto &entry : entries) {
      result.node_set.push_back(entry.identity.node);
      result.node_set_attributes.push_back(entry.identity.attribute);
      result.node_set_string_values.push_back(std::move(entry.text));
   }
   return result;
}

//********************************************************************************************************************
// Registers the supplied namespace URI with the owning XML document so constructed nodes reference consistent
// namespace identifiers.

uint32_t XPathEvaluator::register_constructor_namespace(const std::string &URI) const
{
   if (URI.empty()) return 0;
   return xml ? xml->registerNamespace(URI) : kt::strhash(URI);
}

//********************************************************************************************************************
// Discards the temporary nodes that were constructed since the list held Count entries.  Nodes that a cached prolog
// variable may refer to are kept, because the variable can be read again at any point in the query.
//
// Returns true if every node was discarded.  Otherwise the caller must not rewind next_constructed_node_id, because the
// IDs of the kept nodes would be issued again.

bool XPathEvaluator::release_constructed_nodes(size_t Count)
{
   constructed_nodes.resize(std::max(Count, retained_constructed_nodes));
   return constructed_nodes.size() IS Count;
}

//********************************************************************************************************************
// Recursively clones an XML node subtree so constructor operations can duplicate existing content without mutating
// the original document tree.

std::optional<XTag> XPathEvaluator::clone_node_subtree(const XTag &Source, int ParentID)
{
   if (not charge_sandbox_constructed_node()) return std::nullopt;
   XTag clone(next_constructed_node_id--, Source.LineNo);
   clone.ParentID = ParentID;
   clone.Flags = Source.Flags;
   clone.NamespaceID = Source.NamespaceID;
   clone.Attribs = Source.Attribs;

   clone.Children.reserve(Source.Children.size());
   for (const auto &child : Source.Children) {
      auto child_clone = clone_node_subtree(child, clone.ID);
      if (not child_clone) return std::nullopt;
      clone.Children.push_back(std::move(*child_clone));
   }

   return clone;
}

//********************************************************************************************************************
// A lazy prolog variable may have added a complete tree while this tree was under construction.  In that case give
// the enclosing tree a fresh range of IDs before publishing it, so document order never interleaves the two trees.

XPathVal XPathEvaluator::store_constructed_tree(XTag &&Tree)
{
   if ((not constructed_nodes.empty()) and (constructed_nodes.back()->ID < Tree.ID)) {
      auto renumber = [this](auto &Self, XTag &Node, int ParentID) -> void {
         Node.ID = next_constructed_node_id--;
         Node.ParentID = ParentID;
         for (auto &child : Node.Children) Self(Self, child, Node.ID);
      };
      renumber(renumber, Tree, 0);
   }

   auto *root = constructed_nodes.emplace_back(std::make_unique<XTag>(std::move(Tree))).get();
   auto text = XPathVal::node_string_value(root);
   return XPathVal(NODES{root}, text, {text});
}

//********************************************************************************************************************
// Copy the binding along with a constructed attribute.  Use a fresh prefix if the parent already binds it elsewhere.

static std::string bind_constructor_attribute(XTag &Parent, const XTag &Owner, const std::string &Name)
{
   auto colon = Name.find(':');
   if ((colon IS Name.npos) or (Owner.ID >= 0)) return Name;
   auto prefix = Name.substr(0, colon);
   if (prefix IS "xml") return Name;
   auto uri = extXML::resolvePrefix(prefix, Owner, true);
   if (not uri) return Name;

   size_t suffix = 0;
   while (auto existing = extXML::resolvePrefix(prefix, Parent, true)) {
      if (*existing IS *uri) return prefix + Name.substr(colon);
      prefix = std::format("ns{}", suffix++);
   }
   Parent.Attribs.emplace_back("xmlns:" + prefix, *uri);
   return prefix + Name.substr(colon);
}

//********************************************************************************************************************
// Append one enclosed expression at a time.  Separate adjacent atomic values within the expression with spaces, but
// never insert a separator across a node or expression boundary.  Cloned nodes keep their newly allocated IDs.

bool XPathEvaluator::append_constructor_sequence(XTag &Parent, const XPathVal &Value)
{
   // Apply whitespace rules to the complete run.  Only the outer edges are boundaries and a run consisting entirely
   // of whitespace includes the separators between its items.

   std::optional<std::string> atomic_text;
   auto flush_text = [&]() {
      if (not atomic_text) return true;
      auto text = prepare_constructor_text(*atomic_text, false);
      atomic_text.reset();
      if ((not text) or text->empty()) return true;

      if (not charge_sandbox_constructed_node()) return false;
      kt::vector<XMLAttrib> text_attribs;
      text_attribs.emplace_back("", *text);
      XTag text_node(next_constructed_node_id--, 0, text_attribs);
      text_node.ParentID = Parent.ID;
      Parent.Children.push_back(std::move(text_node));
      return true;
   };

   auto append_item = [&](const XPathVal &Sequence, size_t Index) {
      // Typed atomic items can carry placeholder text nodes.  Empty strings still count towards separator placement.

      auto *node = Index < Sequence.node_set.size() ? Sequence.node_set[Index] : nullptr;
      const auto &items = Sequence.node_set_composite_values;
      if ((not node) or ((Index < items.size()) and items[Index])) {
         if (atomic_text) atomic_text->push_back(' ');
         else atomic_text.emplace();
         *atomic_text += xpath_lexical_string(atomise_sequence_item(Sequence, Index));
         return true;
      }

      if (not flush_text()) return false;
      auto *attribute = Index < Sequence.node_set_attributes.size() ? Sequence.node_set_attributes[Index] : nullptr;
      if (attribute) {
         if (attribute->Name.empty()) return true;
         auto name = bind_constructor_attribute(Parent, *node, attribute->Name);
         for (size_t i = 1; i < Parent.Attribs.size(); ++i) {
            if (Parent.Attribs[i].Name IS name) {
               record_error("XQDY0025: Duplicate attribute name in constructor content.", nullptr, true);
               return false;
            }
         }
         Parent.Attribs.emplace_back(std::move(name), attribute->Value);
         return true;
      }

      auto clone = clone_node_subtree(*node, Parent.ID);
      if (not clone) return false;
      Parent.Children.push_back(std::move(*clone));
      return true;
   };

   return visit_expanded_items(Value, context, append_item, "XQTY0105: Constructor content contains a map.")
      and flush_text();
}

//********************************************************************************************************************
// Atomise one enclosed expression, separating its items with spaces even when an item has an empty string value.

static std::optional<std::string> join_atomised_sequence(XPathEvaluator &Evaluator, const XPathVal &Value)
{
   std::string result;
   bool first = true;
   auto append_item = [&](const XPathVal &Sequence, size_t Index) {
      if (not first) result.push_back(' ');
      first = false;
      result += xpath_lexical_string(atomise_sequence_item(Sequence, Index));
      return true;
   };

   if (not visit_expanded_items(Value, Evaluator.context, append_item)) return std::nullopt;
   return result;
}

//********************************************************************************************************************
// Evaluates an attribute value template (AVT) collected during parsing.  The template parts alternate between literal
// text and embedded expressions, and the resolved string is returned for assignment to the constructed attribute.
// Items within one expression are separated by spaces; neighbouring expressions are not.

std::optional<std::string> XPathEvaluator::evaluate_attribute_value_template(const XPathConstructorAttribute &Attribute,
   uint32_t CurrentPrefix)
{
   kt::Log log("XPath");
   std::string result;

   for (int index = 0; index < std::ssize(Attribute.value_parts); ++index) {
      const auto &part = Attribute.value_parts[index];
      if (not part.is_expression) {
         if (part.text.find('&') IS std::string_view::npos) result += part.text;
         else {
            std::string literal;
            if (decode_references(XMF::NIL, part.text, literal) != ERR::Okay) return std::nullopt;
            result += literal;
         }
         continue;
      }

      auto *expr = Attribute.get_expression_for_part(index);
      if (not expr) {
         log.detail("AVT failed at part index %d", index);
         record_error("XPST0003: Attribute value template part is missing its expression.", nullptr, true);
         return std::nullopt;
      }

      std::string previous_xml_error;
      if (xml) previous_xml_error = xml->ErrorMsg;

      size_t previous_constructed = constructed_nodes.size();
      auto saved_id = next_constructed_node_id;
      bool previous_flag = expression_unsupported;
      expression_unsupported = false;
      XPathVal value = evaluate_expression(expr, CurrentPrefix);

      bool evaluation_failed = expression_unsupported;

      if (evaluation_failed) {
         auto build_variable_list = [](const auto &variables) {
            if (variables.empty()) return std::string("[]");
            std::string result = "[";
            bool first = true;
            for (const auto &binding : variables) {
               result += std::format("{}{}", first ? "" : ", ", binding.first);
               first = false;
            }
            return result + "]";
         };

         std::string signature = build_ast_signature(expr);
         std::string variable_list = build_variable_list(*context.variables);

         if (is_trace_enabled()) {
            int variable_count = std::ssize(*context.variables);
            log.msg(VLF::TRACE, "AVT context variable count: %d", variable_count);
            log.msg(VLF::TRACE, "AVT expression failed: %s | context-vars=%s | prev-flag=%s",
               signature.c_str(), variable_list.c_str(), previous_flag ? "true" : "false");
         }

         record_error("Attribute value template expression could not be evaluated.", expr);
         if (xml and xml->ErrorMsg.empty()) xml->ErrorMsg.assign("Attribute value template expression could not be evaluated.");

         if (release_constructed_nodes(previous_constructed)) next_constructed_node_id = saved_id;
         return std::nullopt;
      }

      if ((xml) and (xml->ErrorMsg != previous_xml_error)) xml->ErrorMsg = previous_xml_error;
      auto text = join_atomised_sequence(*this, value);
      if (release_constructed_nodes(previous_constructed)) next_constructed_node_id = saved_id;
      if (not text) return std::nullopt;
      result += *text;
      expression_unsupported = previous_flag;
   }

   return result;
}

//********************************************************************************************************************
// Reduces the child expressions beneath a constructor content node to a single string value.  Each child expression
// is evaluated and the textual representation is concatenated to form the returned content.

std::optional<std::string> XPathEvaluator::evaluate_constructor_content_string(const XPathNode *Node, uint32_t CurrentPrefix,
   bool ApplyWhitespaceRules, bool PreserveConstruction)
{
   if (not Node) return std::string();
   if (not Node->value.empty())
   {
      if (not ApplyWhitespaceRules) return Node->value;
      if (PreserveConstruction) return Node->value;

      auto prepared_literal = prepare_constructor_text(Node->value, false);
      if (prepared_literal.has_value()) return *prepared_literal;
      return std::string();
   }

   if (Node->child_count() IS 0) return std::string();

   const XPathNode *expr = Node->get_child(0);
   if (not expr) return std::string();

   size_t previous_constructed = constructed_nodes.size();
   auto saved_id = next_constructed_node_id;
   XPathVal value = evaluate_expression(expr, CurrentPrefix);
   if (expression_unsupported) {
      if (is_trace_enabled()) {
         std::string signature = build_ast_signature(expr);
         kt::Log("XPath").msg(VLF::TRACE, "Constructor content expression failed: %s", signature.c_str());
      }
      record_error("Constructor content expression could not be evaluated.", expr);
      if (xml and xml->ErrorMsg.empty()) xml->ErrorMsg.assign("Constructor content expression could not be evaluated.");
      if (release_constructed_nodes(previous_constructed)) next_constructed_node_id = saved_id;
      return std::nullopt;
   }

   auto result = join_atomised_sequence(*this, value);
   if (release_constructed_nodes(previous_constructed)) next_constructed_node_id = saved_id;
   if (not result) return std::nullopt;

   if (not ApplyWhitespaceRules) return result;
   if (PreserveConstruction) return result;

   auto prepared = prepare_constructor_text(*result, false);
   if (prepared.has_value()) return *prepared;
   return std::string();
}

//********************************************************************************************************************
// Resolves the lexical name of a constructor by evaluating the optional expression or using the literal metadata
// captured by the parser.  The resulting string retains the raw QName form so later stages can validate namespace
// bindings.

std::optional<std::string> XPathEvaluator::evaluate_constructor_name_string(const XPathNode *Node,
   uint32_t CurrentPrefix, bool *IsQName)
{
   kt::Log log("XPath");

   if (not Node) return std::string();

   size_t previous_constructed = constructed_nodes.size();
   auto saved_id = next_constructed_node_id;
   XPathVal value = evaluate_expression(Node, CurrentPrefix);
   if (expression_unsupported) {
      if (is_trace_enabled()) {
         std::string signature = build_ast_signature(Node);
         log.msg(VLF::TRACE, "Constructor name expression failed: %s", signature.c_str());
      }
      record_error("Constructor name expression could not be evaluated.", Node);
      if (xml and xml->ErrorMsg.empty()) xml->ErrorMsg.assign("Constructor name expression could not be evaluated.");
      if (release_constructed_nodes(previous_constructed)) next_constructed_node_id = saved_id;
      return std::nullopt;
   }

   if (IsQName) *IsQName = value.get_schema_type() IS xml::schema::SchemaType::XSQName;
   std::string raw = value.to_string();
   if (release_constructed_nodes(previous_constructed)) next_constructed_node_id = saved_id;
   return trim_constructor_whitespace(raw);
}

//********************************************************************************************************************
// Builds an XTag representing a direct element constructor.  The function walks the parsed constructor metadata,
// creates namespace scopes, instantiates attributes, and recursively processes nested constructors and enclosed
// expressions.

std::optional<XTag> XPathEvaluator::build_direct_element_node(const XPathNode *Node, uint32_t CurrentPrefix,
   int ParentID)
{
   kt::Log log("XPath");

   if ((not Node) or (Node->type != XQueryNodeType::DIRECT_ELEMENT_CONSTRUCTOR)) {
      record_error("Invalid direct constructor node encountered.", Node, true);
      return std::nullopt;
   }

   const auto *info = Node->get_constructor_info();
   if (not info) {
      record_error("Direct constructor is missing structural metadata.", Node, true);
      return std::nullopt;
   }

   ConstructorNamespaceScope element_scope;
   element_scope.parent = constructor_scope;

   kt::vector<XMLAttrib> element_attributes;
   element_attributes.emplace_back(format_qname(info->prefix, info->name), "");

   // Namespace declarations apply to all enclosed expressions, even in earlier attribute templates.
   for (const auto &attribute : info->attributes) {
      if (not attribute.is_namespace_declaration) continue;
      auto evaluated = evaluate_attribute_value_template(attribute, CurrentPrefix);
      if (not evaluated) return std::nullopt;
      const auto &value = *evaluated;

      if (attribute.prefix.empty() and (attribute.name IS "xmlns")) {
         element_scope.default_namespace.emplace(register_constructor_namespace(value), value);
      }
      else if (attribute.prefix IS "xmlns") {
         if (attribute.name IS "xml") {
            record_error("Cannot redeclare the xml prefix in constructor scope.", Node, true);
            return std::nullopt;
         }

         if (value.empty()) {
            record_error("Namespace prefix declarations require a non-empty URI.", Node, true);
            return std::nullopt;
         }

         element_scope.prefix_bindings[attribute.name] = { register_constructor_namespace(value), value };
      }

      auto attribute_name = format_qname(attribute.prefix, attribute.name);

      element_attributes.emplace_back(attribute_name, value);
   }

   constructor_scope = &element_scope;
   auto restore = kt::Defer([&] { constructor_scope = element_scope.parent; });

   // Keep bindings used by this element and its attributes on the tag itself.  When copying computed attributes
   // we can only inspect local declarations, even when the query has an XML document.

   auto retain_prefix = [&](const std::string &Prefix) -> std::optional<uint32_t> {
      if (Prefix IS "xml") return register_constructor_namespace(std::string(xml_namespace_uri));

      auto local = element_scope.prefix_bindings.find(Prefix);
      if (local != element_scope.prefix_bindings.end()) return local->second.id;

      auto uri = resolve_namespace_uri(context, Prefix);
      if (not uri) return std::nullopt;

      auto id = register_constructor_namespace(*uri);
      element_scope.prefix_bindings.emplace(Prefix, ConstructorNamespaceScope::Binding{ id, *uri });
      element_attributes.emplace_back("xmlns:" + Prefix, *uri);
      return id;
   };

   for (const auto &attribute : info->attributes) {
      if (attribute.is_namespace_declaration) continue;
      auto value = evaluate_attribute_value_template(attribute, CurrentPrefix);
      if (not value) return std::nullopt;

      if (not attribute.prefix.empty() and not retain_prefix(attribute.prefix)) {
         record_error("XQDY0064: Attribute prefix is not bound in constructor scope.", Node, true);
         return std::nullopt;
      }

      auto attribute_name = format_qname(attribute.prefix, attribute.name);
      log.trace("Adding attribute '%s' with value '%s'", attribute_name.c_str(), value->c_str());
      element_attributes.emplace_back(attribute_name, *value);
   }

   uint32_t namespace_id = 0;
   if (not info->namespace_uri.empty()) namespace_id = register_constructor_namespace(info->namespace_uri);
   else if (not info->prefix.empty()) {
      auto resolved = retain_prefix(info->prefix);
      if (not resolved.has_value()) {
         record_error("XQDY0064: Element prefix is not declared within constructor scope.", Node, true);
         return std::nullopt;
      }
      namespace_id = *resolved;
   }
   else if (element_scope.default_namespace.has_value()) namespace_id = element_scope.default_namespace->id;
   else if (auto uri = resolve_default_element_namespace(context)) {
      namespace_id = register_constructor_namespace(*uri);
      element_scope.default_namespace = ConstructorNamespaceScope::Binding{ namespace_id, *uri };
      // Detached nodes cannot consult the declaring ancestor to recover the URI from the namespace ID.
      if (not uri->empty()) element_attributes.emplace_back("xmlns", *uri);
   }

   if (not charge_sandbox_constructed_node()) return std::nullopt;
   XTag element(next_constructed_node_id--, 0);
   element.ParentID = ParentID;
   element.Flags = XTF::NIL;
   element.NamespaceID = namespace_id;
   element.Attribs = element_attributes;

   element.Children.reserve(Node->child_count());

   for (const auto &child_ptr : Node->children)
   {
      const XPathNode *child = child_ptr.get();
      if (not child) continue;

      if (child->type IS XQueryNodeType::DIRECT_ELEMENT_CONSTRUCTOR)
      {
         auto nested = build_direct_element_node(child, CurrentPrefix, element.ID);
         if (not nested) return std::nullopt;
         element.Children.push_back(std::move(*nested));
         continue;
      }

      if (child->type IS XQueryNodeType::CONSTRUCTOR_CONTENT) {
         if (not child->value.empty()) {
            auto text_value = prepare_constructor_text(child->value, true);
            if (not text_value.has_value()) continue;
            if (text_value->find('&') != std::string::npos) {
               if (decode_references(XMF::NIL, *text_value, *text_value) != ERR::Okay) return std::nullopt;
            }

            kt::vector<XMLAttrib> text_attribs;
            text_attribs.emplace_back("", *text_value);
            if (not charge_sandbox_constructed_node()) return std::nullopt;
            XTag text_node(next_constructed_node_id--, 0, text_attribs);
            text_node.ParentID = element.ID;
            element.Children.push_back(std::move(text_node));
            continue;
         }

         const XPathNode *expr = child->get_child(0);
         if (not expr) continue;

         size_t previous_constructed = constructed_nodes.size();
         XPathVal value = evaluate_expression(expr, CurrentPrefix);
         if (expression_unsupported) return std::nullopt;
         if (not append_constructor_sequence(element, value)) return std::nullopt;
         release_constructed_nodes(previous_constructed);
         continue;
      }

      record_error("Unsupported node encountered within direct constructor content.", child, true);
      return std::nullopt;
   }

   return element;
}

//********************************************************************************************************************
// Entry point used by the evaluator to execute direct element constructors in the expression tree.  The resulting
// element is appended to the constructed node list and wrapped in an XPathVal for downstream consumers.

XPathVal XPathEvaluator::evaluate_direct_element_constructor(const XPathNode *Node, uint32_t CurrentPrefix)
{
   auto element = build_direct_element_node(Node, CurrentPrefix, 0);
   if (not element) {
      if (xml and xml->ErrorMsg.empty()) record_error("Direct element constructor could not be evaluated.", Node, true);
      return XPathVal();
   }

   return store_constructed_tree(std::move(*element));
}

//********************************************************************************************************************
// Resolve static and dynamic constructor names once, retaining the namespace separately from the lexical name.

static std::optional<ParsedQName> resolve_computed_constructor_qname(XPathEvaluator &Evaluator,
   const XPathNode *Node, uint32_t CurrentPrefix)
{
   const auto *info = Node->get_constructor_info();
   if (not info) {
      Evaluator.record_error("Computed constructor is missing metadata.", Node, true);
      return std::nullopt;
   }

   ParsedQName name;
   bool expanded = false;
   if (auto expression = Node->get_name_expression()) {
      bool is_qname = false;
      auto value = Evaluator.evaluate_constructor_name_string(expression, CurrentPrefix, &is_qname);
      if (not value) return std::nullopt;
      expanded = is_qname or value->starts_with("Q{");
      name = parse_qname(*value, is_qname);
   }
   else name = { true, info->prefix, info->name, info->namespace_uri };

   if (not name.valid or name.local.empty()) {
      Evaluator.record_error("XQDY0074: Computed constructor name must resolve to a QName.", Node, true);
      return std::nullopt;
   }

   bool attribute = Node->type IS XQueryNodeType::COMPUTED_ATTRIBUTE_CONSTRUCTOR;
   if (not attribute and not expanded and name.prefix.empty() and name.namespace_uri.empty()) {
      if (auto uri = resolve_default_element_namespace(Evaluator.context)) name.namespace_uri = *uri;
   }
   else if (not expanded and name.namespace_uri.empty() and not name.prefix.empty()) {
      if (auto uri = resolve_namespace_uri(Evaluator.context, name.prefix)) name.namespace_uri = *uri;
      if (not Node->has_name_expression() and (name.namespace_uri.empty() or (name.prefix IS "xmlns"))) {
         Evaluator.record_error("XPST0081: Constructor prefix is not bound in the static context.", Node, true);
         return std::nullopt;
      }
      if (name.namespace_uri.empty()) {
         Evaluator.record_error("XQDY0074: Constructor prefix is not bound in scope.", Node, true);
         return std::nullopt;
      }
   }

   if (attribute and name.prefix.empty() and not name.namespace_uri.empty()) {
      name.prefix = name.namespace_uri IS xml_namespace_uri ? "xml" : "ns0";
   }
   if ((name.prefix IS "xmlns") or (name.namespace_uri IS xmlns_namespace_uri) or
       ((name.prefix IS "xml") != (name.namespace_uri IS xml_namespace_uri)) or
       (attribute and name.namespace_uri.empty() and (name.local IS "xmlns"))) {
      Evaluator.record_error(attribute ? "XQDY0044: Invalid namespace for computed attribute." :
         "XQDY0096: Invalid namespace for computed element.", Node, true);
      return std::nullopt;
   }
   return name;
}

//********************************************************************************************************************
// Detached nodes need a local binding for QName accessors and consumers copying the tree into another document.

static void retain_computed_namespace(kt::vector<XMLAttrib> &Attributes, const ParsedQName &Name)
{
   if (Name.namespace_uri.empty() or (Name.prefix IS "xml")) return;
   Attributes.emplace_back(Name.prefix.empty() ? "xmlns" : "xmlns:" + Name.prefix, Name.namespace_uri);
}

//********************************************************************************************************************

bool XPathEvaluator::populate_constructor_children(XTag &Parent, const XPathNode *Content, uint32_t CurrentPrefix)
{
   if (not Content) return true;
   if (not Content->value.empty()) {
      auto text = prepare_constructor_text(Content->value, true);
      if (text) {
         if (not charge_sandbox_constructed_node()) return false;
         kt::vector<XMLAttrib> attributes;
         attributes.emplace_back("", *text);
         auto &child = Parent.Children.emplace_back(next_constructed_node_id--, 0, attributes);
         child.ParentID = Parent.ID;
      }
   }
   else if (auto *expr = Content->get_child(0)) {
      size_t previous_constructed = constructed_nodes.size();
      auto value = evaluate_expression(expr, CurrentPrefix);
      if (expression_unsupported or not append_constructor_sequence(Parent, value)) return false;
      release_constructed_nodes(previous_constructed);
   }
   return true;
}

//********************************************************************************************************************

XPathVal XPathEvaluator::store_leaf_constructed_node(XTF Flags, const std::string &Name, const std::string &Content)
{
   if (not charge_sandbox_constructed_node()) return XPathVal();
   kt::vector<XMLAttrib> attributes;
   attributes.emplace_back(Name, Content);
   auto &node = constructed_nodes.emplace_back(std::make_unique<XTag>(next_constructed_node_id--, 0, attributes));
   node->ParentID = 0;
   node->Flags = Flags;
   node->NamespaceID = 0;
   return XPathVal(NODES{node.get()}, Content, {Content});
}

//********************************************************************************************************************
// Handles computed element constructors where the element name or namespace is driven by runtime expressions.  The
// method prepares the namespace scope and evaluates the content sequence before emitting the constructed element.

XPathVal XPathEvaluator::evaluate_computed_element_constructor(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if ((not Node) or (Node->type != XQueryNodeType::COMPUTED_ELEMENT_CONSTRUCTOR)) {
      record_error("Invalid computed element constructor node encountered.", Node, true);
      return XPathVal();
   }

   auto name = resolve_computed_constructor_qname(*this, Node, CurrentPrefix);
   if (not name) return XPathVal();

   kt::vector<XMLAttrib> element_attributes;
   element_attributes.emplace_back(format_qname(name->prefix, name->local), "");
   retain_computed_namespace(element_attributes, *name);

   if (not charge_sandbox_constructed_node()) return XPathVal();
   XTag element(next_constructed_node_id--, 0, element_attributes);
   element.ParentID = 0;
   element.Flags = XTF::NIL;
   element.NamespaceID = register_constructor_namespace(name->namespace_uri);

   if (not populate_constructor_children(element, Node->get_child(0), CurrentPrefix)) return XPathVal();
   return store_constructed_tree(std::move(element));
}

//********************************************************************************************************************
// Implements computed attribute constructors, resolving the attribute name at runtime and constructing a single
// attribute node according to the XPath specification.

XPathVal XPathEvaluator::evaluate_computed_attribute_constructor(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if ((not Node) or (Node->type != XQueryNodeType::COMPUTED_ATTRIBUTE_CONSTRUCTOR)) {
      record_error("Invalid computed attribute constructor node encountered.", Node, true);
      return XPathVal();
   }

   auto name = resolve_computed_constructor_qname(*this, Node, CurrentPrefix);
   if (not name) return XPathVal();

   const XPathNode *content_node = Node->get_child(0);
   auto value_string = evaluate_constructor_content_string(content_node, CurrentPrefix, false, false);
   if (not value_string) return XPathVal();

   kt::vector<XMLAttrib> attribute_attribs;
   attribute_attribs.emplace_back(DetachedAttributeTag, "");
   attribute_attribs.emplace_back(format_qname(name->prefix, name->local), *value_string);
   retain_computed_namespace(attribute_attribs, *name);

   if (not charge_sandbox_constructed_node()) return XPathVal();
   XTag attribute_tag(next_constructed_node_id--, 0, attribute_attribs);
   attribute_tag.ParentID = 0;
   attribute_tag.Flags = XTF::NIL;
   attribute_tag.NamespaceID = register_constructor_namespace(name->namespace_uri);

   auto stored = std::make_unique<XTag>(std::move(attribute_tag));
   XTag *owner = stored.get();
   const XMLAttrib *attribute_ptr = owner->Attribs.size() > 1 ? &owner->Attribs[1] : nullptr;
   constructed_nodes.push_back(std::move(stored));

   NODES nodes;
   nodes.push_back(owner);

   std::vector<const XMLAttrib *> attributes;
   attributes.push_back(attribute_ptr);

   return XPathVal(nodes, std::nullopt, {}, std::move(attributes));
}

//********************************************************************************************************************
// Evaluates text constructors by flattening the enclosed expression into a string and returning it as a text node
// for inclusion in the result sequence.

XPathVal XPathEvaluator::evaluate_text_constructor(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if ((not Node) or (Node->type != XQueryNodeType::TEXT_CONSTRUCTOR)) {
      record_error("Invalid text constructor node encountered.", Node, true);
      return XPathVal();
   }

   const XPathNode *content_node = Node->get_child(0);
   bool preserve_construction = prolog_construction_preserve();
   auto content = evaluate_constructor_content_string(content_node, CurrentPrefix, true, preserve_construction);
   if (not content) return XPathVal();

   return store_leaf_constructed_node(XTF::NIL, "", *content);
}

//********************************************************************************************************************
// Evaluates comment constructors by producing the textual content and wrapping it in a
// comment node for downstream processing.

XPathVal XPathEvaluator::evaluate_comment_constructor(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if ((not Node) or (Node->type != XQueryNodeType::COMMENT_CONSTRUCTOR)) {
      record_error("Invalid comment constructor node encountered.", Node, true);
      return XPathVal();
   }

   const XPathNode *content_node = Node->get_child(0);
   auto content = evaluate_constructor_content_string(content_node, CurrentPrefix, false, false);
   if (not content) return XPathVal();

   auto double_dash = content->find("--");
   if (not (double_dash IS std::string::npos)) {
      record_error("XQDY0072: Comments cannot contain consecutive hyphen characters.", Node, true);
      return XPathVal();
   }

   if (not content->empty() and (content->back() IS '-')) {
      record_error("XQDY0072: Comments cannot end with a hyphen.", Node, true);
      return XPathVal();
   }

   return store_leaf_constructed_node(XTF::COMMENT, "", *content);
}

//********************************************************************************************************************
// Executes processing-instruction constructors, resolving the target name and content while enforcing NCName rules
// defined by XPath.

XPathVal XPathEvaluator::evaluate_pi_constructor(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if ((not Node) or (Node->type != XQueryNodeType::PI_CONSTRUCTOR)) {
      record_error("Invalid processing-instruction constructor encountered.", Node, true);
      return XPathVal();
   }

   std::string target;

   if (Node->has_name_expression()) {
      auto target_string = evaluate_constructor_name_string(Node->get_name_expression(), CurrentPrefix);
      if (not target_string) return XPathVal();
      target = *target_string;
   }
   else if (const auto *info = Node->get_constructor_info()) target = info->name;

   target = trim_constructor_whitespace(target);

   if (target.empty()) {
      record_error("Processing-instruction constructor requires a target name.", Node, true);
      return XPathVal();
   }

   if (not is_valid_ncname(target)) {
      record_error("Processing-instruction target must be an NCName.", Node, true);
      return XPathVal();
   }

   const XPathNode *content_node = Node->get_child(0);
   auto content = evaluate_constructor_content_string(content_node, CurrentPrefix, false, false);
   if (not content) return XPathVal();

   auto terminator = content->find("?>");
   if (not (terminator IS std::string::npos)) {
      record_error("XQDY0026: Processing-instruction content cannot contain '?>'.", Node, true);
      return XPathVal();
   }

   return store_leaf_constructed_node(XTF::INSTRUCTION, "?" + target, *content);
}

//********************************************************************************************************************
// Produces document nodes by evaluating the enclosed content, constructing a temporary
// root scope, and appending the resulting children to a synthetic document element.

XPathVal XPathEvaluator::evaluate_document_constructor(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if ((not Node) or (Node->type != XQueryNodeType::DOCUMENT_CONSTRUCTOR)) {
      record_error("Invalid document constructor node encountered.", Node, true);
      return XPathVal();
   }

   kt::vector<XMLAttrib> document_attribs;
   document_attribs.emplace_back("#document", "");

   if (not charge_sandbox_constructed_node()) return XPathVal();
   XTag document_node(next_constructed_node_id--, 0, document_attribs);
   document_node.ParentID = 0;
   document_node.Flags = XTF::NIL;
   document_node.NamespaceID = 0;

   if (not populate_constructor_children(document_node, Node->get_child(0), CurrentPrefix)) return XPathVal();
   return store_constructed_tree(std::move(document_node));
}

//********************************************************************************************************************

ERR XPathEvaluator::process_expression_node_set(const XPathVal &Value)
{
   bool tracing_xpath = is_trace_enabled();
   auto trace_nodes_detail = [&](const char *Format, auto ...Args) {
      if (not tracing_xpath) return;
      kt::Log("XPath").msg(VLF::TRACE, Format, Args...);
   };

   struct NodeEntry {
      XTag * node = nullptr;
      const XMLAttrib * attribute = nullptr;
      size_t original_index = 0;
   };

   auto build_index_summary = [](const std::vector<NodeEntry> &Entries) {
      std::string result;
      for (const auto &entry : Entries) {
         if (not result.empty()) result += ", ";
         result += std::to_string(entry.original_index);
      }
      return result;
   };

   std::vector<NodeEntry> entries;
   entries.reserve(Value.node_set.size());

   for (size_t index = 0; index < Value.node_set.size(); ++index) {
      XTag *candidate = Value.node_set[index];
      if (not candidate) continue;

      const XMLAttrib *attribute = nullptr;
      if (index < Value.node_set_attributes.size()) attribute = Value.node_set_attributes[index];

      entries.push_back({ candidate, attribute, index });
   }

   if (tracing_xpath) {
      std::string original_summary = build_index_summary(entries);
      trace_nodes_detail("FLWOR emit initial tuple materialisation: nodes=%zu, attributes=%zu, order=[%s]",
         entries.size(), Value.node_set_attributes.size(), original_summary.c_str());

      for (size_t entry_index = 0; entry_index < entries.size(); ++entry_index) {
         const auto &entry = entries[entry_index];
         int node_id = entry.node ? entry.node->ID : -1;
         const char *attribute_name = (entry.attribute and !entry.attribute->Name.empty()) ?
            entry.attribute->Name.c_str() : "<node>";
         trace_nodes_detail("FLWOR emit initial entry[%zu]: node-id=%d, attribute=%s, original=%zu",
            entry_index, node_id, attribute_name, entry.original_index);
      }
   }

   if (entries.empty()) return ERR::Search;

   bool preserve_order = Value.preserve_node_order or (not prolog_ordering_is_ordered());

   if (preserve_order) {
      std::vector<NodeEntry> unique_entries;
      unique_entries.reserve(entries.size());

      for (const auto &entry : entries) {
         bool duplicate = false;
         for (const auto &existing : unique_entries) {
            if ((existing.node IS entry.node) and (existing.attribute IS entry.attribute)) {
               duplicate = true;
               break;
            }
         }
         if (not duplicate) unique_entries.push_back(entry);
      }

      if (tracing_xpath) {
         std::string preserved_summary = build_index_summary(unique_entries);
         trace_nodes_detail("FLWOR emit preserved-order pass: unique=%zu, order=[%s]", unique_entries.size(),
            preserved_summary.c_str());
      }

      entries.swap(unique_entries);
   }
   else {
      std::stable_sort(entries.begin(), entries.end(), [this](const NodeEntry &Left, const NodeEntry &Right) {
         if (Left.node IS Right.node) return Left.original_index < Right.original_index;
         if (not Left.node) return false;
         if (not Right.node) return true;
         return axis_evaluator.is_before_in_document_order(Left.node, Right.node);
      });

      auto unique_end = std::unique(entries.begin(), entries.end(), [](const NodeEntry &Left, const NodeEntry &Right) {
         return (Left.node IS Right.node) and (Left.attribute IS Right.attribute);
      });
      entries.erase(unique_end, entries.end());

      if (tracing_xpath) {
         std::string sorted_summary = build_index_summary(entries);
         trace_nodes_detail("FLWOR emit document-order pass: unique=%zu, order=[%s]", entries.size(),
            sorted_summary.c_str());
      }
   }

   bool matched = false;

   for (size_t index = 0; index < entries.size(); ++index) {
      auto &entry = entries[index];
      XTag *candidate = entry.node;
      if (not candidate) continue;

      ContextGuard guard(*this, candidate, index + 1, entries.size(), entry.attribute);
      bool should_terminate = false;
      if (tracing_xpath) {
         int node_id = candidate->ID;
         const char *attribute_name = (entry.attribute and !entry.attribute->Name.empty()) ?
            entry.attribute->Name.c_str() : "<node>";
         trace_nodes_detail("FLWOR emit invoking callback index=%zu node-id=%d attribute=%s original=%zu",
            index, node_id, attribute_name, entry.original_index);
      }
      auto callback_error = invoke_callback(candidate, entry.attribute, matched, should_terminate);

      if (callback_error IS ERR::Terminate) return ERR::Terminate;
      if (callback_error != ERR::Okay) return callback_error;
      if (should_terminate) return ERR::Okay;
   }

   if (matched) return ERR::Okay;
   return ERR::Search;
}

//********************************************************************************************************************

ERR XPathEvaluator::evaluate_top_level_expression(const XPathNode *Node, uint32_t CurrentPrefix)
{
   if (not Node) return ERR::NullArgs;

   const XPathNode *expression = Node;

   if (Node->type IS XQueryNodeType::EXPRESSION) {
      if (Node->child_count() IS 0) return ERR::Search;
      expression = Node->get_child(0);
   }

   expression_unsupported = false;
   auto value = evaluate_expression(expression, CurrentPrefix);
   if (expression_unsupported) {
      if (xml and xml->ErrorMsg.empty()) xml->ErrorMsg = "Unsupported XPath expression.";
      return ERR::NoSupport;
   }

   switch (value.Type) {
      case XPVT::NodeSet:
         return process_expression_node_set(value);

      case XPVT::Boolean:
      case XPVT::Number:
      case XPVT::String:
      case XPVT::Date:
      case XPVT::Time:
      case XPVT::DateTime:
      case XPVT::Map:
      case XPVT::Array:
         return ERR::Okay;
   }

   return ERR::InvalidType;
}

//********************************************************************************************************************

XPathVal XPathEvaluator::evaluate_function_call(const XPathNode *FuncNode, uint32_t CurrentPrefix) {
   if (not FuncNode or FuncNode->type != XQueryNodeType::FUNCTION_CALL) {
      return XPathVal();
   }

   std::string function_name = FuncNode->value;

   // Canonicalise function QName using prolog/document mappings so built-ins and module functions resolve
   if (auto prolog = context.prolog) {
      std::string canonical = prolog->normalise_function_qname(function_name);
      if (canonical != function_name) function_name = std::move(canonical);
   }

   if (function_name IS "text") {
      NODES text_nodes;
      std::optional<std::string> first_value;

      if (context.context_node) {
         for (auto &child : context.context_node->Children) {
            if (not child.isContent()) continue;
            text_nodes.push_back(&child);

            if ((not first_value.has_value()) and (not child.Attribs.empty())) {
               first_value = child.Attribs[0].Value;
            }
         }
      }

      return XPathVal(text_nodes, first_value);
   }

   auto constructor_lookup = resolve_constructor_descriptor(function_name, context);

   if (constructor_lookup.status IS ConstructorLookupStatus::Resolved) {
      return evaluate_type_constructor(constructor_lookup.descriptor, FuncNode, CurrentPrefix);
   }

   if (constructor_lookup.status IS ConstructorLookupStatus::UnknownNamespace) {
      if (auto registered = resolve_registered_function(*this, function_name, CurrentPrefix, FuncNode)) {
         return *registered;
      }

      auto message = std::format("XPST0081: QName '{}' references a namespace prefix that is not in scope.",
         constructor_lookup.display_name);
      record_error(message, FuncNode, true);
      return XPathVal();
   }

   if (constructor_lookup.status IS ConstructorLookupStatus::UnknownType) {
      auto message = std::format("XPST0017: No constructor function is defined for '{}'.",
         constructor_lookup.display_name);
      record_error(message, FuncNode, true);
      return XPathVal();
   }

   if (auto user_result = resolve_user_defined_function(function_name, CurrentPrefix, FuncNode)) {
      return *user_result;
   }

   if (auto registered_result = resolve_registered_function(*this, function_name, CurrentPrefix, FuncNode)) {
      return *registered_result;
   }

   auto &library = XPathFunctionLibrary::instance();

   std::string builtin_lookup_name = function_name;
   if (auto name = split_expanded_name(function_name)) {
      auto builtin_namespace = name->uri;
      auto builtin_local = name->lexical;
      if (builtin_namespace IS xpath_functions_namespace_uri) {
         builtin_lookup_name = builtin_local;
      }
      else if (builtin_namespace IS math_namespace_uri) {
         std::string prefixed_name = std::format("math:{}", builtin_local);
         if (library.has_function(prefixed_name)) builtin_lookup_name = std::move(prefixed_name);
         else if (library.has_function(function_name)) builtin_lookup_name = function_name;
      }
      else if (builtin_namespace IS map_namespace_uri) {
         builtin_lookup_name = std::format("map:{}", builtin_local);
      }
      else if (builtin_namespace IS array_namespace_uri) {
         builtin_lookup_name = std::format("array:{}", builtin_local);
      }
      else {
         // Preserve the existing built-in fallback for a declared default function namespace.
         for (auto scope = context.prolog.get(); scope; scope = scope->parent_prolog.get()) {
            if (not scope->default_function_namespace_uri) continue;
            if (*scope->default_function_namespace_uri IS builtin_namespace) builtin_lookup_name = builtin_local;
            break;
         }
      }
   }

   std::vector<XPathVal> args;
   return library.call_function(builtin_lookup_name, args, context, FuncNode, CurrentPrefix);
}
