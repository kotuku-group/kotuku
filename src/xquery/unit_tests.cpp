// XPath Module Unit Tests
// This file contains compiled-in unit tests for the XPath module, primarily for debugging prolog integration.
// Unit tests need to be enabled in the CMakeLists.txt file and then launched from test_unit_tests.tiri

#include <kotuku/modules/xquery.h>
#include "xquery.h"
#include "api/xquery_functions.h"
#include "../xml/xml.h"

#include "eval/checked_arith.h"
#include "eval/eval_detail.h"
#include <cmath>
#include <string>

//********************************************************************************************************************
// Forward declarations for implementation-local helpers compiled into the same translation unit.

static ERR build_query(extXQuery *Self);

//********************************************************************************************************************
// Test helper functions

static int test_count = 0;
static int pass_count = 0;

static void test_assert(bool Condition, CSTRING TestName, CSTRING Message) {
   kt::Log log("XQueryTests");
   test_count++;
   if (Condition) {
      pass_count++;
      log.msg("PASS: %s", TestName);
   }
   else {
      log.msg("FAIL: %s - %s", TestName, Message);
   }
}

static const XPathNode * expression_body(const std::unique_ptr<XPathNode> &node)
{
   const XPathNode *current = node.get();
   if (not current) return nullptr;
   if (current->type IS XQueryNodeType::EXPRESSION) return current->get_child(0);
   return current;
}

//********************************************************************************************************************

struct resolve_variable_test_context {
   int call_count = 0;
   ankerl::unordered_dense::map<std::string, XPathValue> values;
   ankerl::unordered_dense::map<std::string, ERR> errors;
};

struct search_result_context {
   std::vector<std::string> ids;
};

struct registered_function_test_context {
   int call_count = 0;
   std::vector<std::string> names;
};

static XPathValue make_string_value(std::string_view Value)
{
   XPathValue result(XPVT::String);
   result.StringValue.assign(Value);
   return result;
}

static XPathValue make_number_value(double Value)
{
   XPathValue result(XPVT::Number);
   result.NumberValue = Value;
   return result;
}

static XPathValue make_boolean_value(bool Value)
{
   XPathValue result(XPVT::Boolean);
   result.NumberValue = Value ? 1.0 : 0.0;
   return result;
}

static XPathValue make_map_value(std::string_view Key, const XPathValue &Value)
{
   XPathValue result(XPVT::Map);
   result.map_storage = std::make_shared<XPathMapStorage>();
   XPathMapEntry entry;
   entry.key.assign(Key);
   entry.value.items.push_back(Value);
   result.map_storage->entries.push_back(std::move(entry));
   return result;
}

static XPathValue make_array_value(std::initializer_list<XPathValue> Values)
{
   XPathValue result(XPVT::Array);
   result.array_storage = std::make_shared<XPathArrayStorage>();
   for (const auto &value : Values) {
      XPathValueSequence member;
      member.items.push_back(value);
      result.array_storage->members.push_back(std::move(member));
   }
   return result;
}

static ERR resolve_variable_test_callback(objXQuery *Query, std::string_view Name, XPathValue *Result, APTR Meta)
{
   auto &context = *(resolve_variable_test_context *)Meta;
   context.call_count++;

   std::string name(Name);

   if (auto error = context.errors.find(name); error != context.errors.end()) {
      return error->second;
   }

   if (auto value = context.values.find(name); value != context.values.end()) {
      *Result = value->second;
      return ERR::Okay;
   }

   return ERR::Search;
}

static std::string tag_attribute_value(extXML *XML, int TagID, std::string_view AttributeName)
{
   if (not XML) return std::string();

   XTag *tag = XML->getTag(TagID);
   if (not tag) return std::string();

   for (const auto &attrib : tag->Attribs) {
      if (attrib.Name IS AttributeName) return attrib.Value;
   }

   return std::string();
}

static ERR collect_search_result(extXML *XML, int TagID, CSTRING Attrib, APTR Meta)
{
   auto &context = *(search_result_context *)Meta;
   context.ids.push_back(tag_attribute_value(XML, TagID, "id"));
   return ERR::Okay;
}

static ERR registered_function_test_callback(objXQuery *Query, std::string_view Name,
   const std::vector<XPathValue> &Args, XPathValue &Result, APTR Meta)
{
   (void)Query;
   auto &context = *(registered_function_test_context *)Meta;
   context.call_count++;
   context.names.emplace_back(Name);

   if (Args.empty()) return ERR::Args;

   Result = make_number_value(Args[0].NumberValue * 2.0);
   return ERR::Okay;
}

static bool compile_query_for_test(extXQuery &Query, std::string_view Statement, FUNCTION ResolveVariable = FUNCTION())
{
   Query.Statement.assign(Statement);
   Query.StatementSet = true;
   if (Query.ResolveVariable.defined()) Query.ResolveVariable.unpin();
   Query.ResolveVariable.disable();
   Query.ResolveVariable = ResolveVariable;
   if (Query.ResolveVariable.defined()) Query.ResolveVariable.pin();
   Query.ParseResult = CompiledXQuery();
   Query.ModuleCache.reset();
   Query.ErrorMsg.clear();
   Query.StaleBuild = true;
   return build_query(&Query) IS ERR::Okay;
}

static bool evaluate_query_text(extXQuery &Query, std::string_view Statement, XPathVal &Result,
   resolve_variable_test_context *Context = nullptr)
{
   FUNCTION callback;
   if (Context) callback = C_FUNCTION(resolve_variable_test_callback, Context);

   if (not compile_query_for_test(Query, Statement, callback)) return false;

   XPathEvaluator evaluator(&Query, nullptr, Query.ParseResult.expression.get(), &Query.ParseResult);
   return evaluator.evaluate_xpath_expression(*Query.ParseResult.expression.get(), &Result) IS ERR::Okay;
}

static ERR search_query_text(extXQuery &Query, extXML *XML, std::string_view Statement,
   resolve_variable_test_context *ResolveContext, search_result_context &SearchResults)
{
   Query.Callback = C_FUNCTION(collect_search_result, &SearchResults);
   FUNCTION resolver = ResolveContext ? C_FUNCTION(resolve_variable_test_callback, ResolveContext) : FUNCTION();
   if (not compile_query_for_test(Query, Statement, resolver)) return ERR::Syntax;

   XPathEvaluator evaluator(&Query, XML, Query.ParseResult.expression.get(), &Query.ParseResult);
   return evaluator.find_tag(*Query.ParseResult.expression.get(), 0);
}

//********************************************************************************************************************
// XQueryProlog API Tests

static void test_prolog_api() {
   kt::Log log("PrologTests");

   // Test 1: Create empty prolog
   {
      XQueryProlog prolog;
      test_assert(prolog.functions.empty(), "Empty prolog creation", "New prolog should have no functions");
   }

   // Test 2: Declare a function
   {
      XQueryProlog prolog;
      XQueryFunction func;
      func.qname = "local:test";
      func.parameter_names.push_back("x");
      prolog.declare_function(std::move(func));

      auto found = prolog.find_function("local:test", 1);
      test_assert(found not_eq nullptr, "Function declaration", "Declared function should be findable");
   }

   // Test 3: Function arity matching
   {
      XQueryProlog prolog;
      XQueryFunction func;
      func.qname = "local:add";
      func.parameter_names.push_back("a");
      func.parameter_names.push_back("b");
      prolog.declare_function(std::move(func));

      auto found1 = prolog.find_function("local:add", 2);
      auto found2 = prolog.find_function("local:add", 1);

      test_assert((found1 not_eq nullptr) and (found2 IS nullptr),
         "Function arity matching",
         "Function should only match correct arity");
   }

   // Grow the function table after inserting short names, then resolve them through a child prolog.
   {
      auto parent = std::make_shared<XQueryProlog>();
      XQueryProlog child;
      child.parent_prolog = parent;
      for (int i = 0; i < 128; ++i) {
         XQueryFunction function;
         function.qname = std::format("local:f{}", i);
         parent->declare_function(std::move(function));
      }

      std::string_view name = "local:f0()";
      auto found = child.find_function(name.substr(0, 8), 0);
      test_assert(found and (found->qname IS "local:f0"), "Prolog key lifetime",
         "A borrowed lookup key should find a short function name after table growth");
   }

   // Test 4: Variable declaration
   {
      XQueryProlog prolog;
      XQueryVariable var;
      var.qname = "pi";
      prolog.declare_variable("pi", std::move(var));

      auto found = prolog.find_variable("pi");
      test_assert(found not_eq nullptr, "Variable declaration",
         "Declared variable should be findable");
   }

   // Test 6: Multiple functions with same name, different arity
   {
      XQueryProlog prolog;

      XQueryFunction func1;
      func1.qname = "local:format";
      prolog.declare_function(std::move(func1));

      XQueryFunction func2;
      func2.qname = "local:format";
      func2.parameter_names.push_back("fmt");
      prolog.declare_function(std::move(func2));

      XQueryFunction func3;
      func3.qname = "local:format";
      func3.parameter_names.push_back("fmt");
      func3.parameter_names.push_back("arg");
      prolog.declare_function(std::move(func3));

      auto f0 = prolog.find_function("local:format", 0);
      auto f1 = prolog.find_function("local:format", 1);
      auto f2 = prolog.find_function("local:format", 2);
      auto f3 = prolog.find_function("local:format", 3);

      bool all_found = (f0 not_eq nullptr) and (f1 not_eq nullptr) and (f2 not_eq nullptr) and (f3 IS nullptr);
      test_assert(all_found, "Function overloading by arity",
         "Should support multiple arities for same function name");
   }
}

//********************************************************************************************************************
// Prolog Integration Tests

static std::string token_type_name(XPathTokenType Type)
{
   switch (Type) {
      case XPathTokenType::SLASH: return "SLASH";
      case XPathTokenType::DOUBLE_SLASH: return "DOUBLE_SLASH";
      case XPathTokenType::DOT: return "DOT";
      case XPathTokenType::DOUBLE_DOT: return "DOUBLE_DOT";
      case XPathTokenType::IDENTIFIER: return "IDENTIFIER";
      case XPathTokenType::STRING: return "STRING";
      case XPathTokenType::NUMBER: return "NUMBER";
      case XPathTokenType::WILDCARD: return "WILDCARD";
      case XPathTokenType::LBRACKET: return "LBRACKET";
      case XPathTokenType::RBRACKET: return "RBRACKET";
      case XPathTokenType::LPAREN: return "LPAREN";
      case XPathTokenType::RPAREN: return "RPAREN";
      case XPathTokenType::AT: return "AT";
      case XPathTokenType::COMMA: return "COMMA";
      case XPathTokenType::SEMICOLON: return "SEMICOLON";
      case XPathTokenType::PIPE: return "PIPE";
      case XPathTokenType::CONCAT: return "CONCAT";
      case XPathTokenType::PERCENT: return "PERCENT";
      case XPathTokenType::BANG: return "BANG";
      case XPathTokenType::EQUALS: return "EQUALS";
      case XPathTokenType::NOT_EQUALS: return "NOT_EQUALS";
      case XPathTokenType::LESS_THAN: return "LESS_THAN";
      case XPathTokenType::LESS_EQUAL: return "LESS_EQUAL";
      case XPathTokenType::NODE_IS: return "NODE_IS";
      case XPathTokenType::NODE_BEFORE: return "NODE_BEFORE";
      case XPathTokenType::NODE_AFTER: return "NODE_AFTER";
      case XPathTokenType::GREATER_THAN: return "GREATER_THAN";
      case XPathTokenType::GREATER_EQUAL: return "GREATER_EQUAL";
      case XPathTokenType::EQ: return "EQ";
      case XPathTokenType::NE: return "NE";
      case XPathTokenType::LT: return "LT";
      case XPathTokenType::LE: return "LE";
      case XPathTokenType::GT: return "GT";
      case XPathTokenType::GE: return "GE";
      case XPathTokenType::AND: return "AND";
      case XPathTokenType::OR: return "OR";
      case XPathTokenType::NOT: return "NOT";
      case XPathTokenType::IF: return "IF";
      case XPathTokenType::THEN: return "THEN";
      case XPathTokenType::ELSE: return "ELSE";
      case XPathTokenType::FOR: return "FOR";
      case XPathTokenType::LET: return "LET";
      case XPathTokenType::IN: return "IN";
      case XPathTokenType::RETURN: return "RETURN";
      case XPathTokenType::WHERE: return "WHERE";
      case XPathTokenType::GROUP: return "GROUP";
      case XPathTokenType::BY: return "BY";
      case XPathTokenType::ORDER: return "ORDER";
      case XPathTokenType::STABLE: return "STABLE";
      case XPathTokenType::ASCENDING: return "ASCENDING";
      case XPathTokenType::DESCENDING: return "DESCENDING";
      case XPathTokenType::EMPTY: return "EMPTY";
      case XPathTokenType::DEFAULT: return "DEFAULT";
      case XPathTokenType::TYPESWITCH: return "TYPESWITCH";
      case XPathTokenType::CASE: return "CASE";
      case XPathTokenType::DECLARE: return "DECLARE";
      case XPathTokenType::FUNCTION: return "FUNCTION";
      case XPathTokenType::VARIABLE: return "VARIABLE";
      case XPathTokenType::NAMESPACE: return "NAMESPACE";
      case XPathTokenType::EXTERNAL: return "EXTERNAL";
      case XPathTokenType::BOUNDARY_SPACE: return "BOUNDARY_SPACE";
      case XPathTokenType::BASE_URI: return "BASE_URI";
      case XPathTokenType::GREATEST: return "GREATEST";
      case XPathTokenType::LEAST: return "LEAST";
      case XPathTokenType::COLLATION: return "COLLATION";
      case XPathTokenType::CONSTRUCTION: return "CONSTRUCTION";
      case XPathTokenType::ORDERING: return "ORDERING";
      case XPathTokenType::COPY_NAMESPACES: return "COPY_NAMESPACES";
      case XPathTokenType::DECIMAL_FORMAT: return "DECIMAL_FORMAT";
      case XPathTokenType::OPTION: return "OPTION";
      case XPathTokenType::IMPORT: return "IMPORT";
      case XPathTokenType::MODULE: return "MODULE";
      case XPathTokenType::SCHEMA: return "SCHEMA";
      case XPathTokenType::COUNT: return "COUNT";
      case XPathTokenType::SOME: return "SOME";
      case XPathTokenType::EVERY: return "EVERY";
      case XPathTokenType::SATISFIES: return "SATISFIES";
      case XPathTokenType::CAST: return "CAST";
      case XPathTokenType::CASTABLE: return "CASTABLE";
      case XPathTokenType::TREAT: return "TREAT";
      case XPathTokenType::AS: return "AS";
      case XPathTokenType::INSTANCE: return "INSTANCE";
      case XPathTokenType::OF: return "OF";
      case XPathTokenType::TO: return "TO";
      case XPathTokenType::MAP: return "MAP";
      case XPathTokenType::ARRAY: return "ARRAY";
      case XPathTokenType::PLUS: return "PLUS";
      case XPathTokenType::MINUS: return "MINUS";
      case XPathTokenType::MULTIPLY: return "MULTIPLY";
      case XPathTokenType::DIVIDE: return "DIVIDE";
      case XPathTokenType::INTEGER_DIVIDE: return "INTEGER_DIVIDE";
      case XPathTokenType::MODULO: return "MODULO";
      case XPathTokenType::AXIS_SEPARATOR: return "AXIS_SEPARATOR";
      case XPathTokenType::COLON: return "COLON";
      case XPathTokenType::DOLLAR: return "DOLLAR";
      case XPathTokenType::ASSIGN: return "ASSIGN";
      case XPathTokenType::LBRACE: return "LBRACE";
      case XPathTokenType::RBRACE: return "RBRACE";
      case XPathTokenType::TAG_OPEN: return "TAG_OPEN";
      case XPathTokenType::CLOSE_TAG_OPEN: return "CLOSE_TAG_OPEN";
      case XPathTokenType::TAG_CLOSE: return "TAG_CLOSE";
      case XPathTokenType::EMPTY_TAG_CLOSE: return "EMPTY_TAG_CLOSE";
      case XPathTokenType::PRAGMA: return "PRAGMA";
      case XPathTokenType::DIRECT_PI: return "DIRECT_PI";
      case XPathTokenType::DIRECT_COMMENT: return "DIRECT_COMMENT";
      case XPathTokenType::CDATA: return "CDATA";
      case XPathTokenType::TEXT_CONTENT: return "TEXT_CONTENT";
      case XPathTokenType::QUESTION_MARK: return "QUESTION_MARK";
      case XPathTokenType::LOOKUP: return "LOOKUP";
      case XPathTokenType::END_OF_INPUT: return "END_OF_INPUT";
      case XPathTokenType::UNKNOWN: return "UNKNOWN";
   }
   return std::format("Invalid token ({})", int(Type));
}

static void test_query_languages()
{
   extXQuery defaults;
   test_assert((defaults.Language IS XQL::AUTO) and (defaults.XmlEdition IS 0), "Language defaults",
      "Stack queries should default to automatic language and XML edition selection");

   XPathTokeniser xpath(XQL::XP30);
   XPathTokeniser xquery(XQL::XQ30);
   auto comparison = xpath.tokenize("/<a div 3");
   auto constructor = xquery.tokenize("/<a/>");
   test_assert((comparison.tokens[1].type IS XPathTokenType::LESS_THAN) and
      (constructor.tokens[1].type IS XPathTokenType::TAG_OPEN), "Less-than boundary",
      "The language must be known before scanning markup");

   XPathParser parser;
   auto module = parser.parse(xquery.tokenize("xquery version '1.0'; declare variable $x := 1; ()"));
   auto literal = parser.parse(xpath.tokenize("'&amp;'"), module.prolog);
   auto body = expression_body(literal.expression);
   test_assert((module.language IS XQL::XQ10) and (literal.language IS XQL::XP30) and body and
      (body->value IS "&amp;"), "Per-query version", "A shared prolog must not override the requesting language");

   objXML::create document = { fl::Statement("<r xmlns:p='urn:p'><child/></r>") };
   objXQuery::create query = { fl::Statement("()") };
   if (not document.ok() or not query.ok()) {
      test_assert(false, "Namespace results", "Unable to create test objects");
      return;
   }
   XPathValue *result = nullptr;
   auto source = "/*/namespace::p, /*/namespace::p, /*/*/namespace::p";
   bool evaluated = (query->setLanguage(XQL::XP30) IS ERR::Okay) and
      (query->setStatement(source) IS ERR::Okay) and (query->evaluate(*document, 0, XEF::NIL) IS ERR::Okay) and
      (query->getResult(result) IS ERR::Okay);
   test_assert(evaluated and result and (result->node_set.size() IS 3) and
      (result->node_set[0] IS result->node_set[1]) and (result->node_set[1] != result->node_set[2]) and
      (result->node_set[0]->ParentID IS document->Tags.front().ID) and
      (XPathVal::node_string_value(result->node_set[2]) IS "urn:p"), "Namespace identity",
      "Repeated traversals share one live binding per owner and prefix");
}

static void test_tokeniser_prolog_keywords()
{
   kt::Log log("TokeniserTests");

   XPathTokeniser tokeniser;

   auto function_block = tokeniser.tokenize("declare function local:square($x) { $x * $x }");
   const auto &function_tokens = function_block.tokens;
   test_assert(function_tokens.size() >= 6, "Function declaration token count",
      "Tokeniser should emit tokens for sample prolog function");

   if (!function_tokens.empty())
   {
      bool declare_keyword = function_tokens[0].type not_eq XPathTokenType::IDENTIFIER;
      std::string declare_message = "Tokeniser reports 'declare' as " +
         token_type_name(function_tokens[0].type);
      test_assert(declare_keyword, "Prolog keyword: declare",
         declare_message.c_str());
   }

   if (function_tokens.size() > 1)
   {
      bool function_keyword = function_tokens[1].type not_eq XPathTokenType::IDENTIFIER;
      std::string function_message = "Tokeniser reports 'function' as " +
         token_type_name(function_tokens[1].type);
      test_assert(function_keyword, "Prolog keyword: function",
         function_message.c_str());
   }

   if (function_tokens.size() > 3)
   {
      bool colon_classified = function_tokens[3].type IS XPathTokenType::COLON;
      test_assert(colon_classified, "QName prefix separator",
         "Colon between prefix and local name should be tokenised as COLON");
   }

   auto variable_block = tokeniser.tokenize("declare variable $value := 1");
   const auto &variable_tokens = variable_block.tokens;
   test_assert(variable_tokens.size() >= 5, "Variable declaration token count",
      "Tokeniser should emit tokens for sample variable declaration");

   if (!variable_tokens.empty())
   {
      bool declare_keyword = variable_tokens[0].type not_eq XPathTokenType::IDENTIFIER;
      std::string declare_message = "Tokeniser reports 'declare' as " +
         token_type_name(variable_tokens[0].type);
      test_assert(declare_keyword, "Prolog keyword reuse: declare",
         declare_message.c_str());
   }

   if (variable_tokens.size() > 1)
   {
      bool variable_keyword = variable_tokens[1].type not_eq XPathTokenType::IDENTIFIER;
      std::string variable_message = "Tokeniser reports 'variable' as " +
         token_type_name(variable_tokens[1].type);
      test_assert(variable_keyword, "Prolog keyword: variable",
         variable_message.c_str());
   }

   if (variable_tokens.size() > 4)
   {
      bool assign_token = variable_tokens[4].type IS XPathTokenType::ASSIGN;
      test_assert(assign_token, "Variable assignment operator",
         "':=' should be tokenised as ASSIGN for prolog variables");
   }

   auto namespace_block = tokeniser.tokenize("declare namespace ex = \"http://example.org\"");
   const auto &namespace_tokens = namespace_block.tokens;
   test_assert(namespace_tokens.size() >= 4, "Namespace declaration token count",
      "Tokeniser should emit tokens for namespace declaration");

   if (!namespace_tokens.empty())
   {
      bool declare_keyword = namespace_tokens[0].type not_eq XPathTokenType::IDENTIFIER;
      std::string declare_message = "Tokeniser reports 'declare' as " +
         token_type_name(namespace_tokens[0].type);
      test_assert(declare_keyword, "Prolog keyword reuse: declare (namespace)",
         declare_message.c_str());
   }

   if (namespace_tokens.size() > 1)
   {
      bool namespace_keyword = namespace_tokens[1].type not_eq XPathTokenType::IDENTIFIER;
      std::string namespace_message = "Tokeniser reports 'namespace' as " +
         token_type_name(namespace_tokens[1].type);
      test_assert(namespace_keyword, "Prolog keyword: namespace",
         namespace_message.c_str());
   }

   auto external_block = tokeniser.tokenize("declare variable $flag external");
   const auto &external_tokens = external_block.tokens;
   test_assert(external_tokens.size() >= 5, "External variable token count",
      "Tokeniser should emit tokens for external variable declaration");

   if (external_tokens.size() > 4)
   {
      bool external_keyword = external_tokens[4].type not_eq XPathTokenType::IDENTIFIER;
      std::string external_message = "Tokeniser reports 'external' as " +
         token_type_name(external_tokens[4].type);
      test_assert(external_keyword, "Prolog keyword: external",
         external_message.c_str());
   }
}

static void test_tokeniser_map_array_lookup()
{
   kt::Log log("TokeniserMapArray");

   XPathTokeniser tokeniser;

   auto map_block = tokeniser.tokenize("map { \"k\" : 1 }");
   bool map_keyword = !map_block.tokens.empty() and (map_block.tokens[0].type IS XPathTokenType::MAP);
   std::string map_message = "Tokeniser reports 'map' as " +
      token_type_name(map_block.tokens.empty() ? XPathTokenType::UNKNOWN : map_block.tokens[0].type);
   test_assert(map_keyword, "Map constructor keyword", map_message.c_str());

   auto array_block = tokeniser.tokenize("array { 1, 2 }");
   bool array_keyword = !array_block.tokens.empty() and (array_block.tokens[0].type IS XPathTokenType::ARRAY);
   std::string array_message = "Tokeniser reports 'array' as " +
      token_type_name(array_block.tokens.empty() ? XPathTokenType::UNKNOWN : array_block.tokens[0].type);
   test_assert(array_keyword, "Array constructor keyword", array_message.c_str());

   auto lookup_block = tokeniser.tokenize("$m?foo?1");
   size_t lookup_tokens = 0;
   for (const auto &token : lookup_block.tokens)
   {
      if (token.type IS XPathTokenType::LOOKUP) lookup_tokens++;
   }
   test_assert(lookup_tokens >= 2, "Lookup operator token",
      "Tokeniser should classify '?foo' and '?1' as LOOKUP tokens");

   auto occurrence_block = tokeniser.tokenize("declare variable $s as xs:string? external");
   bool saw_occurrence = false;
   for (const auto &token : occurrence_block.tokens)
   {
      if (token.type IS XPathTokenType::QUESTION_MARK) saw_occurrence = true;
   }
   test_assert(saw_occurrence, "Occurrence indicator token",
      "Tokeniser should still emit QUESTION_MARK for type occurrence indicators");
}

//********************************************************************************************************************
// Ensures the parser populates cached operator metadata for recognised unary and binary nodes.

static void test_parser_operator_cache_population()
{
   kt::Log log("OperatorTests");

   XPathTokeniser tokeniser;
   auto token_block = tokeniser.tokenize("1 + 2 * 3 and not(-$flag)");

   XPathParser parser;
   auto compiled = parser.parse(std::move(token_block));

   bool has_expression = compiled.expression not_eq nullptr;
   test_assert(has_expression, "Parser expression availability", "Parser should return an expression tree");
   if (not has_expression) return;

   struct CacheFlags {
      bool plus_cached = false;
      bool multiply_cached = false;
      bool logical_and_cached = false;
      bool unary_not_cached = false;
      bool unary_negate_cached = false;
   } flags;

   auto inspect = [&](auto &&self, const XPathNode *node) -> void {
      if (not node) return;

      if ((node->type IS XQueryNodeType::EXPRESSION) and (node->child_count() > 0)) {
         if (auto *child = node->get_child(0)) self(self, child);
         return;
      }

      if (node->type IS XQueryNodeType::BINARY_OP) {
         auto op_text = node->get_value_view();
         if (op_text IS "+") flags.plus_cached = node->has_cached_binary_kind();
         else if (op_text IS "*") flags.multiply_cached = node->has_cached_binary_kind();
         else if (op_text IS "and") flags.logical_and_cached = node->has_cached_binary_kind();
      }
      else if (node->type IS XQueryNodeType::UNARY_OP) {
         auto op_text = node->get_value_view();
         if (op_text IS "not") flags.unary_not_cached = node->has_cached_unary_kind();
         else if (op_text IS "-") flags.unary_negate_cached = node->has_cached_unary_kind();
      }

      size_t child_total = node->child_count();
      for (size_t index = 0; index < child_total; index++) {
         if (auto *child = node->get_child(index)) self(self, child);
      }
   };

   inspect(inspect, compiled.expression.get());

   test_assert(flags.plus_cached, "Binary operator '+' cache", "Parser should cache addition operator kind");
   test_assert(flags.multiply_cached, "Binary operator '*' cache", "Parser should cache multiplication operator kind");
   test_assert(flags.logical_and_cached, "Binary operator 'and' cache", "Parser should cache logical and operator kind");
   test_assert(flags.unary_not_cached, "Unary operator 'not' cache", "Parser should cache logical not operator kind");
   test_assert(flags.unary_negate_cached, "Unary operator '-' cache", "Parser should cache negation operator kind");
}

//********************************************************************************************************************
// ResolveVariable callback integration tests.

static void test_resolve_variable_callback()
{
   kt::Log log("ResolveVariableTests");

   {
      extXQuery query;
      resolve_variable_test_context context;
      context.values.insert_or_assign("city", make_string_value("London"));

      XPathVal result;
      bool ok = evaluate_query_text(query, "concat($city, '-', $city)", result, &context);

      test_assert(ok, "ResolveVariable string callback", "String callback-backed variables should evaluate successfully");
      if (ok) {
         test_assert(result.to_string() IS "London-London", "ResolveVariable string result",
            "String callback should supply the requested variable value");
      }
      test_assert(context.call_count IS 1, "ResolveVariable positive cache",
         "Repeated variable references in one evaluation should hit the callback only once");
   }

   {
      extXQuery query;
      resolve_variable_test_context context;
      context.values.insert_or_assign("price", make_number_value(12.5));

      XPathVal result;
      bool ok = evaluate_query_text(query, "$price * 2", result, &context);

      test_assert(ok, "ResolveVariable number callback", "Numeric callback-backed variables should evaluate successfully");
      if (ok) {
         test_assert(std::abs(result.to_number() - 25.0) < 0.0001, "ResolveVariable numeric result",
            "Numeric callback should preserve typed arithmetic semantics");
      }
   }

   {
      extXQuery query;
      resolve_variable_test_context context;
      auto count = make_number_value(4);
      count.is_integer = true;
      XPathVal copied(count);
      test_assert(copied.is_integer and (copied.NumberValue IS 4.0), "Public integer copy",
         "Converting a public XPathValue should preserve its integer flag");
      context.values.insert_or_assign("count", count);
      context.values.insert_or_assign("ratio", make_number_value(4));

      XPathVal result;
      bool ok = evaluate_query_text(query, "$count * 2 - 1", result, &context);
      test_assert(ok and result.is_integer and (result.to_number() IS 7.0), "ResolveVariable integer result",
         "Arithmetic on an integer callback value should return an xs:integer");

      ok = evaluate_query_text(query, "count(1 to 2 * $count)", result, &context);
      test_assert(ok and (result.to_number() IS 8.0), "ResolveVariable integer range",
         "Integer callback values should be usable in computed range bounds");

      auto large = make_number_value(0x1p53);
      large.is_integer = true;
      large.StringValue = "9007199254740993";
      context.values.insert_or_assign("large", large);
      ok = evaluate_query_text(query, "$large - 9007199254740992", result, &context);
      test_assert(ok and result.is_integer and (result.NumberValue IS 1), "Exact host integer",
         "Resolving a public integer should preserve its matching magnitude");

      ok = evaluate_query_text(query, "$ratio * 2", result, &context);
      test_assert(ok and not result.is_integer, "ResolveVariable untyped number",
         "Numbers without the integer flag should be promoted to xs:double");
   }

   {
      extXQuery query;
      resolve_variable_test_context context;
      context.values.insert_or_assign("enabled", make_boolean_value(true));

      XPathVal result;
      bool ok = evaluate_query_text(query, "if ($enabled) then 'yes' else 'no'", result, &context);

      test_assert(ok, "ResolveVariable boolean callback", "Boolean callback-backed variables should evaluate successfully");
      if (ok) {
         test_assert(result.to_string() IS "yes", "ResolveVariable boolean result",
            "Boolean callback should participate in conditional evaluation");
      }
   }

   {
      extXQuery query;
      resolve_variable_test_context context;
      context.values.insert_or_assign("cfg", make_map_value("mode", make_string_value("strict")));

      XPathVal result;
      bool ok = evaluate_query_text(query,
         "declare namespace map = 'http://www.w3.org/2005/xpath-functions/map'; string(map:get($cfg, 'mode'))",
         result, &context);

      test_assert(ok, "ResolveVariable map callback", "Map callback-backed variables should evaluate successfully");
      if (ok) {
         test_assert(result.to_string() IS "strict", "ResolveVariable map result",
            "Map callback should preserve composite map values");
      }
   }

   {
      extXQuery query;
      resolve_variable_test_context context;
      context.values.insert_or_assign("items",
         make_array_value({ make_string_value("red"), make_string_value("green"), make_string_value("blue") }));

      XPathVal result;
      bool ok = evaluate_query_text(query,
         "declare namespace array = 'http://www.w3.org/2005/xpath-functions/array'; string-join($items?*, ',')",
         result, &context);

      test_assert(ok, "ResolveVariable array callback", "Array callback-backed variables should evaluate successfully");
      if (ok) {
         test_assert(result.to_string() IS "red,green,blue", "ResolveVariable array result",
            "Array callback should preserve composite array members");
      }
   }

   {
      extXQuery query;
      resolve_variable_test_context context;
      context.values.insert_or_assign("city", make_string_value("Ignored"));
      query.Variables["city"] = "Paris";

      XPathVal result;
      bool ok = evaluate_query_text(query, "$city", result, &context);

      test_assert(ok, "ResolveVariable SetKey precedence", "SetKey variables should resolve before the callback");
      if (ok) {
         test_assert(result.to_string() IS "Paris", "ResolveVariable SetKey value",
            "SetKey should win over the callback for matching variable names");
      }
      test_assert(context.call_count IS 0, "ResolveVariable SetKey bypass",
         "SetKey variables should not invoke the callback");
   }

   {
      extXQuery query;
      resolve_variable_test_context context;
      context.values.insert_or_assign("city", make_string_value("Ignored"));

      XPathVal result;
      bool ok = evaluate_query_text(query, "let $city := 'Rome' return $city", result, &context);

      test_assert(ok, "ResolveVariable local precedence", "Local FLWOR variables should resolve before the callback");
      if (ok) {
         test_assert(result.to_string() IS "Rome", "ResolveVariable local value",
            "Local FLWOR bindings should override the callback");
      }
      test_assert(context.call_count IS 0, "ResolveVariable local bypass",
         "Local FLWOR bindings should not invoke the callback");
   }

   {
      extXQuery query;
      resolve_variable_test_context context;
      context.values.insert_or_assign("city", make_string_value("Ignored"));

      XPathVal result;
      bool ok = evaluate_query_text(query, "declare variable $city := 'Berlin'; $city", result, &context);

      test_assert(ok, "ResolveVariable declared precedence", "Declared prolog variables should resolve before the callback");
      if (ok) {
         test_assert(result.to_string() IS "Berlin", "ResolveVariable declared value",
            "Declared prolog variables should override the callback");
      }
      test_assert(context.call_count IS 0, "ResolveVariable declared bypass",
         "Declared prolog variables should not invoke the callback");
   }

   {
      auto xml = kt::Create<objXML>({ fl::Statement("<root><item id='a'/><item id='b'/><item id='c'/></root>") });
      bool xml_ok = xml.ok() and (*xml);
      test_assert(xml_ok, "ResolveVariable search XML setup", "Search integration test requires a valid XML document");

      if (xml_ok) {
         extXQuery query;
         resolve_variable_test_context resolve_context;
         resolve_context.values.insert_or_assign("wanted", make_string_value("b"));
         search_result_context search_results;

         auto error = search_query_text(query, (extXML *)*xml, "/root/item[@id = $wanted]",
            &resolve_context, search_results);

         bool matched = (!error) and (search_results.ids.size() IS 1) and (search_results.ids[0] IS "b");
         test_assert(matched, "ResolveVariable search callback",
            "Search() evaluation should accept callback-backed variables inside predicates");
         test_assert(resolve_context.call_count IS 1, "ResolveVariable search cache",
            "Search() should still use evaluator-local callback caching");
      }
   }

   {
      extXQuery query;
      resolve_variable_test_context context;

      XPathVal result;
      bool ok = evaluate_query_text(query, "$counter + $counter", result, &context);
      test_assert(not ok, "ResolveVariable missing variable failure",
         "Unknown callback-backed variables should fail when the callback reports ERR::Search");
      test_assert(context.call_count IS 1, "ResolveVariable missing cache",
         "Missing callback-backed variables should be cached as misses within one evaluation");
   }

   {
      extXQuery query;
      resolve_variable_test_context context;
      context.errors.insert_or_assign("explode", ERR::AccessObject);

      XPathVal result;
      bool ok = evaluate_query_text(query, "$explode", result, &context);
      test_assert(not ok, "ResolveVariable callback error", "Callback failures should abort evaluation");
      test_assert(query.ParseResult.error_msg.find("ResolveVariable callback failed") != std::string::npos,
         "ResolveVariable callback error message",
         "Callback failures should report a specific diagnostic");
   }

   {
      extXQuery query;
      resolve_variable_test_context context;
      context.values.insert_or_assign("city", make_string_value("Lisbon"));

      XPathVal first_result;
      XPathVal second_result;

      bool first_ok = evaluate_query_text(query, "concat($city, '')", first_result, &context);
      bool second_ok = evaluate_query_text(query, "concat($city, '')", second_result, &context);

      test_assert(first_ok and second_ok, "ResolveVariable per-evaluation reset",
         "Separate evaluations should each resolve callback-backed variables successfully");
      test_assert(context.call_count IS 2, "ResolveVariable cache lifetime",
         "Callback caches must be evaluator-local and not leak across evaluations");
   }
}

static void test_registered_function_qname_normalisation()
{
   kt::Log log("RegisteredFunctionTests");

   {
      extXQuery query;
      registered_function_test_context context;
      FUNCTION callback = C_FUNCTION(registered_function_test_callback, &context);
      query.RegisteredFunctions["ext:double"] = callback;
      query.RegisteredFunctions["ext:double"].pin();

      XPathVal result;
      bool ok = evaluate_query_text(query,
         "declare namespace ext = 'urn:test'; ext:double(21)",
         result);

      test_assert(ok, "Registered function prefix lookup",
         "Prefixed registrations should resolve against canonical QNames");
      if (ok) {
         test_assert(std::abs(result.to_number() - 42.0) < 0.0001, "Registered function prefix result",
            "Prefixed registered functions should evaluate successfully");
      }
      test_assert(context.call_count IS 1, "Registered function prefix callback count",
         "Prefixed registered functions should invoke the callback once");
      if (context.call_count IS 1) {
         test_assert(context.names[0] IS "Q{urn:test}double", "Registered function prefix callback name",
            "Callback should receive the canonical expanded QName");
      }

      ok = evaluate_query_text(query, "ext:double(21)", result);
      test_assert(ok and (result.to_number() IS 42.0), "Registered function without namespace declaration",
         "A registered lexical QName should resolve without a prolog");
   }

   {
      extXQuery query;
      registered_function_test_context context;
      FUNCTION callback = C_FUNCTION(registered_function_test_callback, &context);
      query.RegisteredFunctions["double"] = callback;
      query.RegisteredFunctions["double"].pin();

      XPathVal result;
      bool ok = evaluate_query_text(query,
         "declare default function namespace 'urn:test'; double(21)",
         result);

      test_assert(ok, "Registered function default namespace lookup",
         "Default-function-namespace registrations should resolve against canonical QNames");
      if (ok) {
         test_assert(std::abs(result.to_number() - 42.0) < 0.0001, "Registered function default namespace result",
            "Default-function-namespace registered functions should evaluate successfully");
      }
      test_assert(context.call_count IS 1, "Registered function default namespace callback count",
         "Default-function-namespace registered functions should invoke the callback once");
      if (context.call_count IS 1) {
         test_assert(context.names[0] IS "Q{urn:test}double", "Registered function default namespace callback name",
            "Callback should receive the canonical expanded QName");
      }
   }
}

//********************************************************************************************************************
// A general step must leave the following separator to the enclosing path.

static void test_general_path_steps()
{
   using Kind = XQueryNodeType;
   XPathTokeniser tokeniser;
   XPathParser parser;
   auto axes = parser.parse(tokeniser.tokenize("/r//n/text()"));
   test_assert(axes.expression and (axes.expression->type IS Kind::LOCATION_PATH), "Axis path",
      "Pure axis paths should remain available to streaming searches");

   auto mixed = parser.parse(tokeniser.tokenize("/r/(n except n[1])//@id/string()"));
   auto path = expression_body(mixed.expression);
   bool complete = path and (path->type IS Kind::PATH) and (path->child_count() IS 5);
   test_assert(complete, "Mixed path", "Expected a base, a set expression, two axis steps and a call");
   if (not complete) return;

   test_assert((path->get_child(0)->type IS Kind::LOCATION_PATH) and (path->get_child(1)->type IS Kind::BINARY_OP)
      and (path->get_child(2)->type IS Kind::STEP) and (path->get_child(3)->type IS Kind::STEP)
      and (path->get_child(4)->type IS Kind::FUNCTION_CALL), "Path precedence",
      "The parenthesised expression should be one step followed by both axes and the function call");
}

//********************************************************************************************************************
// Check operator boundaries independently of the string conversions used at run time.

static void test_string_concatenation()
{
   using Op = BinaryOperationKind;
   XPathTokeniser tokeniser;
   auto block = tokeniser.tokenize("a|b||'c'||d");
   const auto &tokens = block.tokens;
   test_assert((tokens.size() >= 7) and (tokens[1].type IS XPathTokenType::PIPE) and
      (tokens[3].type IS XPathTokenType::CONCAT) and (tokens[5].type IS XPathTokenType::CONCAT),
      "Pipe tokens", "A single pipe should remain a union operator");

   XPathParser parser;
   auto query = parser.parse(tokeniser.tokenize("1 to 2 || 34 - 50 || 3 instance of xs:integer eq 'x'"));
   auto comparison = expression_body(query.expression);
   auto chain = comparison ? comparison->get_child(0) : nullptr;
   auto first = chain ? chain->get_child(0) : nullptr;
   auto type_test = chain ? chain->get_child(1) : nullptr;
   auto range = first ? first->get_child(0) : nullptr;
   auto difference = first ? first->get_child(1) : nullptr;
   test_assert(comparison and (comparison->get_cached_binary_kind() IS Op::VALUE_EQ) and
      chain and (chain->get_cached_binary_kind() IS Op::CONCAT) and first and
      (first->get_cached_binary_kind() IS Op::CONCAT), "Concatenation associativity",
      "The left-associated chain should be the left operand of eq");
   test_assert(range and (range->get_cached_binary_kind() IS Op::RANGE) and
      difference and (difference->get_cached_binary_kind() IS Op::SUB) and
      type_test and (type_test->type IS XQueryNodeType::INSTANCE_OF_EXPRESSION), "Concatenation precedence",
      "Ranges, arithmetic and instance of should bind more tightly than concatenation");
}

//********************************************************************************************************************

static void test_simple_map()
{
   using Kind = XQueryNodeType;
   XPathTokeniser tokeniser;
   auto block = tokeniser.tokenize("a!b != '!'");

   const auto &tokens = block.tokens;
   test_assert((tokens.size() >= 5) and (tokens[1].type IS XPathTokenType::BANG) and
      (tokens[3].type IS XPathTokenType::NOT_EQUALS), "Simple map tokens", "Keep != distinct from !");

   XPathParser parser;
   auto query = parser.parse(tokeniser.tokenize("-a/b ! c/d ! ."));
   auto sign = expression_body(query.expression);
   auto chain = sign ? sign->get_child(0) : nullptr;
   auto first = chain ? chain->get_child(0) : nullptr;
   test_assert(sign and (sign->type IS Kind::UNARY_OP) and chain and first and
      (chain->get_cached_binary_kind() IS BinaryOperationKind::SIMPLE_MAP) and
      (first->get_cached_binary_kind() IS BinaryOperationKind::SIMPLE_MAP), "Simple map associativity",
      "A unary sign should apply to the entire left-associated map chain");
   test_assert(first and (first->child_count() IS 2) and (first->get_child(0)->type IS Kind::LOCATION_PATH) and
      (first->get_child(1)->type IS Kind::LOCATION_PATH), "Simple map precedence",
      "Both operands should contain complete paths");
}

//********************************************************************************************************************

static void test_parser_map_array_lookup_nodes()
{
   kt::Log log("ParserMapArrayNodes");

   {
      XPathTokeniser tokeniser;
      auto block = tokeniser.tokenize("map { \"k\" : 1 }");
      XPathParser parser;
      auto compiled = parser.parse(std::move(block));

      bool has_expression = compiled.expression not_eq nullptr;
      test_assert(has_expression, "Map constructor parse", "Parser should accept map constructors");
      if (not has_expression) return;

      const XPathNode *map_node = expression_body(compiled.expression);
      bool correct_type = map_node and (map_node->type IS XQueryNodeType::MAP_CONSTRUCTOR);
      test_assert(correct_type, "Map constructor node type", "Parser should emit MAP_CONSTRUCTOR nodes");
      if (correct_type) {
         test_assert(map_node->map_entry_count() IS 1, "Map constructor entry count", "Map constructor should store entries");
      }
   }

   {
      XPathTokeniser tokeniser;
      auto block = tokeniser.tokenize("array { 1, 2 }");
      XPathParser parser;
      auto compiled = parser.parse(std::move(block));

      bool has_expression = compiled.expression not_eq nullptr;
      test_assert(has_expression, "Array constructor parse", "Parser should accept array constructors");
      if (not has_expression) return;

      const XPathNode *array_node = expression_body(compiled.expression);
      bool correct_type = array_node and (array_node->type IS XQueryNodeType::ARRAY_CONSTRUCTOR);
      test_assert(correct_type, "Array constructor node type", "Parser should emit ARRAY_CONSTRUCTOR nodes");
      if (correct_type) {
         test_assert(array_node->array_member_count() IS 2, "Array constructor member count", "Array constructor should store members");
      }
   }

   {
      XPathTokeniser tokeniser;
      auto block = tokeniser.tokenize("$m?foo?1");
      XPathParser parser;
      auto compiled = parser.parse(std::move(block));

      bool has_expression = compiled.expression not_eq nullptr;
      test_assert(has_expression, "Lookup expression parse", "Parser should accept lookup expressions");
      if (not has_expression) return;

      const XPathNode *lookup_node = expression_body(compiled.expression);
      bool correct_type = lookup_node and (lookup_node->type IS XQueryNodeType::LOOKUP_EXPRESSION);
      test_assert(correct_type, "Lookup expression node type", "Parser should emit LOOKUP_EXPRESSION nodes");
      if (correct_type) {
         test_assert(lookup_node->lookup_specifier_count() IS 2, "Lookup specifier count", "Lookup expressions should retain chained specifiers");
         auto first = lookup_node->get_lookup_specifier(0);
         bool first_kind = first and (first->kind IS XPathLookupSpecifierKind::NCName);
         test_assert(first_kind, "Lookup NCName specifier", "First lookup should treat NCName keys as literals");
         auto second = lookup_node->get_lookup_specifier(1);
         bool second_kind = second and (second->kind IS XPathLookupSpecifierKind::IntegerLiteral);
         test_assert(second_kind, "Lookup integer specifier", "Second lookup should capture integer literals");
      }
   }
}

static void test_prolog_in_xpath()
{
   kt::Log log("PrologInXPath");

   // Test 1: Check if prolog structure can be accessed
   {
      XQueryProlog prolog;
      XQueryFunction func;
      func.qname = "local:square";
      func.parameter_names.push_back("x");
      prolog.declare_function(std::move(func));

      // Verify the function signature is correct
      auto found = prolog.find_function("local:square", 1);
      bool has_correct_params = false;
      if (found) {
         has_correct_params = (found->parameter_names.size() IS 1) and
                             (found->parameter_names[0] IS "x");
      }

      test_assert(has_correct_params, "Function parameter names",
         "Function should retain parameter names correctly");
   }

   // Test 2: Variable external flag
   {
      XQueryProlog prolog;
      XQueryVariable var;
      var.qname = "external_var";
      var.is_external = true;
      prolog.declare_variable("external_var", std::move(var));

      auto found = prolog.find_variable("external_var");
      test_assert(found and found->is_external, "External variable flag",
         "External variables should be marked correctly");
   }

   // Test 3: Function external flag
   {
      XQueryProlog prolog;
      XQueryFunction func;
      func.qname = "local:external_func";
      func.is_external = true;
      prolog.declare_function(std::move(func));

      auto found = prolog.find_function("local:external_func", 0);
      test_assert(found and found->is_external, "External function flag",
         "External functions should be marked correctly");
   }
}

//********************************************************************************************************************

static ERR resolve_dataset_test_variable(objXQuery *, std::string_view Name, XPathValue *Result, APTR Meta)
{
   auto documents = (objXML **)Meta;
   if (Name IS "first") Result->node_set.push_back(&documents[0]->Tags.front());
   else if (Name IS "second") Result->node_set.push_back(&documents[1]->Tags.front());
   else return ERR::Search;
   Result->Type = XPVT::NodeSet;
   return ERR::Okay;
}

static void test_registered_documents()
{
   objXML::create first = { fl::Statement("<sales><region id='A'/><region id='B'/></sales>") };
   objXML::create second = { fl::Statement("<sales><region id='C'/><region id='D'/></sales>") };
   if (not first.ok() or not second.ok()) {
      test_assert(false, "Create external documents", "Failed to initialise XML test datasets");
      return;
   }

   objXML *documents[] = { *first, *second };
   objXQuery::create object = { fl::Statement("()") };
   if (not object.ok()) {
      test_assert(false, "Create XQuery", "Failed to initialise the test expression");
      return;
   }
   auto &query = *(extXQuery *)*object;
   for (auto document : documents) {
      test_assert(query.registerDocument(document) IS ERR::Okay,
         "Register a document", "Registration must accept XML documents");
   }

   constexpr auto statement =
      "string-join(("
      "name($first//region[1]/..),"
      "name($second//region[2]/parent::sales),"
      "name($first//region[1]/ancestor::sales),"
      "name(root($second//region[1])),"
      "string($first//region[1]/following-sibling::region/@id),"
      "string($second//region[2]/preceding-sibling::region/@id),"
      "string($first/sales/region[2]/@id),"
      "string-join(($first//region | $second//region)/@id, '')"
      "), '|')";
   auto callback = C_FUNCTION(resolve_dataset_test_variable, documents);
   if (not compile_query_for_test(query, statement, callback)) {
      test_assert(false, "Compile external axes", query.ErrorMsg.c_str());
      return;
   }

   XPathEvaluator evaluator(&query, nullptr, query.ParseResult.expression.get(), &query.ParseResult);
   evaluator.eval_flags = XEF::SANDBOX;
   XPathVal result;
   auto error = evaluator.evaluate_xpath_expression(*query.ParseResult.expression, &result);
   auto text = result.to_string();
   const bool ordered = text.ends_with("ABCD") or text.ends_with("CDAB");
   test_assert((error IS ERR::Okay) and text.starts_with("sales|sales|sales|sales|B|C|B|") and ordered,
      "External XML axes and document order", text.c_str());
}

//********************************************************************************************************************

static void test_query_date_time()
{
   constexpr auto statement =
      "string-join((current-date(), current-time(), current-dateTime(), implicit-timezone(),"
      "adjust-date-to-timezone(xs:date('2023-01-01Z')),"
      "adjust-time-to-timezone(xs:time('12:00:00Z')),"
      "adjust-dateTime-to-timezone(xs:dateTime('2023-01-01T12:00:00Z')),"
      "xs:gDay('---02') eq xs:gDay('---02-03:30'), xs:gYear('1956') ne xs:gYear('1956Z')), '|')";
   objXQuery::create object = { fl::Statement(statement) };
   if (not object.ok()) {
      test_assert(false, "Create date/time query", "Failed to initialise the test expression");
      return;
   }

   auto &query = *(extXQuery *)*object;
   const auto &root = query.ParseResult.expression;
   XPathEvaluator evaluator(&query, nullptr, root.get(), &query.ParseResult);

   // Supply a fixed snapshot so the test is independent of the host clock and timezone.

   evaluator.query_date_time = DateTimeComponents{
      .year = 2024, .month = 2, .day = 29, .hour = 23, .minute = 59, .second = 58,
      .has_date = true, .has_time = true, .has_timezone = true, .timezone_offset_minutes = -210
   };
   auto result = evaluator.evaluate_expression(expression_body(root), 0).to_string();
   test_assert(result IS "2024-02-29-03:30|23:59:58-03:30|2024-02-29T23:59:58-03:30|-PT3H30M|"
      "2022-12-31-03:30|08:30:00-03:30|2023-01-01T08:30:00-03:30|true|true",
      "Shared query timestamp and implicit timezone", result.c_str());

   evaluator.initialise_query_context(root.get());
   test_assert(not evaluator.query_date_time, "Reset query timestamp", "A new query retained the previous timestamp");
}

//********************************************************************************************************************
// Host sequences may populate only one of the parallel fields, without any node pointers.

static void test_sequence_cardinality()
{
   const auto &library = XPathFunctionLibrary::instance();
   XPathContext context;
   auto check_singleton = [&](const XPathVal &Value, CSTRING Name) {
      std::vector<XPathVal> args { Value };
      test_assert(library.call_function("count", args, context).NumberValue IS 1 and
         library.call_function("exists", args, context).to_boolean() and
         not library.call_function("empty", args, context).to_boolean(), Name,
         "count(), exists() and empty() should agree on a singleton");
   };

   XMLAttrib attribute { "id", "" };
   XPathVal value(NODES{});
   value.node_set_attributes.push_back(&attribute);
   check_singleton(value, "Attribute-only sequence");

   value.node_set_attributes.clear();
   value.node_set_string_override = "";
   check_singleton(value, "Empty string override");

   value.node_set_string_override.reset();
   value.node_set_composite_values.push_back(std::make_shared<XPathValue>(XPVT::Array));
   check_singleton(value, "Composite-only sequence");
}

//********************************************************************************************************************

static void test_atomic_numbers()
{
   using Type = xml::schema::SchemaType;
   auto round_trip = [](auto Number, Type Family) {
      XPathVal value{double(Number)};
      value.set_schema_type(xml::schema::registry().find_descriptor(Family));
      auto text = value.to_string();
      auto parsed = decltype(Number)(XPathVal::string_to_number(text));
      test_assert((parsed IS Number) and (std::signbit(parsed) IS std::signbit(Number)),
         "Numeric round trip", text.c_str());
   };
   round_trip(std::numeric_limits<double>::denorm_min(), Type::XSDouble);
   round_trip(std::numeric_limits<double>::max(), Type::XSDouble);
   round_trip(std::numeric_limits<float>::denorm_min(), Type::XSFloat);
   round_trip(std::numeric_limits<float>::max(), Type::XSFloat);
   round_trip(-0.0f, Type::XSFloat);
   round_trip(0.0, Type::XSDouble);

   XPathVal value(1.0e6);
   test_assert(value.to_string() IS "1.0E6", "Untyped number", "Expected a double");
   value.is_integer = true;
   test_assert(value.to_string() IS "1000000", "Host integer hint", "Expected integer digits");
   XPathVal single(0.1);
   single.set_schema_type(xml::schema::registry().find_descriptor(Type::XSFloat));
   test_assert((single.NumberValue IS double(0.1f)) and (single.to_string() IS "0.1"),
      "Float storage", "Expected binary32 before formatting");

   extXQuery query;
   XPathVal result;
   bool difference = evaluate_query_text(query, "123456789012345678 - 123456789012345677", result);
   test_assert(difference and result.is_integer and (result.NumberValue IS 1),
      "Adjacent integer difference", "Subtraction should return the integer one");
   bool range = evaluate_query_text(query, "9007199254740992 to 9007199254740993", result);
   test_assert(range and (for_sequence_length(result) IS 2) and
      (atomise_sequence_item(result, 1).to_string() IS "9007199254740993"),
      "Exact range items", "Sequence copies should retain integer digits");
   for (auto statement : { "for $x in 1 return true()", "for $x in 1 return false()" }) {
      bool ok = evaluate_query_text(query, statement, result);
      auto item = atomise_sequence_item(result, 0);
      test_assert(ok and (for_sequence_length(result) IS 1) and (item.Type IS XPVT::Boolean) and
         (atomic_type(item) IS Type::XSBoolean), "Boolean sequence item", statement);
   }
}

//********************************************************************************************************************

static void test_flwor_clauses()
{
   using Node = XQueryNodeType;
   extXQuery query;
   query.Language = XQL::XQ30;
   auto source = "for $x in 1 to 4 count $i where $i gt 1 group by $g := $x mod 2 "
      "let $n := count($x) order by $n count $r return $r";
   bool ok = compile_query_for_test(query, source);
   auto body = expression_body(query.ParseResult.expression);
   constexpr Node expected[] = { Node::FOR_BINDING, Node::COUNT_CLAUSE, Node::WHERE_CLAUSE, Node::GROUP_CLAUSE,
      Node::LET_BINDING, Node::ORDER_CLAUSE, Node::COUNT_CLAUSE, Node::VARIABLE_REFERENCE };
   ok = ok and body and (body->type IS Node::FLWOR_EXPRESSION) and (body->child_count() IS std::size(expected));
   for (size_t i = 0; ok and (i < std::size(expected)); ++i) ok = body->get_child(i)->type IS expected[i];
   test_assert(ok and query.ParseResult.free_variables.empty(), "FLWOR clause order", source);

   source = "for $x in () where $later count $later return $later";
   ok = compile_query_for_test(query, source);
   auto &free = query.ParseResult.free_variables;
   test_assert(ok and (free.size() IS 1) and (free.front().first IS "later"), "Count variable scope", source);

   source = "let $x := 1 return for $y in () group by $x return $y";
   test_assert(not compile_query_for_test(query, source) and query.ErrorMsg.starts_with("XQST0094"),
      "Grouping scope", source);

   XPathVal result;
   source = "for $x in (1, 2) order by (1 to $x) return $x";
   test_assert(not evaluate_query_text(query, source, result) and query.ParseResult.error_msg.starts_with("XPTY0004"),
      "Sort key cardinality", source);

   source = "for $x in 1 to 4 group by $y := $x, $y := $y mod 2 count $x return $x";
   ok = evaluate_query_text(query, source, result);
   test_assert(ok and (for_sequence_length(result) IS 2) and (atomise_sequence_item(result, 1).to_number() IS 2),
      "Grouping after a failed sort", source);
}

//********************************************************************************************************************

static void test_typed_bindings()
{
   extXQuery query;
   query.Language = XQL::XQ30;
   auto source = "some $x as xs:integer in $x, $y as xs:integer in $x satisfies $y eq $x";
   bool ok = compile_query_for_test(query, source);
   auto &free = query.ParseResult.free_variables;
   test_assert(ok and (free.size() IS 1) and (free.front().first IS "x"), "Quantified binding scope", source);

   XPathVal result;
   source = "for $x as xs:integer allowing empty in () return 1";
   test_assert(not evaluate_query_text(query, source, result) and query.ParseResult.error_msg.starts_with("XPTY0004"),
      "Required item on empty input", source);

   source = "for $x as xs:integer? allowing empty at $p in () count $n return ($p, $n)";
   ok = evaluate_query_text(query, source, result);
   test_assert(ok and (for_sequence_length(result) IS 2) and is_single_integer(atomise_sequence_item(result, 0)) and
      (atomise_sequence_item(result, 0).to_number() IS 0) and (atomise_sequence_item(result, 1).to_number() IS 1),
      "Position and count on empty input", source);

   source = "every $x in (1, '2'), $y as xs:integer in $x satisfies true()";
   test_assert(not evaluate_query_text(query, source, result) and query.ParseResult.error_msg.starts_with("XPTY0004"),
      "Later quantified item type", source);

   source = "some $x as xs:integer in (1, '2') satisfies $x eq 1";
   test_assert(evaluate_query_text(query, source, result) and result.to_boolean(), "Quantified early exit", source);

   query.Language = XQL::XP30;
   test_assert(not compile_query_for_test(query, source) and query.ErrorMsg.starts_with("XPST0003"),
      "XPath quantified grammar", source);
}

//********************************************************************************************************************

static void test_extension_expressions()
{
   XPathTokeniser scanner(XQL::XQ30);
   std::string_view source = "(# Q{urn:hint}for (: ' } <x> #)(#xs:if#){()}";
   auto block = scanner.tokenize(source);
   const auto &tokens = block.tokens;
   test_assert((tokens.size() IS 7) and (tokens[0].type IS XPathTokenType::PRAGMA) and
      (tokens[0].text IS "Q{urn:hint}for") and (tokens[0].length IS source.find("(#xs")) and
      (tokens[1].type IS XPathTokenType::PRAGMA) and (tokens[1].text IS "xs:if") and
      (tokens[2].position IS source.find("{()")), "Opaque pragma contents and token positions", source.data());

   extXQuery query;
   query.Language = XQL::XQ30;
   registered_function_test_context context;
   query.RegisteredFunctions["ext:double"] = C_FUNCTION(registered_function_test_callback, &context);
   query.RegisteredFunctions["ext:double"].pin();
   XPathVal result;
   source = "declare namespace ext = 'urn:test'; (#ext:first ext:double(0)#)(#local:second#){ext:double(21)}";
   bool ok = evaluate_query_text(query, source, result);
   test_assert(ok and (context.call_count IS 1) and (result.to_number() IS 42),
      "Single fallback evaluation", source.data());

   source = "if (false()) then (#local:a#)(#missing:b#){0} else 1";
   test_assert(not compile_query_for_test(query, source) and query.ErrorMsg.starts_with("XPST0081"),
      "Static pragma prefix check", source.data());
   source = "try { (#xs:ignored#){(: no fallback :)} } catch * { 1 }";
   test_assert(not compile_query_for_test(query, source) and query.ErrorMsg.starts_with("XQST0079"),
      "Missing pragma fallback is a static error", source.data());
}

//********************************************************************************************************************

static void test_window_clauses()
{
   extXQuery query;
   query.Language = XQL::XQ30;
   auto source = "for $i in 1 where true() for sliding window $w as xs:integer+ in 1 to 3 "
      "start $s at $p when $s ge $i only end $e at $q when $q gt $p count $n return ($w, $n)";
   bool ok = compile_query_for_test(query, source);
   auto body = expression_body(query.ParseResult.expression);
   auto clause = body ? body->get_child(2) : nullptr;
   test_assert(ok and clause and (clause->type IS XQueryNodeType::WINDOW_CLAUSE) and clause->binding_type and
      clause->window and clause->window->sliding and clause->window->only and (clause->child_count() IS 3) and
      query.ParseResult.free_variables.empty(), "Sliding window between clauses", source);

   source = "for tumbling window $w in $s start $s when $e end $e when $w return ($s, $e, $w)";
   ok = compile_query_for_test(query, source);
   auto &free = query.ParseResult.free_variables;
   test_assert(ok and (free.size() IS 3) and (free[0].first IS "s") and (free[1].first IS "e") and
      (free[2].first IS "w"), "Window binding scope", source);

   source = "declare namespace a='urn:w'; declare namespace b='urn:w'; "
      "for tumbling window $a:w in () start at $b:w when true() return 1";
   test_assert(not compile_query_for_test(query, source) and query.ErrorMsg.starts_with("XQST0103"),
      "Duplicate expanded window name", source);

   XPathVal result;
   source = "for tumbling window $w as xs:integer in 1 to 2 start at $i when $i eq 1 "
      "return try { $w } catch * { 0 }";
   test_assert(not evaluate_query_text(query, source, result) and query.ParseResult.error_msg.starts_with("XPTY0004"),
      "Window cardinality before return", source);

   source = "try { for sliding window $w in 1 start when true() end when error() return 1 } catch * { 42 }";
   ok = evaluate_query_text(query, source, result);
   test_assert(ok and query.ParseResult.error_msg.empty() and (result.to_number() IS 42),
      "Recover from failed window condition", source);
}

//********************************************************************************************************************

static void test_try_catch()
{
   extXQuery query;
   query.Language = XQL::XQ30;
   auto source = "try { $err:code } catch * { $err:code }, $err:code";
   bool ok = compile_query_for_test(query, source);
   auto &free = query.ParseResult.free_variables;
   test_assert(ok and (free.size() IS 2) and (free.front().first IS "err:code") and
      (free.back().first IS "err:code"), "Catch variable scope", source);

   XPathVal result;
   source = "try { 1 } catch * { count() }";
   test_assert(not evaluate_query_text(query, source, result) and query.ParseResult.error_msg.starts_with("XPST0017"),
      "Check skipped handler signatures", source);

   source = "try { 1 div 0 } catch * { error() } catch * { 2 }";
   test_assert(not evaluate_query_text(query, source, result) and
      (query.ParseResult.error_msg.find("FOER0000") != std::string::npos), "Handler failure escapes", source);

   source = "try { (1, 2, 1 div 0) } catch err:FOAR0001 { 7 }";
   ok = evaluate_query_text(query, source, result);
   test_assert(ok and query.ParseResult.error_msg.empty() and (for_sequence_length(result) IS 1) and
      (result.to_number() IS 7), "Discard partial results and caught diagnostics", source);

   source = "try { try { error() } catch err:FOAR0001 { 1 } } catch * { $err:code }";
   ok = evaluate_query_text(query, source, result);
   test_assert(ok and (result.get_schema_type() IS xml::schema::SchemaType::XSQName) and
      (parse_qname(result.to_string(), true).local IS "FOER0000"), "Unmatched error propagation", source);

   source = "declare variable $x := try { 1 div 0 } catch err:OTHER { 0 }; try { $x } catch * { 1 }";
   test_assert(not evaluate_query_text(query, source, result) and query.ParseResult.error_msg.starts_with("FOAR0001"),
      "A lazy global retains its own handlers", source);

   for (auto invalid : { "try { 1 }", "try {} catch * { 1 }", "try { 1 } catch * | { 2 }",
         "try { 1 } catch * ($x) { 2 }", "try { 1 } catch * {}" }) {
      test_assert(not compile_query_for_test(query, invalid) and query.ErrorMsg.starts_with("XPST0003"),
         "Malformed try/catch", invalid);
   }

   source = "try { 1 } catch * { 'x' cast as xs:missing }";
   test_assert(not compile_query_for_test(query, source) and query.ErrorMsg.starts_with("XPST0051"),
      "Check skipped cast targets", source);

   source = "try { 1 } catch * { 1 instance of (xs:missing) }";
   test_assert(not compile_query_for_test(query, source) and query.ErrorMsg.starts_with("XPST0051"),
      "Check parenthesised types in skipped handlers", source);

   source = "try { 1 } catch * { 1 instance of function(xs:missing) as xs:integer }";
   test_assert(not compile_query_for_test(query, source) and query.ErrorMsg.starts_with("XPST0051"),
      "Check nested function parameter types in skipped handlers", source);

   source = "try { error() } catch * { 1 instance of ((xs:integer))? }";
   test_assert(evaluate_query_text(query, source, result) and result.to_boolean(),
      "Resolve parenthesised item types before applying cardinality", source);

   source = "try { 1 } catch missing:* { 2 }";
   test_assert(not compile_query_for_test(query, source) and query.ErrorMsg.starts_with("XPST0081"),
      "Unbound catch prefix", source);

   source = "try { 1 } catch * { 2 }";
   for (auto language : { XQL::XP20, XQL::XP30, XQL::XQ10 }) {
      query.Language = language;
      test_assert(not compile_query_for_test(query, source) and query.ErrorMsg.starts_with("XPST0003"),
         "Try/catch requires XQuery 3.0", source);
   }
}

//********************************************************************************************************************

static void test_range_length()
{
   constexpr auto minimum = std::numeric_limits<int64_t>::min();
   constexpr auto maximum = std::numeric_limits<int64_t>::max();
   uint64_t length = 0;
   test_assert(not compute_range_length_s64(minimum, maximum, length), "Full range", "Length must overflow");
   test_assert(compute_range_length_s64(minimum, maximum - 1, length) and
      (length IS std::numeric_limits<uint64_t>::max()), "Wide range", "Expected UINT64_MAX items");
   test_assert(compute_range_length_s64(2, -1, length) and (length IS 0), "Descending range", "Expected no items");
}

//********************************************************************************************************************

static void run_unit_tests(std::string_view Options, int &Passed, int &Total)
{
   kt::Log log("XQueryTests");

   test_count = 0;
   pass_count = 0;

   if (Options IS "resolve_variable") {
      test_resolve_variable_callback();
   }
   else if (Options IS "registered_function") {
      test_registered_function_qname_normalisation();
   }
   else {
      test_query_languages();
      test_tokeniser_prolog_keywords();
      test_tokeniser_map_array_lookup();
      test_parser_operator_cache_population();
      test_general_path_steps();
      test_string_concatenation();
      test_simple_map();
      test_parser_map_array_lookup_nodes();
      test_prolog_api();
      test_query_date_time();
      test_sequence_cardinality();
      test_atomic_numbers();
      test_flwor_clauses();
      test_typed_bindings();
      test_extension_expressions();
      test_window_clauses();
      test_try_catch();
      test_range_length();
      test_registered_documents();
      test_prolog_in_xpath();
      test_resolve_variable_callback();
      test_registered_function_qname_normalisation();
   }

   Passed = pass_count;
   Total = test_count;
   log.msg("Test Summary: %d of %d tests passed.", Passed, Total);
}
