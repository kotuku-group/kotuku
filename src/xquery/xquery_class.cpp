/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
XQuery: Provides an interface for XQuery evaluation and execution.

The XQuery class provides comprehensive support for executing XPath 2.0 and XQuery expressions, enabling navigation
of XML documents.  It operates in conjunction with the @XML class to provide a standards-compliant query
engine with extensive functionality.

<header>XPath 2.0 Path Expressions</>

Select a language and version with #Language. Explicit XPath enables all 13 standard axes
(`child`, `descendant`, `descendant-or-self`, `following`, `following-sibling`, `parent`, `ancestor`,
`ancestor-or-self`, `preceding`, `preceding-sibling`, `self`, `attribute`, and `namespace`), node tests for element
names, wildcards (`*`), and attribute selectors (`@attr`), numeric position filters (`[1]`, `[2]`), comparison
operators, and complex boolean expressions in predicates.  Both absolute paths (`/root/element`), relative paths
(`element/subelement`), and recursive descent (`//element`) are supported.

<header>XQuery Language Support</>

The class implements core XQuery 1.0 functionality including FLWOR expressions (`for`, `let`, `where`, `order by`,
and `return` clauses) for advanced querying, sequence operations for constructing, filtering, and manipulating
sequences of nodes and values, and a comprehensive type system supporting strings, numbers, booleans, node sets,
dates, durations, and QNames.

XQuery 3.0 features include version declarations, variable and function visibility annotations, typed context item
declarations and try/catch expressions. General higher-order functions are not yet supported.

Use `try { 10 div $n } catch err:FOAR0001 { 0 }` to recover from division by zero. The first matching handler
receives the error QName in `$err:code` and any description and payload in `$err:description` and `$err:value`.
Static errors and errors raised by the selected handler propagate to the caller.

<header>Function Library</>

The prefixes `math`, `map`, `array` and `err` are bound to their standard XQuery namespaces by default.
A prolog namespace declaration can rebind them.  Host-registered functions can use a prefixed name without a
prolog declaration.

A rich set of standard functions is provided across multiple categories:

<list type="bullet">
<li>Node Functions: `position()`, `last()`, `count()`, `id()`, `name()`, `local-name()`, `namespace-uri()`, `root()`, `node-name()`, `base-uri()`</li>
<li>String Functions: `concat()`, `substring()`, `contains()`, `starts-with()`, `ends-with()`, `string-length()`, `normalize-space()`, `upper-case()`, `lower-case()`, `translate()`, `string-join()`, `encode-for-uri()`, `escape-html-uri()`</li>
<li>Numeric Functions: `number()`, `sum()`, `floor()`, `ceiling()`, `round()`, `round-half-to-even()`, `abs()`, `min()`, `max()`, `avg()`</li>
<li>Boolean Functions: `boolean()`, `not()`, `true()`, `false()`, `exists()`, `empty()`, `lang()`</li>
<li>Sequence Functions: `distinct-values()`, `index-of()`, `insert-before()`, `remove()`, `reverse()`, `subsequence()`, `unordered()`, `deep-equal()`, `zero-or-one()`, `one-or-more()`, `exactly-one()`</li>
<li>Regular Expressions: `matches()`, `replace()`, `tokenize()`, `analyze-string()`</li>
<li>Date and Time Functions: `current-date()`, `current-time()`, `current-dateTime()`, date and time component extractors, timezone adjustments, duration calculations</li>
<li>Document Functions: `doc()`, `doc-available()`, `collection()`, `unparsed-text()`, `unparsed-text-lines()`, `document-uri()`</li>
<li>QName Functions: `QName()`, `resolve-QName()`, `prefix-from-QName()`, `local-name-from-QName()`, `namespace-uri-from-QName()`, `namespace-uri-for-prefix()`, `in-scope-prefixes()`</li>
<li>URI Functions: `resolve-uri()`, `iri-to-uri()`</li>
<li>Formatting Functions: `format-date()`, `format-time()`, `format-dateTime()`, `format-integer()`</li>
<li>Utility Functions: `error()`, `trace()`</li>
</list>

<header>Expression Compilation</>

XPath and XQuery expressions are compiled into an optimised internal representation for efficient reuse.  Expressions
can be run in their own thread, with the result available in #Result and #ResultString on completion, but the targeted XML
object will be locked for the duration of the query.

<header>Evaluation Modes</>

There are two distinct methods for query evaluation.  Value evaluation returns typed results (XPathValue)
that can represent node sets, strings, numbers, booleans, dates, or sequences.  Node iteration invokes a callback
function for each matching node, enabling streaming processing of large result sets.

<header>Usage Patterns</>

Compiling and evaluating queries:

<pre>
objXQuery::create query { statement="/bookstore/book[@price < 10]/title" };
if (query.ok()) {
   XPathValue *result;
   if (!query->evaluate(xml)) {
      std::string_view str;
      query->getResultString(str);
      log.msg("Got: %s", str.data());
   }
}
</pre>

Node iteration with callbacks:

<pre>
objXQuery::create query { statement="//chapter[@status='draft']" };
if (query.ok()) {
   auto callback = C_FUNCTION(process_node);
   query->search(xml, &callback);
}
</pre>

<header>Extensions</>

The module includes several Kotuku-specific extensions beyond the standard specification.  Content matching with the
`[=...]` syntax allows matching on encapsulated content, e.g., `/menu[=contentmatch]`.  Backslash (`\`) can be used as
an escape character in attribute strings.  FLWOR expressions can bind a one-based position with
`for $item at $position in ...`.

-END-

TODO:
* Allow modules to be preloaded.  There are many ways this could be achieved, e.g.
  - Load the module as a separate XQuery and link it via a new method.
  - Provide a callback that is invoked when an import is encountered, this allows the the host application to supply
    the XQuery module.
  - Create a global cache of loaded modules that is shared by all XQuery instances.  A single LoadModule(URI) function
    would manage it.  Probably the best option.

*********************************************************************************************************************/

#include "eval/eval_detail.h"

#ifdef ANALYSE_MEMORY_USAGE
#include <kotuku/memtracker.h>
#endif

//********************************************************************************************************************

static std::string xml_escape(const std::string &str)
{
   std::string escaped;
   bool needs_escaping = false;
   for (size_t index = 0; index < str.size(); ++index) {
      char c = str[index];
      if (CSTRING esc = xml_escape_table[uint8_t(c)]) {
         if (not needs_escaping) {
            escaped.reserve(str.size() + (str.size()>>4));
            escaped = str.substr(0, index);
            needs_escaping = true;
         }
         escaped += esc;
      }
      else if (needs_escaping) escaped += c;
   }

   if (needs_escaping) return escaped;
   else return str;
}

//********************************************************************************************************************

static ERR build_query(extXQuery *Self)
{
   kt::Log log;

   Self->ListVariables.clear();
   Self->ListFunctions.clear();

   if (not Self->StatementSet and Self->Statement.empty()) {
      Self->ErrorMsg = "Statement field undefined";
      return log.warning(ERR::FieldNotSet);
   }

   Self->ErrorMsg.clear();

   XPathTokeniser tokeniser(Self->Language, Self->XmlEdition);
   XPathParser parser;

   auto token_block = tokeniser.tokenize(Self->Statement);
   Self->ParseResult = parser.parse(std::move(token_block), Self->SharedProlog);

   if (not parser.has_errors() and Self->ParseResult.prolog and Self->ParseResult.prolog->is_library_module) {
      // XQuery module detected - empty result is normal
      // Synthesise an empty-sequence expression node so downstream code has a valid AST.
      log.msg("XQuery module compiled");
      if (not Self->ParseResult.expression) Self->ParseResult.expression = std::make_unique<XPathNode>(XQueryNodeType::EMPTY_SEQUENCE);
   }
   else if (not Self->ParseResult.expression) {
      auto parser_errors = parser.get_errors();
      if (parser_errors.empty()) Self->ErrorMsg = "Failed to parse XQuery expression";
      else {
         for (const auto &err : parser_errors) {
            if (not Self->ErrorMsg.empty()) Self->ErrorMsg += "; ";
            Self->ErrorMsg += err;
         }
      }

      log.warning("%s", Self->ErrorMsg.c_str());
      return ERR::Syntax;
   }

   if (not Self->ResultExpression.empty()) {
      XPathTokeniser helper(XQL::XQ30, Self->XmlEdition);
      XPathParser helper_parser;
      auto compiled = helper_parser.parse(helper.tokenize(Self->ResultExpression), Self->ParseResult.prolog, true);
      if (helper_parser.has_errors() or not compiled.expression or (compiled.prolog != Self->ParseResult.prolog)) {
         Self->ErrorMsg = helper_parser.has_errors() ? helper_parser.get_errors().front() :
            "XPST0003: Expected a result expression without a prolog";
         return ERR::Syntax;
      }
      auto &calls = Self->ParseResult.try_calls;
      calls.insert(calls.end(), compiled.try_calls.begin(), compiled.try_calls.end());
      Self->ParseResult.result_expression = std::move(compiled.expression);
      Self->ParseResult.result_free_variables = std::move(compiled.free_variables);
   }

   // If the expression featured an XQuery prolog then attach it to the parse result only.
   // Evaluator reads from the parse context; do not mutate the AST.
   // ModuleCache holds strong ref; ParseResult.module_cache is weak to break cycles with cached modules.

   Self->ModuleCache = std::make_shared<XQueryModuleCache>();
   Self->ModuleCache->query = Self;
   Self->ParseResult.module_cache = Self->ModuleCache;

   if (Self->ParseResult.prolog and (Self->ParseResult.prolog != Self->SharedProlog)) {
      Self->ParseResult.prolog->bind_module_cache(Self->ModuleCache);
   }

   Self->StaleBuild = false;
   return ERR::Okay;
}

//********************************************************************************************************************
// Convert an expanded QName (e.g., Q{uri}local) to lexical form (e.g., prefix:local or local).

static std::string to_lexical_name(const XQueryProlog &Prolog, const std::string &QName)
{
   auto name = split_expanded_name(QName);
   if (not name) return QName;

   if (Prolog.module_namespace_prefix and (Prolog.module_namespace_uri IS name->uri)) {
      return std::format("{}:{}", *Prolog.module_namespace_prefix, name->lexical);
   }
   for (const auto &[prefix, uri] : Prolog.declared_namespace_uris) {
      if (uri IS name->uri) return std::format("{}:{}", prefix, name->lexical);
   }

   if (Prolog.default_function_namespace_uri IS name->uri) return std::string(name->lexical);
   return QName;
}

//********************************************************************************************************************

#ifdef ANALYSE_MEMORY_USAGE
struct QueryMemoryTracker {
   extXQuery *query;
   kt::MemTracker tracker;

   explicit QueryMemoryTracker(extXQuery *Query) : query(Query) {}

   ~QueryMemoryTracker() {
      auto stats = tracker.getStats();
      query->MemoryUsage = stats.total_size;
      kt::Log().msg("Memory allocated: %zu bytes in %zu blocks, average size: %zu bytes",
         stats.total_size, stats.total_alloc, stats.avg_size());
   }
};
#endif

enum class QueryMode { Evaluate, Search };

//********************************************************************************************************************
// Keep the XML lock alive until the evaluator has finished with the context and any borrowed nodes.

static ERR run_query(extXQuery *Self, extXML *XML, int Index, XEF Flags, QueryMode Mode)
{
   kt::Log log;

   auto preview = std::string_view(Self->Statement).substr(0, 40);
   preview = preview.substr(0, preview.find('\n'));
   if (Mode IS QueryMode::Search) {
      log.branch("Expression: %.*s, Callback: %c, BasePath: %s", int(preview.size()), preview.data(),
         Self->Callback.defined() ? 'Y' : 'N', Self->Path.c_str());
   }
   else log.branch("Expression: %.*s, BasePath: %s", int(preview.size()), preview.data(), Self->Path.c_str());

#ifdef ANALYSE_MEMORY_USAGE
   QueryMemoryTracker tracker(Self);
#endif

   Self->ErrorMsg.clear();
   if (Mode IS QueryMode::Evaluate) {
      Self->ResultString.clear();
      Self->Result = XPathVal(kt::vector<XTag *>());
      Self->ConstructedNodes.clear();
   }

   if (Self->StaleBuild) {
      if (auto err = build_query(Self); err != ERR::Okay) return err;
   }

   Self->XML = XML;
   Self->ParseResult.error_msg.clear();
   if (Index and not XML) {
      Self->ErrorMsg = "An XML object is required when Index is specified.";
      return log.warning(ERR::NullArgs);
   }

   kt::ScopedObjectLock lock(XML);
   if (XML and not lock.granted()) return lock.error;
   if (XML and Self->Path.empty()) Self->Path = XML->Path;

   XTag *root = nullptr;
   if (Index) {
      root = XML->getTag(Index);
      if (not root) {
         Self->ErrorMsg = std::format("The target XML tag index {} was not found.", Index);
         return log.warning(ERR::NotFound);
      }
   }

   if (XML and (Mode IS QueryMode::Search)) (void)XML->getMap();

   auto *expression = Self->ParseResult.expression.get();
   XPathEvaluator eval(Self, XML, expression, &Self->ParseResult);
   eval.eval_flags = Flags;
   std::optional<ContextGuard> focus;
   if (root) {
      if ((Flags & XEF::LIMIT_SCOPE) != XEF::NIL) eval.set_absolute_root_node(root);
      focus.emplace(eval, root, 1, 1);
   }

   ERR error;
   if (Mode IS QueryMode::Search) error = eval.find_tag(*expression, 0);
   else {
      error = eval.evaluate_xpath_expression(*expression, &Self->Result);
      Self->ConstructedNodes = std::move(eval.constructed_nodes);
      eval.axis_evaluator.retain_namespace_nodes(Self->ConstructedNodes);

      // A FLWOR or path may wrap a single atomic boolean in a sequence. Expose the stored item,
      // including false, without applying effective boolean value rules to other results.
      auto &result = Self->Result;
      if ((error IS ERR::Okay) and (result.Type IS XPVT::NodeSet) and (for_sequence_length(result) IS 1) and
          not result.node_set_composite_values.empty() and result.node_set_composite_values[0] and
          (result.node_set_composite_values[0]->Type IS XPVT::Boolean)) {
         result = atomise_sequence_item(result, 0);
      }
   }
   Self->ErrorMsg = Self->ParseResult.error_msg;
   return error;
}

/*********************************************************************************************************************

-ACTION-
Activate: Run an XQuery expression.

Use Activate to run a compiled XQuery expression without an XML document reference.  The result of the evaluation is
returned in the #Result field as XPathValue, which can represent various types of data including node sets, strings,
numbers, or booleans.  On error, the #ErrorMsg field will contain a descriptive message.

Use #Evaluate() or #Search() for expressions expecting an XML document context.

-ERRORS-
Okay
Syntax

*********************************************************************************************************************/

static ERR XQUERY_Activate(extXQuery *Self)
{
   return run_query(Self, nullptr, 0, XEF::NIL, QueryMode::Evaluate);
}

/*********************************************************************************************************************

-ACTION-
Clear: Clears all XQuery results and returns the object to its pre-compiled state.

Use Clear() to remove the resources consumed by the XQuery and reset its state.  The #Statement, #Path and
#Prolog fields are retained, allowing the object to be re-activated at any time.

*********************************************************************************************************************/

static ERR XQUERY_Clear(extXQuery *Self)
{
   Self->ErrorMsg.clear();
   Self->ListVariables.clear();
   Self->ListFunctions.clear();
   Self->ParseResult = CompiledXQuery();
   Self->ModuleCache.reset();
   Self->ResultString.clear();
   Self->Result = XPathVal(kt::vector<XTag *>());
   Self->ConstructedNodes.clear();
   Self->StaleBuild = true;
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
Evaluate: Run an XQuery expression against an XML document.

Use Evaluate to run a compiled XQuery expression against an XML document.  The result of the evaluation is returned
in the #Result field as XPathValue, which can represent various types of data including node sets, strings, numbers,
or booleans.

Use the `SANDBOX` evaluation flag to block external document, collection and text access and module imports.
The resource availability functions return false.  Sandboxed evaluation restricts evaluation steps,
levels of evaluation depth, items in an integer range and constructed nodes.  Failures are described
in #ErrorMsg.

-INPUT-
obj(XML) XML: Targeted XML document to query.  Can be NULL for XQuery expressions that do not require a context.
int Index: Optional tag index that establishes the initial context for the query.
int(XEF) Flags: Optional flags.

-ERRORS-
Okay
NullArgs
Syntax: An expression failed, including when sandbox evaluation rejects an operation or exceeds a limit.
AllocMemory
NotFound
NotInitialised

-TAGS-
mutates-object, retains-input

*********************************************************************************************************************/

static ERR XQUERY_Evaluate(extXQuery *Self, struct xq::Evaluate *Args)
{
   kt::Log log;

   if (not Args) return log.warning(ERR::NullArgs);
   if (not Self->initialised()) return log.warning(ERR::NotInitialised);

   return run_query(Self, (extXML *)Args->XML, Args->Index, Args->Flags, QueryMode::Evaluate);
}

//********************************************************************************************************************

static void clear_xquery_callback(FUNCTION &Function)
{
   if (Function.defined()) {
      if (Function.isScript() and (not Function.stale())) ((objScript *)Function.Context)->derefProcedure(Function);
      Function.unpin();
      Function.disable();
   }
}

static void clear_registered_functions(extXQuery *Self)
{
   for (auto & [name, function] : Self->RegisteredFunctions) clear_xquery_callback(function);
   Self->RegisteredFunctions.clear();
}

//********************************************************************************************************************

extXQuery::~extXQuery()
{
   clear_registered_functions(this);
   clear_xquery_callback(ResolveVariable);
}

/*********************************************************************************************************************
-ACTION-
GetKey: Read XQuery variable values.
-END-
*********************************************************************************************************************/

static ERR XQUERY_GetKey(extXQuery *Self, struct acGetKey *Args)
{
   if ((not Args) or (not Args->Value) or (Args->Key.empty())) return ERR::NullArgs;

   if (auto it = Self->Variables.find(Args->Key); it != Self->Variables.end()) {
      Args->Value->assign(it->second);
      return ERR::Okay;
   }
   else {
      Args->Value->clear();
      return ERR::UnsupportedField;
   }
}

/*********************************************************************************************************************

-ACTION-
Init: Compiles the XQuery statement.

Initialisation will compile the XQuery #Statement string into a compiled form that can be executed.

If parsing fails, the object will not be initialised and an error message will be defined in the #ErrorMsg field.

Note: This function can hang temporarily if the expression references network URIs.  Consider calling it from a
separate thread to avoid blocking in such cases.

*********************************************************************************************************************/

static ERR XQUERY_Init(extXQuery *Self)
{
#ifdef ANALYSE_MEMORY_USAGE
   QueryMemoryTracker tracker(Self);
#endif

   // Not providing a statement is permitted as the object may be preallocated for later use.
   if (Self->StatementSet or not Self->Statement.empty()) return build_query(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
InspectFunctions: Returns information about compiled XQuery functions.

Use InspectFunctions to retrieve metadata about user-defined or standard XQuery functions available in the
compiled XQuery object.  The function name can include wildcards to match multiple functions.

The ResultFlags parameter controls which pieces of information are included in the output XML document.  If
no flags are specified, all available information is returned.

The structure of the returned XML document is as follows, with each matching function returned in series:

<pre>
&lt;function&gt;
  &lt;name&gt;function-name&lt;/name&gt;
  &lt;parameters&gt;
    &lt;parameter&gt;
      &lt;name&gt;param1&lt;/name&gt;
      &lt;type&gt;type1&lt;/type&gt;
    &lt;/parameter&gt;
    ...
  &lt;/parameters&gt;
  &lt;returnType&gt;type&lt;/returnType&gt;
  &lt;userDefined&gt;true|false&lt;/userDefined&gt;
  &lt;signature&gt;function-signature&lt;/signature&gt;
  &lt;ast&gt;... serialized function body AST ...&lt;/ast&gt;
&lt;/function&gt;
</pre>

-INPUT-
strview Name: The name of the function or functions to inspect (supports wildcards).
int(XIF) ResultFlags: Bitmask controlling the returned information.
^&string Result: Receives a serialised XML document describing the function(s).

-ERRORS-
Okay
NullArgs
Search

-TAGS-
mutates-object, caller-owns-result, null-terminated-result

-END-

*********************************************************************************************************************/

static ERR XQUERY_InspectFunctions(extXQuery *Self, struct xq::InspectFunctions *Args)
{
   kt::Log log;
   if ((not Args) or (not Args->Result)) return log.warning(ERR::NullArgs);
   Args->Result->clear();

   if (Self->StaleBuild) {
      if (auto err = build_query(Self); err != ERR::Okay) return err;
   }

   std::ostringstream stream;

   auto flags = Args->ResultFlags;
   if (flags IS XIF::NIL) flags = XIF::ALL;
   auto name_filter = Args->Name.empty() ? std::string_view("*") : Args->Name;

   // Extract function information based on ResultFlags
   auto process_function = [&](const XQueryProlog &Prolog, const XQueryFunction &Function) {
      if (stream.tellp()) stream << '\n';

      stream << "<function>";
      if ((flags & XIF::NAME) != XIF::NIL) {
         auto fname = to_lexical_name(Prolog, Function.qname);
         stream << std::format("<name>{}</name>", xml_escape(fname));
      }

      if ((flags & XIF::PARAMETERS) != XIF::NIL) {
         stream << "<parameters>";
         size_t parameter_count = Function.parameter_names.size();
         for (size_t i = 0; i < parameter_count; ++i) {
            stream << "<parameter>";
            stream << std::format("<name>${}</name>", xml_escape(Function.parameter_names[i]));
            bool has_type = (i < Function.parameter_types.size()) and (not Function.parameter_types[i].empty());
            if (has_type) {
               stream << std::format("<type>{}</type>", xml_escape(Function.parameter_types[i]));
            }
            stream << "</parameter>";
         }
         stream << "</parameters>";
      }

      if ((flags & XIF::RETURN_TYPE) != XIF::NIL) {
         stream << std::format("<returnType>{}</returnType>", Function.return_type ? xml_escape(*Function.return_type) : "item()*");
      }

      if ((flags & XIF::USER_DEFINED) != XIF::NIL) {
         stream << std::format("<userDefined>{}</userDefined>", Function.is_external ? "false" : "true");
      }

      if ((flags & XIF::SIGNATURE) != XIF::NIL) {
         stream << std::format("<signature>{}</signature>", xml_escape(Function.signature()));
      }

      if ((flags & XIF::AST) != XIF::NIL) {
         if (Function.body) {
            std::string body;
            XPathEvaluator eval(Self, Self->XML, Function.body.get(), &Self->ParseResult);
            body = xml_escape(eval.build_ast_signature(Function.body.get()));
            stream << "<ast>" << body << "</ast>";
         }
      }
      stream << "</function>";
   };

   if (Self->ParseResult.prolog) {
      for (const auto &entry : Self->ParseResult.prolog->functions) {
         const auto &fn = entry.second;
         auto fname = to_lexical_name(*Self->ParseResult.prolog, fn.qname);
         if (kt::wildcmp(name_filter, fname)) {
            process_function(*Self->ParseResult.prolog, fn);
         }
      }

      // Include functions declared in imported modules
      std::shared_ptr<XQueryModuleCache> mod_cache = Self->ParseResult.prolog->get_module_cache();
      if (mod_cache) {
         for (auto it = mod_cache->modules.begin(); it != mod_cache->modules.end(); ++it) {
            if ((it->second) and (it->second->prolog)) {
               const auto &module_prolog = *it->second->prolog;
               for (auto fn = it->second->prolog->functions.begin(); fn != it->second->prolog->functions.end(); ++fn) {
                  if (fn->second.is_private) continue;
                  auto fname = to_lexical_name(module_prolog, fn->second.qname);
                  if (kt::wildcmp(name_filter, fname)) {
                     process_function(module_prolog, fn->second);
                  }
               }
            }
         }
      }

      if (not stream.tellp()) return log.warning(ERR::Search);

      *Args->Result = stream.str();
      return ERR::Okay;
   }
   else return log.warning(ERR::Search);
}

/*********************************************************************************************************************

-METHOD-
RegisterFunction: Register a custom XQuery function.

Use RegisterFunction to define a custom function that can be invoked within XQuery expressions.  The function
will be associated with the specified name and can be called like any standard XQuery function.

The C++ function prototype is `ERR (*XQuery, std::string_view FunctionName, const std::vector<XPathValue> &Args, XPathValue &Result, APTR Meta))`

Script callbacks are not currently supported.

-INPUT-
strview FunctionName: The name of the function to register (e.g., "custom-function").
func Callback: The callback function to register for FunctionName.

-ERRORS-
Okay
NullArgs
NoSupport: The provided callback is not a C function reference.

-TAGS-
mutates-object, copies-input, callback-held

-END-

*********************************************************************************************************************/

static ERR XQUERY_RegisterFunction(extXQuery *Self, struct xq::RegisterFunction *Args)
{
   kt::Log log;

   if (not Args) return log.warning(ERR::NullArgs);
   if (Args->FunctionName.empty()) return log.warning(ERR::NullArgs);
   if (not Args->Callback.defined()) return log.warning(ERR::NullArgs);
   if (not Args->Callback.isC()) {
      Args->Callback.consume();
      return log.warning(ERR::NoSupport);
   }

   auto &function = Self->RegisteredFunctions[std::string(Args->FunctionName)];
   clear_xquery_callback(function);
   function = Args->Callback;
   function.pin();
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
RegisterDocument: Makes externally bound XML nodes available for axis navigation.

A query can receive nodes from an XML document other than the one passed to #Evaluate() or #Search(), typically
through a #ResolveVariable callback or a function added with #RegisterFunction().  The query cannot locate the
document that owns such nodes unless it is registered with RegisterDocument.  Unregistered nodes can still be read,
but upward navigation through the `parent`, `ancestor` and `ancestor-or-self` axes stops at the node, and functions
that depend on the owning document, such as `base-uri()`, cannot resolve it.

Registrations persist across evaluations and can be made at any time before evaluation.  Registering the same
document more than once has no additional effect.  Each registered document is locked for the duration of an
evaluation.

The XQuery object records the document's object ID only and does not take ownership of it.  A registered document
that has been freed, or that cannot be locked, is skipped silently at evaluation time.  The caller must keep the
document alive while the #Result references any of its nodes.  Pass `NULL` to remove all registrations.

-INPUT-
obj(XML) XML: The XML document to register, or `NULL` to clear all registered documents.

-ERRORS-
Okay
NullArgs
InvalidObject: The XML parameter does not refer to an @XML object.

-TAGS-
mutates-object, does-not-take-ownership

*********************************************************************************************************************/

static ERR XQUERY_RegisterDocument(extXQuery *Self, struct xq::RegisterDocument *Args)
{
   if (not Args) return ERR::NullArgs;
   if (not Args->XML) Self->ExternalDocuments.clear();
   else {
      if ((Args->XML->classID() != CLASSID::XML) and (Args->XML->baseClassID() != CLASSID::XML)) {
         return ERR::InvalidObject;
      }
      auto id = Args->XML->UID;
      if (std::ranges::find(Self->ExternalDocuments, id) IS Self->ExternalDocuments.end()) {
         Self->ExternalDocuments.push_back(id);
      }
   }
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Reset: Synonym for #Clear().
-END-
*********************************************************************************************************************/

static ERR XQUERY_Reset(extXQuery *Self)
{
   return acClear(Self);
}

/*********************************************************************************************************************

-METHOD-
Search: For node-based queries, calls a function for each matching node.

Use the Search method to scan an XML document for tags or attributes that match a compiled XQuery expression.
For every matching node, a user-defined callback function is invoked, allowing custom processing of each result.

If no callback is provided, the search stops after the first match and the @XML object's cursor markers will reflect
the position of the node.

Note that valid function execution can return `ERR:Search` if zero matches are found.

The C++ prototype for Callback is `ERR Function(*XML, int TagID, CSTRING Attrib, APTR Meta)`.  For Tiri, use
`function(XML, TagID, Attrib)`

The `SANDBOX` flag applies the same limits as #Evaluate().

-INPUT-
obj(XML) XML: Target XML document to search.
func Callback: Optional callback function to invoke for each matching node.
int Index: Optional tag index that establishes the initial context for the query.
int(XEF) Flags: Optional flags.

-ERRORS-
Okay: At least one matching node was found and processed.
NullArgs: At least one required parameter was not provided.
Syntax: The provided query expression has syntax errors.
Search: No matching node was found.
Terminate: The callback function requested termination of the search.
NotFound: The specified Index does not correspond to a valid XML tag.

-TAGS-
mutates-object, retains-input, callback-inlines

*********************************************************************************************************************/

static ERR XQUERY_Search(extXQuery *Self, struct xq::Search *Args)
{
   if (not Args) return kt::Log().warning(ERR::NullArgs);

   if (Args->Callback.defined()) {
      Self->Callback = Args->Callback;
      Self->Callback.pin();
   }
   else Self->Callback.Type = CALL::NIL;

   auto clear_callback = kt::Defer([&]() {
      if (Self->Callback.defined()) Self->Callback.unpin();
      Self->Callback.clear();
      Args->Callback.consume();
   });

   return run_query(Self, (extXML *)Args->XML, Args->Index, Args->Flags, QueryMode::Search);
}

/*********************************************************************************************************************

-ACTION-
SetKey: Set XQuery variable values.

Use SetKey to store key-value pairs that can be referenced in XQuery expressions using the variable syntax
`$variableName`.

A key of the form `module{URI}` supplies file locations for imports of that namespace without an explicit
location, including transitive imports. Supply one path per line when several libraries share a namespace.
Changing the locations clears the compiled module cache. An empty value removes the hints. The sandbox still
prohibits module imports.

A key of the form `document{URI}` maps a document URI to a local path for `doc()` and `doc-available()`.
An empty value removes the mapping.  Document access remains subject to sandbox restrictions.

-ERRORS-
Okay:
NullArgs: The `Key` parameter was not specified.
-END-

*********************************************************************************************************************/

static ERR XQUERY_SetKey(extXQuery *Self, struct acSetKey *Args)
{
   kt::Log log;

   if ((not Args) or (Args->Key.empty())) return log.warning(ERR::NullArgs);

   log.trace("Setting variable '%.*s' = '%.*s'", int(Args->Key.size()), Args->Key.data(), int(Args->Value.size()), Args->Value.data());

   std::string_view key(Args->Key);
   if (key.ends_with('}') and (key.starts_with("module{") or key.starts_with("document{"))) {
      auto &locations = key.starts_with("module{") ? Self->ModuleLocations : Self->DocumentLocations;
      auto start = key.find('{') + 1;
      std::string uri(key.substr(start, key.size() - start - 1));
      if (uri.empty()) return ERR::NullArgs;
      if (Args->Value.empty()) locations.erase(uri);
      else locations[uri] = Args->Value;
      return XQUERY_Clear(Self);
   }
   Self->Variables[Args->Key] = Args->Value;
   Self->ListVariables.clear();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ErrorMsg: A readable description of the last parse or execution error.

This field may provide a textual description of the last parse or execution error that occurred.

-FIELD-
FeatureFlags: Flags indicating the features of a compiled XQuery expression.

*********************************************************************************************************************/

static ERR GET_FeatureFlags(extXQuery *Self, XQF &Value)
{
   if (not Self->initialised()) return ERR::NotInitialised;

   Value = Self->ParseResult.feature_flags();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Functions: Returns an allocated list of all declared XQuery functions.

Provides a list of all XQuery functions that have been defined by the user or during evaluation of the XQuery
expression (via the `declare` keyword).

Example: For `declare function math:cube($x) { }` the name `math:cube` would appear in the list.

Duplicate function names are not removed.

*********************************************************************************************************************/

static ERR GET_Functions(extXQuery *Self, std::span<std::string> &Value)
{
   if (not Self->initialised()) return ERR::NotInitialised;

   if ((Self->ListFunctions.empty()) and (Self->ParseResult.prolog)) {
      // Include functions declared in the main query prolog
      for (auto prolog = Self->ParseResult.prolog.get(); prolog; prolog = prolog->parent_prolog.get()) {
         for (const auto &[key, function] : prolog->functions) {
            Self->ListFunctions.push_back(to_lexical_name(*prolog, function.qname));
         }
      }

      // Include functions declared in imported modules
      std::shared_ptr<XQueryModuleCache> mod_cache = Self->ParseResult.prolog->get_module_cache();
      if (mod_cache) {
         for (auto it = mod_cache->modules.begin(); it != mod_cache->modules.end(); ++it) {
            if ((it->second) and (it->second->prolog)) {
               for (auto fn = it->second->prolog->functions.begin(); fn != it->second->prolog->functions.end(); ++fn) {
                  if (fn->second.is_private) continue;
                  Self->ListFunctions.push_back(to_lexical_name(*it->second->prolog, fn->second.qname));
               }
            }
         }
      }
   }

   Value = std::span<std::string>(Self->ListFunctions.data(), Self->ListFunctions.size());
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Language: Selects the language and version before tokenisation.
Prefix: XQL

The default AUTO mode detects XQuery constructs and permits map and array extensions. Explicit XPath retains
literal references and supports the namespace axis. Explicit XQuery decodes XML references and accepts a leading
version declaration. Changing Language clears the compilation and results. #FeatureFlags describes the compiled
expression independently of this setting.

*********************************************************************************************************************/

static ERR SET_Language(extXQuery *Self, XQL Value)
{
   if ((Value < XQL::AUTO) or (Value > XQL::XQ30)) return ERR::OutOfRange;
   if (Self->Language IS Value) return ERR::Okay;
   Self->Language = Value;
   return XQUERY_Clear(Self);
}

/*********************************************************************************************************************

-FIELD-
MemoryUsage: The total amount of memory allocated by the last compilation or evaluation.

If the XQuery module has been compiled with `ANALYSE_MEMORY_USAGE` defined, this field will contain the total
amount of memory (in bytes) allocated during the last compilation or evaluation of the XQuery object.

-FIELD-
Path: Base path for resolving relative references.

Set the Path field to define the base-uri for an XQuery expression.  If left unset, the path will be computed through
automated means on-the-fly, which relies on the working directory or XML document path.

-FIELD-
Prolog: Shares compiled declarations from another XQuery object.

Setting Prolog to another XQuery object makes the namespaces, variables and functions declared in that object's
prolog available to this object.  This allows a common set of declarations to be compiled once and shared by many
queries.  The source object normally contains only a prolog, followed by an empty sequence `()` as the query body.  A
library module (`module namespace ...`) is also accepted.

The source object is compiled when the field is set if it has not been compiled already, and the field cannot be
set if that compilation fails.  The compiled declarations
are captured at that point: modifying the source's #Statement afterwards does not affect this object until Prolog is
set again.  The captured declarations remain valid if the source object is freed, but reading the Prolog field
returns `NULL` once the source no longer exists.

The object's own #Statement can declare a prolog in addition to the shared one.  When the names conflict, local
declarations take precedence over the shared declarations.  Module imports in the shared prolog are inherited and
are therefore blocked when an evaluation uses the `SANDBOX` flag.

With the `PROLOG_PARAMETERS` flag, a local external variable takes its value from the matching variable in the
shared prolog before falling back to its default.  This preserves the type and cardinality of the supplied value.
Bindings supplied by #SetKey() still take precedence.

Setting the field has the same effect as calling #Clear(): existing results are discarded and the #Statement is
recompiled on its next use.  Set the field to `NULL` to remove the shared declarations.  An object cannot use itself
as its Prolog.

*********************************************************************************************************************/

static ERR GET_Prolog(extXQuery *Self, objXQuery * &Value)
{
   Value = Self->PrologID ? (objXQuery *)GetObjectPtr(Self->PrologID) : nullptr;
   return ERR::Okay;
}

static ERR SET_Prolog(extXQuery *Self, objXQuery *Value)
{
   if (Value) {
      if ((Value IS Self) or (Value->classID() != CLASSID::XQUERY)) return ERR::InvalidObject;
      kt::ScopedObjectLock source((extXQuery *)Value);
      if (not source.granted()) return source.error;
      if (source->StaleBuild) {
         if (auto error = build_query(source.obj); error != ERR::Okay) return error;
      }
      Self->SharedProlog = source->ParseResult.prolog;
      Self->PrologID = Value->UID;
   }
   else {
      Self->SharedProlog.reset();
      Self->PrologID = 0;
   }
   return XQUERY_Clear(Self);
}

/*********************************************************************************************************************

-FIELD-
ResolveVariable: Callback function for resolving unknown variables.

This callback is invoked when an XQuery expression refers to a variable that has not been declared in the
XQuery expression or XQuery module.  Variable resolution precedence is:

<list type="bullet">
<li>Evaluator-local bindings</li>
<li>#SetKey() string variables</li>
<li>Declared/internal XQuery variables</li>
<li>This callback for otherwise unresolved names</li>
</list>

The C++ prototype is `ERR ResolveVariable(objXQuery *Query, std::string_view Name, XPathValue *Result, APTR Meta)`.
Script callbacks are not supported.

A number is untyped by default, so arithmetic promotes it to `xs:double`.  Set `is_integer` in the `Result` to declare a
whole number as an `xs:integer`.

Return `ERR::Okay` when the variable is recognised and `Result` has been populated, `ERR::Search` when the name is
unknown, or another error code to abort evaluation.

*********************************************************************************************************************/

static ERR GET_ResolveVariable(extXQuery *Self, FUNCTION * &Value)
{
   Value = &Self->ResolveVariable;
   return ERR::Okay;
}

static ERR SET_ResolveVariable(extXQuery *Self, FUNCTION *Value)
{
   if (Value) {
      if (not Value->isC()) return ERR::NoSupport;
      clear_xquery_callback(Self->ResolveVariable);
      Self->ResolveVariable = *Value;
      Self->ResolveVariable.pin();
   }
   else clear_xquery_callback(Self->ResolveVariable);

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Result: Returns the results of the most recently executed query.

Following the successful execution of an XQuery expression, the results can be retrieved as an XPathValue object
through this field.  A string result may contain zero characters.  An empty sequence returns a null pointer.

*********************************************************************************************************************/

static ERR GET_Result(extXQuery *Self, XPathValue **Value)
{
   *Value = for_sequence_length(Self->Result) ? &Self->Result : nullptr;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ResultExpression: Optional XQuery 3.0 expression applied to the typed result.

Evaluate and Activate bind the value of #Statement to `$result` and evaluate this expression with the same focus
and declarations. The expression cannot contain a prolog. Leave it empty to return the original value. Changing
this field clears the compilation and results. Search operates on #Statement alone.

*********************************************************************************************************************/

static ERR SET_ResultExpression(extXQuery *Self, const std::string_view &Value)
{
   Self->ResultExpression = Value;
   return XQUERY_Clear(Self);
}

/*********************************************************************************************************************

-FIELD-
ResultString: Returns the results of the most recently executed query as a string.

Following the successful execution of an XQuery expression, the results can be retrieved as a string through this
field.  The string representation is generated from the #Result field, which holds the raw evaluation output.

Note that if the result is empty, the returned string will also be empty (i.e. is not considered an error).  The
string is managed internally and does not require manual deallocation.

The string result becomes invalid if the XQuery object is modified, re-executed or destroyed.

*********************************************************************************************************************/

static ERR GET_ResultString(extXQuery *Self, std::string_view &Value)
{
   if (Self->ResultString.empty() and for_sequence_length(Self->Result)) {
      Self->ResultString = xpath_lexical_string(Self->Result);
   }
   Value = Self->ResultString;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ResultType: Returns the value type of the most recently executed query.
Prefix: XPVT

If an XQuery expression returns a #Result, the type can be retrieved from this field.

*********************************************************************************************************************/

static ERR GET_ResultType(extXQuery *Self, XPVT &Value)
{
   Value = for_sequence_length(Self->Result) ? Self->Result.Type : XPVT::NIL;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Statement: XQuery statements are specified here.

Set the Statement field with an XPath or XQuery expression for compilation. An explicitly empty statement is a
syntax error. Omit the field entirely to preallocate a query.

If this field is set after initialisation then #Clear() will be applied to the object first.  The expression will
be compiled on the next execution attempt.

If the statement is an XQuery expression with base-uri references, the #Path field should be set to establish
the base path for relative references.

-END-

*********************************************************************************************************************/

static ERR SET_Statement(extXQuery *Self, const std::string_view &Value)
{
   XQUERY_Clear(Self);

   Self->StatementSet = true;
   Self->Statement = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Variables: Returns an allocated list of all defined XQuery variables.

Provides a list of all XQuery variables that have been defined using the #SetKey() action, or during evaluation of
the XQuery expression (via the `declare` keyword).

Example: For `declare variable $math:pi := 3.14159;` the variable name `math:pi` would appear in the list.

Duplicate variable names are not removed.

*********************************************************************************************************************/

static ERR GET_Variables(extXQuery *Self, std::span<std::string> &Value)
{
   if (not Self->initialised()) return ERR::NotInitialised;

   if (Self->ListVariables.empty()) {
      for (const auto &var : Self->Variables) {
         Self->ListVariables.push_back(var.first);
      }

      // Scan imported modules for additional variables

      if (Self->ParseResult.prolog) {
         // Include variables declared in the main query prolog
         for (auto prolog = Self->ParseResult.prolog.get(); prolog; prolog = prolog->parent_prolog.get()) {
            for (const auto &[name, variable] : prolog->variables) Self->ListVariables.push_back(name);
         }

         // Include variables declared in imported modules
         std::shared_ptr<XQueryModuleCache> mod_cache = Self->ParseResult.prolog->get_module_cache();
         if (mod_cache) {
            for (auto it = mod_cache->modules.begin(); it != mod_cache->modules.end(); ++it) {
               if ((it->second) and (it->second->prolog)) {
                  for (auto var = it->second->prolog->variables.begin(); var != it->second->prolog->variables.end(); ++var) {
                     if (not var->second.is_private) Self->ListVariables.push_back(var->first);
                  }
               }
            }
         }
      }
   }

   Value = std::span<std::string>(Self->ListVariables.data(), Self->ListVariables.size());
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XmlEdition: Controls XML 1.0 name syntax.

Use 5 for Fifth Edition names or 4 for the legacy ASCII name scanner. Zero selects Fifth Edition in explicit
language modes and the legacy scanner in automatic mode. Changing the edition clears compiled results.

-END-

*********************************************************************************************************************/

static ERR SET_XmlEdition(extXQuery *Self, int Value)
{
   if (Value and (Value != 4) and (Value != 5)) return ERR::OutOfRange;
   Self->XmlEdition = Value;
   return XQUERY_Clear(Self);
}

//********************************************************************************************************************

#include "xquery_class_def.cpp"

static const FieldArray clFields[] = {
   { "ErrorMsg",         FDF_CPPSTRING|FDF_R },
   { "Path",             FDF_CPPSTRING|FDF_RW },
   { "Statement",        FDF_CPPSTRING|FDF_RW, nullptr, SET_Statement },
   { "MemoryUsage",      FDF_INT64|FDF_R },
   { "ResultExpression", FDF_CPPSTRING|FDF_RW, nullptr, SET_ResultExpression },
   { "Language",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SET_Language, &clXQueryLanguage },
   { "XmlEdition",       FDF_INT|FDF_RW, nullptr, SET_XmlEdition },
   // Virtual fields
   { "Result",           FDF_VIRTUAL|FDF_PTR|FDF_STRUCT|FDF_PURE|FDF_R, GET_Result, nullptr, "XPathValue" },
   { "ResultString",     FDF_VIRTUAL|FDF_CPPSTRING|FDF_R, GET_ResultString },
   { "FeatureFlags",     FDF_VIRTUAL|FDF_INTFLAGS|FDF_PURE|FDF_R, GET_FeatureFlags, nullptr, &clXQueryXQF },
   { "ResultType",       FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_PURE|FDF_R, GET_ResultType, nullptr, &clXQueryXPVT },
   { "Prolog",           FDF_VIRTUAL|FDF_OBJECT|FDF_RW, GET_Prolog, SET_Prolog, CLASSID::XQUERY },
   { "ResolveVariable",  FDF_VIRTUAL|FDF_FUNCTION|FDF_PURE|FDF_RW, GET_ResolveVariable, SET_ResolveVariable },
   { "Functions",        FDF_VIRTUAL|FDF_VECTOR|FDF_CPPSTRING|FDF_R, GET_Functions },
   { "Variables",        FDF_VIRTUAL|FDF_VECTOR|FDF_CPPSTRING|FDF_R, GET_Variables },
   END_FIELD
};

static ERR add_xquery_class(void)
{
   clXQuery = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::XQUERY),
      fl::ClassVersion(VER_XQUERY),
      fl::Name("XQuery"),
      fl::FileExtension("xqm|xq"),
      fl::FileDescription("XQuery Module"),
      fl::Icon("filetypes/xml"),
      fl::Category(CCF::DATA),
      fl::Actions(clXQueryActions),
      fl::Methods(clXQueryMethods),
      fl::Fields(clFields),
      fl::Size(sizeof(extXQuery)),
      fl::Path(MOD_PATH));

   return clXQuery ? ERR::Okay : ERR::AddClass;
}
