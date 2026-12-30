#pragma once

#include <kotuku/system/errors.h>
#include <string>
#include <vector>
#include <memory>
#include <optional>
#include <utility>
#include <string_view>
#include <cstring>
#include <kotuku/modules/xquery.h>
#include <algorithm>
#include <array>
#include <unordered_set>
#include <unordered_map>
#include "eval/date_time_utils.h"

//*********************************************************************************************************************

enum class BinaryOperationKind {
   AND,
   OR,
   UNION,
   INTERSECT,
   EXCEPT,
   COMMA,
   CONCAT,
   SIMPLE_MAP,
   GENERAL_EQ,
   GENERAL_NE,
   GENERAL_LT,
   GENERAL_LE,
   GENERAL_GT,
   GENERAL_GE,
   VALUE_EQ,
   VALUE_NE,
   VALUE_LT,
   VALUE_LE,
   VALUE_GT,
   VALUE_GE,
   NODE_IS,
   NODE_BEFORE,
   NODE_AFTER,
   ADD,
   SUB,
   MUL,
   DIV,
   IDIV,
   MOD,
   RANGE,
   UNKNOWN
};

enum class UnaryOperationKind {
   PLUS,
   NEGATE,
   LOGICAL_NOT,
   UNKNOWN
};

[[nodiscard]] std::optional<BinaryOperationKind> lookup_binary_operator_kind(std::string_view Text);
[[nodiscard]] std::optional<UnaryOperationKind> lookup_unary_operator_kind(std::string_view Text);

enum class XPathTokenType {
   // Path operators
   SLASH,             // /
   DOUBLE_SLASH,      // //
   DOT,               // .
   DOUBLE_DOT,        // ..

   // Identifiers and literals
   IDENTIFIER,        // element names, function names
   STRING,            // quoted strings
   NUMBER,            // numeric literals
   WILDCARD,          // *

   // Brackets and delimiters
   LBRACKET,          // [
   RBRACKET,          // ]
   LPAREN,            // (
   RPAREN,            // )
   AT,                // @
   COMMA,             // ,
   SEMICOLON,         // ;
   PIPE,              // |
   CONCAT,            // ||
   PERCENT,           // %
   BANG,              // !

   // Operators
   EQUALS,            // =
   NOT_EQUALS,        // !=
   LESS_THAN,         // <
   LESS_EQUAL,        // <=
   GREATER_THAN,      // >
   GREATER_EQUAL,     // >=
   NODE_IS,           // is
   NODE_BEFORE,       // <<
   NODE_AFTER,        // >>
   EQ,                // eq
   NE,                // ne
   LT,                // lt
   LE,                // le
   GT,                // gt
   GE,                // ge

   // Boolean operators
   AND,               // and
   OR,                // or
   NOT,               // not

   // Flow keywords
   IF,                // if
   THEN,              // then
   ELSE,              // else
   FOR,               // for
   LET,               // let
   IN,                // in
   RETURN,            // return
   WHERE,             // where
   GROUP,             // group
   BY,                // by
   ORDER,             // order
   STABLE,            // stable
   ASCENDING,         // ascending
   DESCENDING,        // descending
   EMPTY,             // empty
   DEFAULT,           // default
   TYPESWITCH,        // typeswitch keyword
   CASE,              // case keyword
   DECLARE,           // declare keyword
   FUNCTION,          // function keyword
   VARIABLE,          // variable keyword
   NAMESPACE,         // namespace keyword
   EXTERNAL,          // external keyword
   BOUNDARY_SPACE,    // boundary-space keyword
   BASE_URI,          // base-uri keyword
   GREATEST,          // greatest
   LEAST,             // least
   COLLATION,         // collation
   CONSTRUCTION,      // construction
   ORDERING,          // ordering keyword used in prolog
   COPY_NAMESPACES,   // copy-namespaces keyword
   DECIMAL_FORMAT,    // decimal-format keyword
   OPTION,            // option keyword
   IMPORT,            // import keyword
   MODULE,            // module keyword
   SCHEMA,            // schema keyword
   COUNT,             // count
   SOME,              // some
   EVERY,             // every
   SATISFIES,         // satisfies
   CAST,              // cast keyword
   CASTABLE,          // castable keyword
   TREAT,             // treat keyword
   AS,                // as keyword
   INSTANCE,          // instance keyword
   OF,                // of keyword
   TO,                // to keyword
   MAP,               // map keyword (constructor)
   ARRAY,             // array keyword (constructor)

   // Arithmetic operators
   PLUS,              // +
   MINUS,             // -
   MULTIPLY,          // * (when not wildcard)
   DIVIDE,            // div
   INTEGER_DIVIDE,    // idiv
   MODULO,            // mod

   // Axis specifiers
   AXIS_SEPARATOR,    // ::
   COLON,             // :

   // Variables and functions
   DOLLAR,            // $
   ASSIGN,            // :=

   // Constructor delimiters
   LBRACE,            // {
   RBRACE,            // }
   TAG_OPEN,          // < (direct constructors)
   CLOSE_TAG_OPEN,    // </
   TAG_CLOSE,         // >
   EMPTY_TAG_CLOSE,   // />

   // Special tokens
   PRAGMA,            // (# EQName ... #)
   DIRECT_PI,         // direct processing instruction
   DIRECT_COMMENT,    // direct XML comment
   CDATA,             // literal content with no references or enclosed expressions
   TEXT_CONTENT,      // literal content inside direct constructors
   QUESTION_MARK,     // ? occurrence indicator
   LOOKUP,            // ? lookup operator
   END_OF_INPUT,
   UNKNOWN
};

// XPath Axis Types

enum class AxisType {
   CHILD,
   DESCENDANT,
   PARENT,
   ANCESTOR,
   FOLLOWING_SIBLING,
   PRECEDING_SIBLING,
   FOLLOWING,
   PRECEDING,
   ATTRIBUTE,
   NAMESPACE,
   SELF,
   DESCENDANT_OR_SELF,
   ANCESTOR_OR_SELF
};

enum class SequenceCardinality {
   ExactlyOne,
   ZeroOrOne,
   OneOrMore,
   ZeroOrMore
};

enum class SequenceItemKind {
   Atomic,
   Element,
   Attribute,
   Text,
   ProcessingInstruction,
   Node,
   Item,
   Map,
   Array,
   Function,
   EmptySequence
};

//********************************************************************************************************************
// Split expanded names without copying. The lexical part of an encoded xs:QName may include a prefix.

struct ExpandedName {
   std::string_view uri;
   std::string_view lexical;
};

inline std::optional<ExpandedName> split_expanded_name(std::string_view Name)
{
   if (not Name.starts_with("Q{")) return std::nullopt;
   auto end = Name.find('}');
   if ((end IS Name.npos) or (end + 1 IS Name.size())) return std::nullopt;
   return ExpandedName { Name.substr(2, end - 2), Name.substr(end + 1) };
}

//********************************************************************************************************************

struct XPathNode;
struct SequenceEntry;

class XPathErrorReporter {
   public:
   virtual ~XPathErrorReporter() = default;
   virtual void record_error(std::string_view Message, bool Force = false) = 0;
   virtual void record_error(std::string_view Message, const XPathNode *Node, bool Force = false) = 0;
};

// Represents a user-defined decimal format declared in the prolog.

struct DecimalFormat {
   std::string name;
   std::string decimal_separator = ".";
   std::string grouping_separator = ",";
   std::string exponent_separator = "e";
   std::string infinity = "INF";
   std::string minus_sign = "-";
   std::string nan = "NaN";
   std::string percent = "%";
   std::string per_mille = "\xE2\x80\xB0"; // UTF-8 encoding of ‰ (per-mille)
   std::string zero_digit = "0";
   std::string digit = "#";
   std::string pattern_separator = ";";
};

// Represents a user-defined XQuery function declared in the prolog.

struct XQueryFunction {
   std::string qname;
   std::vector<std::string> parameter_names;
   std::vector<std::string> parameter_types;
   std::optional<std::string> return_type;
   std::unique_ptr<XPathNode> body;
   XQL language = XQL::AUTO;
   bool is_private = false;
   bool is_external = false;
   mutable std::string cached_signature;

   [[nodiscard]] const std::string & signature() const;
};

//********************************************************************************************************************
// Heterogeneous lookup keeps stored names owned by the prolog and avoids allocating on a lookup.

struct TransparentStringHash {
   using is_transparent = void;

   [[nodiscard]] size_t operator()(std::string_view Value) const noexcept {
      return std::hash<std::string_view>{}(Value);
   }
};

struct TransparentStringEqual {
   using is_transparent = void;

   [[nodiscard]] bool operator()(std::string_view Lhs, std::string_view Rhs) const noexcept {
      return Lhs IS Rhs;
   }
};

struct FunctionKeyView {
   std::string_view qname;
   size_t arity;
};

struct FunctionKey {
   std::string qname;
   size_t arity;

   operator FunctionKeyView() const noexcept { return { qname, arity }; }
};

struct FunctionKeyHash {
   using is_transparent = void;

   [[nodiscard]] size_t operator()(FunctionKeyView Key) const noexcept {
      return TransparentStringHash{}(Key.qname) ^ (std::hash<size_t>{}(Key.arity) << 1);
   }
};

struct FunctionKeyEqual {
   using is_transparent = void;

   [[nodiscard]] bool operator()(FunctionKeyView Lhs, FunctionKeyView Rhs) const noexcept {
      return (Lhs.arity IS Rhs.arity) and (Lhs.qname IS Rhs.qname);
   }
};

// Represents a user-defined XQuery variable declared in the prolog.

struct XQueryVariable {
   std::string qname;
   std::unique_ptr<XPathNode> initializer;
   std::optional<std::string> declared_type;
   const XQueryVariable *shared_parameter = nullptr; // Owned by the immutable parent prolog.
   XQL language = XQL::AUTO;
   bool is_private = false;
   bool is_external = false;
};

// Represents an XQuery module import declaration.

struct XQueryModuleImport {
   std::string target_namespace;
   std::vector<std::string> location_hints;
};

enum class TokenTextKind {
   BorrowedInput,
   ArenaOwned
};

enum class XPathLookupSpecifierKind {
   NCName,
   Wildcard,
   IntegerLiteral,
   Expression
};

struct TokenBuffer;
struct XPathToken;

struct XPathAttributeValuePart {
   bool is_expression = false;
   std::string_view text;
   TokenTextKind text_kind = TokenTextKind::BorrowedInput;
   std::vector<XPathToken> expression;
};

struct XPathConstructorAttribute {
   std::string prefix;
   std::string name;
   std::string namespace_uri;
   bool is_namespace_declaration = false;
   std::vector<XPathAttributeValuePart> value_parts;
   std::vector<std::unique_ptr<XPathNode>> expression_parts;
   std::shared_ptr<TokenBuffer> value_storage;

   void set_expression_for_part(size_t index, std::unique_ptr<XPathNode> expr) {
      if (expression_parts.size() <= index) expression_parts.resize(index + 1);
      expression_parts[index] = std::move(expr);
   }

   [[nodiscard]] XPathNode * get_expression_for_part(size_t index) const {
      return index < expression_parts.size() ? expression_parts[index].get() : nullptr;
   }
};

struct XPathConstructorInfo {
   std::string prefix, name, namespace_uri;
   std::vector<XPathConstructorAttribute> attributes;
};

struct XPathMapConstructorEntry {
   std::unique_ptr<XPathNode> key_expression;
   std::unique_ptr<XPathNode> value_expression;
};

struct XPathLookupSpecifier {
   XPathLookupSpecifierKind kind = XPathLookupSpecifierKind::NCName;
   std::string literal_value;
   std::unique_ptr<XPathNode> expression;
};

struct XPathOrderSpecOptions {
   bool is_descending = false;
   bool has_empty_mode = false;
   bool empty_is_greatest = false;
};

struct XPathTypeswitchCaseInfo {
   std::string variable_name;
   std::string sequence_type;

   [[nodiscard]] bool has_variable() const { return !variable_name.empty(); }
   [[nodiscard]] bool has_sequence_type() const { return !sequence_type.empty(); }
};

struct SequenceTypeInfo;

inline constexpr std::string_view glErrorNamespace = "http://www.w3.org/2005/xqt-errors";

// Use expanded keys so that rebinding the prefix err cannot hide a different variable with the same spelling.
inline constexpr std::array<std::string_view, 7> glErrorVariables = {
   "Q{http://www.w3.org/2005/xqt-errors}code",
   "Q{http://www.w3.org/2005/xqt-errors}description",
   "Q{http://www.w3.org/2005/xqt-errors}value",
   "Q{http://www.w3.org/2005/xqt-errors}module",
   "Q{http://www.w3.org/2005/xqt-errors}line-number",
   "Q{http://www.w3.org/2005/xqt-errors}column-number",
   "Q{http://www.w3.org/2005/xqt-errors}additional"
};

struct XPathSourceLocation {
   uint32_t line = 0;
   uint32_t column = 0;
};

// A window clause stores its input, start test and optional end test as consecutive children.

struct XPathWindowClause {
   struct Variables {
      std::string current, position, previous, next;
   };

   Variables start, end;
   bool sliding = false;
   bool only = false;
};

struct XPathNode {
   XPathSourceLocation location;
   XQueryNodeType type;
   std::string value;
   std::string positional_variable;
   std::unique_ptr<XQueryFunction> inline_function;
   std::unique_ptr<SequenceTypeInfo> binding_type;
   std::unique_ptr<XPathWindowClause> window;
   std::vector<std::unique_ptr<XPathNode>> children;
   std::optional<XPathConstructorInfo> constructor_info;
   std::unique_ptr<XPathNode> name_expression;
   bool allowing_empty = false;
   bool order_clause_is_stable = false;
   bool contains_cdata = false;
   std::optional<XPathOrderSpecOptions> order_spec_options;
   std::optional<XPathTypeswitchCaseInfo> typeswitch_case_info;
   // Cached operator metadata populated by the parser to avoid repeated string comparisons.
   std::optional<BinaryOperationKind> cached_binary_kind;
   std::optional<UnaryOperationKind> cached_unary_kind;
   std::vector<XPathMapConstructorEntry> map_constructor_entries;
   std::vector<std::unique_ptr<XPathNode>> array_constructor_members;
   std::vector<XPathLookupSpecifier> lookup_specifiers;

   XPathNode(XQueryNodeType t, std::string v = "") : type(t), value(std::move(v)) {}

   inline void add_child(std::unique_ptr<XPathNode> child) { children.push_back(std::move(child)); }
   [[nodiscard]] inline XPathNode * get_child(size_t Index) const {
      return Index < children.size() ? children[Index].get() : nullptr;
   }
   [[nodiscard]] inline size_t child_count() const { return children.size(); }
   inline void set_constructor_info(XPathConstructorInfo info) { constructor_info = std::move(info); }
   [[nodiscard]] inline const XPathConstructorInfo * get_constructor_info() const { return constructor_info ? &(*constructor_info) : nullptr; }
   inline void set_name_expression(std::unique_ptr<XPathNode> expr) { name_expression = std::move(expr); }
   [[nodiscard]] inline XPathNode * get_name_expression() const { return name_expression.get(); }
   [[nodiscard]] inline bool has_name_expression() const { return name_expression != nullptr; }
   inline void set_typeswitch_case_info(XPathTypeswitchCaseInfo Info) { typeswitch_case_info = std::move(Info); }

   [[nodiscard]] inline const XPathTypeswitchCaseInfo * get_typeswitch_case_info() const { return typeswitch_case_info ? &(*typeswitch_case_info) : nullptr; }

   inline void set_cached_binary_kind(BinaryOperationKind Kind) { cached_binary_kind = Kind; }
   [[nodiscard]] inline bool has_cached_binary_kind() const { return cached_binary_kind.has_value(); }
   [[nodiscard]] inline std::optional<BinaryOperationKind> get_cached_binary_kind() const { return cached_binary_kind; }

   inline void set_cached_unary_kind(UnaryOperationKind Kind) { cached_unary_kind = Kind; }
   [[nodiscard]] inline bool has_cached_unary_kind() const { return cached_unary_kind.has_value(); }
   [[nodiscard]] inline std::optional<UnaryOperationKind> get_cached_unary_kind() const { return cached_unary_kind; }

   inline void add_map_entry(XPathMapConstructorEntry Entry) { map_constructor_entries.push_back(std::move(Entry)); }
   [[nodiscard]] inline size_t map_entry_count() const { return map_constructor_entries.size(); }
   [[nodiscard]] inline const XPathMapConstructorEntry * get_map_entry(size_t Index) const {
      return Index < map_constructor_entries.size() ? &map_constructor_entries[Index] : nullptr;
   }

   inline void add_array_member(std::unique_ptr<XPathNode> Member) {
      array_constructor_members.push_back(std::move(Member));
   }

   [[nodiscard]] inline size_t array_member_count() const { return array_constructor_members.size(); }

   [[nodiscard]] inline XPathNode * get_array_member(size_t Index) const {
      return Index < array_constructor_members.size() ? array_constructor_members[Index].get() : nullptr;
   }

   inline void add_lookup_specifier(XPathLookupSpecifier Specifier) {
      lookup_specifiers.push_back(std::move(Specifier));
   }

   [[nodiscard]] inline size_t lookup_specifier_count() const { return lookup_specifiers.size(); }

   [[nodiscard]] inline const XPathLookupSpecifier * get_lookup_specifier(size_t Index) const {
      return Index < lookup_specifiers.size() ? &lookup_specifiers[Index] : nullptr;
   }

   [[nodiscard]] inline std::string_view get_value_view() const { return value; }

   inline void set_order_spec_options(XPathOrderSpecOptions Options) {
      order_spec_options = std::move(Options);
   }

   [[nodiscard]] inline bool has_order_spec_options() const {
      return order_spec_options.has_value();
   }

   [[nodiscard]] inline const XPathOrderSpecOptions * get_order_spec_options() const {
      return order_spec_options ? &(*order_spec_options) : nullptr;
   }
};

//********************************************************************************************************************
// XPath Tokenization Infrastructure

struct TokenBuffer {
   std::vector<size_t> line_breaks;
   XPathSourceLocation origin { 1, 1 };

   XPathSourceLocation location(size_t Position) const {
      auto line = std::lower_bound(line_breaks.begin(), line_breaks.end(), Position);
      if (line IS line_breaks.begin()) return { origin.line, origin.column + uint32_t(Position) };
      return { origin.line + uint32_t(line - line_breaks.begin()), uint32_t(Position - line[-1]) };
   }

   std::string_view write_copy(std::string_view Text) {
      if (Text.empty()) return std::string_view();
      ensure_capacity(Text.size());
      Chunk &chunk = chunks.back();
      char *start = chunk.data.get() + chunk.size;
      std::memcpy(start, Text.data(), Text.size());
      chunk.size += Text.size();
      return std::string_view(start, Text.size());
   }

   void reset() {
      origin = { 1, 1 };
      chunks.clear();
      next_chunk_capacity = initial_reserve_bytes;
   }

   private:
   struct Chunk {
      std::unique_ptr<char[]> data;
      size_t capacity;
      size_t size;
   };

   static constexpr size_t initial_reserve_bytes = 4096;

   void ensure_capacity(size_t AdditionalBytes) {
      if (chunks.empty()) {
         allocate_chunk(AdditionalBytes > initial_reserve_bytes ? AdditionalBytes : initial_reserve_bytes);
         return;
      }

      Chunk &chunk = chunks.back();
      if ((chunk.capacity - chunk.size) >= AdditionalBytes) return;

      size_t required = AdditionalBytes;
      size_t new_capacity = next_chunk_capacity;
      if (new_capacity < required) {
         while (new_capacity < required) new_capacity *= 2;
      }
      allocate_chunk(new_capacity);
   }

   void allocate_chunk(size_t Capacity) {
      Chunk chunk;
      chunk.data = std::make_unique<char[]>(Capacity);
      chunk.capacity = Capacity;
      chunk.size = 0;
      chunks.push_back(std::move(chunk));
      next_chunk_capacity = Capacity * 2;
   }

   std::vector<Chunk> chunks;
   size_t next_chunk_capacity = initial_reserve_bytes;
};

struct XPathToken {
   XPathTokenType type = XPathTokenType::UNKNOWN;
   std::string_view text;
   size_t position = 0;
   size_t length = 0;
   TokenTextKind text_kind = TokenTextKind::BorrowedInput;
   std::vector<XPathAttributeValuePart> attribute_value_parts;

   XPathToken() = default;

   XPathToken(XPathTokenType Type, std::string_view Text, size_t Position = 0, size_t Length = 0, TokenTextKind Kind = TokenTextKind::BorrowedInput)
      : type(Type), text(Text), position(Position), length(Length), text_kind(Kind) {}
};

inline bool is_xpath(XQL Language)
{
   return (Language IS XQL::XP20) or (Language IS XQL::XP30);
}

struct TokenBlock {
   XQL language = XQL::AUTO;
   int xml_edition = 0;
   std::shared_ptr<TokenBuffer> storage = std::make_shared<TokenBuffer>();
   std::vector<XPathToken> tokens;

   void ensure_storage() {
      if (!storage) storage = std::make_shared<TokenBuffer>();
   }

   std::string_view write_copy(std::string_view Text) {
      ensure_storage();
      return storage->write_copy(Text);
   }
};

extern std::string_view keyword_from_token_type(XPathTokenType Type);

//********************************************************************************************************************

class XPathTokeniser {
   private:
   XQL language;
   int xml_edition;
   std::string_view input;
   size_t position;
   size_t length;

   [[nodiscard]] bool is_alpha(char c) const;
   [[nodiscard]] bool is_digit(char c) const;
   [[nodiscard]] bool is_alnum(char c) const;
   [[nodiscard]] bool is_whitespace(char c) const;
   [[nodiscard]] bool is_name_start_char(char c) const;
   [[nodiscard]] bool is_name_char(char c) const;

   void scan_tokens(TokenBlock &Block, unsigned TemplateDepth);
   bool scan_ncname();
   bool skip_comment();
   XPathToken scan_identifier(const std::vector<XPathToken> &Tokens);
   XPathToken scan_pragma();
   XPathToken scan_number();
   XPathToken scan_string(char QuoteChar, TokenBlock &Block);
   bool scan_constructor_text(TokenBlock &Block);
   XPathToken scan_attribute_value(char QuoteChar, TokenBlock &Block, unsigned TemplateDepth);
   XPathToken scan_operator();

   [[nodiscard]] char peek(size_t offset = 0) const;
   void skip_whitespace();
   [[nodiscard]] bool match(std::string_view Str);

   public:
   explicit XPathTokeniser(XQL Language = XQL::AUTO, int Edition = 0)
      : language(Language), xml_edition(Edition), position(0), length(0) {}

   TokenBlock tokenize(std::string_view XPath);
   TokenBlock tokenize(std::string_view XPath, TokenBlock Block);
   [[nodiscard]] char current() const;
   void advance();
};

//********************************************************************************************************************

struct XQueryProlog;
struct XQueryModuleCache;

struct CompiledXQuery {
   XQL language = XQL::AUTO;
   std::unique_ptr<XPathNode> result_expression;
   // Non-owning references into the statement, helper and prolog, checked after host registration and imports.
   std::vector<const XPathNode *> try_calls;
   std::vector<std::pair<std::string, XQueryNodeType>> free_variables;
   std::vector<std::pair<std::string, XQueryNodeType>> result_free_variables;
   std::unique_ptr<XPathNode> expression;
   std::shared_ptr<XQueryProlog> prolog;
   std::weak_ptr<XQueryModuleCache> module_cache;  // weak_ptr to break circular reference with XQueryModuleCache::modules
   std::string error_msg;

   // A mapped URI can have the same spelling as an independently resolved file path.
   enum class DocumentSource { File, Mapped };
   ankerl::unordered_dense::map<std::pair<URI_STR, DocumentSource>, extXML *> XMLCache;

   CompiledXQuery() = default;
   CompiledXQuery(CompiledXQuery &&Source) noexcept { *this = std::move(Source); }
   CompiledXQuery &operator=(CompiledXQuery &&Source) noexcept {
      if (this IS &Source) return *this;

      clear_xml_cache();

      language = Source.language;
      result_expression = std::move(Source.result_expression);
      try_calls = std::move(Source.try_calls);
      free_variables = std::move(Source.free_variables);
      result_free_variables = std::move(Source.result_free_variables);
      expression     = std::move(Source.expression);
      prolog         = std::move(Source.prolog);
      module_cache   = std::move(Source.module_cache);
      error_msg      = std::move(Source.error_msg);
      XMLCache       = std::move(Source.XMLCache);
      Source.XMLCache.clear();

      return *this;
   }
   CompiledXQuery(const CompiledXQuery &) = delete;
   CompiledXQuery &operator=(const CompiledXQuery &) = delete;

   ~CompiledXQuery() {
      clear_xml_cache();
   }

   void clear_xml_cache() {
      for (auto &entry : XMLCache) {
         if (entry.second) FreeResource(entry.second);
      }
      XMLCache.clear();
   }

   XQF feature_flags() const;
};

//********************************************************************************************************************
// Utilised to cache imported XQuery modules (compiled query result).

class extXQuery;
class XPathEvaluator;

struct XQueryModuleCache {
   extXQuery *query = nullptr;
   std::string base_path;
   ankerl::unordered_dense::map<std::string, std::shared_ptr<CompiledXQuery>> modules;
   std::unordered_set<std::string> loading_in_progress;

   using Libraries = std::vector<std::shared_ptr<XQueryProlog>>;
   ankerl::unordered_dense::map<const XQueryModuleImport *, Libraries> resolved_imports;
   bool validate_imports(const XQueryProlog &, XPathEvaluator &);
   std::span<const std::shared_ptr<XQueryProlog>> libraries_for(const XQueryModuleImport &) const;

   private:
   Libraries load_import(const XQueryModuleImport &, const XQueryProlog &, XPathEvaluator &);
   CompiledXQuery * load_library(const std::string &, const std::string &, XPathEvaluator &);
};

//********************************************************************************************************************
// XPath Parser

class XPathParser {
   private:
   std::vector<XPathToken> tokens;
   size_t current_token;
   XQL language = XQL::AUTO;
   int xml_edition = 0;
   bool xquery_literals = false;
   bool parsing_try = false;
   void prepare_tokens(TokenBlock TokenList);
   void collect_variable_references(CompiledXQuery &Query, XPathNode *Expression, const XQueryProlog *Base,
      bool ResultExpression);

   // Grammar rule methods
   std::unique_ptr<XPathNode> parse_expr();
   std::unique_ptr<XPathNode> parse_expr_single();
   std::unique_ptr<XPathNode> parse_binding(XQueryNodeType Kind);
   std::unique_ptr<XPathNode> parse_window_clause();
   std::unique_ptr<XPathNode> parse_flwor_expr();
   std::unique_ptr<XPathNode> parse_where_clause();
   std::unique_ptr<XPathNode> parse_group_clause();
   bool parse_key_collation();
   std::unique_ptr<XPathNode> parse_order_clause(bool StartsWithStable);
   std::unique_ptr<XPathNode> parse_order_spec();
   std::unique_ptr<XPathNode> parse_count_clause();
   std::unique_ptr<XPathNode> parse_or_expr();
   std::unique_ptr<XPathNode> parse_and_expr();
   std::unique_ptr<XPathNode> parse_comparison_expr();
   std::unique_ptr<XPathNode> parse_concat_expr();
   std::unique_ptr<XPathNode> parse_instance_of_expr();
   std::unique_ptr<XPathNode> parse_range_expr();
   std::unique_ptr<XPathNode> parse_additive_expr();
   std::unique_ptr<XPathNode> parse_multiplicative_expr();
   std::unique_ptr<XPathNode> parse_cast_expr();
   std::unique_ptr<XPathNode> parse_unary_expr();
   std::unique_ptr<XPathNode> parse_intersect_expr();
   std::unique_ptr<XPathNode> parse_union_expr();
   std::unique_ptr<XPathNode> parse_simple_map_expr();
   std::unique_ptr<XPathNode> parse_extension_expr();
   std::unique_ptr<XPathNode> parse_path_expr();
   std::unique_ptr<XPathNode> parse_filter_expr();
   std::unique_ptr<XPathNode> parse_if_expr();
   std::unique_ptr<XPathNode> parse_try_catch_expr();
   std::unique_ptr<XPathNode> parse_typeswitch_expr();
   std::unique_ptr<XPathNode> parse_quantified_expr();
   std::unique_ptr<XPathNode> parse_step_expr();
   std::unique_ptr<XPathNode> parse_step();
   std::unique_ptr<XPathNode> parse_node_test();
   [[nodiscard]] bool kind_test_ahead() const;
   std::optional<std::string> parse_kind_test();
   std::unique_ptr<XPathNode> parse_predicate();
   std::unique_ptr<XPathNode> parse_predicate_value();
   std::unique_ptr<XPathNode> parse_primary_expr();
   std::unique_ptr<XPathNode> parse_function_call();
   std::unique_ptr<XPathNode> parse_variable_reference();
   std::unique_ptr<XPathNode> parse_direct_constructor();
   std::unique_ptr<XPathNode> parse_computed_constructor(XQueryNodeType Type);
   std::unique_ptr<XPathNode> parse_map_constructor();
   std::unique_ptr<XPathNode> parse_array_constructor();
   std::unique_ptr<XPathNode> parse_lookup_expression(std::unique_ptr<XPathNode> Base);
   std::unique_ptr<XPathNode> parse_enclosed_expr(bool AllowEmpty = false);
   std::unique_ptr<XPathNode> parse_embedded_expr(XPathAttributeValuePart &Part);

   // Prolog parsing helpers
   bool parse_version_decl();
   bool parse_context_decl(XQueryProlog &Prolog);
   void parse_prolog(XQueryProlog &Prolog);
   bool parse_module_decl(XQueryProlog &prolog);
   bool parse_declare_statement(XQueryProlog &prolog);
   bool parse_namespace_decl(XQueryProlog &prolog);
   bool parse_default_namespace_decl(XQueryProlog &prolog, bool IsFunctionNamespace);
   bool parse_default_collation_decl(XQueryProlog &prolog);
   struct Annotations {
      bool is_private = false;
      unsigned visibility_count = 0;
   };

   bool parse_annotations(Annotations &Result);
   bool parse_variable_decl(XQueryProlog &Prolog, bool Private);
   bool parse_function_decl(XQueryProlog &Prolog, bool Private);
   bool parse_function_body(XQueryFunction &Function);
   bool parse_arguments(XPathNode &Call);
   bool parse_boundary_space_decl(XQueryProlog &prolog);
   bool parse_base_uri_decl(XQueryProlog &prolog);
   bool parse_construction_decl(XQueryProlog &prolog);
   bool parse_ordering_decl(XQueryProlog &prolog);
   bool parse_empty_order_decl(XQueryProlog &prolog);
   bool parse_copy_namespaces_decl(XQueryProlog &prolog);
   bool parse_decimal_format_decl(XQueryProlog &Prolog, bool Default);
   bool parse_option_decl(XQueryProlog &prolog);
   bool parse_import_statement(XQueryProlog &prolog);
   bool parse_import_module_decl(XQueryProlog &prolog);
   bool parse_import_schema_decl();
   std::optional<std::string> parse_qname_string(bool AllowWildcard = false);
   std::optional<std::string> parse_ncname();
   std::optional<std::string> parse_string_literal_value();

   inline std::optional<std::string> parse_uri_literal() {
      return parse_string_literal_value();
   }

   // Consumes any declaration separators (semicolons) and returns true if any were found.

   inline bool consume_declaration_separator() {
      if (language != XQL::AUTO) return match(XPathTokenType::SEMICOLON);
      bool consumed = false;
      while (match(XPathTokenType::SEMICOLON)) consumed = true;
      return consumed;
   }

   enum class TypeContext { Expression, Declaration, Typeswitch };
   std::optional<std::string> collect_sequence_type(TypeContext Context = TypeContext::Expression,
      bool ItemOnly = false);
   std::optional<std::string> parse_declared_type();
   std::optional<std::string> type_namespace_uri(std::string_view Name);
   std::optional<std::string> resolve_atomic_type(std::string_view Name);

   // Utility methods
   [[nodiscard]] inline bool check(XPathTokenType type) const {
      return peek().type IS type;
   }

   [[nodiscard]] bool has_qname_suffix(size_t Index, bool AllowWildcard = false) const;
   [[nodiscard]] bool is_function_call_ahead(size_t Index) const;

   [[nodiscard]] inline bool match(XPathTokenType type) {
      if (check(type)) {
         advance();
         return true;
      }
      return false;
   }

   bool check_keyword(std::string_view Keyword) const;
   bool match_keyword(std::string_view Keyword);

   // Returns true if the given keyword token type can function as an identifier
   // in name contexts (element names, attribute names, function names, etc.).
   // All XPath/XQuery keywords are valid XML names and should be permitted.

   [[nodiscard]] inline bool is_keyword_acceptable_as_identifier(XPathTokenType Type) const {
      return not keyword_from_token_type(Type).empty();
   }

   // Helper that treats keyword tokens as identifiers in name contexts.
   // Use this for steps, function names, predicates, and variable bindings, where keywords are valid identifiers.
   // All XPath/XQuery keywords can function as element/attribute names since they are valid XML NCNames.

   bool is_identifier_token(const XPathToken &Token) const {
      if (Token.type IS XPathTokenType::IDENTIFIER) return true;
      return is_keyword_acceptable_as_identifier(Token.type);
   }

   [[nodiscard]] std::optional<XQueryNodeType> computed_constructor_type(const XPathToken &Token) const;

   // Lightweight representation of a QName recognised within constructor syntax.

   struct ConstructorName {
      std::string Prefix;
      std::string LocalName;
   };

   std::optional<ConstructorName> parse_constructor_qname();
   bool consume_token(XPathTokenType, std::string_view);
   std::optional<XPathLookupSpecifier> parse_lookup_specifier();

   [[nodiscard]] inline const XPathToken & peek() const {
      return current_token < tokens.size() ? tokens[current_token] : tokens.back(); // END_OF_INPUT
   }

   [[nodiscard]] inline const XPathToken & previous() const {
      return tokens[current_token - 1];
   }

   [[nodiscard]] inline bool is_at_end() const {
      return peek().type IS XPathTokenType::END_OF_INPUT;
   }

   inline void advance() {
      if (!is_at_end()) current_token++;
   }

   [[nodiscard]] inline bool is_step_start_token(XPathTokenType type) const {
      // Structural tokens that start steps
      if (type IS XPathTokenType::DOT or
          type IS XPathTokenType::DOUBLE_DOT or
          type IS XPathTokenType::AT or
          type IS XPathTokenType::WILDCARD or
          type IS XPathTokenType::MULTIPLY or
          type IS XPathTokenType::IDENTIFIER) {
         return true;
      }

      // All keyword tokens can start steps (as element names)
      return is_keyword_acceptable_as_identifier(type);
   }

   // Node creation helpers
   std::unique_ptr<XPathNode> create_binary_op(std::unique_ptr<XPathNode> Left, const XPathToken &Op, std::unique_ptr<XPathNode> Right);
   std::unique_ptr<XPathNode> create_unary_op(const XPathToken &Op, std::unique_ptr<XPathNode> Operand);

   public:
   XPathParser() : current_token(0) {}

   CompiledXQuery parse(TokenBlock TokenList, const std::shared_ptr<XQueryProlog> &BaseProlog = {},
      bool ResultExpression = false);

   // Error handling

   inline void report_error(std::string_view Message) { errors.emplace_back(Message); }
   [[nodiscard]] inline bool has_errors() const { return !errors.empty(); }
   inline const std::vector<std::string> & get_errors() const { return errors; }

   private:
   std::vector<std::string> errors;
   std::shared_ptr<XQueryProlog> active_prolog;
   std::shared_ptr<TokenBuffer> token_storage;
};

//*********************************************************************************************************************

class extXQuery : public objXQuery {
public:
   ankerl::unordered_dense::map<std::string, std::string, TransparentStringHash, TransparentStringEqual> Variables;
   ankerl::unordered_dense::map<std::string, std::string> ModuleLocations;
   ankerl::unordered_dense::map<std::string, std::string> DocumentLocations;
   ankerl::unordered_dense::map<std::string, FUNCTION> RegisteredFunctions;
   FUNCTION Callback;
   FUNCTION ResolveVariable;
   CompiledXQuery ParseResult; // Result of parsing the query.
   std::shared_ptr<XQueryModuleCache> ModuleCache; // Strong reference; ParseResult.module_cache is weak to break cycles
   std::shared_ptr<XQueryProlog> SharedProlog;
   OBJECTID PrologID = 0;
   std::vector<OBJECTID> ExternalDocuments;
   XPathVal Result; // Result of the last execution.
   std::vector<std::unique_ptr<XTag>> ConstructedNodes; // Keeps constructed-node results alive after evaluation.
   kt::vector<std::string> ListVariables; // List of variable names.
   kt::vector<std::string> ListFunctions; // List of function names.
   std::string ResultString; // Cached string representation of the result.
   extXML *XML; // During query execution, the context XML document.
   bool StatementSet = false;
   bool StaleBuild = true; // If true, the compiled query needs to be rebuilt.

   extXQuery() noexcept : extXQuery(nullptr, 0) { }
   extXQuery(objMetaClass *Class, OBJECTID UID) noexcept : objXQuery(Class, UID) {
      Language = XQL::AUTO;
      XmlEdition = 0;
   }

   ~extXQuery();
};

//********************************************************************************************************************
// If an XQuery expression contains a prolog, it will be parsed into this structure and maintained in the XPathNode
// prolog field.

struct XQueryProlog {
   XQueryProlog();

   std::shared_ptr<XQueryProlog> parent_prolog;

   struct CopyNamespaces {
      bool preserve = true;
      bool inherit = true;
   } copy_namespaces;

   struct ExportValidationResult {
      bool valid = true;
      std::string error_message;
      std::string problematic_qname;
      bool is_function = false;  // true if problematic item is a function, false if variable
   };

   enum class BoundarySpace { Preserve, Strip } boundary_space = BoundarySpace::Strip;
   enum class ConstructionMode { Preserve, Strip } construction_mode = ConstructionMode::Strip;
   enum class OrderingMode { Ordered, Unordered } ordering_mode = OrderingMode::Ordered;
   enum class EmptyOrder { Greatest, Least } empty_order = EmptyOrder::Greatest;

   ankerl::unordered_dense::map<std::string, uint32_t, TransparentStringHash, TransparentStringEqual> declared_namespaces;
   ankerl::unordered_dense::map<std::string, std::string, TransparentStringHash, TransparentStringEqual> declared_namespace_uris;
   ankerl::unordered_dense::map<std::string, XQueryVariable, TransparentStringHash, TransparentStringEqual> variables;
   ankerl::unordered_dense::map<FunctionKey, XQueryFunction, FunctionKeyHash, FunctionKeyEqual> functions;
   ankerl::unordered_dense::map<std::string, DecimalFormat> decimal_formats;
   ankerl::unordered_dense::map<std::string, std::string> options;

   std::optional<XQueryVariable> context_item;
   std::vector<XQueryModuleImport> module_imports;

   std::optional<uint32_t> default_element_namespace;
   std::optional<uint32_t> default_function_namespace;
   std::optional<std::string> default_element_namespace_uri;
   std::optional<std::string> default_function_namespace_uri;
   std::string module_location;
   std::optional<std::string> module_namespace_uri;
   std::optional<std::string> module_namespace_prefix;

   std::string static_base_uri;
   std::string default_collation;

   bool is_library_module = false;
   bool static_base_uri_declared = false;
   bool default_collation_declared = false;
   bool boundary_space_declared = false;
   bool construction_declared = false;
   bool ordering_declared = false;
   bool empty_order_declared = false;
   bool copy_namespaces_declared = false;
   bool default_decimal_format_declared = false;

   bool declare_namespace(std::string_view prefix, std::string_view uri, extXML *document);
   bool declare_variable(std::string_view qname, XQueryVariable variable);
   bool declare_function(XQueryFunction function);
   bool declare_module_import(XQueryModuleImport import_decl, std::string *error_message = nullptr);
   [[nodiscard]] bool validate_library_exports() const;
   [[nodiscard]] ExportValidationResult validate_library_exports_detailed() const;
   [[nodiscard]] const XQueryFunction * find_function(std::string_view qname, size_t arity) const;
   [[nodiscard]] const XQueryVariable * find_variable(std::string_view qname) const;
   [[nodiscard]] const XQueryVariable * exported_variable(std::string_view LocalName) const;
   [[nodiscard]] const XQueryModuleImport * find_import(uint32_t NamespaceHash) const;
   [[nodiscard]] const std::string * find_namespace_uri(std::string_view Prefix) const;
   [[nodiscard]] uint32_t resolve_prefix(std::string_view prefix, const extXML *document) const;
   [[nodiscard]] std::string normalise_function_qname(std::string_view QName) const;
   void bind_module_cache(std::shared_ptr<XQueryModuleCache> cache);
   [[nodiscard]] std::shared_ptr<XQueryModuleCache> get_module_cache() const;

   private:
   std::weak_ptr<XQueryModuleCache> module_cache;
};


namespace xml::schema {
   class SchemaTypeRegistry;
   class SchemaTypeDescriptor;
   SchemaTypeRegistry & registry();
}

class XPathArena {
   private:
   struct TieredNodeVectorPool {
      static constexpr size_t size_classes = 5;
      static constexpr size_t tier_limits[size_classes] = { 16, 64, 256, 1024, 4096 };

      std::array<std::vector<std::unique_ptr<NODES>>, size_classes> storage{};
      std::array<std::vector<NODES *>, size_classes> free_lists{};
      ankerl::unordered_dense::map<NODES *, size_t> allocated_tier;

      [[nodiscard]] static size_t select_tier(size_t size) {
         for (size_t i = 0; i < size_classes; ++i) if (size <= tier_limits[i]) return i;
         return size_classes - 1;
      }

      NODES & acquire() { return acquire(0); }

      NODES & acquire(size_t reserve_hint) {
         size_t tier = select_tier(reserve_hint > 0 ? reserve_hint : 1);

         // Prefer exact tier, then larger tiers
         for (size_t t = tier; t < size_classes; ++t) {
            auto &list = free_lists[t];
            if (!list.empty()) {
               auto *vec = list.back();
               list.pop_back();
               vec->clear();
               // Track location for proper release
               allocated_tier[vec] = t;
               return *vec;
            }
         }

         // Allocate new in preferred tier
         auto &bucket = storage[tier];
         bucket.push_back(std::make_unique<NODES>());
         auto &vec = *bucket.back();
         vec.clear();
         allocated_tier[&vec] = tier;
         return vec;
      }

      void release(NODES &vec) {
         vec.clear();
         size_t tier = 0;
         auto it = allocated_tier.find(&vec);
         if (it != allocated_tier.end()) tier = it->second;
         free_lists[tier].push_back(&vec);
      }

      void reset() {
         for (size_t t = 0; t < size_classes; ++t) {
            free_lists[t].clear();
            for (auto &entry : storage[t]) {
               entry->clear();
               free_lists[t].push_back(entry.get());
               allocated_tier[entry.get()] = t;
            }
         }
      }
   };

   TieredNodeVectorPool node_vectors;

   public:
   XPathArena() = default;
   XPathArena(const XPathArena &) = delete;
   XPathArena & operator=(const XPathArena &) = delete;

   NODES & acquire_node_vector() { return node_vectors.acquire(); }
   NODES & acquire_node_vector(size_t reserve_hint) { return node_vectors.acquire(reserve_hint); }
   void release_node_vector(NODES &Vector) { node_vectors.release(Vector); }

   void reset() { node_vectors.reset(); }
};

//********************************************************************************************************************
// Axis Evaluation Engine

class AxisEvaluator {
   private:
   CompiledXQuery *state;
   extXML *xml;
   XPathArena & arena;
   const std::vector<extXML *> *external_documents;
   const std::vector<std::unique_ptr<XTag>> *constructed_nodes;
   std::vector<std::unique_ptr<XTag>> namespace_node_storage;
   ankerl::unordered_dense::map<XTag *, NODES> namespaces_by_owner;
   ankerl::unordered_dense::map<XTag *, XTag *> namespace_owners;

   struct AncestorPathView {
      std::span<XTag *const> Path;
      NODES * Storage = nullptr;
      bool Cached = false;
   };

   ankerl::unordered_dense::map<XTag *, NODES *> ancestor_path_cache;
   std::vector<std::unique_ptr<NODES>> ancestor_path_storage;
   ankerl::unordered_dense::map<std::pair<XTag *, XTag *>, bool> document_order_cache;

   // Optimized namespace handling data structures
   struct NamespaceDeclaration {
      std::string prefix;
      std::string uri;
      bool inherited = false;

      bool operator<(const NamespaceDeclaration &other) const {
         return prefix < other.prefix;
      }
   };

   // Reusable storage for namespace processing to avoid allocations
   std::vector<NamespaceDeclaration> namespace_declarations;
   std::vector<int> visited_node_ids;

   // Helper methods for specific axes
   void evaluate_child_axis(XTag *ContextNode, NODES &Output);
   void evaluate_descendant_axis(XTag *ContextNode, NODES &Output);
   void evaluate_parent_axis(XTag *ContextNode, NODES &Output);
   void evaluate_ancestor_axis(XTag *ContextNode, NODES &Output);
   void evaluate_following_sibling_axis(XTag *ContextNode, NODES &Output);
   void evaluate_preceding_sibling_axis(XTag *ContextNode, NODES &Output);
   void evaluate_document_axis(AxisType Axis, XTag *Node, NODES &Output);
   void evaluate_namespace_axis(XTag *ContextNode, NODES &Output);
   void evaluate_self_axis(XTag *ContextNode, NODES &Output);
   void evaluate_descendant_or_self_axis(XTag *ContextNode, NODES &Output);
   void evaluate_ancestor_or_self_axis(XTag *ContextNode, NODES &Output);

   void append_subtrees(std::span<XTag> Roots, NODES &Output);

   // Document order utilities
   AncestorPathView build_ancestor_path(XTag *Node);
   void release_ancestor_path(AncestorPathView &View);

   // Helper methods for tag lookup
   XTag * find_constructed_parent(XTag *ReferenceNode);

   public:
   explicit AxisEvaluator(CompiledXQuery *State, extXML *XML, XPathArena &Arena,
      const std::vector<extXML *> *ExternalDocuments = nullptr,
      const std::vector<std::unique_ptr<XTag>> *ConstructedNodes = nullptr)
      : state(State), xml(XML), arena(Arena), external_documents(ExternalDocuments),
        constructed_nodes(ConstructedNodes) {}

   // Main evaluation method
   void evaluate_axis(AxisType Axis, XTag *ContextNode, NODES &Output);
   std::span<const NamespaceDeclaration> collect_namespace_declarations(XTag *Node);

   // Evaluation lifecycle helpers
   XTag * namespace_owner(XTag *Node) const;
   XTag * find_parent(XTag *ReferenceNode);
   void reset_namespace_nodes();
   void retain_namespace_nodes(std::vector<std::unique_ptr<XTag>> &Storage);

   // Node-set utilities
   bool is_before_in_document_order(XTag *Node1, XTag *Node2, const XMLAttrib *Attribute1 = nullptr,
      const XMLAttrib *Attribute2 = nullptr);

   // Utility methods
   static std::optional<AxisType> lookup_axis_name(std::string_view AxisName);
   static AxisType parse_axis_name(std::string_view AxisName) {
      return lookup_axis_name(AxisName).value_or(AxisType::CHILD);
   }

   // Capacity estimation helper
   size_t estimate_result_size(AxisType Axis, XTag *ContextNode);
};

//********************************************************************************************************************
// XPath Evaluation Context.  Stored in XPathEvaluator and initialised in its constructor.
// The context is pushed and popped as a stack frame during the evaluation process.

struct XPathContext {
   mutable XPathEvaluator *eval = nullptr;
   XTag *context_node = nullptr;
   const XPathVal *atomic_item = nullptr;
   const XMLAttrib * attribute_node = nullptr;
   // Positions are one-based. A null node can represent the document root or an atomic item.
   size_t position = 0;
   size_t size = 0;
   ankerl::unordered_dense::map<std::string, XPathVal> * variables = nullptr;
   extXML *xml = nullptr;
   bool *expression_unsupported = nullptr;
   xml::schema::SchemaTypeRegistry * schema_registry = nullptr;
   std::shared_ptr<XQueryProlog> prolog;
   std::shared_ptr<XQueryModuleCache> module_cache;

   [[nodiscard]] inline std::shared_ptr<XQueryModuleCache> modules();
   [[nodiscard]] bool has_focus() const { return position != 0; }

   XPathContext() = default;
};

struct SequenceTypeInfo;

struct XPathDynamicError {
   std::string code;
   std::optional<std::string> description;
   XPathVal value = XPathVal(NODES{});
   std::string module;
   XPathSourceLocation location;
   XPathVal additional = XPathVal(NODES{});
};

class XPathEvaluator : public XPathErrorReporter {
   public:

   enum class PredicateResult {
      MATCH,
      NO_MATCH,
      UNSUPPORTED
   };

   extXQuery *query;
   extXML *xml;
   const XPathNode * query_root = nullptr;
   const XQueryFunction *active_function = nullptr;
   CompiledXQuery * parse_context = nullptr;
   XQL language = XQL::AUTO;
   XTag * absolute_root_node = nullptr;
   XTag * initial_context_node = nullptr;
   const XMLAttrib *initial_attribute = nullptr;
   std::optional<XPathVal> initial_atomic;
   bool initial_focus = false;
   bool document_focus = false;
   bool resolving_context = false;
   bool resolve_initial_focus();
   XPathContext context;
   XPathArena arena;
   std::vector<std::unique_ptr<kt::ScopedObjectLock<>>> external_document_locks;
   std::vector<extXML *> external_documents;
   AxisEvaluator axis_evaluator;
   ankerl::unordered_dense::map<std::pair<XTag *, const XMLAttrib *>, size_t> generated_ids;
   bool expression_unsupported = false;
   std::unique_ptr<XPathDynamicError> *error_target = nullptr;
   const XPathNode *calling_function = nullptr;
   bool trace_xpath_enabled = false;

   XEF eval_flags = XEF::NIL;
   size_t eval_steps = 0;
   size_t constructed_node_count = 0;
   uint32_t eval_depth = 0;
   CSTRING sandbox_error = nullptr;

   // Variable storage owned by the evaluator
   ankerl::unordered_dense::map<std::string, XPathVal> variable_storage;
   ankerl::unordered_dense::map<const XQueryVariable *, XPathVal> prolog_variable_cache;
   ankerl::unordered_dense::map<std::string, XPathVal> resolved_callback_variables;
   std::unordered_set<std::string> missing_callback_variables;
   std::unordered_set<const XQueryVariable *> variables_in_evaluation;

   // Tracks in-scope namespace declarations while building constructed nodes so nested
   // constructors inherit and override prefixes correctly.
   struct ConstructorNamespaceScope {
      struct Binding {
         uint32_t id;
         std::string uri;
      };

      const ConstructorNamespaceScope * parent = nullptr;
      ankerl::unordered_dense::map<std::string, Binding, TransparentStringHash, TransparentStringEqual> prefix_bindings;
      std::optional<Binding> default_namespace;

      const Binding *find(std::string_view Prefix) const {
         for (auto scope = this; scope; scope = scope->parent) {
            if (Prefix.empty()) {
               if (scope->default_namespace) return &*scope->default_namespace;
            }
            else {
               auto it = scope->prefix_bindings.find(Prefix);
               if (it != scope->prefix_bindings.end()) return &it->second;
            }
         }
         return nullptr;
      }
   };

   const ConstructorNamespaceScope *constructor_scope = nullptr;

   static constexpr auto DetachedAttributeTag = "$attribute";
   std::vector<std::unique_ptr<XTag>> constructed_nodes;
   size_t retained_constructed_nodes = 0; // Leading entries that must be kept for prolog_variable_cache
   int next_constructed_node_id = -1;

   struct AxisMatch {
      XTag * node = nullptr;
      const XMLAttrib * attribute = nullptr;

      bool operator==(const AxisMatch &) const = default;
   };

   std::vector<XPathContext> context_stack;

   // All focus changes in a query share one local timestamp and implicit timezone.

   std::optional<DateTimeComponents> query_date_time;
   const DateTimeComponents &current_date_time();

   // Cache for any form of unparsed text resource, e.g. loaded via the unparsed-text() function in XQuery.

   ankerl::unordered_dense::map<std::string, std::string> text_cache;

   std::vector<AxisMatch> dispatch_axis(AxisType Axis, XTag *ContextNode, const XMLAttrib *ContextAttribute = nullptr);
   extXML * resolve_document_for_node(XTag *Node) const;
   bool is_foreign_document_node(XTag *Node) const;
   void normalise_path_nodes(std::vector<AxisMatch> &Matches);
   XPathVal path_node_value(const std::vector<AxisMatch> &Matches) const;
   XPathVal evaluate_path_expression_value(const XPathNode *PathNode, uint32_t CurrentPrefix);
   ERR evaluate_top_level_expression(const XPathNode *Node, uint32_t CurrentPrefix);
   ERR process_expression_node_set(const XPathVal &Value);
   XPathVal evaluate_set_value(std::span<const XPathNode *const> Branches, BinaryOperationKind Operation,
      uint32_t CurrentPrefix);
   ERR evaluate_union(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal evaluate_flwor_pipeline(const XPathNode *Node, uint32_t CurrentPrefix);
   void initialise_query_context(const XPathNode *Root);

   uint32_t register_constructor_namespace(const std::string &URI) const;
   bool release_constructed_nodes(size_t Count);
   std::optional<XTag> clone_node_subtree(const XTag &Source, int ParentID);
   XPathVal store_constructed_tree(XTag &&Tree);
   XPathVal store_leaf_constructed_node(XTF Flags, const std::string &Name, const std::string &Content);
   bool populate_constructor_children(XTag &Parent, const XPathNode *Content, uint32_t CurrentPrefix);
   bool append_constructor_sequence(XTag &Parent, const XPathVal &Value);
   std::optional<std::string> evaluate_attribute_value_template(const XPathConstructorAttribute &Attribute,
      uint32_t CurrentPrefix);
   std::optional<std::string> evaluate_constructor_content_string(const XPathNode *Node, uint32_t CurrentPrefix,
      bool ApplyWhitespaceRules, bool PreserveConstruction);
   std::optional<std::string> evaluate_constructor_name_string(const XPathNode *Node, uint32_t CurrentPrefix,
      bool *IsQName = nullptr);
   std::optional<std::string> prepare_constructor_text(std::string_view Text, bool IsLiteral) const;
   bool prolog_has_boundary_space_preserve() const;
   bool prolog_construction_preserve() const;
   bool prolog_ordering_is_ordered() const;
   bool prolog_empty_is_greatest() const;
   std::optional<XTag> build_direct_element_node(const XPathNode *Node, uint32_t CurrentPrefix, int ParentID);
   XPathVal evaluate_direct_element_constructor(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal evaluate_computed_element_constructor(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal evaluate_computed_attribute_constructor(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal evaluate_text_constructor(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal evaluate_comment_constructor(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal evaluate_pi_constructor(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal evaluate_document_constructor(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal nodeset_from_sequence_entries(const std::vector<SequenceEntry> &Entries);
   XPathVal materialise_sequence_value(const XPathValueSequence &Sequence);
   XPathVal concatenate_sequence_values(const std::vector<XPathVal> &Values);
   XPathVal apply_lookup_to_value(const XPathVal &BaseValue, const XPathLookupSpecifier &Specifier,
      uint32_t CurrentPrefix, const XPathNode *ContextNode);
   XPathVal lookup_map_value(const XPathVal &BaseValue, const XPathLookupSpecifier &Specifier,
      uint32_t CurrentPrefix, const XPathNode *ContextNode);
   XPathVal lookup_array_value(const XPathVal &BaseValue, const XPathLookupSpecifier &Specifier,
      uint32_t CurrentPrefix, const XPathNode *ContextNode);
   XPathVal lookup_nodeset_value(const XPathVal &BaseValue, const XPathLookupSpecifier &Specifier,
      uint32_t CurrentPrefix, const XPathNode *ContextNode);

   // Expression node type handlers
   XPathVal handle_empty_sequence(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_number(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_literal(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_map_constructor(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_array_constructor(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_lookup_expression(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_cast_expression(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_treat_as_expression(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_instance_of_expression(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_try_catch(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_typeswitch_expression(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_union_node(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_conditional(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_let_expression(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_for_expression(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_quantified_expression(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_filter(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_path(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_simple_map(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal evaluate_focus_step(const XPathNode *Step, const XPathVal &Input, size_t Index, size_t Size,
      uint32_t CurrentPrefix);
   XPathVal handle_unary_op(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_binary_op(const XPathNode *Node, uint32_t CurrentPrefix);
   bool is_arithmetic_chain_candidate(BinaryOperationKind OpKind) const;
   std::vector<const XPathNode *> collect_operation_chain(const XPathNode *Node, BinaryOperationKind OpKind) const;
   XPathVal evaluate_arithmetic_chain(const std::vector<const XPathNode *> &Operands,
      BinaryOperationKind OpKind, uint32_t CurrentPrefix);
   XPathVal handle_binary_logical(const XPathNode *Node, const XPathNode *Left, const XPathNode *Right,
      uint32_t CurrentPrefix, BinaryOperationKind OpKind);
   XPathVal handle_binary_comparison(const XPathNode *Node, const XPathNode *Left, const XPathNode *Right,
      uint32_t CurrentPrefix, BinaryOperationKind OpKind);
   XPathVal handle_binary_arithmetic(const XPathNode *Node, const XPathNode *Left, const XPathNode *Right,
      uint32_t CurrentPrefix, BinaryOperationKind OpKind);
   XPathVal handle_binary_sequence(const XPathNode *Node, const XPathNode *Left, const XPathNode *Right,
      uint32_t CurrentPrefix, BinaryOperationKind OpKind);
   XPathVal handle_binary_set_ops(const XPathNode *Node, const XPathNode *Left, const XPathNode *Right,
      uint32_t CurrentPrefix, BinaryOperationKind OpKind);
   XPathVal handle_expression_wrapper(const XPathNode *Node, uint32_t CurrentPrefix);
   XPathVal handle_variable_reference(const XPathNode *Node, uint32_t CurrentPrefix);

   std::optional<bool> matches_sequence_type(const XPathVal &Value, const SequenceTypeInfo &SequenceInfo,
      const XPathNode *ContextNode);

   void expand_axis_candidates(const AxisMatch &ContextEntry, AxisType Axis,
      const XPathNode *NodeTest, std::vector<AxisMatch> &FilteredMatches);
   ERR apply_predicates_to_candidates(const std::vector<const XPathNode *> &PredicateNodes,
      uint32_t CurrentPrefix, std::vector<AxisMatch> &Candidates, std::vector<AxisMatch> &ScratchBuffer);
   ERR process_step_matches(const std::vector<AxisMatch> &Matches, AxisType Axis, bool IsLastStep,
      bool &Matched, std::vector<AxisMatch> &NextContext, bool &ShouldTerminate);
   ERR invoke_callback(XTag *Node, const XMLAttrib *Attribute, bool &Matched, bool &ShouldTerminate);

   PredicateResult handle_attribute_exists_predicate(const XPathNode *Expression, uint32_t CurrentPrefix);
   PredicateResult handle_attribute_equals_predicate(const XPathNode *Expression, uint32_t CurrentPrefix);
   PredicateResult handle_content_equals_predicate(const XPathNode *Expression, uint32_t CurrentPrefix);

   std::string build_ast_signature(const XPathNode *Node) const;

   bool sandboxed() const { return (eval_flags & XEF::SANDBOX) != XEF::NIL; }
   void fail_sandbox(CSTRING Message);
   bool charge_sandbox_steps(size_t Steps);
   bool charge_sandbox_constructed_node();
   bool prepare_imports();

   void capture_error(std::string_view Message, const XPathNode *Node);
   void record_error(std::string_view Message, bool Force = false) override;
   void record_error(std::string_view Message, const XPathNode *Node, bool Force = false) override;
   bool evaluate_arguments(const XPathNode *FuncNode, uint32_t CurrentPrefix, std::vector<XPathVal> &Args);
   std::optional<XPathVal> resolve_user_defined_function(std::string_view FunctionName,
      uint32_t CurrentPrefix, const XPathNode *FuncNode, bool CheckOnly);
   XPathVal evaluate_user_defined_function(const XQueryFunction &Function,
      const std::vector<XPathVal> &Args, uint32_t CurrentPrefix, const XPathNode *FuncNode);
   ERR resolve_variable_value(std::string_view QName, uint32_t CurrentPrefix,
      XPathVal &OutValue, const XPathNode *ReferenceNode);

   public:
   // Constructor
   XPathEvaluator(extXQuery *, extXML *, const XPathNode *, CompiledXQuery *);

   ERR evaluate_ast(const XPathNode *Node, uint32_t CurrentPrefix);
   ERR evaluate_location_path(const XPathNode *PathNode, uint32_t CurrentPrefix);
   ERR evaluate_step_ast(const XPathNode *StepNode, uint32_t CurrentPrefix);
   ERR evaluate_step_sequence(const NODES &ContextNodes, const std::vector<const XPathNode *> &Steps, size_t StepIndex, uint32_t CurrentPrefix, bool &Matched);
   bool match_node_test(const XPathNode *NodeTest, AxisType Axis, XTag *Candidate, const XMLAttrib *Attribute);
   PredicateResult evaluate_predicate(const XPathNode *PredicateNode, uint32_t CurrentPrefix);

   XPathVal evaluate_expression(const XPathNode *ExprNode, uint32_t CurrentPrefix);
   XPathVal evaluate_function_call(const XPathNode *FuncNode, uint32_t CurrentPrefix, bool CheckOnly = false);
   XPathVal evaluate_type_constructor(const std::shared_ptr<xml::schema::SchemaTypeDescriptor> &TargetDescriptor,
      const XPathNode *CallSite, uint32_t CurrentPrefix);

   // Entry point for compiled XPath evaluation
   ERR find_tag(const XPathNode &, uint32_t);
   void set_absolute_root_node(XTag *Node);

   inline bool is_trace_enabled() const { return trace_xpath_enabled; }

   // Full XPath expression evaluation returning computed values.  Will update the provided XPathValue
   ERR evaluate_xpath_expression(const XPathNode &, XPathVal *, uint32_t CurrentPrefix = 0);

   // Context management for AST evaluation
   void push_context(XTag *Node, size_t Position = 1, size_t Size = 1, const XMLAttrib *Attribute = nullptr);
   void pop_context();
};

//********************************************************************************************************************

struct SequenceEntry {
   XTag * node = nullptr;
   const XMLAttrib * attribute = nullptr;
   std::string string_value;
   std::shared_ptr<XPathValue> composite_value;
   XPathVal::Descriptor item_type;
};

struct ForBindingDefinition {
   std::string name;
   const XPathNode * sequence = nullptr;
   std::string positional_name;
};

struct CastTargetInfo {
   std::string type_name;
   bool allows_empty = false;
};

struct SequenceTypeInfo {
   SequenceCardinality occurrence = SequenceCardinality::ExactlyOne;
   SequenceItemKind kind = SequenceItemKind::Atomic;
   std::string type_name;
   bool map_allows_any = false;
   std::string map_key_type;
   std::shared_ptr<SequenceTypeInfo> map_value_type;
   bool array_allows_any = false;
   std::shared_ptr<SequenceTypeInfo> array_member_type;

   [[nodiscard]] inline bool allows_empty() const {
      return (occurrence IS SequenceCardinality::ZeroOrOne) or (occurrence IS SequenceCardinality::ZeroOrMore);
   }

   [[nodiscard]] inline bool allows_multiple() const {
      return (occurrence IS SequenceCardinality::OneOrMore) or (occurrence IS SequenceCardinality::ZeroOrMore);
   }
};

std::optional<SequenceTypeInfo> parse_sequence_type_literal(std::string_view Literal);

//********************************************************************************************************************

// Restore the caller's focus on every exit, including short-circuited predicates and quantified expressions.

class ContextGuard
{
   private:
   XPathEvaluator & evaluator;

   public:
   ContextGuard(XPathEvaluator &Evaluator, XTag *Node, size_t Position, size_t Size,
      const XMLAttrib *Attribute = nullptr)
      : evaluator(Evaluator)
   {
      evaluator.push_context(Node, Position, Size, Attribute);
   }

   ~ContextGuard() {
      evaluator.pop_context();
   }

   ContextGuard(const ContextGuard &) = delete;
   ContextGuard & operator=(const ContextGuard &) = delete;
};

//********************************************************************************************************************

class VariableBindingGuard
{
   private:
   XPathContext & context;
   std::string variable_name;
   std::optional<XPathVal> previous_value;
   bool had_previous_value = false;

   public:
   VariableBindingGuard(XPathContext &Context, std::string Name, XPathVal Value)
      : context(Context), variable_name(std::move(Name))
   {
      auto existing = context.variables->find(variable_name);
      had_previous_value = (existing != context.variables->end());
      if (had_previous_value) previous_value = existing->second;

      (*context.variables)[variable_name] = std::move(Value);
   }

   ~VariableBindingGuard() {
      if (had_previous_value) (*context.variables)[variable_name] = *previous_value;
      else context.variables->erase(variable_name);
   }

   VariableBindingGuard(const VariableBindingGuard &) = delete;
   VariableBindingGuard & operator=(const VariableBindingGuard &) = delete;

   VariableBindingGuard(VariableBindingGuard &&) = default;
   VariableBindingGuard & operator=(VariableBindingGuard &&) = default;
};

[[nodiscard]] inline std::shared_ptr<XQueryModuleCache> XPathContext::modules() { return eval->parse_context->module_cache.lock(); };

extern "C" ERR load_regex(void);
