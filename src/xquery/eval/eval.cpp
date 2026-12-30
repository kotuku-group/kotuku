// Initialise query state, enforce sandbox limits and run compiled queries for Search and Evaluate.

#include "eval_detail.h"
#include <ranges>
#include "../../xml/schema/schema_types.h"

//********************************************************************************************************************
// Constructs the evaluator with a reference to the XML document. Initialises the axis evaluator, configures
// trace settings from log depth, and prepares the evaluation context with schema registry and variable storage.

XPathEvaluator::XPathEvaluator(extXQuery *Query, extXML *XML, const XPathNode *QueryRoot, CompiledXQuery *ParseContext)
   : xml(XML), query_root(QueryRoot), parse_context(ParseContext),
     language(ParseContext ? ParseContext->language : XQL::AUTO),
     axis_evaluator(ParseContext, XML, arena, &external_documents, &constructed_nodes)
{
   trace_xpath_enabled = GetResource(RES::LOG_DEPTH) >= 8;
   query = Query;
   if (Query) {
      for (auto id : Query->ExternalDocuments) {
         if (XML and (id IS XML->UID)) continue;
         auto lock = std::make_unique<kt::ScopedObjectLock<>>(id);
         if (lock->granted() and ((lock->obj->classID() IS CLASSID::XML) or
             (lock->obj->baseClassID() IS CLASSID::XML))) {
            auto document = (extXML *)lock->obj;
            document->getMap();
            external_documents.push_back(document);
            external_document_locks.push_back(std::move(lock));
         }
      }
   }
   context.eval = this;
   context.xml = XML;
   if (XML) context.position = context.size = 1;
   context.expression_unsupported = &expression_unsupported;
   context.schema_registry = &xml::schema::registry();
   context.variables = &variable_storage;
   initialise_query_context(QueryRoot);
}

//********************************************************************************************************************

void XPathEvaluator::fail_sandbox(CSTRING Message)
{
   if (not sandbox_error) sandbox_error = Message;
   record_error(sandbox_error, true);
}

//********************************************************************************************************************

bool XPathEvaluator::charge_sandbox_steps(size_t Steps)
{
   constexpr size_t max_steps = 100000;
   if (not sandboxed()) return true;
   if (sandbox_error) return false;
   if (Steps <= max_steps - eval_steps) {
      eval_steps += Steps;
      return true;
   }
   fail_sandbox("Evaluation step limit exceeded in sandbox mode.");
   return false;
}

bool XPathEvaluator::charge_sandbox_constructed_node()
{
   constexpr size_t max_constructed_nodes = 8192;
   if (not sandboxed()) return true;
   if (sandbox_error) return false;
   if (++constructed_node_count <= max_constructed_nodes) return true;
   fail_sandbox("Constructed node limit exceeded in sandbox mode.");
   return false;
}

//********************************************************************************************************************
// Resolve imports once per declaration before checking variables or evaluating context initialisers.
// A shared prolog can be used with a different base path or sandbox setting on each invocation.

bool XPathEvaluator::prepare_imports()
{
   for (auto scope = context.prolog.get(); scope; scope = scope->parent_prolog.get()) {
      if (scope->module_imports.empty()) continue;
      if (sandboxed()) {
         fail_sandbox("Module imports are disabled in sandbox mode.");
         return false;
      }
      auto &cache = context.module_cache;
      if (not cache or not query) {
         record_error("XQST0059: Module imports require a query cache.", true);
         return false;
      }
      if (cache->base_path != query->Path) {
         cache->resolved_imports.clear();
         cache->modules.clear();
         cache->base_path = query->Path;
         query->ListVariables.clear();
         query->ListFunctions.clear();
      }
      if (not cache->validate_imports(*scope, *this)) return false;
   }
   return true;
}

//********************************************************************************************************************

void XPathEvaluator::set_absolute_root_node(XTag *Node)
{
   absolute_root_node = Node;
}

//********************************************************************************************************************
// Prepares the evaluation context for a new query, wiring prolog metadata and module caches when present.

void XPathEvaluator::initialise_query_context(const XPathNode *Root)
{
   initial_context_node = context.context_node;
   initial_focus = context.has_focus();
   initial_attribute = context.attribute_node;
   initial_atomic.reset();
   generated_ids.clear();
   query_date_time.reset();
   eval_depth = 0;
   error_target = nullptr;
   context.prolog = nullptr;
   context.module_cache = nullptr;
   prolog_variable_cache.clear();
   retained_constructed_nodes = 0;
   resolved_callback_variables.clear();
   missing_callback_variables.clear();
   variables_in_evaluation.clear();

   if (Root) query_root = Root;

   std::shared_ptr<XQueryProlog> prolog;
   std::shared_ptr<XQueryModuleCache> module_cache;

   // Prefer explicit parse context (from CompiledXQuery) if provided

   if (parse_context) {
      prolog = parse_context->prolog;
      module_cache = parse_context->module_cache.lock();
   }

   context.prolog = std::move(prolog);
   context.module_cache = std::move(module_cache);

   if (!context.module_cache and context.prolog) {
      context.module_cache = context.prolog->get_module_cache();
   }
}

//********************************************************************************************************************
// Returns true when the active prolog requests boundary-space preservation.

bool XPathEvaluator::prolog_has_boundary_space_preserve() const
{
   auto prolog = context.prolog;
   if (not prolog) return false;
   return prolog->boundary_space IS XQueryProlog::BoundarySpace::Preserve;
}

//********************************************************************************************************************
// Determines whether construction mode should preserve boundary whitespace during node creation.

bool XPathEvaluator::prolog_construction_preserve() const
{
   auto prolog = context.prolog;
   if (not prolog) return false;
   return prolog->construction_mode IS XQueryProlog::ConstructionMode::Preserve;
}

//********************************************************************************************************************
// Reports whether the prolog enforces ordered results for sequence operations.

bool XPathEvaluator::prolog_ordering_is_ordered() const
{
   auto prolog = context.prolog;
   if (not prolog) return true;
   return prolog->ordering_mode IS XQueryProlog::OrderingMode::Ordered;
}

//********************************************************************************************************************
// Indicates whether empty sequences should compare as greatest according to the prolog settings.

bool XPathEvaluator::prolog_empty_is_greatest() const
{
   auto prolog = context.prolog;
   if (not prolog) return true;
   return prolog->empty_order IS XQueryProlog::EmptyOrder::Greatest;
}

//********************************************************************************************************************

std::string XPathEvaluator::build_ast_signature(const XPathNode *Node) const
{
   if (not Node) return std::string("#");

   std::string children_sig;
   for (size_t index = 0; index < Node->child_count(); ++index) {
      auto child = Node->get_child(index);
      children_sig += build_ast_signature(child);
      children_sig += ',';
   }

   return std::format("({}|{}:{})", int(Node->type), Node->value, children_sig);
}

//********************************************************************************************************************
// Engine diagnostics start with their standard error code. Only dynamic and type errors can reach a handler.
// fn:error supplies its own expanded QName and payload, even when the name looks like a static error code.

void XPathEvaluator::capture_error(std::string_view Message, const XPathNode *Node)
{
   if (not error_target or *error_target or sandbox_error) return;
   if ((Message.size() < 9) or (Message[8] != ':')) return;
   auto code = Message.substr(0, 8);
   if (not code.starts_with("FO") and not code.starts_with("SE") and not code.starts_with("XPDY") and
       not code.starts_with("XQDY") and not code.starts_with("XPTY") and not code.starts_with("XQTY")) return;

   auto &dynamic_error = *error_target;
   dynamic_error = std::make_unique<XPathDynamicError>();
   dynamic_error->code = canonicalise_qname_value(glErrorNamespace, "err", code);
   dynamic_error->description = trim_view(Message.substr(9));
   if (not Node) Node = calling_function;
   if (Node) dynamic_error->location = Node->location;
   if (context.prolog) dynamic_error->module = context.prolog->module_location;
}

//********************************************************************************************************************
// Records an error for the XML object & sets the expression_unsupported flag.
// Setting Force will override existing error_msg.
// Additionally, if a Node is provided, a detailed stack trace is logged.

void XPathEvaluator::record_error(std::string_view Message, bool Force)
{
   expression_unsupported = true;
   capture_error(Message, nullptr);
   kt::Log("XPath").warning("%.*s", (int)Message.size(), Message.data());
   if (Force or parse_context->error_msg.empty()) parse_context->error_msg.assign(Message);
}

void XPathEvaluator::record_error(std::string_view Message, const XPathNode *Node, bool Force)
{
   kt::Log log("XPath");

   expression_unsupported = true;

   capture_error(Message, Node);

   // Expression signature (compact AST fingerprint)

   std::string signature;
   if (Node) signature = build_ast_signature(Node);

   log.branch("%.*s %s [Stack detail follows]", (int)Message.size(), Message.data(), signature.c_str());

   if (Force or parse_context->error_msg.empty()) parse_context->error_msg.assign(Message);

   // Dump evaluator context stack from outermost to innermost.
   // Frames in context_stack are prior contexts; current context is appended last.

   auto emit_frame = [&](const XPathContext &frame, size_t index) {
      int node_id = -1;
      CSTRING node_name = "(null)";
      CSTRING attr_name = "∅";
      CSTRING doc_label = "unknown";

      if (frame.context_node) {
         node_id = frame.context_node->ID;
         if (not frame.context_node->Attribs.empty()) node_name = frame.context_node->Attribs[0].Name.c_str();

         // Document label: 'this' if owned by this->xml, 'foreign' if another extXML, otherwise 'unknown'
         if (is_foreign_document_node(frame.context_node)) doc_label = "foreign";
         else if (xml) doc_label = "this";
      }

      if (frame.attribute_node) attr_name = frame.attribute_node->Name.c_str();

      log.detail("[%u] node-id=%d name='%s' pos=%u/%u attr=%s doc=%s",
         unsigned(index), node_id, node_name, unsigned(frame.position), unsigned(frame.size), attr_name, doc_label);
   };

   // Emit stored frames

   for (size_t i = 0; i < context_stack.size(); ++i) emit_frame(context_stack[i], i);

   // Emit current frame as the last entry

   emit_frame(context, context_stack.size());

   // Optionally include variable bindings present in the current context

   if (not context.variables->empty()) {
      // Build a comma-separated list of variable names (best-effort, avoid allocations where possible)
      std::string names;
      names.reserve(64);
      bool first = true;
      for (const auto &entry : *context.variables) {
         if (not first) names += ", ";
         first = false;
         names += entry.first;
      }
      log.detail("Variables: count=%u names=[%s]", unsigned(context.variables->size()), names.c_str());
   }
}

//********************************************************************************************************************
// A variable outside lexical scope may still be provided by a host or an imported module. Do not invoke a
// resolver speculatively, since callbacks are lazy and may have side effects.

static bool check_variable_references(XPathEvaluator &Evaluator, bool ResultExpression = false)
{
   auto compiled = Evaluator.parse_context;
   auto query = Evaluator.query;
   if (not compiled or not query) return true;

   // Resolve signatures in all branches without executing arguments, user functions or callbacks.
   if (not ResultExpression) {
      auto check_calls = [&](const CompiledXQuery &Module) {
         if (Module.try_calls.empty()) return true;
         auto caller = std::exchange(Evaluator.context.prolog, Module.prolog);
         auto restore = kt::Defer([&] { Evaluator.context.prolog = std::move(caller); });
         for (auto call : Module.try_calls) {
            Evaluator.evaluate_function_call(call, 0, true);
            if (Evaluator.expression_unsupported) return false;
         }
         return true;
      };
      if (not check_calls(*compiled)) return false;
      if (auto &cache = Evaluator.context.module_cache) {
         for (const auto &[path, module] : cache->modules) {
            if (not check_calls(*module)) return false;
         }
      }
   }
   if (query->ResolveVariable.defined()) return true;

   const auto &context = Evaluator.context;
   const auto &references = ResultExpression ? compiled->result_free_variables : compiled->free_variables;
   for (const auto &[name, clause] : references) {
      // Standalone XML path predicates support optional host parameters. A missing parameter gives no match.
      if (not ResultExpression and context.xml and (clause IS XQueryNodeType::PREDICATE) and
          (Evaluator.query_root->type IS XQueryNodeType::LOCATION_PATH)) continue;
      if (query->Variables.contains(name)) continue;
      uint32_t hash = 0;
      std::string_view local;
      if (auto expanded = split_expanded_name(name)) {
         hash = kt::strhash(expanded->uri);
         local = expanded->lexical;
      }
      else if (auto colon = name.find(':'); colon != std::string::npos) {
         auto prefix = std::string_view(name).substr(0, colon);
         local = std::string_view(name).substr(colon + 1);
         hash = context.prolog->resolve_prefix(prefix, context.xml);
         if (not hash and not resolve_namespace_uri(context, prefix)) {
            Evaluator.record_error(std::format("XPST0081: Unknown namespace prefix '{}' in ${}.", prefix, name), true);
            return false;
         }
      }
      if (auto import = context.prolog->find_import(hash); import and context.module_cache) {
         auto libraries = context.module_cache->libraries_for(*import);
         if (std::ranges::any_of(libraries, [&](const auto &Library) { return Library->exported_variable(local); })) {
            continue;
         }
      }
      auto message = std::format("XPST0008: Variable ${} is not in scope.", name);
      if (clause IS XQueryNodeType::GROUP_KEY) message += " Group key expression could not be evaluated.";
      Evaluator.record_error(message, true);
      return false;
   }
   return true;
}

//********************************************************************************************************************
// Resolve the host focus and any inherited defaults before evaluating the main module. The item is
// evaluation-local, including when several queries share the same prolog.

bool XPathEvaluator::resolve_initial_focus()
{
   if (not context.prolog) return true;
   std::vector<const XQueryVariable *> declarations;
   std::vector<const XQueryVariable *> constraints;
   for (auto scope = context.prolog.get(); scope; scope = scope->parent_prolog.get()) {
      if (scope->context_item) declarations.push_back(&*scope->context_item);
   }

   if (context.module_cache) {
      for (const auto &[key, module] : context.module_cache->modules) {
         if (module->prolog->context_item) {
            constraints.push_back(&*module->prolog->context_item);
         }
      }
   }
   if (declarations.empty() and constraints.empty()) return true;

   XPathVal item(NODES{});
   if (initial_focus) {
      // With index zero the host supplies a document node, even if its first tag is an element.
      if (document_focus) initial_context_node = nullptr;
      item = path_node_value({{ initial_context_node, initial_attribute }});
   }

   auto validate = [&](const XQueryVariable &Declaration) {
      if (not initial_focus) {
         record_error("XPDY0002: No external context item supplied", true);
         return false;
      }
      if (Declaration.declared_type) {
         auto type = parse_sequence_type_literal(*Declaration.declared_type);
         if (not type or not matches_sequence_type(item, *type, query_root).value_or(false)) {
            record_error("XPTY0004: Context item does not match the declared type", true);
            return false;
         }
      }
      return true;
   };

   for (auto declaration : std::views::reverse(declarations)) {
      if (declaration->initializer and (not declaration->is_external or not initial_focus)) {
         ContextGuard absent(*this, nullptr, 0, 0);
         resolving_context = true;
         item = evaluate_expression(declaration->initializer.get(), 0);
         resolving_context = false;
         if (expression_unsupported) return false;
         if (for_sequence_length(item) != 1) {
            record_error("XPTY0004: A context item initialiser must yield one item", true);
            return false;
         }
         initial_focus = true;
      }
      if (not validate(*declaration)) return false;
   }
   for (auto constraint : constraints) {
      if (not validate(*constraint)) return false;
   }

   if (is_node_item(item, 0)) {
      initial_context_node = item.node_set.front();
      initial_attribute = item.node_set_attributes.empty() ? nullptr : item.node_set_attributes.front();
   }
   else {
      initial_context_node = nullptr;
      initial_attribute = nullptr;
      initial_atomic = item.Type IS XPVT::NodeSet ? atomise_sequence_item(item, 0) : std::move(item);
   }
   context.context_node = initial_context_node;
   context.attribute_node = initial_attribute;
   context.atomic_item = initial_atomic ? &*initial_atomic : nullptr;
   context.position = context.size = 1;
   retained_constructed_nodes = constructed_nodes.size();
   return true;
}

//********************************************************************************************************************
// Public method for AST Evaluation

ERR XPathEvaluator::find_tag(const XPathNode &XPath, uint32_t CurrentPrefix)
{
   // Reset the evaluator state
   axis_evaluator.reset_namespace_nodes();
   arena.reset();

   initialise_query_context(&XPath);

   if (not prepare_imports() or not check_variable_references(*this) or not resolve_initial_focus()) {
      return ERR::Syntax;
   }
   auto error = evaluate_ast(&XPath, CurrentPrefix);
   if (sandbox_error) {
      parse_context->error_msg = sandbox_error;
      return ERR::Syntax;
   }
   return error;
}

//********************************************************************************************************************
// Public method to evaluate complete XPath expressions and return computed values

ERR XPathEvaluator::evaluate_xpath_expression(const XPathNode &XPath, XPathVal *Result, uint32_t CurrentPrefix)
{
   std::optional<ContextGuard> root_guard;
   if (xml) {
      (void)xml->getMap(); // Ensure the tag ID and ParentID values are defined

      if (xml->Tags.empty()) {
         if (parse_context) parse_context->error_msg = "XML document contains no tags.";
         return ERR::NoData;
      }

      // At index zero XQuery 3.0 starts on the document, including when the file has no XML declaration.
      // The null node with a present focus represents the document. Keep legacy searches on the first tag.

      document_focus = not context.context_node;
      if (document_focus) root_guard.emplace(*this, language IS XQL::XQ30 ? nullptr : &xml->Tags[0], 1, 1);
   }

   // Evaluate the compiled AST and return the XPathVal directly

   expression_unsupported = false;
   constructed_nodes.clear();
   next_constructed_node_id = -1;

   initialise_query_context(&XPath);

   if (not prepare_imports() or not check_variable_references(*this) or
       (parse_context and parse_context->result_expression and not check_variable_references(*this, true)) or
       not resolve_initial_focus()) {
      return ERR::Syntax;
   }

   const XPathNode *node = &XPath;
   if (node->type IS XQueryNodeType::EXPRESSION) {
      if (node->child_count() > 0) node = node->get_child(0);
      else node = nullptr;
   }

   *Result = std::move(evaluate_expression(node, CurrentPrefix));
   if (not expression_unsupported and parse_context and parse_context->result_expression) {
      VariableBindingGuard binding(context, "result", std::move(*Result));
      auto helper = parse_context->result_expression.get();
      if (helper->type IS XQueryNodeType::EXPRESSION) helper = helper->get_child(0);
      // Result expressions are compiled as XQuery 3.0 independently of the statement language.
      auto previous_language = std::exchange(language, XQL::XQ30);
      *Result = evaluate_expression(helper, CurrentPrefix);
      language = previous_language;
   }
   Result->is_integer = is_single_integer(*Result);

   if (sandbox_error) {
      parse_context->error_msg = sandbox_error;
      return ERR::Syntax;
   }

   if (expression_unsupported) {
      if (parse_context->error_msg.empty()) parse_context->error_msg = "Unsupported XPath expression.";
      return ERR::Syntax;
   }
   else return ERR::Okay;
}
