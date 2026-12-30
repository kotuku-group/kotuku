
#include "../eval/eval_detail.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <span>
#include <kotuku/strings.hpp>
#include <utility>
#include "../../link/unicode.h"
#include "../../xml/unescape.h"
#include "../../xml/uri_utils.h"
#include "../../xml/schema/schema_types.h"

[[nodiscard]] std::optional<BinaryOperationKind> lookup_binary_operator_kind(std::string_view Text)
{
   struct BinaryOperatorMapping {
      std::string_view token;
      BinaryOperationKind kind;
   };

   static constexpr std::array<BinaryOperatorMapping, 30> mappings = {{
      {"and", BinaryOperationKind::AND},
      {"or", BinaryOperationKind::OR},
      {"|", BinaryOperationKind::UNION},
      {"||", BinaryOperationKind::CONCAT},
      {"!", BinaryOperationKind::SIMPLE_MAP},
      {"intersect", BinaryOperationKind::INTERSECT},
      {"except", BinaryOperationKind::EXCEPT},
      {",", BinaryOperationKind::COMMA},
      {"=", BinaryOperationKind::GENERAL_EQ},
      {"!=", BinaryOperationKind::GENERAL_NE},
      {"<", BinaryOperationKind::GENERAL_LT},
      {"<=", BinaryOperationKind::GENERAL_LE},
      {">", BinaryOperationKind::GENERAL_GT},
      {">=", BinaryOperationKind::GENERAL_GE},
      {"eq", BinaryOperationKind::VALUE_EQ},
      {"ne", BinaryOperationKind::VALUE_NE},
      {"lt", BinaryOperationKind::VALUE_LT},
      {"le", BinaryOperationKind::VALUE_LE},
      {"gt", BinaryOperationKind::VALUE_GT},
      {"ge", BinaryOperationKind::VALUE_GE},
      {"is", BinaryOperationKind::NODE_IS},
      {"<<", BinaryOperationKind::NODE_BEFORE},
      {">>", BinaryOperationKind::NODE_AFTER},
      {"+", BinaryOperationKind::ADD},
      {"-", BinaryOperationKind::SUB},
      {"*", BinaryOperationKind::MUL},
      {"div", BinaryOperationKind::DIV},
      {"idiv", BinaryOperationKind::IDIV},
      {"mod", BinaryOperationKind::MOD},
      {"to", BinaryOperationKind::RANGE}
   }};

   for (const auto &entry : mappings) {
      if (entry.token IS Text) return entry.kind;
   }
   return std::nullopt;
}

[[nodiscard]] std::optional<UnaryOperationKind> lookup_unary_operator_kind(std::string_view Text)
{
   struct UnaryOperatorMapping {
      std::string_view token;
      UnaryOperationKind kind;
   };

   static constexpr std::array<UnaryOperatorMapping, 3> mappings = {{
      {"+", UnaryOperationKind::PLUS},
      {"-", UnaryOperationKind::NEGATE},
      {"not", UnaryOperationKind::LOGICAL_NOT}
   }};

   for (const auto &entry : mappings) {
      if (entry.token IS Text) return entry.kind;
   }
   return std::nullopt;
}

// Helper to compute feature flags from the parsed prolog and AST

XQF CompiledXQuery::feature_flags() const
{
   XQF flags = XQF::NIL;

   for (auto p = prolog.get(); p; p = p->parent_prolog.get()) {
      bool has_any_prolog_decl = false;
      if (not p->declared_namespaces.empty()) has_any_prolog_decl = true;
      if (not p->variables.empty()) has_any_prolog_decl = true;
      if (not p->functions.empty()) has_any_prolog_decl = true;
      if (not p->module_imports.empty()) { has_any_prolog_decl = true; flags |= XQF::MODULE_IMPORTS; }
      if (p->module_namespace_uri.has_value() or p->module_namespace_prefix.has_value()) has_any_prolog_decl = true;
      if (p->static_base_uri_declared or (not p->static_base_uri.empty())) { has_any_prolog_decl = true; flags |= XQF::BASE_URI_DECLARED; }
      if (p->default_collation_declared or (not p->default_collation.empty())) { has_any_prolog_decl = true; flags |= XQF::DEFAULT_COLLATION_DECLARED; }
      if (p->default_function_namespace.has_value() or p->default_function_namespace_uri.has_value()) { has_any_prolog_decl = true; flags |= XQF::DEFAULT_FUNCTION_NS; }
      if (p->default_element_namespace.has_value() or p->default_element_namespace_uri.has_value()) { has_any_prolog_decl = true; flags |= XQF::DEFAULT_ELEMENT_NS; }
      if (p->boundary_space_declared and (p->boundary_space IS XQueryProlog::BoundarySpace::Preserve)) flags |= XQF::BOUNDARY_PRESERVE;
      if (p->construction_declared and (p->construction_mode IS XQueryProlog::ConstructionMode::Preserve)) flags |= XQF::CONSTRUCTION_PRESERVE;
      if (p->ordering_declared and (p->ordering_mode IS XQueryProlog::OrderingMode::Unordered)) flags |= XQF::ORDERING_UNORDERED;

      if (has_any_prolog_decl) flags |= XQF::HAS_PROLOG;
      if ((p IS prolog.get()) and p->is_library_module) flags |= XQF::LIBRARY_MODULE;
   }

   if (expression) {
      // Mark simple XPath location paths
      if (expression->type IS XQueryNodeType::LOCATION_PATH) flags |= XQF::XPATH;

      // AST-derived flags
      auto scan_ast = [&](auto &&self, const XPathNode *node) -> void {
         if (not node) return;
         if (node->type IS XQueryNodeType::WILDCARD) flags |= XQF::HAS_WILDCARD_TESTS;
         for (const auto &child : node->children) self(self, child.get());
      };

      scan_ast(scan_ast, expression.get());
   }

   return flags;
};

//********************************************************************************************************************
// Resolve each prefix where its name occurs. A constructor can rebind the prefix of an outer variable.

struct VariableName {
   std::string_view spelling;
   std::optional<std::string_view> uri;

   std::string_view local() const {
      if (auto name = split_expanded_name(spelling)) return name->lexical;
      return spelling.substr(spelling.find(':') + 1);
   }

   bool matches(const VariableName &Other) const {
      if (not uri or not Other.uri) return (uri IS Other.uri) and (spelling IS Other.spelling);
      return (*uri IS *Other.uri) and (local() IS Other.local());
   }
};

static VariableName variable_name(const XQueryProlog &Prolog, std::string_view Name,
   std::span<const XPathConstructorAttribute *const> Namespaces = {})
{
   if (auto expanded = split_expanded_name(Name)) return { Name, expanded->uri };
   auto colon = Name.find(':');
   if (colon IS Name.npos) return { Name, std::string_view{} };
   auto prefix = Name.substr(0, colon);
   for (auto it = Namespaces.rbegin(); it != Namespaces.rend(); ++it) {
      if ((*it)->name IS prefix) return { Name, (*it)->namespace_uri };
   }
   if (auto uri = Prolog.find_namespace_uri(prefix)) return { Name, *uri };
   return { Name, predefined_namespace_uri(prefix) };
}

static bool same_variable_name(const XQueryProlog &Prolog, std::string_view Left, std::string_view Right)
{
   return variable_name(Prolog, Left).matches(variable_name(Prolog, Right));
}

//********************************************************************************************************************
// An alias in a nearer scope takes precedence over the same spelling in an outer scope.

static const XQueryVariable * find_variable_declaration(const XQueryProlog &Prolog, const VariableName &Name)
{
   if (Name.spelling.find(':') IS Name.spelling.npos) return Prolog.find_variable(Name.spelling);

   for (auto owner = &Prolog; owner; owner = owner->parent_prolog.get()) {
      auto exact = owner->variables.find(Name.spelling);
      if ((exact != owner->variables.end()) and Name.matches(variable_name(*owner, exact->first))) {
         return &exact->second;
      }
      if (not Name.uri) continue;
      for (const auto &[key, candidate] : owner->variables) {
         if (Name.matches(variable_name(*owner, key))) return &candidate;
      }
   }
   return nullptr;
}

//********************************************************************************************************************
// Resolve references to the nearest lexical declaration. Keep the spelling used by the binding for runtime
// lookup, even when the reference used another prefix for the same namespace. SetKey and ResolveVariable can
// supply names after compilation, so record unresolved references for checking before evaluation.

void XPathParser::collect_variable_references(CompiledXQuery &Query, XPathNode *Expression,
   const XQueryProlog *Base, bool ResultExpression)
{
   using Node = XQueryNodeType;
   std::vector<VariableName> scope;
   std::vector<const XPathConstructorAttribute *> namespaces;
   auto clause = Node::EXPRESSION;
   bool inside_try = false;
   const XQueryVariable *initialising = nullptr;
   const auto &prolog = *Query.prolog;
   auto declarations = &prolog;

   auto bind = [&](std::string_view Name) {
      scope.push_back(variable_name(*declarations, Name, namespaces));
   };

   auto resolve = [&](std::string &Name, bool Shared) {
      auto reference = variable_name(*declarations, Name, namespaces);
      auto matches = [&](const auto &Var) { return Var.matches(reference); };
      auto binding = std::find_if(scope.rbegin(), scope.rend(), matches);
      if (binding != scope.rend()) {
         if (not Shared and (Name != binding->spelling)) Name.assign(binding->spelling);
         return;
      }

      auto variable = find_variable_declaration(*declarations, reference);
      if (variable and not Shared and (Name != variable->qname)) Name = variable->qname;
      if (not variable or (variable IS initialising)) Query.free_variables.emplace_back(Name, clause);
   };

   auto visit = [&](auto &Self, XPathNode *Current, bool Shared) -> void {
      if (not Current) return;
      if (Current->type IS Node::VARIABLE_REFERENCE) {
         resolve(Current->value, Shared);
         return;
      }

      bool enclosing_try = inside_try;
      if (Current->type IS Node::TRY_CATCH_EXPRESSION) {
         inside_try = true;
         if (not Shared and (Query.language IS XQL::AUTO)) Query.language = XQL::XQ30;
      }
      if (inside_try and (Current->type IS Node::FUNCTION_CALL) and not Current->inline_function) {
         Query.try_calls.push_back(Current);
      }

      const size_t outer = scope.size();
      const size_t outer_namespaces = namespaces.size();
      auto previous = clause;
      if ((Current->type IS Node::GROUP_KEY) or (Current->type IS Node::PREDICATE)) clause = Current->type;
      if (Current->type IS Node::CATCH_CLAUSE) {
         for (auto name : glErrorVariables) scope.push_back({ name, glErrorNamespace });
      }
      if (auto info = Current->get_typeswitch_case_info(); info and not info->variable_name.empty()) {
         bind(info->variable_name);
      }

      if (auto &function = Current->inline_function) {
         for (const auto &name : function->parameter_names) bind(name);
         Self(Self, function->body.get(), Shared);
         scope.resize(outer);
      }
      Self(Self, Current->get_name_expression(), Shared);
      if (auto info = Current->get_constructor_info()) {
         for (const auto &attribute : info->attributes) {
            if (attribute.prefix IS "xmlns") namespaces.push_back(&attribute);
         }
         for (const auto &attribute : info->attributes) {
            for (const auto &part : attribute.expression_parts) Self(Self, part.get(), Shared);
         }
      }
      for (const auto &entry : Current->map_constructor_entries) {
         Self(Self, entry.key_expression.get(), Shared);
         Self(Self, entry.value_expression.get(), Shared);
      }
      for (const auto &member : Current->array_constructor_members) Self(Self, member.get(), Shared);
      for (const auto &lookup : Current->lookup_specifiers) Self(Self, lookup.expression.get(), Shared);

      // Rebinding a tuple variable through a namespace alias must replace the same runtime slot.
      auto bind_tuple = [&](std::string &Name, bool RequireExisting = false) {
         auto reference = variable_name(*declarations, Name, namespaces);
         for (size_t i = scope.size(); i > outer; --i) {
            auto &binding = scope[i - 1];
            if (not binding.matches(reference)) continue;
            if (not Shared and (Name != binding.spelling)) Name.assign(binding.spelling);
            return;
         }
         if (RequireExisting) {
            report_error("XQST0094: Grouping variable $" + Name + " is absent from the input tuple");
         }
         else bind(Name);
      };

      // A binding only becomes visible after its own source, and ends with the enclosing expression.
      for (const auto &child : Current->children) {
         if (not child) continue;
         if (auto &window = child->window) {
            // Check the original names before bind_tuple normalises aliases of an earlier tuple variable.
            std::vector<VariableName> names;
            auto check_name = [&](const std::string &Name) {
               if (Name.empty()) return;
               auto name = variable_name(*declarations, Name, namespaces);
               if (not name.uri or Name.starts_with("xmlns:") or
                   (name.uri->empty() and (Name.find(':') != Name.npos))) {
                  report_error("XPST0081: Unbound namespace in window variable $" + Name);
                  return;
               }
               for (const auto &existing : names) {
                  if (existing.matches(name)) {
                     report_error("XQST0103: Duplicate window variable $" + Name);
                     return;
                  }
               }
               names.push_back(name);
            };
            check_name(child->value);
            for (auto vars : { &window->start, &window->end }) {
               for (auto name : { &vars->current, &vars->position, &vars->previous, &vars->next }) check_name(*name);
            }

            Self(Self, child->get_child(0), Shared);
            auto condition = [&](XPathWindowClause::Variables &Vars, XPathNode *Test) {
               for (auto name : { &Vars.current, &Vars.position, &Vars.previous, &Vars.next }) {
                  if (not name->empty()) bind_tuple(*name);
               }
               Self(Self, Test, Shared);
            };
            condition(window->start, child->get_child(1));
            condition(window->end, child->get_child(2));
            bind_tuple(child->value);
            continue;
         }
         if (child->type IS Node::GROUP_CLAUSE) {
            for (const auto &key : child->children) {
               Self(Self, key.get(), Shared);
               bind_tuple(key->value, not key->get_child(0));
            }
            continue;
         }
         Self(Self, child.get(), Shared);
         switch (child->type) {
            case Node::FOR_BINDING:
            case Node::LET_BINDING:
            case Node::QUANTIFIED_BINDING:
            case Node::COUNT_CLAUSE:
               bind_tuple(child->value);
               if (not child->positional_variable.empty()) bind_tuple(child->positional_variable);
               break;
            default: break;
         }
      }
      scope.resize(outer);
      namespaces.resize(outer_namespaces);
      inside_try = enclosing_try;
      clause = previous;
   };

   // The statement already collected references from the prolog. Only the helper body can see $result.
   if (ResultExpression) bind("result");
   visit(visit, Expression, false);
   if (ResultExpression) return;
   for (auto owner = &prolog; owner; owner = owner->parent_prolog.get()) {
      declarations = owner;
      bool shared = (owner IS Base) or (owner != &prolog);
      for (const auto &[key, function] : owner->functions) {
         scope.clear();
         for (const auto &name : function.parameter_names) bind(name);
         visit(visit, function.body.get(), shared);
      }
      scope.clear();
      if (owner->context_item) visit(visit, owner->context_item->initializer.get(), shared);
      for (const auto &[name, variable] : owner->variables) {
         initialising = &variable;
         visit(visit, variable.initializer.get(), shared);
         initialising = nullptr;
      }
   }

   // A try expression can appear after any of the declarations. Apply the detected mode to this module only.
   if ((language IS XQL::AUTO) and (Query.language IS XQL::XQ30) and (&prolog != Base)) {
      for (auto &[key, function] : Query.prolog->functions) function.language = Query.language;
      for (auto &[name, variable] : Query.prolog->variables) variable.language = Query.language;
      if (Query.prolog->context_item) Query.prolog->context_item->language = Query.language;
   }
}

//********************************************************************************************************************
// Apply the same keyword rules to full queries and expressions embedded in attribute templates.

void XPathParser::prepare_tokens(TokenBlock TokenList)
{
   token_storage = std::move(TokenList.storage);
   if (!token_storage) token_storage = std::make_shared<TokenBuffer>();

   // A direct constructor identifies XQuery even when a string literal precedes it in the expression.
   language = TokenList.language;
   xml_edition = TokenList.xml_edition;
   xquery_literals = (language IS XQL::XQ30) or (language IS XQL::XQ10);
   tokens = std::move(TokenList.tokens);
   for (auto &token : tokens) {
      switch (token.type) {
         case XPathTokenType::TAG_OPEN:
         case XPathTokenType::DIRECT_COMMENT:
         case XPathTokenType::DIRECT_PI:
            if (language IS XQL::AUTO) xquery_literals = true;
            break;
         case XPathTokenType::FUNCTION:
         case XPathTokenType::VARIABLE:
         case XPathTokenType::NAMESPACE:
         case XPathTokenType::EXTERNAL:
         case XPathTokenType::BOUNDARY_SPACE:
         case XPathTokenType::BASE_URI:
            token.type = XPathTokenType::IDENTIFIER;
            break;
         default:
            break;
      }
   }
   current_token = 0;
   errors.clear();
}

//********************************************************************************************************************
// Parses a list of XPath tokens and returns a CompiledXQuery object containing:
//   - expression: the root node of the parse tree (AST) if parsing succeeds, or nullptr if parsing fails
//   - prolog: the parsed XQuery prolog
//   - (optional) module cache and other metadata
// Errors can be inspected via the error list.

CompiledXQuery XPathParser::parse(TokenBlock TokenList, const std::shared_ptr<XQueryProlog> &BaseProlog,
   bool ResultExpression)
{
   CompiledXQuery result;
   prepare_tokens(std::move(TokenList));

   if (check_keyword("xquery") and (current_token + 1 < tokens.size())) {
      auto next = tokens[current_token + 1].text;
      if (((next IS "version") or (next IS "encoding")) and not parse_version_decl()) return result;
   }
   result.language = language;
   bool module_declaration = false;
   if (check_keyword("module")) {
      size_t lookahead = current_token + 1U;
      bool is_module_decl = false;

      if (lookahead < tokens.size()) {
         const auto &next = tokens[lookahead];
         std::string_view keyword = keyword_from_token_type(next.type);
         if (keyword IS "namespace") is_module_decl = true;
         else if ((next.type IS XPathTokenType::IDENTIFIER) and (next.text IS "namespace")) is_module_decl = true;
      }

      module_declaration = is_module_decl;
   }

   if (is_xpath(language) and module_declaration) {
      report_error("XPST0003: XPath does not allow module declarations");
      return result;
   }
   const bool local_prolog = not is_xpath(language) and (module_declaration or
      check(XPathTokenType::SEMICOLON) or check_keyword("declare") or check_keyword("import"));
   // A result expression shares the statement's declarations even when the statement is a library.
   if (BaseProlog and not local_prolog and (ResultExpression or not BaseProlog->is_library_module)) {
      result.prolog = BaseProlog;
   }
   else {
      result.prolog = std::make_shared<XQueryProlog>();
      result.prolog->parent_prolog = BaseProlog;
   }
   active_prolog = result.prolog;

   if (module_declaration) {
      if (language IS XQL::AUTO) xquery_literals = true;
      advance();
      if (not parse_module_decl(*result.prolog)) return result;
   }

   if (local_prolog) parse_prolog(*result.prolog);
   if (has_errors()) return result;

   if (module_declaration) {
      if (not result.prolog->validate_library_exports()) {
         report_error("XQST0048: Library module exports must use the declared namespace");
      }

      while ((language IS XQL::AUTO) and match(XPathTokenType::SEMICOLON)) {}

      if (not is_at_end()) {
         XPathToken token = peek();
         std::string token_text(token.text);
         if (token_text.empty()) token_text = "<unexpected>";
         report_error("XPST0003: Library module must not contain a query body (unexpected token '" + token_text + "')");
      }

      // A library has declarations to resolve even though it has no query body.
      if (not has_errors()) collect_variable_references(result, nullptr, BaseProlog.get(), false);
      return result;
   }

   auto expression = parse_expr();
   active_prolog = nullptr;

   if (not is_at_end()) {
      XPathToken token = peek();
      std::string token_text(token.text);
      if (token_text.empty()) token_text = "<unexpected>";
      report_error("XPST0003: Unexpected token '" + token_text + "' in XPath expression");
      result.expression.reset();
      return result;
   }
   if (has_errors() or not expression) {
      if (not has_errors()) report_error("XPST0003: Expected a query body");
      return result;
   }

   collect_variable_references(result, expression.get(), BaseProlog.get(), ResultExpression);
   if (has_errors()) return result;
   if (expression->type IS XQueryNodeType::LOCATION_PATH) {
      result.expression = std::move(expression);
      return result;
   }

   auto root = std::make_unique<XPathNode>(XQueryNodeType::EXPRESSION);
   root->add_child(std::move(expression));
   result.expression = std::move(root);
   return result;
}

//********************************************************************************************************************
// A colon can also separate a map key from its value. Only consume it as part of a contiguous QName.

bool XPathParser::has_qname_suffix(size_t Index, bool AllowWildcard) const
{
   if ((Index + 2 >= tokens.size()) or (tokens[Index + 1].type != XPathTokenType::COLON)) return false;
   const auto &prefix = tokens[Index];
   const auto &colon = tokens[Index + 1];
   const auto &local = tokens[Index + 2];
   if ((prefix.position + prefix.length != colon.position) or (colon.position + colon.length != local.position)) {
      return false;
   }
   return is_identifier_token(local) or (AllowWildcard and (local.type IS XPathTokenType::WILDCARD));
}

//********************************************************************************************************************

bool XPathParser::is_function_call_ahead(size_t Index) const
{
   if (Index >= tokens.size()) return false;

   const auto &first = tokens[Index];
   if (not is_identifier_token(first)) return false;

   size_t lookahead = Index + (has_qname_suffix(Index) ? 3 : 1);
   if (lookahead >= tokens.size()) return false;
   return tokens[lookahead].type IS XPathTokenType::LPAREN;
}

//********************************************************************************************************************

extern std::string_view keyword_from_token_type(XPathTokenType Type)
{
   switch (Type) {
      case XPathTokenType::AND:               return "and";
      case XPathTokenType::OR:                return "or";
      case XPathTokenType::NOT:               return "not";
      case XPathTokenType::DIVIDE:            return "div";
      case XPathTokenType::INTEGER_DIVIDE:    return "idiv";
      case XPathTokenType::MODULO:            return "mod";
      case XPathTokenType::NODE_IS:           return "is";
      case XPathTokenType::EQ:                return "eq";
      case XPathTokenType::NE:                return "ne";
      case XPathTokenType::LT:                return "lt";
      case XPathTokenType::LE:                return "le";
      case XPathTokenType::GT:                return "gt";
      case XPathTokenType::GE:                return "ge";
      case XPathTokenType::IF:                return "if";
      case XPathTokenType::THEN:              return "then";
      case XPathTokenType::ELSE:              return "else";
      case XPathTokenType::FOR:               return "for";
      case XPathTokenType::LET:               return "let";
      case XPathTokenType::IN:                return "in";
      case XPathTokenType::RETURN:            return "return";
      case XPathTokenType::WHERE:             return "where";
      case XPathTokenType::GROUP:             return "group";
      case XPathTokenType::BY:                return "by";
      case XPathTokenType::ORDER:             return "order";
      case XPathTokenType::STABLE:            return "stable";
      case XPathTokenType::ASCENDING:         return "ascending";
      case XPathTokenType::DESCENDING:        return "descending";
      case XPathTokenType::EMPTY:             return "empty";
      case XPathTokenType::DEFAULT:           return "default";
      case XPathTokenType::TYPESWITCH:        return "typeswitch";
      case XPathTokenType::CASE:              return "case";
      case XPathTokenType::DECLARE:           return "declare";
      case XPathTokenType::FUNCTION:          return "function";
      case XPathTokenType::VARIABLE:          return "variable";
      case XPathTokenType::NAMESPACE:         return "namespace";
      case XPathTokenType::EXTERNAL:          return "external";
      case XPathTokenType::BOUNDARY_SPACE:    return "boundary-space";
      case XPathTokenType::BASE_URI:          return "base-uri";
      case XPathTokenType::GREATEST:          return "greatest";
      case XPathTokenType::LEAST:             return "least";
      case XPathTokenType::COLLATION:         return "collation";
      case XPathTokenType::CONSTRUCTION:      return "construction";
      case XPathTokenType::ORDERING:          return "ordering";
      case XPathTokenType::COPY_NAMESPACES:   return "copy-namespaces";
      case XPathTokenType::DECIMAL_FORMAT:    return "decimal-format";
      case XPathTokenType::OPTION:            return "option";
      case XPathTokenType::IMPORT:            return "import";
      case XPathTokenType::MODULE:            return "module";
      case XPathTokenType::SCHEMA:            return "schema";
      case XPathTokenType::COUNT:             return "count";
      case XPathTokenType::SOME:              return "some";
      case XPathTokenType::EVERY:             return "every";
      case XPathTokenType::SATISFIES:         return "satisfies";
      case XPathTokenType::CAST:              return "cast";
      case XPathTokenType::CASTABLE:          return "castable";
      case XPathTokenType::TREAT:             return "treat";
      case XPathTokenType::AS:                return "as";
      case XPathTokenType::INSTANCE:          return "instance";
      case XPathTokenType::OF:                return "of";
      case XPathTokenType::TO:                return "to";
      default:
         break;
   }

   return std::string_view();
}

//********************************************************************************************************************
// A contextual keyword can arrive as an identifier or a dedicated token.

bool XPathParser::check_keyword(std::string_view Keyword) const
{
   const auto &token = peek();
   if (token.type IS XPathTokenType::IDENTIFIER) return token.text IS Keyword;
   return keyword_from_token_type(token.type) IS Keyword;
}

bool XPathParser::match_keyword(std::string_view Keyword)
{
   if (not check_keyword(Keyword)) return false;
   advance();
   return true;
}

//********************************************************************************************************************
// After decoding fails, distinguish an illegal XML codepoint from malformed reference syntax.

static bool has_invalid_character_reference(std::string_view Text)
{
   for (auto start = Text.find("&#"); start != Text.npos; start = Text.find("&#")) {
      Text.remove_prefix(start);
      auto end = Text.find(';');
      if (end IS Text.npos) break;
      auto reference = Text.substr(0, end + 1);
      Text.remove_prefix(end + 1);

      bool hex = reference.starts_with("&#x");
      auto digits = reference.substr(hex ? 3 : 2);
      digits.remove_suffix(1);
      auto alphabet = hex ? "0123456789abcdefABCDEF" : "0123456789";
      if (digits.empty() or (digits.find_first_not_of(alphabet) != digits.npos)) continue;

      char buffer[6];
      size_t length;
      if (not decode_numeric_reference(reference, buffer, length, XMF::WELL_FORMED)) return true;
   }
   return false;
}

//********************************************************************************************************************
// Only decode references when the query establishes XQuery syntax. Standalone XPath strings retain '&'.

std::optional<std::string> XPathParser::parse_string_literal_value()
{
   if (not check(XPathTokenType::STRING)) {
      report_error("XPST0003: Expected string literal");
      return std::nullopt;
   }

   std::string value(peek().text);
   advance();
   if (xquery_literals and (value.find('&') != value.npos) and
       (decode_references(XMF::WELL_FORMED, value, value) != ERR::Okay)) {
      if (has_invalid_character_reference(value)) report_error("XQST0090: Invalid XML character reference");
      else report_error("XPST0003: Malformed reference in string literal");
      return std::nullopt;
   }
   return value;
}

//********************************************************************************************************************

std::optional<std::string> XPathParser::parse_ncname()
{
   if (not is_identifier_token(peek())) {
      report_error("XPST0003: Expected name");
      return std::nullopt;
   }

   std::string name(peek().text);
   advance();
   return name;
}

//********************************************************************************************************************
// Decode character references before collapsing whitespace in the namespace part of an EQName.

static std::optional<std::string> braced_uri(std::string_view Text)
{
   std::string uri;
   if (decode_references(XMF::WELL_FORMED, Text, uri) != ERR::Okay) return std::nullopt;
   size_t length = 0;
   bool space = false;
   for (char ch : uri) {
      if (is_space_character(ch)) space = length != 0;
      else {
         if (space) uri[length++] = ' ';
         uri[length++] = ch;
         space = false;
      }
   }
   uri.resize(length);
   return uri;
}

//********************************************************************************************************************
// Whitespace and comments can separate tokens, but a QName or wildcard name test is a single lexical unit.

std::optional<std::string> XPathParser::parse_qname_string(bool AllowWildcard)
{
   const auto &first = peek();
   bool wildcard = AllowWildcard and check(XPathTokenType::WILDCARD);
   if (not wildcard and not is_identifier_token(first)) {
      report_error("XPST0003: Expected QName");
      return std::nullopt;
   }

   std::string name(first.text);
   if (current_token and (previous().type IS XPathTokenType::DOLLAR)) {
      if (auto expanded = split_expanded_name(first.text)) {
         auto uri = braced_uri(expanded->uri);
         if (not uri) {
            report_error("XPST0003: Invalid reference in variable URI");
            return std::nullopt;
         }
         if (*uri IS "http://www.w3.org/2000/xmlns/") {
            report_error("XQST0070: Reserved namespace in variable name");
            return std::nullopt;
         }
         if (uri->empty()) name = expanded->lexical;
         else name = std::format("Q{{{}}}{}", *uri, expanded->lexical);
      }
   }
   if (has_qname_suffix(current_token, AllowWildcard and not wildcard)) {
      current_token += 2;
      name.append(":");
      name.append(peek().text);
   }
   advance();
   return name;
}

//********************************************************************************************************************
// Resolve type names in the declaring prolog, including inherited and predefined namespaces.

std::optional<std::string> XPathParser::type_namespace_uri(std::string_view Name)
{
   auto colon = Name.find(':');
   if (colon IS Name.npos) {
      for (auto scope = active_prolog.get(); scope; scope = scope->parent_prolog.get()) {
         if (scope->default_element_namespace_uri) return scope->default_element_namespace_uri;
      }
      return std::string();
   }
   auto prefix = Name.substr(0, colon);
   if (auto uri = active_prolog->find_namespace_uri(prefix)) return *uri;
   if (auto uri = resolve_namespace_uri(XPathContext{}, prefix)) return uri;
   report_error(std::format("XPST0081: Unknown namespace prefix '{}' in '{}'.", prefix, Name));
   return std::nullopt;
}

//********************************************************************************************************************
// Resolve declarations and the types in potentially skipped handlers in their original namespace scope.

std::optional<std::string> XPathParser::resolve_atomic_type(std::string_view Name)
{
   auto uri = type_namespace_uri(Name);
   if (not uri) return std::nullopt;
   auto local = Name.substr(Name.find(':') + 1);
   auto type = xml::schema::registry().find_descriptor(*uri, local);
   if (not type or not type->is_derived_from(xml::schema::SchemaType::XSAnyAtomicType)) {
      report_error(std::format("XPST0051: Unknown atomic type '{}'.", Name));
      return std::nullopt;
   }
   return type->type_name;
}

//********************************************************************************************************************
// Unprefixed node tests use the child axis even when they look like a function call.

static bool is_simple_node_test(std::string_view Name)
{
   return (Name IS "node") or (Name IS "text") or (Name IS "comment") or
      (Name IS "processing-instruction") or (Name IS "namespace-node");
}

//********************************************************************************************************************

static bool is_named_kind_test(std::string_view Name)
{
   return (Name IS "element") or (Name IS "attribute") or (Name IS "document-node") or
      (Name IS "schema-element") or (Name IS "schema-attribute");
}

//********************************************************************************************************************
// Check the lexical name before expanding the default function namespace. A prefixed name is never reserved.

static bool is_reserved_function_name(std::string_view Name)
{
   return is_simple_node_test(Name) or is_named_kind_test(Name) or (Name IS "empty-sequence") or
      (Name IS "function") or (Name IS "if") or (Name IS "item") or (Name IS "namespace-node") or
      (Name IS "switch") or (Name IS "typeswitch") or (Name IS "map") or (Name IS "array");
}

//********************************************************************************************************************
// Kind tests can appear in both axis steps and sequence types. Resolve names while the static namespaces
// are available, including in expressions which may never execute.

bool XPathParser::kind_test_ahead() const
{
   if (not is_identifier_token(peek()) or (current_token + 1 >= tokens.size()) or
       (tokens[current_token + 1].type != XPathTokenType::LPAREN)) return false;

   return is_named_kind_test(peek().text);
}

//********************************************************************************************************************

std::optional<std::string> XPathParser::parse_kind_test()
{
   std::string kind(peek().text);
   advance();
   if (not consume_token(XPathTokenType::LPAREN, "XPST0003: Expected '(' in kind test")) return std::nullopt;
   bool schema = kind.starts_with("schema-");
   if (not schema and match(XPathTokenType::RPAREN)) return kind + "()";

   std::string test = kind + "(";
   if (kind IS "document-node") {
      if ((peek().text != "element") and (peek().text != "schema-element")) {
         report_error("XPST0003: Expected an element test in document-node()");
         return std::nullopt;
      }
      auto element = parse_kind_test();
      if (not element) return std::nullopt;
      test += *element;
   }
   else {
      if (not schema and (match(XPathTokenType::WILDCARD) or match(XPathTokenType::MULTIPLY))) test += '*';
      else {
         auto name = parse_qname_string();
         if (not name or not type_namespace_uri(*name)) return std::nullopt;
         if (schema) {
            // Without schema imports there are no global element or attribute declarations in static scope.
            if (not consume_token(XPathTokenType::RPAREN, "XPST0003: Expected ')' after schema name")) {
               return std::nullopt;
            }
            report_error(std::format("XPST0008: No in-scope declaration for {}({})", kind, *name));
            return std::nullopt;
         }
         test += *name;
      }

      if (match(XPathTokenType::COMMA)) {
         auto name = parse_qname_string();
         if (not name) return std::nullopt;
         auto uri = type_namespace_uri(*name);
         if (not uri) return std::nullopt;
         auto local = std::string_view(*name).substr(name->find(':') + 1);
         auto type = xml::schema::registry().find_descriptor(*uri, local);
         if (not type) {
            report_error(std::format("XPST0008: Unknown type '{}' in {} test", *name, kind));
            return std::nullopt;
         }
         test += "," + type->type_name;
         if ((kind IS "element") and match(XPathTokenType::QUESTION_MARK)) test += '?';
      }
   }
   if (not consume_token(XPathTokenType::RPAREN, "XPST0003: Expected ')' after kind test")) return std::nullopt;
   return test + ")";
}

//********************************************************************************************************************

std::optional<std::string> XPathParser::collect_sequence_type(TypeContext Context, bool ItemOnly)
{
   if (check(XPathTokenType::PERCENT)) {
      Annotations annotations;
      if (not parse_annotations(annotations)) return std::nullopt;
      if (not check_keyword("function")) {
         report_error("XPST0003: An annotated type must be a function test");
         return std::nullopt;
      }
   }
   // EmptySequenceType is a complete type. A following '+' or '*' can only be an arithmetic operator.
   if (check_keyword("empty-sequence")) {
      advance();
      if (not consume_token(XPathTokenType::LPAREN, "XPST0003: Expected '(' in empty-sequence()") or
          not consume_token(XPathTokenType::RPAREN, "XPST0003: Expected ')' in empty-sequence()")) {
         return std::nullopt;
      }
      return "empty-sequence()";
   }

   std::string collected;
   int paren_depth = 0;
   bool has_base_name = false;
   bool finished_parens = false;
   bool resolve_types = (Context IS TypeContext::Declaration) or parsing_try;
   XPathTokenType previous_type = XPathTokenType::UNKNOWN;

   // Grouping parentheses enclose an item type. Resolve it in the same scope before reading its occurrence.
   if (match(XPathTokenType::LPAREN)) {
      if ((language IS XQL::XP20) or (language IS XQL::XQ10)) {
         report_error("XPST0003: Parenthesised item types require version 3.0");
         return std::nullopt;
      }
      size_t depth = 1;
      while (match(XPathTokenType::LPAREN)) ++depth;
      auto item = collect_sequence_type(Context, true);
      if (not item or (*item IS "empty-sequence()")) {
         if (not has_errors()) report_error("XPST0003: Expected an item type inside parentheses");
         return std::nullopt;
      }
      for (; depth; --depth) {
         if (not consume_token(XPathTokenType::RPAREN, "XPST0003: Expected ')' after item type")) return std::nullopt;
      }
      collected = std::move(*item);
      has_base_name = true;
      finished_parens = true;
      previous_type = XPathTokenType::RPAREN;
   }

   while (not is_at_end()) {
      const auto &token = peek();

      if (paren_depth IS 0) {
         if ((token.type IS XPathTokenType::COMMA) or (token.type IS XPathTokenType::RPAREN) or
             (token.type IS XPathTokenType::LBRACE) or (token.type IS XPathTokenType::ASSIGN) or
             (token.type IS XPathTokenType::SEMICOLON) or (token.type IS XPathTokenType::RBRACKET)) break;
         if (check_keyword("external")) break;
         if ((Context IS TypeContext::Typeswitch) and (token.type IS XPathTokenType::RETURN) and
             (previous_type != XPathTokenType::COLON)) break;

         if (has_base_name) {
            bool is_occurrence = (token.type IS XPathTokenType::QUESTION_MARK) or
               (token.type IS XPathTokenType::WILDCARD) or (token.type IS XPathTokenType::MULTIPLY) or
               (token.type IS XPathTokenType::PLUS);
            if (is_occurrence and not ItemOnly) {
               if (token.type != XPathTokenType::QUESTION_MARK) collected.push_back(' ');
               collected.append(std::string(token.text));
               advance();
               break;
            }
            if (finished_parens and collected.starts_with("function") and match_keyword("as")) {
               auto result = collect_sequence_type(Context);
               if (not result) return std::nullopt;
               return collected + " as " + *result;
            }
            if (finished_parens) break;
            if ((previous_type != XPathTokenType::COLON) and
                (token.type != XPathTokenType::COLON) and
                (token.type != XPathTokenType::LPAREN)) break;
         }
      }

      if ((language != XQL::AUTO) and ((token.text IS "map") or (token.text IS "array")) and
          (current_token + 1 < tokens.size()) and (tokens[current_token + 1].type IS XPathTokenType::LPAREN)) {
         report_error("XPST0003: Map and array tests require version 3.1");
         return std::nullopt;
      }

      if (collected.empty() and is_identifier_token(token) and (current_token + 1 < tokens.size()) and
          (tokens[current_token + 1].type IS XPathTokenType::LPAREN) and not is_simple_node_test(token.text) and
          not is_named_kind_test(token.text) and (token.text != "item") and (token.text != "namespace-node") and
          (token.text != "function") and (token.text != "map") and (token.text != "array")) {
         report_error(std::format("XPST0003: Invalid item type '{}()'", token.text));
         return std::nullopt;
      }

      // Reuse axis tests so PI targets are validated as NCNames instead of schema types.
      bool pi_test = (token.text IS "processing-instruction") and (current_token + 1 < tokens.size()) and
         (tokens[current_token + 1].type IS XPathTokenType::LPAREN);
      if ((collected.empty() or resolve_types) and (pi_test or kind_test_ahead())) {
         auto test = parse_node_test();
         if (not test) return std::nullopt;
         if (pi_test) collected += "processing-instruction(" + test->value + ")";
         else collected += test->value;
         previous_type = XPathTokenType::RPAREN;
         if (not paren_depth) {
            has_base_name = true;
            finished_parens = true;
         }
         continue;
      }

      // Store canonical names so a caller's namespace bindings cannot change a declared type. This also
      // resolves the key and member types of nested map and array declarations.
      if (resolve_types and is_identifier_token(token) and
          not ((previous_type IS XPathTokenType::RPAREN) and check_keyword("as")) and
          ((current_token + 1 >= tokens.size()) or (tokens[current_token + 1].type != XPathTokenType::LPAREN))) {
         auto name = parse_qname_string();
         if (not name) return std::nullopt;
         auto type = resolve_atomic_type(*name);
         if (not type) return std::nullopt;
         collected += *type;
         previous_type = XPathTokenType::IDENTIFIER;
         if (not paren_depth) has_base_name = true;
         continue;
      }

      if (token.type IS XPathTokenType::LPAREN) paren_depth++;
      else if (token.type IS XPathTokenType::RPAREN) {
         if (paren_depth IS 0) break;
         paren_depth--;
         if (paren_depth IS 0) finished_parens = true;
      }

      bool add_space = not collected.empty();
      if (add_space) {
         if ((previous_type IS XPathTokenType::COLON) or (token.type IS XPathTokenType::COLON) or
             (previous_type IS XPathTokenType::QUESTION_MARK) or
             (token.type IS XPathTokenType::QUESTION_MARK)) add_space = false;
      }

      if (add_space) collected.push_back(' ');
      collected.append(std::string(token.text));
      advance();
      previous_type = token.type;
      if (paren_depth IS 0) has_base_name = true;
   }

   if (paren_depth) {
      report_error("XPST0003: Expected ')' in sequence type");
      return std::nullopt;
   }
   if (collected.empty()) return std::nullopt;
   return collected;
}

//********************************************************************************************************************
// Check the complete annotation even when the variable or function is never used.

std::optional<std::string> XPathParser::parse_declared_type()
{
   auto declaration = collect_sequence_type(TypeContext::Declaration);
   if (not declaration) {
      if (not has_errors()) report_error("XPST0003: Expected sequence type after 'as'");
      return std::nullopt;
   }

   auto info = parse_sequence_type_literal(*declaration);
   if (not info or ((info->kind IS SequenceItemKind::Atomic) and
       not xml::schema::registry().find_descriptor(info->type_name))) {
      report_error(std::format("XPST0003: Invalid sequence type '{}'.", *declaration));
      return std::nullopt;
   }
   return declaration;
}

//********************************************************************************************************************
// A version declaration belongs to this module, independently of any inherited prolog.

bool XPathParser::parse_version_decl()
{
   if (is_xpath(language)) {
      report_error("XPST0003: XPath cannot contain a version declaration");
      return false;
   }
   advance();
   xquery_literals = true;
   bool version = match_keyword("version");
   if (version) {
      auto value = parse_string_literal_value();
      if (not value) return false;
      if (*value IS "1.0") language = XQL::XQ10;
      else if ((*value IS "3.0") and (language != XQL::XQ10)) language = XQL::XQ30;
      else {
         report_error("XQST0031: Unsupported XQuery version");
         return false;
      }
   }
   else if (language IS XQL::XQ10) {
      report_error("XPST0003: XQuery 1.0 requires a version before encoding");
      return false;
   }
   else language = XQL::XQ30;

   if (match_keyword("encoding")) {
      auto name = parse_string_literal_value();
      if (not name) return false;
      constexpr std::string_view letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
      if (name->empty() or (letters.find(name->front()) IS letters.npos) or
         (name->find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") != name->npos)) {
         report_error("XQST0087: Invalid encoding name");
         return false;
      }
   }
   return consume_token(XPathTokenType::SEMICOLON, "XPST0003: Expected ';' after version declaration");
}

//********************************************************************************************************************
// Parse declarations up to the start of the query body. The caller checks the accumulated errors.

void XPathParser::parse_prolog(XQueryProlog &Prolog)
{
   bool declarations_started = false;
   while (not is_at_end()) {
      if ((language IS XQL::AUTO) and match(XPathTokenType::SEMICOLON)) continue;

      // A bare keyword or one followed by an operator can be the first name test in the body.
      if (current_token + 1 >= tokens.size()) break;
      const auto &next = tokens[current_token + 1];
      if ((next.text IS "union") or (next.text IS "except") or (next.text IS "intersect")) break;
      if ((next.type != XPathTokenType::PERCENT) and
          (not is_identifier_token(next) or lookup_binary_operator_kind(next.text))) break;

      if (match_keyword("declare")) {
         if (language IS XQL::AUTO) xquery_literals = true;
         if ((check(XPathTokenType::PERCENT)) or check_keyword("context") or check_keyword("variable") or
             check_keyword("function") or check_keyword("option")) {
            declarations_started = true;
         }
         else if (declarations_started) {
            report_error("XPST0003: Prolog setters must precede variable, function and option declarations");
            return;
         }
         if (not parse_declare_statement(Prolog)) return;
      }
      else if (match_keyword("import")) {
         if (language IS XQL::AUTO) xquery_literals = true;
         if (declarations_started) {
            report_error("XPST0003: Imports must precede variable, function and option declarations");
            return;
         }
         if (not parse_import_statement(Prolog)) return;
      }
      else break;

      if (not consume_declaration_separator() and (check_keyword("declare") or check_keyword("import"))) {
         report_error("XPST0003: Expected ';' between prolog declarations");
         return;
      }
   }
}

//********************************************************************************************************************

bool XPathParser::parse_module_decl(XQueryProlog &prolog)
{
   if (prolog.is_library_module) {
      report_error("XQST0031: Multiple module declarations are not permitted");
      return false;
   }

   if (not match_keyword("namespace")) {
      report_error("XPST0003: Expected 'namespace' after 'module'");
      return false;
   }

   auto prefix = parse_ncname();
   if (not prefix) return false;

   if (not consume_token(XPathTokenType::EQUALS, "XPST0003: Expected '=' in module declaration")) return false;

   auto uri = parse_uri_literal();
   if (not uri) return false;

   std::string normalised_uri = xml::uri::normalise_uri_separators(*uri);

   if (not prolog.declare_namespace(*prefix, normalised_uri, nullptr)) {
      report_error("XQST0033: Duplicate namespace prefix declaration");
      return false;
   }

   prolog.is_library_module = true;
   prolog.module_namespace_prefix = *prefix;
   prolog.module_namespace_uri = std::move(normalised_uri);

   if (not match(XPathTokenType::SEMICOLON)) {
      report_error("XPST0003: Expected ';' after module declaration");
      return false;
   }

   while ((language IS XQL::AUTO) and match(XPathTokenType::SEMICOLON)) {}

   return true;
}

//********************************************************************************************************************
// Context declarations share variable initialiser syntax but require exactly one item.

bool XPathParser::parse_context_decl(XQueryProlog &Prolog)
{
   if ((language IS XQL::XQ10) or not match_keyword("item")) {
      report_error("XPST0003: Expected a context item declaration in XQuery 3.0");
      return false;
   }
   if (Prolog.context_item) {
      report_error("XQST0099: Duplicate context item declaration");
      return false;
   }

   auto &item = Prolog.context_item.emplace();
   item.language = language;
   if (match_keyword("as")) {
      item.declared_type = parse_declared_type();
      if (not item.declared_type) return false;
      auto type = parse_sequence_type_literal(*item.declared_type);
      if (not type or (type->occurrence != SequenceCardinality::ExactlyOne) or
          (type->kind IS SequenceItemKind::EmptySequence)) {
         report_error("XPST0003: Expected a single item type");
         return false;
      }
   }
   item.is_external = match_keyword("external");
   if (item.is_external and not check(XPathTokenType::ASSIGN)) return true;
   if (not consume_token(XPathTokenType::ASSIGN, "XPST0003: Expected ':=' or external")) return false;
   if (Prolog.is_library_module) {
      report_error("XQST0113: A library cannot initialise the context item");
      return false;
   }
   item.initializer = parse_expr_single();
   if (not item.initializer) report_error("XPST0003: Expected a context item initialiser");
   return item.initializer != nullptr;
}

//********************************************************************************************************************
// Parses a "declare" statement and dispatches to the relevant declaration parser.

bool XPathParser::parse_declare_statement(XQueryProlog &prolog)
{
   // Dispatches to the relevant declaration parser based on the keyword following "declare".
   if (match_keyword("context")) return parse_context_decl(prolog);
   if (match_keyword("namespace")) return parse_namespace_decl(prolog);

   if (match_keyword("default")) {
      if (match_keyword("element")) return parse_default_namespace_decl(prolog, false);
      if (match_keyword("function")) return parse_default_namespace_decl(prolog, true);
      if (match_keyword("collation")) return parse_default_collation_decl(prolog);
      if (match_keyword("decimal-format")) return parse_decimal_format_decl(prolog, true);
      if (match_keyword("order")) return parse_empty_order_decl(prolog);

      report_error("XPST0003: Unsupported default declaration");
      return false;
   }

   if ((check(XPathTokenType::PERCENT)) or check_keyword("variable") or check_keyword("function")) {
      Annotations annotations;
      if (not parse_annotations(annotations)) return false;
      if (annotations.visibility_count > 1) {
         report_error(check_keyword("variable") ? "XQST0116: Repeated variable visibility" :
            "XQST0106: Repeated function visibility");
         return false;
      }
      if (match_keyword("variable")) return parse_variable_decl(prolog, annotations.is_private);
      if (match_keyword("function")) return parse_function_decl(prolog, annotations.is_private);
      report_error("XPST0003: Expected an annotated variable or function");
      return false;
   }
   if (match_keyword("boundary-space")) return parse_boundary_space_decl(prolog);
   if (match_keyword("base-uri")) return parse_base_uri_decl(prolog);
   if (match_keyword("construction")) return parse_construction_decl(prolog);
   if (match_keyword("ordering")) return parse_ordering_decl(prolog);
   if (match_keyword("copy-namespaces")) return parse_copy_namespaces_decl(prolog);
   if (match_keyword("decimal-format")) return parse_decimal_format_decl(prolog, false);
   if (match_keyword("option")) return parse_option_decl(prolog);

   report_error("XPST0003: Unsupported declaration in prolog");
   return false;
}

//********************************************************************************************************************
// Parses a "declare namespace" statement and stores the prefix binding inside the active prolog.

bool XPathParser::parse_namespace_decl(XQueryProlog &prolog)
{
   auto prefix = parse_ncname();
   if (not prefix) return false;

   if (not consume_token(XPathTokenType::EQUALS, "XPST0003: Expected '=' in namespace declaration")) return false;

   auto uri = parse_uri_literal();
   if (not uri) return false;

   if (not prolog.declare_namespace(*prefix, *uri, nullptr)) {
      report_error("XQST0033: Duplicate namespace prefix declaration");
      return false;
   }

   return true;
}

//********************************************************************************************************************
// Handles "declare default element|function namespace" declarations.

bool XPathParser::parse_default_namespace_decl(XQueryProlog &prolog, bool IsFunctionNamespace)
{
   if (not match_keyword("namespace")) {
      report_error("XPST0003: Expected 'namespace' in default namespace declaration");
      return false;
   }

   auto uri = parse_uri_literal();
   if (not uri) return false;

   std::string cleaned = xml::uri::normalise_uri_separators(*uri);
   uint32_t hash = kt::strhash(cleaned);
   if (IsFunctionNamespace) {
      prolog.default_function_namespace = hash;
      prolog.default_function_namespace_uri = cleaned;
   }
   else {
      prolog.default_element_namespace = hash;
      prolog.default_element_namespace_uri = cleaned;
   }

   return true;
}

//********************************************************************************************************************
// Consumes a "declare default collation" declaration and records the URI.

bool XPathParser::parse_default_collation_decl(XQueryProlog &prolog)
{
   auto collation = parse_uri_literal();
   if (not collation) return false;

   if (prolog.default_collation_declared) {
      report_error("XQST0038: Duplicate default collation declaration");
      return false;
   }

   prolog.default_collation = *collation;
   prolog.default_collation_declared = true;
   return true;
}

//********************************************************************************************************************
// Parses a prolog variable declaration, supporting both inline initialisers and external markers.

bool XPathParser::parse_variable_decl(XQueryProlog &prolog, bool Private)
{
   if (not consume_token(XPathTokenType::DOLLAR, "XPST0003: Expected '$' in variable declaration")) return false;

   auto name = parse_qname_string();
   if (not name) return false;

   XQueryVariable variable;
   variable.language = language;
   variable.is_private = Private;
   variable.qname = *name;

   if (match_keyword("as")) {
      variable.declared_type = parse_declared_type();
      if (not variable.declared_type) return false;
   }

   variable.is_external = match_keyword("external");
   if (not variable.is_external or check(XPathTokenType::ASSIGN)) {
      if (not consume_token(XPathTokenType::ASSIGN, "XPST0003: Expected ':=' in variable declaration")) return false;
      variable.initializer = parse_expr_single();
      if (not variable.initializer) {
         report_error("XPST0003: Expected a variable initialiser");
         return false;
      }
   }

   for (const auto &[existing, declaration] : prolog.variables) {
      if (same_variable_name(prolog, existing, *name)) {
         report_error("XQST0049: Duplicate variable declaration");
         return false;
      }
   }

   // Bind the shared declaration once, resolving each prefix in its own scope.
   if (variable.is_external and prolog.parent_prolog) {
      variable.shared_parameter = find_variable_declaration(*prolog.parent_prolog, variable_name(prolog, *name));
   }

   if (not prolog.declare_variable(*name, std::move(variable))) {
      report_error("XQST0049: Duplicate variable declaration");
      return false;
   }
   return true;
}

//********************************************************************************************************************
// Normalisation expands explicit bindings and inherited defaults. Resolve the remaining predefined names
// without changing the keys used by function lookup and inspection.

static std::optional<std::string> declared_function_namespace(std::string_view Name)
{
   if (auto expanded = split_expanded_name(Name)) return std::string(expanded->uri);
   auto colon = Name.find(':');
   if (colon IS Name.npos) return "http://www.w3.org/2005/xpath-functions";
   auto prefix = Name.substr(0, colon);
   return resolve_namespace_uri(XPathContext{}, prefix);
}

//********************************************************************************************************************

static bool is_reserved_function_namespace(std::string_view Uri)
{
   return (Uri IS "http://www.w3.org/2005/xpath-functions") or
      (Uri IS "http://www.w3.org/2005/xpath-functions/math") or
      (Uri IS "http://www.w3.org/2005/xpath-functions/map") or
      (Uri IS "http://www.w3.org/2005/xpath-functions/array") or
      (Uri IS "http://www.w3.org/2001/XMLSchema") or (Uri IS "http://www.w3.org/2001/XMLSchema-instance") or
      (Uri IS "http://www.w3.org/XML/1998/namespace") or (Uri IS "http://www.w3.org/2012/xquery");
}

//********************************************************************************************************************
// Unprefixed annotation names always use the XQuery namespace, regardless of default function namespace.

bool XPathParser::parse_annotations(Annotations &Result)
{
   constexpr std::string_view xquery = "http://www.w3.org/2012/xquery";
   while (check(XPathTokenType::PERCENT)) {
      if ((language IS XQL::XQ10) or (language IS XQL::XP20)) {
         report_error("XPST0003: Annotations require version 3.0");
         return false;
      }
      advance();
      auto name = parse_qname_string();
      if (not name) return false;
      std::string_view local(*name);
      std::string uri(xquery);
      if (auto expanded = split_expanded_name(*name)) {
         uri = expanded->uri;
         local = expanded->lexical;
         if ((uri.find('&') != uri.npos) and (decode_references(XMF::WELL_FORMED, uri, uri) != ERR::Okay)) {
            report_error("XPST0003: Invalid reference in annotation URI");
            return false;
         }
      }
      else if (auto colon = name->find(':'); colon != name->npos) {
         auto prefix = local.substr(0, colon);
         local.remove_prefix(colon + 1);
         if (auto binding = active_prolog->find_namespace_uri(prefix)) uri = *binding;
         else if (auto predefined = declared_function_namespace(*name)) uri = *predefined;
         else {
            report_error("XPST0081: Unknown annotation prefix");
            return false;
         }
      }

      if ((uri IS xquery) and ((local IS "public") or (local IS "private"))) {
         ++Result.visibility_count;
         Result.is_private = local IS "private";
      }
      else if (is_reserved_function_namespace(uri)) {
         report_error("XQST0045: Annotation in a reserved namespace");
         return false;
      }

      if (match(XPathTokenType::LPAREN)) {
         do {
            if (match(XPathTokenType::NUMBER)) continue;
            if (not parse_string_literal_value()) return false;
         } while (match(XPathTokenType::COMMA));
         if (not consume_token(XPathTokenType::RPAREN, "XPST0003: Expected ')' after annotation literals")) {
            return false;
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Parses a prolog function declaration, capturing parameters, optional types, and the function body.

bool XPathParser::parse_function_decl(XQueryProlog &prolog, bool Private)
{
   auto qname = parse_qname_string();
   if (not qname) return false;

   if (is_reserved_function_name(*qname)) {
      report_error(std::format("XPST0003: Reserved function name '{}'", *qname));
      return false;
   }
   XQueryFunction function;
   function.qname = prolog.normalise_function_qname(*qname);
   if (not parse_function_body(function)) return false;
   auto uri = declared_function_namespace(function.qname);
   if (not uri or (uri->empty() and (qname->find(':') != qname->npos))) {
      report_error(std::format("XPST0081: Unbound namespace prefix in '{}'", *qname));
      return false;
   }
   if (uri->empty()) {
      report_error("XQST0060: A declared function must have a namespace");
      return false;
   }
   if (is_reserved_function_namespace(*uri)) {
      report_error(std::format("XQST0045: Function '{}' is in a reserved namespace", *qname));
      return false;
   }

   function.is_private = Private;
   if (prolog.declare_function(std::move(function))) return true;
   report_error("XQST0034: Duplicate function declaration");
   return false;
}

//********************************************************************************************************************

bool XPathParser::parse_function_body(XQueryFunction &function)
{
   function.language = language;
   if (not consume_token(XPathTokenType::LPAREN, "XPST0003: Expected '(' after function name")) return false;

   std::vector<std::string> parameter_names;
   std::vector<std::string> parameter_types;

   if (not check(XPathTokenType::RPAREN)) {
      while (true) {
         if (not consume_token(XPathTokenType::DOLLAR, "XPST0003: Expected '$' at start of parameter")) return false;

         auto param_name = parse_qname_string();
         if (not param_name) return false;

         auto duplicate = [&](const auto &Name) { return same_variable_name(*active_prolog, Name, *param_name); };
         if (std::ranges::any_of(parameter_names, duplicate)) {
            report_error("XQST0039: Duplicate parameter name in function declaration");
            return false;
         }

         parameter_names.push_back(*param_name);

         std::optional<std::string> type_annotation;
         if (match_keyword("as")) {
            type_annotation = parse_declared_type();
            if (not type_annotation) return false;
         }

         if (type_annotation) parameter_types.push_back(*type_annotation);
         else parameter_types.emplace_back();

         if (not match(XPathTokenType::COMMA)) break;
      }
   }

   if (not consume_token(XPathTokenType::RPAREN, "XPST0003: Expected ')' after parameters")) return false;

   std::optional<std::string> return_type;
   if (match_keyword("as")) {
      return_type = parse_declared_type();
      if (not return_type) return false;
   }

   function.parameter_names = std::move(parameter_names);
   function.parameter_types = std::move(parameter_types);

   if (return_type and !return_type->empty()) function.return_type = return_type;

   function.is_external = not function.qname.empty() and match_keyword("external");
   if (not function.is_external) {
      function.body = parse_enclosed_expr();
      if (not function.body) return false;
   }

   return true;
}

//********************************************************************************************************************
// Applies the "declare boundary-space" policy to the active prolog.

bool XPathParser::parse_boundary_space_decl(XQueryProlog &prolog)
{
   if (prolog.boundary_space_declared) {
      report_error("XQST0068: Duplicate boundary-space declaration");
      return false;
   }

   if (match_keyword("preserve")) {
      prolog.boundary_space = XQueryProlog::BoundarySpace::Preserve;
      prolog.boundary_space_declared = true;
      return true;
   }

   if (match_keyword("strip")) {
      prolog.boundary_space = XQueryProlog::BoundarySpace::Strip;
      prolog.boundary_space_declared = true;
      return true;
   }

   report_error("XPST0003: Expected 'preserve' or 'strip' in boundary-space declaration");
   return false;
}

//********************************************************************************************************************
// Parses a "declare base-uri" statement and stores the literal URI.

bool XPathParser::parse_base_uri_decl(XQueryProlog &prolog)
{
   auto uri = parse_uri_literal();
   if (not uri) return false;

   if (prolog.static_base_uri_declared) {
      report_error("XQST0032: Duplicate base-uri declaration");
      return false;
   }

   prolog.static_base_uri = *uri;
   prolog.static_base_uri_declared = true;
   return true;
}

//********************************************************************************************************************
// Records the "declare construction" policy that governs node construction during evaluation.

bool XPathParser::parse_construction_decl(XQueryProlog &prolog)
{
   if (prolog.construction_declared) {
      report_error("XQST0067: Duplicate construction mode declaration");
      return false;
   }

   if (match_keyword("preserve")) {
      prolog.construction_mode = XQueryProlog::ConstructionMode::Preserve;
      prolog.construction_declared = true;
      return true;
   }

   if (match_keyword("strip")) {
      prolog.construction_mode = XQueryProlog::ConstructionMode::Strip;
      prolog.construction_declared = true;
      return true;
   }

   report_error("XPST0003: Expected 'preserve' or 'strip' in construction declaration");
   return false;
}

//********************************************************************************************************************
// Stores the "declare ordering" mode controlling sequence ordering expectations.

bool XPathParser::parse_ordering_decl(XQueryProlog &prolog)
{
   if (prolog.ordering_declared) {
      report_error("XQST0065: Duplicate ordering mode declaration");
      return false;
   }

   if (match_keyword("ordered")) {
      prolog.ordering_mode = XQueryProlog::OrderingMode::Ordered;
      prolog.ordering_declared = true;
      return true;
   }

   if (match_keyword("unordered")) {
      prolog.ordering_mode = XQueryProlog::OrderingMode::Unordered;
      prolog.ordering_declared = true;
      return true;
   }

   report_error("XPST0003: Expected 'ordered' or 'unordered' in ordering declaration");
   return false;
}

//********************************************************************************************************************
// Handles the "declare default order empty" declaration.

bool XPathParser::parse_empty_order_decl(XQueryProlog &prolog)
{
   if (not match_keyword("empty")) {
      report_error("XPST0003: Expected 'empty' in default order declaration");
      return false;
   }

   if (prolog.empty_order_declared) {
      report_error("XQST0069: Duplicate default empty order declaration");
      return false;
   }

   if (match_keyword("greatest")) {
      prolog.empty_order = XQueryProlog::EmptyOrder::Greatest;
      prolog.empty_order_declared = true;
      return true;
   }

   if (match_keyword("least")) {
      prolog.empty_order = XQueryProlog::EmptyOrder::Least;
      prolog.empty_order_declared = true;
      return true;
   }

   report_error("XPST0003: Expected 'greatest' or 'least' after 'empty'");
   return false;
}

//********************************************************************************************************************
// Parses "declare copy-namespaces" preserving the preserve/no-preserve and inherit/no-inherit flags.

bool XPathParser::parse_copy_namespaces_decl(XQueryProlog &prolog)
{
   if (prolog.copy_namespaces_declared) {
      report_error("XQST0055: Duplicate copy-namespaces declaration");
      return false;
   }

   bool preserve = true;
   bool inherit = true;

   if (match_keyword("preserve")) preserve = true;
   else if (match_keyword("no-preserve")) preserve = false;
   else {
      report_error("XPST0003: Expected 'preserve' or 'no-preserve' in copy-namespaces declaration");
      return false;
   }

   if (not consume_token(XPathTokenType::COMMA, "XPST0003: Expected ',' in copy-namespaces declaration")) return false;

   if (match_keyword("inherit")) inherit = true;
   else if (match_keyword("no-inherit")) inherit = false;
   else {
      report_error("XPST0003: Expected 'inherit' or 'no-inherit' in copy-namespaces declaration");
      return false;
   }

   prolog.copy_namespaces.preserve = preserve;
   prolog.copy_namespaces.inherit = inherit;
   prolog.copy_namespaces_declared = true;
   return true;
}

//********************************************************************************************************************
// The zero codepoint of each Unicode decimal digit family (Nd), including adjacent sets in a single range.

static bool is_decimal_zero(uint32_t Codepoint)
{
   static constexpr uint32_t zeros[] = {
      0x0030, 0x0660, 0x06f0, 0x07c0, 0x0966, 0x09e6, 0x0a66, 0x0ae6, 0x0b66, 0x0be6, 0x0c66, 0x0ce6,
      0x0d66, 0x0de6, 0x0e50, 0x0ed0, 0x0f20, 0x1040, 0x1090, 0x17e0, 0x1810, 0x1946, 0x19d0, 0x1a80,
      0x1a90, 0x1b50, 0x1bb0, 0x1c40, 0x1c50, 0xa620, 0xa8d0, 0xa900, 0xa9d0, 0xa9f0, 0xaa50, 0xabf0,
      0xff10, 0x104a0, 0x10d30, 0x10d40, 0x11066, 0x110f0, 0x11136, 0x111d0, 0x112f0, 0x11450, 0x114d0,
      0x11650, 0x116c0, 0x116d0, 0x116da, 0x11730, 0x118e0, 0x11950, 0x11bf0, 0x11c50, 0x11d50, 0x11da0,
      0x11de0, 0x11f50, 0x16130, 0x16a60, 0x16ac0, 0x16b50, 0x16d70, 0x1ccf0, 0x1d7ce, 0x1d7d8, 0x1d7e2,
      0x1d7ec, 0x1d7f6, 0x1e140, 0x1e2f0, 0x1e4f0, 0x1e5f1, 0x1e950, 0x1fbf0
   };
   return std::binary_search(std::begin(zeros), std::end(zeros), Codepoint);
}

//********************************************************************************************************************
// Parse a named or default decimal format. Only the explicit default declaration counts for duplicate detection.

bool XPathParser::parse_decimal_format_decl(XQueryProlog &Prolog, bool Default)
{
   DecimalFormat format;
   if (not Default) {
      auto name = parse_qname_string();
      if (not name) return false;
      auto colon = name->find(':');
      if (colon IS name->npos) format.name = *name;
      else {
         auto uri = type_namespace_uri(*name);
         if (not uri) return false;
         format.name = std::format("Q{{{}}}{}", *uri, name->substr(colon + 1));
      }
   }

   if (Default ? Prolog.default_decimal_format_declared : Prolog.decimal_formats.contains(format.name)) {
      report_error("XQST0111: Duplicate decimal-format declaration");
      return false;
   }

   struct Property {
      std::string_view name;
      std::string &value;
      bool declared = false;
   };

   Property properties[] = {
      { "decimal-separator",  format.decimal_separator },
      { "grouping-separator", format.grouping_separator },
      { "exponent-separator", format.exponent_separator },
      { "infinity",           format.infinity },
      { "minus-sign",         format.minus_sign },
      { "NaN",                format.nan },
      { "percent",            format.percent },
      { "per-mille",          format.per_mille },
      { "zero-digit",         format.zero_digit },
      { "digit",              format.digit },
      { "pattern-separator",  format.pattern_separator }
   };

   while (not check(XPathTokenType::SEMICOLON)) {
      auto property = std::ranges::find(properties, peek().text, &Property::name);
      if ((property IS std::end(properties)) or not is_identifier_token(peek()) or
          (peek().position IS previous().position + previous().length)) {
         report_error("XPST0003: Expected decimal-format property or ';'");
         return false;
      }
      if (property->declared) {
         report_error(std::format("XQST0114: Repeated decimal-format property '{}'", property->name));
         return false;
      }
      advance();
      if (not consume_token(XPathTokenType::EQUALS, "XPST0003: Expected '=' after decimal-format property")) {
         return false;
      }
      auto value = parse_string_literal_value();
      if (not value) return false;
      property->declared = true;
      property->value = std::move(*value);
   }

   // Check the final picture alphabet, allowing properties to swap their default characters.
   std::unordered_set<uint32_t> picture;
   for (const auto &property : properties) {
      if ((property.name IS "infinity") or (property.name IS "NaN")) continue;
      int length;
      auto code = UTF8ReadValue(property.value, &length);
      bool zero = property.name IS "zero-digit";
      if (not code or (size_t(length) != property.value.size()) or (zero and not is_decimal_zero(code))) {
         report_error(std::format("XQST0097: Invalid value for decimal-format property '{}'", property.name));
         return false;
      }
      if (property.name IS "minus-sign") continue;
      for (uint32_t index = 0; index < (zero ? 10u : 1u); ++index) {
         if (not picture.insert(code + index).second) {
            report_error("XQST0098: Decimal-format picture characters must be distinct");
            return false;
         }
      }
   }

   Prolog.decimal_formats.insert_or_assign(format.name, std::move(format));
   if (Default) Prolog.default_decimal_format_declared = true;
   return true;
}

//********************************************************************************************************************
// Records a "declare option" entry consisting of a QName and literal value.

bool XPathParser::parse_option_decl(XQueryProlog &prolog)
{
   auto name = parse_qname_string();
   if (not name) return false;

   auto value = parse_string_literal_value();
   if (not value) return false;

   prolog.options[*name] = *value;
   return true;
}

//********************************************************************************************************************
// Parses an "import module" or "import schema" statement, deferring schema handling to a stub.

bool XPathParser::parse_import_statement(XQueryProlog &prolog)
{
   if (match_keyword("module")) return parse_import_module_decl(prolog);
   if (match_keyword("schema")) return parse_import_schema_decl();

   report_error("XPST0003: Expected 'module' or 'schema' after import");
   return false;
}

//********************************************************************************************************************
// Parses an "import module" declaration and records the namespace plus location hints.

bool XPathParser::parse_import_module_decl(XQueryProlog &prolog)
{
   if (not match_keyword("namespace")) {
      report_error("XPST0003: Expected 'namespace' in module import");
      return false;
   }

   auto prefix = parse_ncname();
   if (not prefix) return false;

   if (not consume_token(XPathTokenType::EQUALS, "XPST0003: Expected '=' in module import")) return false;

   auto uri = parse_uri_literal();
   if (not uri) return false;

   XQueryModuleImport module_import;
   module_import.target_namespace = *uri;

   if (match_keyword("at")) {
      while (true) {
         auto location = parse_string_literal_value();
         if (not location) return false;
         module_import.location_hints.push_back(*location);
         if (not match(XPathTokenType::COMMA)) break;
      }
   }

   std::string error;
   if (not prolog.declare_module_import(std::move(module_import), &error)) {
      report_error(error);
      return false;
   }
   if (not prolog.declare_namespace(*prefix, *uri, nullptr)) {
      report_error("XQST0033: Duplicate namespace prefix declaration");
      return false;
   }
   return true;
}

//********************************************************************************************************************
// Emits an error for unsupported "import schema" declarations.

bool XPathParser::parse_import_schema_decl()
{
   if (match_keyword("namespace")) {
      if (not parse_ncname() or not consume_token(XPathTokenType::EQUALS, "XPST0003: Expected '=' in schema import")) {
         return false;
      }
   }
   else if (match_keyword("default")) {
      if (not match_keyword("element") or not match_keyword("namespace")) {
         report_error("XPST0003: Expected 'default element namespace' in schema import");
         return false;
      }
   }
   if (not parse_uri_literal()) return false;
   if (match_keyword("at")) {
      do {
         if (not parse_uri_literal()) return false;
      } while (match(XPathTokenType::COMMA));
   }
   report_error("XQST0009: Schema imports are not supported");
   return false;
}

//********************************************************************************************************************
// Constructs a binary operation AST node from left operand, operator token, and right operand.

std::unique_ptr<XPathNode> XPathParser::create_binary_op(std::unique_ptr<XPathNode> Left, const XPathToken &Op,
   std::unique_ptr<XPathNode> Right)
{
   if (not Left or not Right) {
      if (not has_errors()) report_error(std::format("XPST0003: Missing operand for '{}'", Op.text));
      return nullptr;
   }

   auto binary_op = std::make_unique<XPathNode>(XQueryNodeType::BINARY_OP, std::string(Op.text));
   binary_op->location = token_storage->location(Op.position);
   binary_op->add_child(std::move(Left));
   binary_op->add_child(std::move(Right));
   if (auto cached_kind = lookup_binary_operator_kind(binary_op->get_value_view()); cached_kind.has_value()) {
      binary_op->set_cached_binary_kind(*cached_kind);
   }
   return binary_op;
}

//********************************************************************************************************************
// Constructs a unary operation AST node from operator token and operand.

std::unique_ptr<XPathNode> XPathParser::create_unary_op(const XPathToken &Op, std::unique_ptr<XPathNode> Operand)
{
   if (not Operand) {
      if (not has_errors()) report_error(std::format("XPST0003: Missing operand for '{}'", Op.text));
      return nullptr;
   }

   auto unary_op = std::make_unique<XPathNode>(XQueryNodeType::UNARY_OP, std::string(Op.text));
   unary_op->add_child(std::move(Operand));
   if (auto cached_kind = lookup_unary_operator_kind(unary_op->get_value_view()); cached_kind.has_value()) {
      unary_op->set_cached_unary_kind(*cached_kind);
   }
   return unary_op;
}

//********************************************************************************************************************
// Parse the axis and node test. The caller attaches predicates in axis order.

std::unique_ptr<XPathNode> XPathParser::parse_step()
{
   auto step = std::make_unique<XPathNode>(XQueryNodeType::STEP);

   // Handle abbreviated steps
   if (check(XPathTokenType::DOT)) {
      advance();
      step->value = "."; // Unlike self::node(), the context item expression also accepts atomic values.
      step->add_child(std::make_unique<XPathNode>(XQueryNodeType::AXIS_SPECIFIER, "self"));
      step->add_child(std::make_unique<XPathNode>(XQueryNodeType::NODE_TYPE_TEST, "node"));
      return step;
   }

   if (check(XPathTokenType::DOUBLE_DOT)) {
      advance();
      step->add_child(std::make_unique<XPathNode>(XQueryNodeType::AXIS_SPECIFIER, "parent"));
      step->add_child(std::make_unique<XPathNode>(XQueryNodeType::NODE_TYPE_TEST, "node"));
      return step;
   }

   // Handle explicit axis specifiers (axis::node-test)
   if (is_identifier_token(peek())) {
      // Look ahead for axis separator
      if (current_token + 1 < tokens.size() and tokens[current_token + 1].type IS XPathTokenType::AXIS_SEPARATOR) {
         std::string axis_name(peek().text);
         auto type = AxisEvaluator::lookup_axis_name(axis_name);
         if (not type or ((*type IS AxisType::NAMESPACE) and not is_xpath(language))) {
            report_error(std::format("XPST0003: Invalid XQuery axis '{}'", axis_name));
            return nullptr;
         }
         advance(); // consume axis name
         advance(); // consume "::"
         auto axis = std::make_unique<XPathNode>(XQueryNodeType::AXIS_SPECIFIER, axis_name);
         step->add_child(std::move(axis));
      }
   }
   else if (match(XPathTokenType::AT)) { // Handle attribute axis (@)
      auto axis = std::make_unique<XPathNode>(XQueryNodeType::AXIS_SPECIFIER, "attribute");
      step->add_child(std::move(axis));
   }

   // Parse node test
   if (not step->child_count() and (peek().text IS "attribute") and kind_test_ahead()) {
      step->add_child(std::make_unique<XPathNode>(XQueryNodeType::AXIS_SPECIFIER, "attribute"));
   }
   if (not step->child_count() and not is_xpath(language) and (peek().text IS "namespace-node") and
       is_function_call_ahead(current_token)) {
      report_error("XPST0003: An abbreviated namespace-node step requires XPath");
      return nullptr;
   }
   auto node_test = parse_node_test();
   if (not node_test) {
      if (not has_errors()) report_error("XPST0003: Expected a node test after the axis specifier");
      return nullptr;
   }
   step->add_child(std::move(node_test));
   return step;
}

//********************************************************************************************************************
// Parses node tests including wildcards, name tests (element names), qualified names with namespaces,
// and node type tests like node(), text(), comment(), and processing-instruction().

std::unique_ptr<XPathNode> XPathParser::parse_node_test()
{
   if (is_identifier_token(peek())) {
      auto name = peek().text;

      if (kind_test_ahead()) {
         auto kind = parse_kind_test();
         if (not kind) return nullptr;
         return std::make_unique<XPathNode>(XQueryNodeType::NODE_TYPE_TEST, std::move(*kind));
      }

      if (is_simple_node_test(name) and (current_token + 1 < tokens.size()) and
          (tokens[current_token + 1].type IS XPathTokenType::LPAREN)) {
         advance(); // consume identifier

         if (not match(XPathTokenType::LPAREN)) {
            report_error("XPST0003: Expected '(' after node type test");
            return nullptr;
         }

         if (name IS "processing-instruction") {
            std::string target;

            if (not check(XPathTokenType::RPAREN)) {
               if (check(XPathTokenType::STRING) or is_identifier_token(peek())) {
                  if (check(XPathTokenType::STRING)) {
                     auto value = parse_string_literal_value();
                     if (not value) return nullptr;
                     target = trim_view(*value);
                  }
                  else {
                     target = peek().text;
                     advance();
                  }
                  if (not is_valid_ncname(target)) {
                     report_error("XPTY0004: Processing-instruction target must be an NCName");
                     return nullptr;
                  }
               }
               else report_error("XPST0003: Expected literal target in processing-instruction()");
            }

            if (not match(XPathTokenType::RPAREN)) {
               report_error("XPST0003: Expected ')' after processing-instruction() test");
            }

            if (has_errors()) return nullptr;
            else return std::make_unique<XPathNode>(XQueryNodeType::PROCESSING_INSTRUCTION_TEST, target);
         }

         if (not match(XPathTokenType::RPAREN)) {
            report_error("XPST0003: Expected ')' after node type test");
            return nullptr;
         }

         return std::make_unique<XPathNode>(XQueryNodeType::NODE_TYPE_TEST, std::string(name));
      }
   }

   // After an occurrence indicator the scanner may have interpreted this name test as multiplication.
   if (match(XPathTokenType::MULTIPLY)) return std::make_unique<XPathNode>(XQueryNodeType::WILDCARD, "*");
   if (not is_identifier_token(peek()) and not check(XPathTokenType::WILDCARD)) return nullptr;
   auto name = parse_qname_string(true);
   if (not name) return nullptr;
   auto type = (*name IS "*") ? XQueryNodeType::WILDCARD : XQueryNodeType::NAME_TEST;
   return std::make_unique<XPathNode>(type, std::move(*name));
}

//********************************************************************************************************************
// Parses predicate expressions enclosed in square brackets, handling index predicates, content equality tests,
// attribute tests, and general expressions for filtering node sets.

std::unique_ptr<XPathNode> XPathParser::parse_predicate()
{
   if (not match(XPathTokenType::LBRACKET)) return nullptr;

   auto predicate = std::make_unique<XPathNode>(XQueryNodeType::PREDICATE);

   if (check(XPathTokenType::NUMBER) and (current_token + 1 < tokens.size()) and
       (tokens[current_token + 1].type IS XPathTokenType::RBRACKET)) {
      // Index predicate [1], [2], etc.  A number that starts a longer expression, e.g. [2 * $n], is parsed below.
      std::string index(peek().text);
      advance();
      predicate->add_child(std::make_unique<XPathNode>(XQueryNodeType::NUMBER, index));
   }
   else if (check(XPathTokenType::EQUALS)) {
      // Content predicate [=value]
      advance(); // consume =
      auto content_value = parse_predicate_value();

      if (content_value) {
         auto content_test = std::make_unique<XPathNode>(XQueryNodeType::BINARY_OP, "content-equals");
         content_test->add_child(std::move(content_value));
         predicate->add_child(std::move(content_test));
      }
      else report_error("XPST0003: Expected literal after '=' in content predicate");
   }
   else if (check(XPathTokenType::AT)) {
      size_t attribute_token_index = current_token;
      advance(); // consume '@'

      bool handled_attribute = false;
      std::unique_ptr<XPathNode> attribute_expression;

      if (is_identifier_token(peek()) or check(XPathTokenType::WILDCARD)) {
         auto attr_name = parse_qname_string(true);
         if (not attr_name) return nullptr;

         if (check(XPathTokenType::EQUALS) or check(XPathTokenType::RBRACKET)) {
            if (match(XPathTokenType::EQUALS)) {
               auto attr_value = parse_predicate_value();

               if (attr_value) {
                  auto attr_test = std::make_unique<XPathNode>(XQueryNodeType::BINARY_OP, "attribute-equals");
                  attr_test->add_child(std::make_unique<XPathNode>(XQueryNodeType::LITERAL, *attr_name));
                  attr_test->add_child(std::move(attr_value));
                  attribute_expression = std::move(attr_test);
               }
               // Other operands, e.g. [@a = @b] or [@a = (1, 2)], are left to the general expression parser.
            }
            else {
               auto attr_exists = std::make_unique<XPathNode>(XQueryNodeType::BINARY_OP, "attribute-exists");
               attr_exists->add_child(std::make_unique<XPathNode>(XQueryNodeType::LITERAL, *attr_name));
               attribute_expression = std::move(attr_exists);
            }

            if (attribute_expression and check(XPathTokenType::RBRACKET)) {
               predicate->add_child(std::move(attribute_expression));
               handled_attribute = true;
            }
         }
      }

      if (not handled_attribute) {
         current_token = attribute_token_index;
         if (auto expression = parse_expr(); expression) predicate->add_child(std::move(expression));
      }
   }
   else { // Complex expression
      if (auto expression = parse_expr(); expression) {
         predicate->add_child(std::move(expression));
      }
   }

   if (has_errors()) return nullptr;

   if (not predicate->child_count()) {
      report_error("XPST0003: Expected a predicate expression");
      return nullptr;
   }
   if (not consume_token(XPathTokenType::RBRACKET, "XPST0003: Expected ']' to close predicate")) return nullptr;
   return predicate;
}

//********************************************************************************************************************
// Parses values within predicates, handling strings, identifiers, numbers, wildcards, and variable references.

std::unique_ptr<XPathNode> XPathParser::parse_predicate_value()
{
   if (check(XPathTokenType::STRING)) {
      auto value = parse_string_literal_value();
      if (not value) return nullptr;
      return std::make_unique<XPathNode>(XQueryNodeType::LITERAL, std::move(*value));
   }

   if (is_identifier_token(peek()) or check(XPathTokenType::NUMBER)) {
      std::string value(peek().text);
      advance();

      while (check(XPathTokenType::MULTIPLY) or check(XPathTokenType::WILDCARD)) {
         value += '*';
         advance();
      }

      return std::make_unique<XPathNode>(XQueryNodeType::LITERAL, value);
   }

   if (check(XPathTokenType::DOLLAR)) return parse_variable_reference();

   return nullptr;
}

//********************************************************************************************************************
// Parses a single XPath expression, dispatching to control flow (if, for, let, some, every) or operator parsing.

std::unique_ptr<XPathNode> XPathParser::parse_expr_single()
{
   if (check(XPathTokenType::IF) and (current_token + 1 < tokens.size()) and
       (tokens[current_token + 1].type IS XPathTokenType::LPAREN)) return parse_if_expr();

   if (((language IS XQL::XQ30) or (language IS XQL::AUTO)) and check_keyword("try") and
       (current_token + 1 < tokens.size()) and (tokens[current_token + 1].type IS XPathTokenType::LBRACE)) {
      return parse_try_catch_expr();
   }

   if (not is_xpath(language) and check_keyword("validate") and (current_token + 1 < tokens.size()) and
       (tokens[current_token + 1].type IS XPathTokenType::LBRACE)) {
      report_error("XQST0075: Schema validation is not supported");
      return nullptr;
   }

   if (check_keyword("typeswitch") and not is_xpath(language)) return parse_typeswitch_expr();

   if ((check(XPathTokenType::FOR) or check_keyword("let")) and (current_token + 1 < tokens.size())) {
      const auto &next = tokens[current_token + 1];
      if (next.type IS XPathTokenType::DOLLAR) return parse_flwor_expr();
      if ((language IS XQL::XQ30) and check(XPathTokenType::FOR) and
          ((next.text IS "tumbling") or (next.text IS "sliding"))) return parse_flwor_expr();
   }

   if (check(XPathTokenType::SOME) or check(XPathTokenType::EVERY)) {
      return parse_quantified_expr();
   }

   return parse_or_expr();
}

//********************************************************************************************************************
// The first child of each clause is its body. Resolve the remaining name tests once, even for skipped handlers.

std::unique_ptr<XPathNode> XPathParser::parse_try_catch_expr()
{
   advance();
   auto previous = std::exchange(parsing_try, true);
   auto restore = kt::Defer([&] { parsing_try = previous; });
   auto target = parse_enclosed_expr();
   if (not target) return nullptr;
   auto result = std::make_unique<XPathNode>(XQueryNodeType::TRY_CATCH_EXPRESSION);
   result->add_child(std::move(target));

   while (match_keyword("catch")) {
      auto clause = std::make_unique<XPathNode>(XQueryNodeType::CATCH_CLAUSE);
      do {
         auto test = parse_qname_string(true);
         if (not test) return nullptr;
         if (auto name = split_expanded_name(*test)) {
            std::string uri;
            if ((decode_references(XMF::WELL_FORMED, name->uri, uri) != ERR::Okay) or
                ((name->lexical != "*") and not is_valid_ncname(name->lexical))) {
               report_error("XPST0003: Invalid expanded catch name");
               return nullptr;
            }
            *test = canonicalise_qname_value(trim_view(uri), {}, name->lexical);
         }
         else if (not test->starts_with('*')) {
            auto uri = type_namespace_uri(*test);
            if (not uri) return nullptr;
            auto local = std::string_view(*test).substr(test->find(':') + 1);
            *test = canonicalise_qname_value(*uri, {}, local);
         }
         clause->add_child(std::make_unique<XPathNode>(XQueryNodeType::NAME_TEST, std::move(*test)));
      } while (match(XPathTokenType::PIPE));

      auto body = parse_enclosed_expr();
      if (not body) return nullptr;
      clause->children.insert(clause->children.begin(), std::move(body));
      result->add_child(std::move(clause));
   }
   if (result->child_count() < 2) {
      report_error("XPST0003: Expected at least one catch clause");
      return nullptr;
   }
   return result;
}

//********************************************************************************************************************
// Parses comma-separated expressions building a sequence from multiple expressions.

std::unique_ptr<XPathNode> XPathParser::parse_expr()
{
   auto expression = parse_expr_single();
   if (not expression) return nullptr;

   while (match(XPathTokenType::COMMA)) {
      XPathToken comma = previous();
      auto right = parse_expr_single();
      if (not right) return nullptr;
      expression = create_binary_op(std::move(expression), comma, std::move(right));
   }

   return expression;
}

//********************************************************************************************************************
// For, let and quantified bindings share the optional XQuery type declaration. Only a for binding
// can preserve empty inputs or introduce a positional variable.

std::unique_ptr<XPathNode> XPathParser::parse_binding(XQueryNodeType Kind)
{
   bool is_window = Kind IS XQueryNodeType::WINDOW_CLAUSE;
   bool is_for = Kind IS XQueryNodeType::FOR_BINDING;
   bool is_let = Kind IS XQueryNodeType::LET_BINDING;
   if (not match(XPathTokenType::DOLLAR)) {
      if (is_window) report_error("XPST0003: Expected '$' after 'window'");
      else if (not is_for and not is_let) report_error("XPST0003: Expected '$' after quantified expression keyword");
      else report_error(is_for ? "XPST0003: Expected '$' after 'for'" : "XPST0003: Expected '$' after 'let'");
      return nullptr;
   }

   auto name = parse_qname_string();
   if (not name) return nullptr;
   auto binding = std::make_unique<XPathNode>(Kind, *name);
   if (not is_xpath(language) and match_keyword("as")) {
      auto type = parse_declared_type();
      if (not type) return nullptr;
      binding->binding_type = std::make_unique<SequenceTypeInfo>(*parse_sequence_type_literal(*type));
   }
   if (is_for and (language IS XQL::XQ30) and match_keyword("allowing")) {
      if (not match_keyword("empty")) {
         report_error("XPST0003: Expected 'empty' after 'allowing'");
         return nullptr;
      }
      binding->allowing_empty = true;
   }
   if (is_for and not is_xpath(language) and match_keyword("at")) {
      if (not consume_token(XPathTokenType::DOLLAR, "XPST0003: Expected '$' after 'at'")) return nullptr;
      auto position = parse_qname_string();
      if (not position) return nullptr;
      if (same_variable_name(*active_prolog, *position, *name)) {
         report_error("XQST0089: A for binding and its positional variable must have distinct names");
         return nullptr;
      }
      binding->positional_variable = std::move(*position);
   }

   if (not match(is_let ? XPathTokenType::ASSIGN : XPathTokenType::IN)) {
      if (is_let) report_error("XPST0003: Expected ':=' in let binding");
      else if (is_for or is_window) report_error("XPST0003: Expected 'in' in for expression");
      else report_error("XPST0003: Expected 'in' in quantified expression");
      return nullptr;
   }

   auto start = current_token;
   auto expression = parse_expr_single();
   if (is_let and (language IS XQL::AUTO)) {
      // A lone clause keyword can otherwise be mistaken for an element name.
      if (expression and (current_token IS start + 1) and (start < tokens.size())) {
         auto keyword = keyword_from_token_type(tokens[start].type);
         if ((keyword IS "return") or (keyword IS "where") or (keyword IS "group") or
             (keyword IS "order") or (keyword IS "count") or (keyword IS "stable")) expression.reset();
      }
      if (not expression) report_error("XPST0003: Expected expression after ':=' in let binding");
   }
   if (not expression) return nullptr;
   binding->add_child(std::move(expression));
   return binding;
}

//********************************************************************************************************************
// The caller consumed 'for'. Window keywords remain ordinary names outside this production.

std::unique_ptr<XPathNode> XPathParser::parse_window_clause()
{
   auto location = token_storage->location(peek().position);
   bool sliding = check_keyword("sliding");
   advance();
   if (not match_keyword("window")) {
      report_error("XPST0003: Expected 'window' after 'tumbling' or 'sliding'");
      return nullptr;
   }
   auto clause = parse_binding(XQueryNodeType::WINDOW_CLAUSE);
   if (not clause) return nullptr;
   clause->location = location;
   clause->window = std::make_unique<XPathWindowClause>();
   auto &window = *clause->window;
   window.sliding = sliding;

   auto variable = [&](std::string &Name) {
      if (not consume_token(XPathTokenType::DOLLAR, "XPST0003: Expected a window variable")) return false;
      auto name = parse_qname_string();
      if (not name) return false;
      Name = std::move(*name);
      return true;
   };
   auto condition = [&](XPathWindowClause::Variables &Vars) {
      if (check(XPathTokenType::DOLLAR) and not variable(Vars.current)) return false;
      if (match_keyword("at") and not variable(Vars.position)) return false;
      if (match_keyword("previous") and not variable(Vars.previous)) return false;
      if (match_keyword("next") and not variable(Vars.next)) return false;
      if (not match_keyword("when")) {
         report_error("XPST0003: Expected 'when' in window condition");
         return false;
      }
      auto test = parse_expr_single();
      if (not test) return false;
      clause->add_child(std::move(test));
      return true;
   };

   if (not match_keyword("start")) {
      report_error("XPST0003: Expected 'start' in window clause");
      return nullptr;
   }
   if (not condition(window.start)) return nullptr;
   window.only = match_keyword("only");
   if (match_keyword("end")) {
      if (not condition(window.end)) return nullptr;
   }
   else if (sliding or window.only) {
      report_error("XPST0003: Expected 'end' in window clause");
      return nullptr;
   }
   return clause;
}

//********************************************************************************************************************
// XQuery 3.0 permits any intermediate clause after the initial binding. Automatic XML searches retain
// the original clause order, and XPath only allows a single comma-separated binding clause.

std::unique_ptr<XPathNode> XPathParser::parse_flwor_expr()
{
   using Node = XQueryNodeType;
   auto flwor = std::make_unique<XPathNode>(Node::FLWOR_EXPRESSION);
   enum class Clause { Binding, Where, Group, Order, Count };
   auto previous = Clause::Binding;
   bool simple = true;

   while (true) {
      bool is_for = match(XPathTokenType::FOR);
      if (is_for or match_keyword("let")) {
         if ((is_xpath(language) and flwor->child_count()) or (not is_for and (language IS XQL::XP20)) or
             ((language != XQL::XQ30) and (previous != Clause::Binding))) {
            report_error("XPST0003: Unexpected binding clause");
            return nullptr;
         }
         if (is_for and (language IS XQL::XQ30) and (check_keyword("tumbling") or check_keyword("sliding"))) {
            auto window = parse_window_clause();
            if (not window) return nullptr;
            flwor->add_child(std::move(window));
            simple = false;
            continue;
         }
         do {
            auto binding = parse_binding(is_for ? Node::FOR_BINDING : Node::LET_BINDING);
            if (not binding) return nullptr;
            if (binding->binding_type or binding->allowing_empty or
                (flwor->child_count() and (flwor->get_child(0)->type != binding->type))) {
               simple = false;
            }
            flwor->add_child(std::move(binding));
         } while (match(XPathTokenType::COMMA));
         continue;
      }

      if (not flwor->child_count()) {
         report_error("XPST0003: Expected 'for' or 'let' expression");
         return nullptr;
      }
      if (is_xpath(language) or check_keyword("return")) break;

      Clause next;
      if (check_keyword("where")) next = Clause::Where;
      else if (check_keyword("group") and (language != XQL::XQ10)) next = Clause::Group;
      else if (check_keyword("stable") or check_keyword("order")) next = Clause::Order;
      else if (check_keyword("count") and (language != XQL::XQ10)) next = Clause::Count;
      else break;

      if ((language != XQL::XQ30) and (next <= previous)) {
         if ((next IS Clause::Where) and (previous IS Clause::Order)) {
            report_error("XPST0003: where clause must precede order by clause");
         }
         else report_error("XPST0003: Repeated or misplaced FLWOR clause");
         return nullptr;
      }

      std::unique_ptr<XPathNode> clause;
      switch (next) {
         case Clause::Where: clause = parse_where_clause(); break;
         case Clause::Group: clause = parse_group_clause(); break;
         case Clause::Order: clause = parse_order_clause(check_keyword("stable")); break;
         case Clause::Count: clause = parse_count_clause(); break;
         default: break;
      }
      if (not clause) return nullptr;
      flwor->add_child(std::move(clause));
      previous = next;
      simple = false;
   }

   if (not match_keyword("return")) {
      report_error("XPST0003: Expected 'return' in FLWOR expression");
      return nullptr;
   }

   auto return_expr = parse_expr_single();
   if (not return_expr) {
      report_error("XPST0003: Expected expression after 'return'");
      return nullptr;
   }

   if (simple) {
      flwor->type = flwor->get_child(0)->type IS Node::FOR_BINDING ? Node::FOR_EXPRESSION : Node::LET_EXPRESSION;
   }
   flwor->add_child(std::move(return_expr));
   return flwor;
}

//********************************************************************************************************************
// Parses a where clause in a FLWOR expression, consuming the 'where' keyword and filtering condition expression.

std::unique_ptr<XPathNode> XPathParser::parse_where_clause()
{
   if (not match_keyword("where")) {
      report_error("XPST0003: Expected 'where' clause");
      return nullptr;
   }

   auto predicate = parse_expr_single();
   if (not predicate) {
      report_error("XPST0003: Expected expression after 'where'");
      return nullptr;
   }

   auto clause = std::make_unique<XPathNode>(XQueryNodeType::WHERE_CLAUSE);
   clause->add_child(std::move(predicate));
   return clause;
}

//********************************************************************************************************************
// Check the URI reference before resolution can normalise malformed characters away.

static bool valid_collation_uri(std::string_view URI)
{
   constexpr std::string_view forbidden = "<>\"{}|\\^`";
   for (size_t i = 0; i < URI.size(); ++i) {
      auto ch = (unsigned char)URI[i];
      if ((ch <= 0x20) or (ch IS 0x7f) or (forbidden.find(char(ch)) != forbidden.npos)) return false;
      if ((ch IS '%') and ((i + 2 >= URI.size()) or not std::isxdigit((unsigned char)URI[i + 1]) or
          not std::isxdigit((unsigned char)URI[i + 2]))) return false;
   }
   auto end = URI.find_first_of(":/?#");
   if ((end != URI.npos) and (URI[end] IS ':')) {
      if (not end or not std::isalpha((unsigned char)URI.front())) return false;
      for (auto ch : URI.substr(1, end - 1)) {
         if (not std::isalnum((unsigned char)ch) and (ch != '+') and (ch != '-') and (ch != '.')) return false;
      }
      URI.remove_prefix(end + 1);
   }
   if (URI.starts_with("//")) {
      URI.remove_prefix(2);
      auto authority = URI.substr(0, URI.find_first_of("/?#"));
      URI.remove_prefix(authority.size());
      auto host = authority.substr(authority.rfind('@') + 1);
      if (host.starts_with('[')) {
         auto close = host.find(']');
         if ((close IS host.npos) or (close < 2)) return false;
         host.remove_prefix(close + 1);
         if (not host.empty() and not host.starts_with(':')) return false;
      }
      if (host.find_first_of("[]") != host.npos) return false;
      auto port = host.find(':');
      if ((port != host.npos) and (host.find_first_not_of("0123456789", port + 1) != host.npos)) return false;
   }
   return (URI.find_first_of("[]") IS URI.npos) and (URI.find('#') IS URI.rfind('#'));
}

//********************************************************************************************************************
// Codepoint is the only supported collation. Resolve and check it statically, even for an empty tuple stream.

bool XPathParser::parse_key_collation()
{
   auto prolog = active_prolog.get();
   bool explicit_uri = match_keyword("collation");
   std::string uri;
   if (explicit_uri) {
      auto literal = parse_uri_literal();
      if (not literal) return false;
      uri = std::move(*literal);
   }
   else {
      while (prolog and not prolog->default_collation_declared) prolog = prolog->parent_prolog.get();
      if (not prolog) return true;
      uri = prolog->default_collation;
   }

   if (not valid_collation_uri(uri)) {
      report_error("XQST0046: Invalid collation URI '" + uri + "'");
      return false;
   }

   if (not xml::uri::is_absolute_uri(uri)) {
      while (prolog and prolog->static_base_uri.empty()) prolog = prolog->parent_prolog.get();
      if (prolog) {
         const auto &base = prolog->static_base_uri;
         if (uri.starts_with("//")) uri = base.substr(0, base.find(':') + 1) + uri;
         else uri = xml::uri::resolve_relative_uri(uri, base);
      }
   }
   if (not uri.empty() and xpath_collation_supported(uri)) return true;
   report_error(std::string(explicit_uri ? "XQST0076" : "XQST0038") + ": Unknown collation '" + uri + "'");
   return false;
}

//********************************************************************************************************************
// A bare key names a variable in this tuple stream. A computed key introduces a binding for subsequent keys.

std::unique_ptr<XPathNode> XPathParser::parse_group_clause()
{
   advance();
   if (not match_keyword("by")) {
      report_error("XPST0003: Expected 'by' after 'group'");
      return nullptr;
   }

   auto clause = std::make_unique<XPathNode>(XQueryNodeType::GROUP_CLAUSE);
   do {
      if (not consume_token(XPathTokenType::DOLLAR, "XPST0003: Expected '$' in group by clause")) return nullptr;
      auto name = parse_qname_string();
      if (not name) return nullptr;
      auto key = std::make_unique<XPathNode>(XQueryNodeType::GROUP_KEY, std::move(*name));
      if (match_keyword("as")) {
         auto type = parse_declared_type();
         if (not type) return nullptr;
         key->binding_type = std::make_unique<SequenceTypeInfo>(*parse_sequence_type_literal(*type));
      }
      if (match(XPathTokenType::ASSIGN)) {
         auto expression = parse_expr_single();
         if (not expression) {
            report_error("XPST0003: Expected expression after ':=' in group by clause");
            return nullptr;
         }
         key->add_child(std::move(expression));
      }
      else if (key->binding_type or (language IS XQL::AUTO)) {
         report_error("XPST0003: Expected ':=' after group by variable name");
         return nullptr;
      }
      if (not parse_key_collation()) return nullptr;
      clause->add_child(std::move(key));
   } while (match(XPathTokenType::COMMA));

   return clause;
}

//********************************************************************************************************************
// Parses an order by clause with optional stability modifier and comma-separated ordering specifications.

std::unique_ptr<XPathNode> XPathParser::parse_order_clause(bool StartsWithStable)
{
   bool clause_is_stable = false;

   if (StartsWithStable) {
      if (not match_keyword("stable")) {
         report_error("XPST0003: Expected 'stable' keyword to start stable order by clause");
         return nullptr;
      }
      clause_is_stable = true;
   }

   if (not match_keyword("order")) {
      report_error("XPST0003: Expected 'order' in order by clause");
      return nullptr;
   }

   if (not match_keyword("by")) {
      report_error("XPST0003: Expected 'by' after 'order'");
      return nullptr;
   }

   auto clause = std::make_unique<XPathNode>(XQueryNodeType::ORDER_CLAUSE);
   clause->order_clause_is_stable = clause_is_stable;

   auto first_spec = parse_order_spec();
   if (not first_spec) return nullptr;
   clause->add_child(std::move(first_spec));

   while (match(XPathTokenType::COMMA)) {
      auto next_spec = parse_order_spec();
      if (not next_spec) return nullptr;
      clause->add_child(std::move(next_spec));
   }

   return clause;
}

//********************************************************************************************************************
// Parses an individual order specification with direction and empty value handling options.

std::unique_ptr<XPathNode> XPathParser::parse_order_spec()
{
   auto order_expr = parse_expr_single();
   if (not order_expr) {
      report_error("XPST0003: Expected expression in order by clause");
      return nullptr;
   }

   auto spec_node = std::make_unique<XPathNode>(XQueryNodeType::ORDER_SPEC);
   spec_node->add_child(std::move(order_expr));

   XPathOrderSpecOptions options;
   bool has_options = false;

   if (match_keyword("ascending")) {
      has_options = true;
      options.is_descending = false;
   }
   else if (match_keyword("descending")) {
      has_options = true;
      options.is_descending = true;
   }

   if (match_keyword("empty")) {
      has_options = true;
      options.has_empty_mode = true;
      if (match_keyword("greatest")) {
         options.empty_is_greatest = true;
      }
      else if (match_keyword("least")) {
         options.empty_is_greatest = false;
      }
      else {
         report_error("XPST0003: Expected 'greatest' or 'least' after 'empty' in order by clause");
         return nullptr;
      }
   }

   if (not parse_key_collation()) return nullptr;
   if (has_options) spec_node->set_order_spec_options(std::move(options));
   return spec_node;
}

//********************************************************************************************************************
// Parses a count clause binding a variable to a position counter in a FLWOR expression.

std::unique_ptr<XPathNode> XPathParser::parse_count_clause()
{
   if (not match_keyword("count")) {
      report_error("XPST0003: Expected 'count' clause");
      return nullptr;
   }

   if (not match(XPathTokenType::DOLLAR)) {
      report_error("XPST0003: Expected '$' after 'count'");
      return nullptr;
   }

   auto variable_name_opt = parse_qname_string();
   if (not variable_name_opt) return nullptr;

   return std::make_unique<XPathNode>(XQueryNodeType::COUNT_CLAUSE, *variable_name_opt);
}

//********************************************************************************************************************
// Parses logical OR expressions, building left-associative binary operation trees from 'or' operators.

std::unique_ptr<XPathNode> XPathParser::parse_or_expr()
{
   auto left = parse_and_expr();

   while (check(XPathTokenType::OR)) {
      XPathToken op = peek();
      advance();
      auto right = parse_and_expr();
      left = create_binary_op(std::move(left), op, std::move(right));
   }

   return left;
}

//********************************************************************************************************************
// Parses logical AND expressions, building left-associative binary operation trees from 'and' operators.

std::unique_ptr<XPathNode> XPathParser::parse_and_expr()
{
   auto left = parse_comparison_expr();

   while (check(XPathTokenType::AND)) {
      XPathToken op = peek();
      advance();
      auto right = parse_comparison_expr();
      left = create_binary_op(std::move(left), op, std::move(right));
   }

   return left;
}

//********************************************************************************************************************
// General, value and node comparisons share a precedence level. Nested comparisons require parentheses.

std::unique_ptr<XPathNode> XPathParser::parse_comparison_expr()
{
   auto left = parse_concat_expr();
   if (not left) return nullptr;

   using Token = XPathTokenType;
   if (check(Token::EQUALS) or check(Token::NOT_EQUALS) or check(Token::EQ) or check(Token::NE) or
       check(Token::LESS_THAN) or check(Token::LESS_EQUAL) or check(Token::GREATER_THAN) or
       check(Token::GREATER_EQUAL) or check(Token::LT) or check(Token::LE) or check(Token::GT) or
       check(Token::GE) or check(Token::NODE_BEFORE) or check(Token::NODE_AFTER) or check_keyword("is")) {
      const auto &op = peek();
      advance();
      return create_binary_op(std::move(left), op, parse_concat_expr());
   }

   return left;
}

//********************************************************************************************************************
// Concatenation associates to the left and binds between comparisons and ranges.

std::unique_ptr<XPathNode> XPathParser::parse_concat_expr()
{
   // Automatic mode retains the legacy binding of 'instance of' outside arithmetic and ranges.
   auto operand = [&] { return (language IS XQL::AUTO) ? parse_instance_of_expr() : parse_range_expr(); };
   auto left = operand();
   if ((language IS XQL::XQ10) or (language IS XQL::XP20)) return left;
   while (left and match(XPathTokenType::CONCAT)) {
      const auto &op = previous();
      auto right = operand();
      left = create_binary_op(std::move(left), op, std::move(right));
   }
   return left;
}

//********************************************************************************************************************
// Parses instance of expressions of the form Expr instance of SequenceType.

std::unique_ptr<XPathNode> XPathParser::parse_instance_of_expr()
{
   auto operand = (language IS XQL::AUTO) ? parse_range_expr() : parse_cast_expr();
   if (not operand) return nullptr;

   while (true) {
      if (not match_keyword("instance")) break;

      if (not match_keyword("of")) {
         report_error("XPST0003: Expected 'of' after 'instance'.");
         return nullptr;
      }

      auto sequence_type_literal = collect_sequence_type();
      if (not sequence_type_literal) {
         report_error("XPST0003: Expected sequence type after 'instance of'.");
         return nullptr;
      }

      std::string sequence_type = *sequence_type_literal;
      if (sequence_type.empty()) {
         report_error("XPST0003: Instance of expression requires a sequence type.");
         return nullptr;
      }

      auto instance_node = std::make_unique<XPathNode>(XQueryNodeType::INSTANCE_OF_EXPRESSION, std::move(sequence_type));
      instance_node->add_child(std::move(operand));
      operand = std::move(instance_node);
   }

   return operand;
}

//********************************************************************************************************************
// Parses range expressions of the form Expr to Expr, binding less tightly than additive operators.

std::unique_ptr<XPathNode> XPathParser::parse_range_expr()
{
   auto left = parse_additive_expr();
   if (not left) return nullptr;

   if (not match_keyword("to")) return left;
   const auto &to_token = previous();

   auto right = parse_additive_expr();
   if (not right) {
      report_error("XPST0003: Range expression requires an expression after 'to'.");
      return nullptr;
   }

   return create_binary_op(std::move(left), to_token, std::move(right));
}

//********************************************************************************************************************
// Parses additive expressions for + and - operators with left-associative binding.

std::unique_ptr<XPathNode> XPathParser::parse_additive_expr()
{
   auto left = parse_multiplicative_expr();

   while (check(XPathTokenType::PLUS) or check(XPathTokenType::MINUS)) {
      XPathToken op = peek();
      advance();
      auto right = parse_multiplicative_expr();
      left = create_binary_op(std::move(left), op, std::move(right));
   }

   return left;
}

//********************************************************************************************************************
// Parses multiplicative expressions for *, div, idiv and mod with left-associative binding.

std::unique_ptr<XPathNode> XPathParser::parse_multiplicative_expr()
{
   auto operand = [&] { return (language IS XQL::AUTO) ? parse_cast_expr() : parse_instance_of_expr(); };
   auto left = operand();

   while (left and (check(XPathTokenType::MULTIPLY) or check(XPathTokenType::WILDCARD) or
          check(XPathTokenType::DIVIDE) or
          check(XPathTokenType::INTEGER_DIVIDE) or check(XPathTokenType::MODULO))) {
      XPathToken op = peek();
      advance();
      auto right = operand();
      left = create_binary_op(std::move(left), op, std::move(right));
   }

   return left;
}

//********************************************************************************************************************
// Parses cast expressions of the form Expr cast as SingleType.

std::unique_ptr<XPathNode> XPathParser::parse_cast_expr()
{
   auto operand = parse_unary_expr();
   if (not operand) return nullptr;

   bool is_cast = match_keyword("cast");
   if (not is_cast and not match_keyword("castable")) return operand;

   if (not match_keyword("as")) {
      if (is_cast) report_error("XPST0003: Expected 'as' after 'cast'.");
      else report_error("XPST0003: Expected 'as' after 'castable'.");
      return nullptr;
   }

   auto type_name = parse_qname_string();
   if (not type_name) {
      report_error("XPST0003: Expected type name after 'as'.");
      return nullptr;
   }

   if (parsing_try) {
      type_name = resolve_atomic_type(*type_name);
      if (not type_name) return nullptr;
      if ((*type_name IS "xs:NOTATION") or (*type_name IS "xs:anyAtomicType")) {
         report_error(std::format("XPST0080: Cannot cast to '{}'.", *type_name));
         return nullptr;
      }
   }
   std::string target_type(trim_view(*type_name));
   if (target_type.empty()) {
      if (is_cast) report_error("XPST0003: Cast expression requires a target type.");
      else report_error("XPST0003: Castable expression requires a target type.");
      return nullptr;
   }

   if (match(XPathTokenType::QUESTION_MARK)) target_type.push_back('?');

   auto node_type = is_cast ? XQueryNodeType::CAST_EXPRESSION : XQueryNodeType::CASTABLE_EXPRESSION;
   auto cast_node = std::make_unique<XPathNode>(node_type, std::move(target_type));
   cast_node->add_child(std::move(operand));
   return cast_node;
}

//********************************************************************************************************************
// Parses unary expressions, handling unary minus and logical NOT operators, allowing recursive unary operator
// application.

std::unique_ptr<XPathNode> XPathParser::parse_unary_expr()
{
   if (match(XPathTokenType::PLUS) or match(XPathTokenType::MINUS)) {
      XPathToken op = previous();
      auto operand = parse_unary_expr();
      return create_unary_op(op, std::move(operand));
   }

   // Parenthesised not() is a function call and must use normal argument parsing and signature checks.
   if (check(XPathTokenType::NOT) and not is_function_call_ahead(current_token)) {
      XPathToken op = peek();
      advance();
      return create_unary_op(op, parse_unary_expr());
   }

   auto operand = parse_union_expr();
   if (not operand) return nullptr;

   while (true) {
      if (not match_keyword("treat")) break;

      if (not match_keyword("as")) {
         report_error("XPST0003: Expected 'as' after 'treat'.");
         return nullptr;
      }

      auto sequence_type_literal = collect_sequence_type();
      if (not sequence_type_literal) {
         report_error("XPST0003: Expected sequence type after 'treat as'.");
         return nullptr;
      }

      std::string sequence_type = *sequence_type_literal;
      if (sequence_type.empty()) {
         report_error("XPST0003: Treat as expression requires a sequence type.");
         return nullptr;
      }

      auto treat_node = std::make_unique<XPathNode>(XQueryNodeType::TREAT_AS_EXPRESSION, std::move(sequence_type));
      treat_node->add_child(std::move(operand));
      operand = std::move(treat_node);
   }

   return operand;
}

//********************************************************************************************************************
// Parses set intersection and exception expressions using 'intersect' and 'except' operators.

std::unique_ptr<XPathNode> XPathParser::parse_intersect_expr() {
   auto left = parse_simple_map_expr();
   if (not left) return nullptr;

   while (match_keyword("intersect") or match_keyword("except")) {
      const auto &op = previous();
      auto right = parse_simple_map_expr();
      if (not right) {
         report_error("XPST0003: Expected expression after set operator");
         return nullptr;
      }

      left = create_binary_op(std::move(left), op, std::move(right));
   }

   return left;
}

//********************************************************************************************************************
// Parses union expressions combining multiple node sets with the '|' or 'union' operator into a single UNION node.

std::unique_ptr<XPathNode> XPathParser::parse_union_expr()
{
   auto left = parse_intersect_expr();
   if (not left) return nullptr;

   if (not check(XPathTokenType::PIPE) and !check_keyword("union")) return left;

   auto union_node = std::make_unique<XPathNode>(XQueryNodeType::UNION);
   union_node->add_child(std::move(left));

   while (match(XPathTokenType::PIPE) or match_keyword("union")) {
      auto branch = parse_intersect_expr();
      if (not branch) {
         report_error("XPST0003: Expected expression after union operator");
         return nullptr;
      }
      union_node->add_child(std::move(branch));
   }

   return union_node;
}

//********************************************************************************************************************
// No pragma namespaces are implemented. Check every name and retain just the fallback in the expression tree.

std::unique_ptr<XPathNode> XPathParser::parse_extension_expr()
{
   while (match(XPathTokenType::PRAGMA)) {
      auto name = previous().text;
      if (auto expanded = split_expanded_name(name)) {
         if (language IS XQL::XQ10) {
            report_error("XPST0003: URI-qualified pragma names require XQuery 3.0");
            return nullptr;
         }
         auto uri = braced_uri(expanded->uri);
         if (not uri) {
            report_error("XPST0003: Invalid reference in pragma URI");
            return nullptr;
         }
         if (*uri IS "http://www.w3.org/2000/xmlns/") {
            report_error("XQST0070: Reserved namespace in pragma name");
            return nullptr;
         }
         continue;
      }

      // A pragma has no default namespace. An explicit empty binding also hides a predefined prefix.
      auto colon = name.find(':');
      auto prefix = name.substr(0, colon);
      auto uri = active_prolog->find_namespace_uri(prefix);
      if ((colon IS name.npos) or (prefix IS "xmlns") or (uri ? uri->empty() : not declared_function_namespace(name))) {
         report_error(std::format("XPST0081: Unbound namespace in pragma '{}'", name));
         return nullptr;
      }
   }

   if (check(XPathTokenType::LBRACE) and (current_token + 1 < tokens.size()) and
       (tokens[current_token + 1].type IS XPathTokenType::RBRACE)) {
      report_error("XQST0079: Ignored pragmas require a fallback expression");
      return nullptr;
   }
   return parse_enclosed_expr();
}

//********************************************************************************************************************
// A map operand is an entire path. Unary signs and set operators apply outside the map chain.

std::unique_ptr<XPathNode> XPathParser::parse_simple_map_expr()
{
   if (check(XPathTokenType::PRAGMA)) return parse_extension_expr();
   auto left = parse_path_expr();
   if ((language IS XQL::XQ10) or (language IS XQL::XP20)) return left;
   while (left and match(XPathTokenType::BANG)) {
      const auto &op = previous();
      auto right = parse_path_expr();
      left = create_binary_op(std::move(left), op, std::move(right));
   }
   return left;
}

//********************************************************************************************************************
// Collect an axis prefix as a LOCATION_PATH so searches can still stream it. A general step closes that
// prefix. Each subsequent child of PATH represents one application of the slash operator.

std::unique_ptr<XPathNode> XPathParser::parse_path_expr()
{
   std::unique_ptr<XPathNode> base;
   std::unique_ptr<XPathNode> path;
   bool axis_prefix = true;
   bool lone_slash = match(XPathTokenType::SLASH);
   if (lone_slash or match(XPathTokenType::DOUBLE_SLASH)) {
      base = std::make_unique<XPathNode>(XQueryNodeType::LOCATION_PATH);
      base->add_child(std::make_unique<XPathNode>(XQueryNodeType::ROOT, lone_slash ? "/" : "//"));
      if (lone_slash and not is_xpath(language) and check(XPathTokenType::LESS_THAN)) {
         report_error("XPST0003: Parenthesise a lone '/' before '<'");
         return nullptr;
      }
   }

   auto append_step = [&](std::unique_ptr<XPathNode> Step) {
      if (axis_prefix and (Step->type IS XQueryNodeType::STEP)) {
         if (not base) base = std::make_unique<XPathNode>(XQueryNodeType::LOCATION_PATH);
         base->add_child(std::move(Step));
         return;
      }

      axis_prefix = false;
      if (not base and not path) base = std::move(Step);
      else {
         if (not path) {
            path = std::make_unique<XPathNode>(XQueryNodeType::PATH);
            path->add_child(std::move(base));
         }
         path->add_child(std::move(Step));
      }
   };

   while (true) {
      auto start = current_token;
      auto step = parse_step_expr();
      if (not step) {
         if (lone_slash and (current_token IS start) and not has_errors()) return base;
         if ((base or path) and not has_errors()) report_error("XPST0003: Expected a path step after '/' or '//'");
         return nullptr;
      }
      append_step(std::move(step));
      lone_slash = false;
      if (match(XPathTokenType::SLASH)) continue;
      if (not match(XPathTokenType::DOUBLE_SLASH)) break;

      auto descendant = std::make_unique<XPathNode>(XQueryNodeType::STEP);
      descendant->add_child(std::make_unique<XPathNode>(XQueryNodeType::AXIS_SPECIFIER, "descendant-or-self"));
      descendant->add_child(std::make_unique<XPathNode>(XQueryNodeType::NODE_TYPE_TEST, "node"));
      append_step(std::move(descendant));
   }

   if (path) return path;
   return base;
}

//********************************************************************************************************************
// Decide between an axis step and a postfix expression without consuming the next path separator.

std::unique_ptr<XPathNode> XPathParser::parse_step_expr()
{
   if (check(XPathTokenType::DOT) and (current_token + 1 < tokens.size())) {
      auto next = tokens[current_token + 1].type;
      if ((next IS XPathTokenType::LBRACKET) or (next IS XPathTokenType::LOOKUP)) return parse_filter_expr();
   }

   if (not is_step_start_token(peek().type)) return parse_filter_expr();

   if (is_function_call_ahead(current_token)) {
      bool simple_test = (tokens[current_token + 1].type IS XPathTokenType::LPAREN) and
         is_simple_node_test(peek().text);
      if (not simple_test and not kind_test_ahead()) return parse_filter_expr();
   }
   else if (computed_constructor_type(peek())) {
      size_t next = current_token + 1;
      if ((next < tokens.size()) and is_identifier_token(tokens[next])) next += has_qname_suffix(next) ? 3 : 1;
      if (next < tokens.size()) {
         auto type = tokens[next].type;
         if ((type IS XPathTokenType::LBRACE) or (type IS XPathTokenType::STRING)) return parse_filter_expr();
      }
   }

   auto step = parse_step();
   if (not step) return nullptr;
   while (check(XPathTokenType::LBRACKET)) {
      auto predicate = parse_predicate();
      if (not predicate) return nullptr;
      step->add_child(std::move(predicate));
   }
   return step;
}

//********************************************************************************************************************
// Postfix predicates and lookups apply to the primary expression alone.

std::unique_ptr<XPathNode> XPathParser::parse_filter_expr()
{
   auto current = parse_primary_expr();
   if (not current) return nullptr;

   bool has_predicate = false;
   XPathNode *predicate_node = nullptr;
   while (true) {
      if (check(XPathTokenType::LBRACKET)) {
         auto predicate = parse_predicate();
         if (not predicate) return nullptr;

         if (not has_predicate) {
            auto filter = std::make_unique<XPathNode>(XQueryNodeType::FILTER);
            filter->add_child(std::move(current));
            predicate_node = filter.get();
            current = std::move(filter);
            has_predicate = true;
         }

         predicate_node->add_child(std::move(predicate));
         continue;
      }

      if (check(XPathTokenType::LOOKUP)) {
         if (language != XQL::AUTO) {
            report_error("XPST0003: Lookup operators require version 3.1");
            return nullptr;
         }
         auto lookup_expr = parse_lookup_expression(std::move(current));
         if (not lookup_expr) return nullptr;
         current = std::move(lookup_expr);
         has_predicate = false;
         predicate_node = nullptr;
         continue;
      }

      break;
   }

   return current;
}

//********************************************************************************************************************
// Parses chained lookup operators applied to a base expression, accumulating lookup specifiers on the node.

std::unique_ptr<XPathNode> XPathParser::parse_lookup_expression(std::unique_ptr<XPathNode> Base)
{
   if (not Base) return nullptr;

   auto lookup_node = std::make_unique<XPathNode>(XQueryNodeType::LOOKUP_EXPRESSION);
   lookup_node->add_child(std::move(Base));

   bool consumed = false;
   while (match(XPathTokenType::LOOKUP)) {
      auto specifier = parse_lookup_specifier();
      if (not specifier) return nullptr;
      lookup_node->add_lookup_specifier(std::move(*specifier));
      consumed = true;
   }

   if (not consumed) {
      report_error("XPST0003: Lookup operator requires a key");
      return nullptr;
   }

   return lookup_node;
}

//********************************************************************************************************************
// Parses the lookup key specifier which may be an NCName, wildcard, integer literal, or a parenthesised expression.

std::optional<XPathLookupSpecifier> XPathParser::parse_lookup_specifier()
{
   XPathLookupSpecifier specifier;

   if (match(XPathTokenType::LPAREN)) {
      auto expr = parse_expr();
      if (not expr) return std::nullopt;

      if (not match(XPathTokenType::RPAREN)) {
         report_error("XPST0003: Expected ')' after lookup expression");
         return std::nullopt;
      }

      specifier.kind = XPathLookupSpecifierKind::Expression;
      specifier.expression = std::move(expr);
      return specifier;
   }

   if (check(XPathTokenType::WILDCARD)) {
      specifier.kind = XPathLookupSpecifierKind::Wildcard;
      specifier.literal_value = "*";
      advance();
      return specifier;
   }

   if (check(XPathTokenType::NUMBER)) {
      specifier.kind = XPathLookupSpecifierKind::IntegerLiteral;
      specifier.literal_value = std::string(peek().text);
      advance();
      return specifier;
   }

   if (is_identifier_token(peek())) {
      auto name = parse_ncname();
      if (not name) return std::nullopt;

      if (check(XPathTokenType::COLON)) {
         report_error("XPST0003: Lookup NCName must not include ':'");
         return std::nullopt;
      }

      specifier.kind = XPathLookupSpecifierKind::NCName;
      specifier.literal_value = std::move(*name);
      return specifier;
   }

   report_error("XPST0003: Invalid lookup specifier");
   return std::nullopt;
}

//********************************************************************************************************************
// Parses conditional if-then-else expressions with mandatory condition, then branch, and else branch.

std::unique_ptr<XPathNode> XPathParser::parse_if_expr()
{
   if (not match(XPathTokenType::IF)) return nullptr;

   if (not match(XPathTokenType::LPAREN)) {
      report_error("XPST0003: Expected '(' after 'if'");
      return nullptr;
   }

   auto condition = parse_expr();
   if (not condition) {
      if (not has_errors()) report_error("XPST0003: Expected an if condition");
      return nullptr;
   }

   if (not match(XPathTokenType::RPAREN)) {
      report_error("XPST0003: Expected ')' after condition in if expression");
      return nullptr;
   }

   if (not match(XPathTokenType::THEN)) {
      report_error("XPST0003: Expected 'then' in if expression");
      return nullptr;
   }

   auto then_branch = parse_expr_single();

   if (not match(XPathTokenType::ELSE)) {
      report_error("XPST0003: Expected 'else' in if expression");
      return nullptr;
   }

   auto else_branch = parse_expr_single();
   if (not then_branch or not else_branch) {
      if (not has_errors()) report_error("XPST0003: Expected both branches of the if expression");
      return nullptr;
   }

   auto conditional = std::make_unique<XPathNode>(XQueryNodeType::CONDITIONAL);
   conditional->add_child(std::move(condition));
   conditional->add_child(std::move(then_branch));
   conditional->add_child(std::move(else_branch));
   return conditional;
}

//********************************************************************************************************************
// Parses XPath 2.0 typeswitch expressions including case clauses and the mandatory default clause.

std::unique_ptr<XPathNode> XPathParser::parse_typeswitch_expr()
{
   if (not match_keyword("typeswitch")) {
      report_error("XPST0003: Expected 'typeswitch' expression.");
      return nullptr;
   }

   if (not match(XPathTokenType::LPAREN)) {
      report_error("XPST0003: Expected '(' after 'typeswitch'.");
      return nullptr;
   }

   auto operand_expr = parse_expr();
   if (not operand_expr) return nullptr;

   if (not match(XPathTokenType::RPAREN)) {
      report_error("XPST0003: Expected ')' after typeswitch operand.");
      return nullptr;
   }

   std::vector<std::unique_ptr<XPathNode>> case_nodes;
   bool saw_case_clause = false;

   while (true) {
      if (not match_keyword("case")) break;

      saw_case_clause = true;

      std::string variable_name;
      if (match(XPathTokenType::DOLLAR)) {
         auto variable_qname = parse_qname_string();
         if (not variable_qname) return nullptr;
         variable_name = *variable_qname;

         if (not match_keyword("as")) {
            report_error("XPST0003: Expected 'as' after case variable name.");
            return nullptr;
         }
      }

      auto sequence_literal = collect_sequence_type(TypeContext::Typeswitch);
      if (not sequence_literal) {
         report_error("XPST0003: Case clause requires a sequence type.");
         return nullptr;
      }

      std::string sequence_type(trim_view(*sequence_literal));
      if (sequence_type.empty()) {
         report_error("XPST0003: Case clause requires a sequence type.");
         return nullptr;
      }

      if (not match_keyword("return")) {
         report_error("XPST0003: Expected 'return' in typeswitch case clause.");
         return nullptr;
      }

      auto branch_expr = parse_expr_single();
      if (not branch_expr) return nullptr;

      auto case_node = std::make_unique<XPathNode>(XQueryNodeType::TYPESWITCH_CASE);
      XPathTypeswitchCaseInfo info;
      info.variable_name = std::move(variable_name);
      info.sequence_type = std::move(sequence_type);
      case_node->set_typeswitch_case_info(std::move(info));
      case_node->add_child(std::move(branch_expr));
      case_nodes.push_back(std::move(case_node));
   }

   if (not saw_case_clause) {
      report_error("XPST0003: Typeswitch expression requires at least one case clause.");
      return nullptr;
   }

   if (not match_keyword("default")) {
      report_error("XPST0003: Typeswitch expression requires a default clause.");
      return nullptr;
   }

   std::string default_variable;
   if (match(XPathTokenType::DOLLAR)) {
      auto variable_qname = parse_qname_string();
      if (not variable_qname) return nullptr;
      default_variable = *variable_qname;
   }

   if (not match_keyword("return")) {
      report_error("XPST0003: Expected 'return' in typeswitch default clause.");
      return nullptr;
   }

   auto default_expr = parse_expr_single();
   if (not default_expr) return nullptr;

   auto typeswitch_node = std::make_unique<XPathNode>(XQueryNodeType::TYPESWITCH_EXPRESSION);
   typeswitch_node->add_child(std::move(operand_expr));

   for (auto &node : case_nodes) typeswitch_node->add_child(std::move(node));

   auto default_node = std::make_unique<XPathNode>(XQueryNodeType::TYPESWITCH_DEFAULT_CASE);
   XPathTypeswitchCaseInfo default_info;
   default_info.variable_name = std::move(default_variable);
   default_node->set_typeswitch_case_info(std::move(default_info));
   default_node->add_child(std::move(default_expr));
   typeswitch_node->add_child(std::move(default_node));

   return typeswitch_node;
}

//********************************************************************************************************************
// Parses quantified expressions using 'some' or 'every' keywords with variable bindings and a 'satisfies' condition.

std::unique_ptr<XPathNode> XPathParser::parse_quantified_expr()
{
   bool is_some = match(XPathTokenType::SOME);
   if (not is_some and not match(XPathTokenType::EVERY)) return nullptr;

   auto quant_node = std::make_unique<XPathNode>(XQueryNodeType::QUANTIFIED_EXPRESSION, is_some ? "some" : "every");

   do {
      auto binding = parse_binding(XQueryNodeType::QUANTIFIED_BINDING);
      if (not binding) return nullptr;
      quant_node->add_child(std::move(binding));
   } while (match(XPathTokenType::COMMA));

   if (not match(XPathTokenType::SATISFIES)) {
      report_error("XPST0003: Expected 'satisfies' in quantified expression");
      return nullptr;
   }

   auto condition_expr = parse_expr_single();
   if (not condition_expr) return nullptr;

   quant_node->add_child(std::move(condition_expr));
   return quant_node;
}

//********************************************************************************************************************
// Parses primary expressions including parenthesised expressions, direct and computed constructors, literals,
// numbers, variable references, function calls, and bare identifiers.

std::unique_ptr<XPathNode> XPathParser::parse_primary_expr()
{
   if (check(XPathTokenType::PERCENT)) {
      Annotations annotations;
      if (not parse_annotations(annotations)) return nullptr;
      if (not match_keyword("function")) {
         report_error("XPST0003: Expected an annotated inline function");
         return nullptr;
      }
      auto call = std::make_unique<XPathNode>(XQueryNodeType::FUNCTION_CALL);
      call->inline_function = std::make_unique<XQueryFunction>();
      if (not parse_function_body(*call->inline_function)) return nullptr;
      if (not consume_token(XPathTokenType::LPAREN, "XPST0003: Expected an inline function invocation")) {
         return nullptr;
      }
      if (not parse_arguments(*call)) return nullptr;
      return call;
   }

   if (check(XPathTokenType::DOT)) {
      auto focus = std::make_unique<XPathNode>(XQueryNodeType::LOCATION_PATH);
      focus->add_child(parse_step());
      return focus;
   }

   if (match(XPathTokenType::LPAREN)) {
      // Check for empty sequence ()
      if (check(XPathTokenType::RPAREN)) {
         advance(); // consume RPAREN
         return std::make_unique<XPathNode>(XQueryNodeType::EMPTY_SEQUENCE);
      }

      auto expr = parse_expr();
      if (not consume_token(XPathTokenType::RPAREN, "XPST0003: Expected ')' to close parenthesised expression")) {
         return nullptr;
      }
      return expr;
   }

   if (check(XPathTokenType::TAG_OPEN) or check(XPathTokenType::DIRECT_COMMENT) or check(XPathTokenType::DIRECT_PI)) {
      return parse_direct_constructor();
   }

   if (check(XPathTokenType::MAP) or check(XPathTokenType::ARRAY) or check(XPathTokenType::LBRACKET)) {
      if (language != XQL::AUTO) {
         report_error("XPST0003: Map and array constructors require version 3.1");
         return nullptr;
      }
      if (check(XPathTokenType::MAP)) return parse_map_constructor();
      return parse_array_constructor();
   }

   if (auto type = computed_constructor_type(peek())) {
      size_t next_index = current_token + 1;
      bool is_function_call = (next_index < tokens.size()) and (tokens[next_index].type IS XPathTokenType::LPAREN);
      if (not is_function_call and is_xpath(language)) {
         report_error("XPST0003: XPath does not allow computed constructors");
         return nullptr;
      }
      if (not is_function_call) return parse_computed_constructor(*type);
   }

   if (check(XPathTokenType::STRING)) {
      auto value = parse_string_literal_value();
      if (not value) return nullptr;
      return std::make_unique<XPathNode>(XQueryNodeType::LITERAL, std::move(*value));
   }

   if (check(XPathTokenType::NUMBER)) {
      std::string value(peek().text);
      advance();
      return std::make_unique<XPathNode>(XQueryNodeType::NUMBER, value);
   }

   if (check(XPathTokenType::DOLLAR)) {
      return parse_variable_reference();
   }

   if (is_function_call_ahead(current_token)) {
      return parse_function_call();
   }

   if (is_identifier_token(peek())) {
      size_t saved_index = current_token;
      auto qname = parse_qname_string();
      if (qname) return std::make_unique<XPathNode>(XQueryNodeType::LITERAL, *qname);

      current_token = saved_index;
      std::string value(peek().text);
      advance();
      return std::make_unique<XPathNode>(XQueryNodeType::LITERAL, value);
   }

   return nullptr;
}

//********************************************************************************************************************
// Parses function call expressions with optional comma-separated arguments enclosed in parentheses.

bool XPathParser::parse_arguments(XPathNode &Call)
{
   if (not check(XPathTokenType::RPAREN)) {
      do {
         auto arg = parse_expr_single();
         if (not arg) {
            if (not has_errors()) report_error("XPST0003: Expected a function argument");
            return false;
         }
         Call.add_child(std::move(arg));
      } while (match(XPathTokenType::COMMA));
   }

   if (not consume_token(XPathTokenType::RPAREN, "XPST0003: Expected ')' after function arguments")) return false;

   return true;
}

//********************************************************************************************************************

std::unique_ptr<XPathNode> XPathParser::parse_function_call()
{
   auto location = token_storage->location(peek().position);
   auto function_name = parse_qname_string();
   if (not function_name) return nullptr;

   if (not match(XPathTokenType::LPAREN)) return nullptr;

   if (is_reserved_function_name(*function_name)) {
      report_error(std::format("XPST0003: Reserved function name '{}'", *function_name));
      return nullptr;
   }

   std::string canonical_name(*function_name);
   if (active_prolog) {
      canonical_name = active_prolog->normalise_function_qname(canonical_name);
   }

   auto function_node = std::make_unique<XPathNode>(XQueryNodeType::FUNCTION_CALL, std::move(canonical_name));

   function_node->location = location;
   if (not parse_arguments(*function_node)) return nullptr;

   // Retain the cached unary operation for not#1 once the argument list has been parsed.
   if ((function_node->get_value_view() IS "not") and (function_node->child_count() IS 1)) {
      function_node->type = XQueryNodeType::UNARY_OP;
      function_node->set_cached_unary_kind(UnaryOperationKind::LOGICAL_NOT);
   }
   return function_node;
}

//********************************************************************************************************************
std::unique_ptr<XPathNode> XPathParser::parse_variable_reference()
{
   if (check(XPathTokenType::DOLLAR)) {
      advance();
      auto name = parse_qname_string();
      if (name) return std::make_unique<XPathNode>(XQueryNodeType::VARIABLE_REFERENCE, *name);
   }
   return nullptr;
}

//********************************************************************************************************************
// Share the keyword mapping between path lookahead and computed constructor parsing.

std::optional<XQueryNodeType> XPathParser::computed_constructor_type(const XPathToken &Token) const
{
   if (Token.type != XPathTokenType::IDENTIFIER) return std::nullopt;
   if (Token.text IS "element") return XQueryNodeType::COMPUTED_ELEMENT_CONSTRUCTOR;
   if (Token.text IS "attribute") return XQueryNodeType::COMPUTED_ATTRIBUTE_CONSTRUCTOR;
   if (Token.text IS "text") return XQueryNodeType::TEXT_CONSTRUCTOR;
   if (Token.text IS "comment") return XQueryNodeType::COMMENT_CONSTRUCTOR;
   if (Token.text IS "processing-instruction") return XQueryNodeType::PI_CONSTRUCTOR;
   if (Token.text IS "document") return XQueryNodeType::DOCUMENT_CONSTRUCTOR;
   return std::nullopt;
}

bool XPathParser::consume_token(XPathTokenType type, std::string_view ErrorMessage)
{
   if (match(type)) return true;
   report_error(ErrorMessage);
   return false;
}

//********************************************************************************************************************
// Parses the QName that follows constructor tokens, handling prefixed names and returning both the prefix and local
// part for later namespace resolution.

std::optional<XPathParser::ConstructorName> XPathParser::parse_constructor_qname()
{
   auto qname = parse_qname_string();
   if (not qname) return std::nullopt;

   ConstructorName name;
   auto colon = qname->find(':');
   if (colon IS qname->npos) name.LocalName = std::move(*qname);
   else {
      name.Prefix = qname->substr(0, colon);
      name.LocalName = qname->substr(colon + 1);
   }
   return name;
}

//********************************************************************************************************************
// A direct constructor can be a primary expression or a child of another direct element.

std::unique_ptr<XPathNode> XPathParser::parse_direct_constructor()
{
   if (match(XPathTokenType::DIRECT_COMMENT)) {
      auto body = previous().text;
      if (body.ends_with('-') or (body.find("--") != body.npos)) {
         report_error("XPST0003: Invalid hyphen sequence in XML comment");
         return nullptr;
      }
      auto comment = std::make_unique<XPathNode>(XQueryNodeType::COMMENT_CONSTRUCTOR);
      auto text = normalise_newlines(std::string(body));
      comment->add_child(std::make_unique<XPathNode>(XQueryNodeType::CONSTRUCTOR_CONTENT, std::move(text)));
      return comment;
   }

   if (match(XPathTokenType::DIRECT_PI)) {
      auto body = previous().text;
      auto separator = body.find_first_of(" \t\r\n");
      auto target = body.substr(0, separator);
      if (not is_valid_ncname(target) or kt::iequals(target, "xml")) {
         report_error("XPST0003: Invalid processing-instruction target");
         return nullptr;
      }

      XPathConstructorInfo instruction;
      instruction.name = target;
      auto pi = std::make_unique<XPathNode>(XQueryNodeType::PI_CONSTRUCTOR);
      pi->set_constructor_info(std::move(instruction));
      auto data = body.find_first_not_of(" \t\r\n", separator);
      if (data != body.npos) {
         auto text = normalise_newlines(std::string(body.substr(data)));
         pi->add_child(std::make_unique<XPathNode>(XQueryNodeType::CONSTRUCTOR_CONTENT, std::move(text)));
      }
      return pi;
   }

   auto valid_literal = [&](std::string_view Text) {
      if ((Text.find('&') IS Text.npos) or (validate_references(XMF::WELL_FORMED, Text, {}) IS ERR::Okay)) return true;
      if (has_invalid_character_reference(Text)) report_error("XQST0090: Invalid XML character reference");
      else report_error("XPST0003: Malformed reference in direct constructor");
      return false;
   };

   if (not consume_token(XPathTokenType::TAG_OPEN, "XPST0003: Expected '<' to start direct constructor")) {
      return nullptr;
   }

   auto element_node = std::make_unique<XPathNode>(XQueryNodeType::DIRECT_ELEMENT_CONSTRUCTOR);
   XPathConstructorInfo info;

   auto element_name = parse_constructor_qname();
   if (not element_name) return nullptr;

   info.prefix = element_name->Prefix;
   info.name = element_name->LocalName;

   auto outer_prolog = active_prolog;
   auto restore = kt::Defer([&] { active_prolog = outer_prolog; });
   std::vector<XPathConstructorAttribute> attributes;

   while (not check(XPathTokenType::TAG_CLOSE) and !check(XPathTokenType::EMPTY_TAG_CLOSE)) {
      if (is_at_end()) {
         report_error("XPST0003: Unexpected end of input in direct constructor start tag");
         return nullptr;
      }

      if (previous().position + previous().length IS peek().position) {
         report_error("XPST0003: Expected whitespace before attribute name");
         return nullptr;
      }

      auto attribute_name = parse_constructor_qname();
      if (not attribute_name) return nullptr;

      XPathConstructorAttribute attribute;
      attribute.prefix = attribute_name->Prefix;
      attribute.name = attribute_name->LocalName;
      attribute.is_namespace_declaration = (attribute.prefix.empty() and attribute.name IS "xmlns") or
         (attribute.prefix IS "xmlns");

      if (not consume_token(XPathTokenType::EQUALS, "XPST0003: Expected '=' after attribute name")) {
         return nullptr;
      }

      if (not check(XPathTokenType::STRING)) {
         report_error("XPST0003: Expected quoted attribute value in direct constructor");
         return nullptr;
      }

      auto &attribute_token = tokens[current_token];
      advance();

      auto parts = std::move(attribute_token.attribute_value_parts);
      if (parts.empty()) {
         XPathAttributeValuePart literal_part;
         literal_part.is_expression = false;
         if (attribute_token.text_kind == TokenTextKind::BorrowedInput) {
            std::string_view literal_text = attribute_token.text;
            if (!token_storage) token_storage = std::make_shared<TokenBuffer>();
            literal_text = token_storage->write_copy(literal_text);
            literal_part.text = literal_text;
            literal_part.text_kind = TokenTextKind::ArenaOwned;
         } else {
            literal_part.text = attribute_token.text;
            literal_part.text_kind = attribute_token.text_kind;
         }
         parts.push_back(std::move(literal_part));
      }

      for (const auto &part : parts) {
         if (not part.is_expression and not valid_literal(part.text)) return nullptr;
      }

      // Kind tests check names during parsing. Keep literal declarations local to this constructor.
      if (attribute.is_namespace_declaration and (parts.size() IS 1) and not parts.front().is_expression) {
         if (active_prolog IS outer_prolog) {
            active_prolog = std::make_shared<XQueryProlog>();
            active_prolog->parent_prolog = outer_prolog;
         }
         if (decode_references(XMF::NIL, parts.front().text, attribute.namespace_uri) != ERR::Okay) return nullptr;
         if (attribute.prefix.empty()) active_prolog->default_element_namespace_uri = attribute.namespace_uri;
         else active_prolog->declare_namespace(attribute.name, attribute.namespace_uri, nullptr);
      }

      attribute.value_storage = token_storage;
      attribute.value_parts = std::move(parts);
      attributes.push_back(std::move(attribute));
   }

   // A template can refer to a prefix declared later on the same start tag.
   for (auto &attribute : attributes) {
      for (size_t index = 0; index < attribute.value_parts.size(); ++index) {
         auto &part = attribute.value_parts[index];
         if (not part.is_expression) continue;
         auto expr = parse_embedded_expr(part);
         if (not expr) return nullptr;
         attribute.set_expression_for_part(index, std::move(expr));
      }
   }

   if (check(XPathTokenType::EMPTY_TAG_CLOSE)) {
      (void)match(XPathTokenType::EMPTY_TAG_CLOSE);
      info.attributes = std::move(attributes);
      element_node->set_constructor_info(std::move(info));
      return element_node;
   }

   if (not consume_token(XPathTokenType::TAG_CLOSE, "XPST0003: Expected '>' to close start tag")) {
      return nullptr;
   }

   info.attributes = std::move(attributes);

   std::string text_buffer;
   bool contains_cdata = false;

   auto flush_text = [&]() {
      if (text_buffer.empty()) return;
      auto text_node = std::make_unique<XPathNode>(XQueryNodeType::CONSTRUCTOR_CONTENT, text_buffer);
      text_node->contains_cdata = contains_cdata;
      element_node->add_child(std::move(text_node));
      text_buffer.clear();
      contains_cdata = false;
   };

   while (not check(XPathTokenType::CLOSE_TAG_OPEN)) {
      if (is_at_end()) {
         report_error("XPST0003: Unexpected end of input in direct constructor content");
         return nullptr;
      }

      if (check(XPathTokenType::TAG_OPEN)) {
         flush_text();
         auto child = parse_direct_constructor();
         if (not child) return nullptr;
         element_node->add_child(std::move(child));
         continue;
      }

      if (check(XPathTokenType::DIRECT_PI) or check(XPathTokenType::DIRECT_COMMENT)) {
         flush_text();
         auto child = parse_direct_constructor();
         if (not child) return nullptr;
         auto content = std::make_unique<XPathNode>(XQueryNodeType::CONSTRUCTOR_CONTENT);
         content->add_child(std::move(child));
         element_node->add_child(std::move(content));
         continue;
      }

      if (match(XPathTokenType::CDATA)) {
         if (previous().text.empty()) continue;
         contains_cdata = true;
         // Adjacent text will be decoded together. Protect literal ampersands in the CDATA section.
         for (char ch : previous().text) {
            if (ch IS '&') text_buffer += "&amp;";
            else text_buffer += ch;
         }
         continue;
      }

      if (check(XPathTokenType::LBRACE)) {
         flush_text();
         auto expr = parse_enclosed_expr();
         if (not expr) return nullptr;
         auto content_node = std::make_unique<XPathNode>(XQueryNodeType::CONSTRUCTOR_CONTENT);
         content_node->add_child(std::move(expr));
         element_node->add_child(std::move(content_node));
         continue;
      }

      if (not match(XPathTokenType::TEXT_CONTENT)) {
         report_error("XPST0003: Unexpected markup or unescaped '}' in direct constructor");
         return nullptr;
      }
      if (not valid_literal(previous().text)) return nullptr;
      text_buffer += previous().text;
   }

   flush_text();
   advance(); // consume '</'
   if (previous().position + previous().length != peek().position) {
      report_error("XPST0003: Expected element name immediately after '</'");
      return nullptr;
   }

   auto closing_name = parse_constructor_qname();
   if (not closing_name) return nullptr;

   if (not consume_token(XPathTokenType::TAG_CLOSE, "XPST0003: Expected '>' to close end tag")) {
      return nullptr;
   }

   if (not (closing_name->Prefix IS info.prefix and closing_name->LocalName IS info.name)) {
      report_error("XPST0003: Mismatched closing tag in direct constructor");
      return nullptr;
   }

   element_node->set_constructor_info(std::move(info));
   return element_node;
}

//********************************************************************************************************************

std::unique_ptr<XPathNode> XPathParser::parse_enclosed_expr(bool AllowEmpty)
{
   if (not consume_token(XPathTokenType::LBRACE, "XPST0003: Expected '{' to begin expression")) {
      return nullptr;
   }

   if (AllowEmpty and match(XPathTokenType::RBRACE)) {
      return std::make_unique<XPathNode>(XQueryNodeType::EMPTY_SEQUENCE);
   }

   auto expr = parse_expr();
   if (not expr) {
      if (not has_errors()) report_error("XPST0003: Expected an enclosed expression");
      return nullptr;
   }

   if (not consume_token(XPathTokenType::RBRACE, "XPST0003: Expected '}' to close expression")) {
      return nullptr;
   }

   return expr;
}

//********************************************************************************************************************
// Bind variables once in the outer tree, where the enclosing function parameters and local bindings are visible.

std::unique_ptr<XPathNode> XPathParser::parse_embedded_expr(XPathAttributeValuePart &Part)
{
   XPathParser embedded_parser;
   embedded_parser.prepare_tokens({ language, xml_edition, token_storage, std::move(Part.expression) });
   embedded_parser.xquery_literals = true;
   embedded_parser.parsing_try = parsing_try;
   embedded_parser.active_prolog = active_prolog;
   auto expr = embedded_parser.parse_expr();
   if (embedded_parser.has_errors()) {
      for (const auto &message : embedded_parser.get_errors()) report_error(message);
      return nullptr;
   }
   if (not expr or not embedded_parser.is_at_end()) {
      report_error("XPST0003: Expected a complete expression in attribute template");
      return nullptr;
   }

   return expr;
}

//********************************************************************************************************************
// All computed constructors enclose their content in braces. Elements, attributes and processing
// instructions also accept a literal name or an enclosed name expression before the content.

std::unique_ptr<XPathNode> XPathParser::parse_computed_constructor(XQueryNodeType Type)
{
   advance();
   auto node = std::make_unique<XPathNode>(Type);
   bool allow_empty = (Type IS XQueryNodeType::COMPUTED_ELEMENT_CONSTRUCTOR) or
      (Type IS XQueryNodeType::COMPUTED_ATTRIBUTE_CONSTRUCTOR) or (Type IS XQueryNodeType::PI_CONSTRUCTOR);
   if (allow_empty) {
      XPathConstructorInfo info;
      if (check(XPathTokenType::LBRACE)) {
         auto name_expr = parse_enclosed_expr();
         if (not name_expr) return nullptr;
         node->set_name_expression(std::move(name_expr));
      }
      else if (Type IS XQueryNodeType::PI_CONSTRUCTOR) {
         if (not is_identifier_token(peek())) {
            report_error("XPST0003: Expected processing-instruction target");
            return nullptr;
         }
         info.name = peek().text;
         advance();
         if (check(XPathTokenType::COLON)) {
            report_error("XPST0003: Processing-instruction target must be an NCName");
            return nullptr;
         }
      }
      else {
         auto name = parse_constructor_qname();
         if (not name) return nullptr;
         info.prefix = std::move(name->Prefix);
         info.name = std::move(name->LocalName);
      }
      node->set_constructor_info(std::move(info));
   }

   auto content_expr = parse_enclosed_expr(allow_empty);
   if (not content_expr) return nullptr;

   auto content_node = std::make_unique<XPathNode>(XQueryNodeType::CONSTRUCTOR_CONTENT);
   content_node->add_child(std::move(content_expr));
   node->add_child(std::move(content_node));
   return node;
}

//********************************************************************************************************************
// Parses XQuery 3.0 map constructors of the form map { ExprSingle : ExprSingle, ... }.

std::unique_ptr<XPathNode> XPathParser::parse_map_constructor()
{
   if (not match(XPathTokenType::MAP)) return nullptr;

   auto node = std::make_unique<XPathNode>(XQueryNodeType::MAP_CONSTRUCTOR);

   if (not consume_token(XPathTokenType::LBRACE, "XPST0003: Expected '{' after 'map'")) {
      return nullptr;
   }

   if (match(XPathTokenType::RBRACE)) return node;

   while (true) {
      auto key_expr = parse_expr_single();
      if (not key_expr) return nullptr;

      if (not match(XPathTokenType::COLON)) {
         report_error("XPST0003: Map constructor requires ':' between key and value");
         return nullptr;
      }

      auto value_expr = parse_expr_single();
      if (not value_expr) return nullptr;

      XPathMapConstructorEntry entry;
      entry.key_expression = std::move(key_expr);
      entry.value_expression = std::move(value_expr);
      node->add_map_entry(std::move(entry));

      if (match(XPathTokenType::COMMA)) {
         if (check(XPathTokenType::RBRACE)) {
            report_error("XPST0003: Map constructor cannot end with a trailing comma");
            return nullptr;
         }
         continue;
      }

      break;
   }

   if (not match(XPathTokenType::RBRACE)) {
      report_error("XPST0003: Expected '}' to close map constructor");
      return nullptr;
   }

   return node;
}

//********************************************************************************************************************
// Parses square array constructors and the legacy array { ExprSingle, ... } form.

std::unique_ptr<XPathNode> XPathParser::parse_array_constructor()
{
   const bool square = match(XPathTokenType::LBRACKET);
   if (not square) {
      if (not match(XPathTokenType::ARRAY)) return nullptr;
      if (not consume_token(XPathTokenType::LBRACE, "XPST0003: Expected '{' after 'array'")) return nullptr;
   }

   const auto close = square ? XPathTokenType::RBRACKET : XPathTokenType::RBRACE;
   auto node = std::make_unique<XPathNode>(XQueryNodeType::ARRAY_CONSTRUCTOR);

   if (match(close)) return node;

   while (true) {
      auto member_expr = parse_expr_single();
      if (not member_expr) return nullptr;
      node->add_array_member(std::move(member_expr));

      if (not match(XPathTokenType::COMMA)) break;

      if (check(close)) {
         report_error("XPST0003: Array constructor cannot end with a trailing comma");
         return nullptr;
      }
   }

   if (not match(close)) {
      report_error(square ? "XPST0003: Expected ']' to close array constructor" :
         "XPST0003: Expected '}' to close array constructor");
      return nullptr;
   }

   return node;
}
