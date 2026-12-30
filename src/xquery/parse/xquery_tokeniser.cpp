// XPath Tokeniser Implementation
//
// The tokeniser converts XPath query strings into a sequence of tokens that can be parsed into an abstract
// syntax tree.  This lexical analysis stage handles all XPath token types including operators, literals,
// keywords, identifiers, and special syntax like axis specifiers and node tests.
//
// The tokeniser uses a single-pass character-by-character scan with lookahead to resolve ambiguous tokens
// (such as differentiating between the multiply operator and wildcard, or recognising multi-character
// operators like '::' and '//').  It maintains keyword mappings for language keywords ('and', 'or', 'if', etc.)
// and properly handles string literals, numeric constants, and qualified names.
//
// This implementation focuses on producing clean token streams that simplify the parser's job, allowing
// the parser to focus on grammatical structure rather than low-level character processing.

#include <kotuku/main.h>
#include "../../link/unicode.h"

#include <array>
#include <cctype>
#include <ranges>
#include <utility>

namespace {

struct KeywordMapping {
   std::string_view text;
   XPathTokenType type;
};

constexpr std::array keyword_mappings{
   KeywordMapping{ "and", XPathTokenType::AND },
   KeywordMapping{ "or", XPathTokenType::OR },
   KeywordMapping{ "not", XPathTokenType::NOT },
   KeywordMapping{ "div", XPathTokenType::DIVIDE },
   KeywordMapping{ "idiv", XPathTokenType::INTEGER_DIVIDE },
   KeywordMapping{ "mod", XPathTokenType::MODULO },
   KeywordMapping{ "is", XPathTokenType::NODE_IS },
   KeywordMapping{ "eq", XPathTokenType::EQ },
   KeywordMapping{ "ne", XPathTokenType::NE },
   KeywordMapping{ "lt", XPathTokenType::LT },
   KeywordMapping{ "le", XPathTokenType::LE },
   KeywordMapping{ "gt", XPathTokenType::GT },
   KeywordMapping{ "ge", XPathTokenType::GE },
   KeywordMapping{ "if", XPathTokenType::IF },
   KeywordMapping{ "then", XPathTokenType::THEN },
   KeywordMapping{ "else", XPathTokenType::ELSE },
   KeywordMapping{ "for", XPathTokenType::FOR },
   KeywordMapping{ "let", XPathTokenType::LET },
   KeywordMapping{ "in", XPathTokenType::IN },
   KeywordMapping{ "return", XPathTokenType::RETURN },
   KeywordMapping{ "where", XPathTokenType::WHERE },
   KeywordMapping{ "group", XPathTokenType::GROUP },
   KeywordMapping{ "by", XPathTokenType::BY },
   KeywordMapping{ "order", XPathTokenType::ORDER },
   KeywordMapping{ "stable", XPathTokenType::STABLE },
   KeywordMapping{ "ascending", XPathTokenType::ASCENDING },
   KeywordMapping{ "descending", XPathTokenType::DESCENDING },
   KeywordMapping{ "empty", XPathTokenType::EMPTY },
   KeywordMapping{ "default", XPathTokenType::DEFAULT },
   KeywordMapping{ "typeswitch", XPathTokenType::TYPESWITCH },
   KeywordMapping{ "case", XPathTokenType::CASE },
   KeywordMapping{ "declare", XPathTokenType::DECLARE },
   KeywordMapping{ "function", XPathTokenType::FUNCTION },
   KeywordMapping{ "variable", XPathTokenType::VARIABLE },
   KeywordMapping{ "namespace", XPathTokenType::NAMESPACE },
   KeywordMapping{ "external", XPathTokenType::EXTERNAL },
   KeywordMapping{ "boundary-space", XPathTokenType::BOUNDARY_SPACE },
   KeywordMapping{ "base-uri", XPathTokenType::BASE_URI },
   KeywordMapping{ "greatest", XPathTokenType::GREATEST },
   KeywordMapping{ "least", XPathTokenType::LEAST },
   KeywordMapping{ "collation", XPathTokenType::COLLATION },
   KeywordMapping{ "construction", XPathTokenType::CONSTRUCTION },
   KeywordMapping{ "ordering", XPathTokenType::ORDERING },
   KeywordMapping{ "copy-namespaces", XPathTokenType::COPY_NAMESPACES },
   KeywordMapping{ "decimal-format", XPathTokenType::DECIMAL_FORMAT },
   KeywordMapping{ "option", XPathTokenType::OPTION },
   KeywordMapping{ "import", XPathTokenType::IMPORT },
   KeywordMapping{ "module", XPathTokenType::MODULE },
   KeywordMapping{ "schema", XPathTokenType::SCHEMA },
   KeywordMapping{ "count", XPathTokenType::COUNT },
   KeywordMapping{ "some", XPathTokenType::SOME },
   KeywordMapping{ "every", XPathTokenType::EVERY },
   KeywordMapping{ "satisfies", XPathTokenType::SATISFIES },
   KeywordMapping{ "to", XPathTokenType::TO },
   KeywordMapping{ "map", XPathTokenType::MAP },
   KeywordMapping{ "array", XPathTokenType::ARRAY },
   KeywordMapping{ "cast", XPathTokenType::CAST },
   KeywordMapping{ "castable", XPathTokenType::CASTABLE },
   KeywordMapping{ "treat", XPathTokenType::TREAT },
   KeywordMapping{ "as", XPathTokenType::AS },
   KeywordMapping{ "instance", XPathTokenType::INSTANCE },
   KeywordMapping{ "of", XPathTokenType::OF }
};

constexpr std::array multi_char_operators{
   std::pair{ std::string_view("||"), XPathTokenType::CONCAT },
   std::pair{ std::string_view("//"), XPathTokenType::DOUBLE_SLASH },
   std::pair{ std::string_view(".."), XPathTokenType::DOUBLE_DOT },
   std::pair{ std::string_view("::"), XPathTokenType::AXIS_SEPARATOR },
   std::pair{ std::string_view("!="), XPathTokenType::NOT_EQUALS },
   std::pair{ std::string_view(">="), XPathTokenType::GREATER_EQUAL },
   std::pair{ std::string_view(">>"), XPathTokenType::NODE_AFTER },
   std::pair{ std::string_view(":="), XPathTokenType::ASSIGN }
};

// The same left context distinguishes the operators 'is', '*' and '<' from names, wildcards and markup.

constexpr bool ends_operand(XPathTokenType Type)
{
   using Token = XPathTokenType;
   return (Type IS Token::IDENTIFIER) or (Type IS Token::WILDCARD) or (Type IS Token::NUMBER) or
      (Type IS Token::STRING) or (Type IS Token::DOT) or (Type IS Token::DOUBLE_DOT) or
      (Type IS Token::RPAREN) or (Type IS Token::RBRACKET) or (Type IS Token::RBRACE) or
      (Type IS Token::TAG_CLOSE) or (Type IS Token::EMPTY_TAG_CLOSE) or (Type IS Token::TEXT_CONTENT) or
      (Type IS Token::DIRECT_COMMENT) or (Type IS Token::DIRECT_PI);
}

}

bool XPathTokeniser::is_alpha(char c) const
{
   return std::isalpha((unsigned char)(c));
}

bool XPathTokeniser::is_digit(char c) const
{
   return std::isdigit((unsigned char)(c));
}

bool XPathTokeniser::is_alnum(char c) const
{
   return std::isalnum((unsigned char)(c));
}

bool XPathTokeniser::is_whitespace(char c) const
{
   return std::isspace((unsigned char)(c));
}

bool XPathTokeniser::is_name_start_char(char c) const
{
   return is_alpha(c) or (c IS '_') or ((uint8_t(c) >= 0xc0) and
      ((xml_edition IS 5) or (not xml_edition and (language != XQL::AUTO))));
}

bool XPathTokeniser::is_name_char(char c) const
{
   return is_alnum(c) or c IS '_' or c IS '-' or c IS '.';
}

char XPathTokeniser::peek(size_t offset) const
{
   size_t pos = position + offset;
   return pos < length ? input[pos] : '\0';
}

// Advances the position pointer past all consecutive whitespace characters in the input string.

void XPathTokeniser::skip_whitespace()
{
   while (position < length and is_whitespace(input[position]))
   {
      position++;
   }
}

// Comments can nest and may contain pragma delimiters, even inside an attribute template.

bool XPathTokeniser::skip_comment()
{
   position += 2;
   size_t depth = 1;
   while ((position < length) and depth) {
      if (match("(:")) { ++depth; position += 2; }
      else if (match(":)")) { --depth; position += 2; }
      else ++position;
   }
   return depth IS 0;
}

bool XPathTokeniser::match(std::string_view Str)
{
   if (position + Str.size() > length) return false;
   return input.compare(position, Str.size(), Str) IS 0;
}

char XPathTokeniser::current() const
{
   return position < length ? input[position] : '\0';
}

void XPathTokeniser::advance()
{
   if (position < length) position++;
}

//********************************************************************************************************************
// Read literal constructor content, leaving markup and enclosed expressions for the main scanner.

bool XPathTokeniser::scan_constructor_text(TokenBlock &Block)
{
   char ch = current();
   if (((ch IS '{') or (ch IS '}')) and (peek(1) IS ch)) {
      Block.tokens.emplace_back(XPathTokenType::TEXT_CONTENT, input.substr(position, 1), position, 2);
      position += 2;
      return true;
   }

   size_t start = position;
   while (position < length) {
      ch = current();
      if ((ch IS '<') or (ch IS '{') or (ch IS '}')) break;
      ++position;
   }
   if (start IS position) return false;
   auto size = position - start;
   Block.tokens.emplace_back(XPathTokenType::TEXT_CONTENT, input.substr(start, size), start, size);
   return true;
}

//********************************************************************************************************************
// Main tokenization function that converts an XPath query string into a vector of tokens. Handles operators,
// literals, identifiers, keywords, and special XPath syntax. Resolves ambiguities such as differentiating
// between the multiply operator and wildcard based on the neighbouring tokens.

TokenBlock XPathTokeniser::tokenize(std::string_view XPath)
{
   TokenBlock block;
   return tokenize(XPath, std::move(block));
}

TokenBlock XPathTokeniser::tokenize(std::string_view XPath, TokenBlock block)
{
   input = XPath;
   position = 0;
   length = input.size();
   block.ensure_storage();
   if (block.storage) block.storage->reset();
   block.language = language;
   block.xml_edition = xml_edition;
   if (not is_xpath(language) and (language != XQL::AUTO) and (XPath.find('\r') != XPath.npos)) {
      std::string source;
      source.reserve(XPath.size());
      for (size_t i = 0; i < XPath.size(); ++i) {
         if (XPath[i] != '\r') source += XPath[i];
         else {
            source += '\n';
            if ((i + 1 < XPath.size()) and (XPath[i + 1] IS '\n')) ++i;
         }
      }
      input = block.write_copy(source);
      length = input.size();
   }
   auto &lines = block.storage->line_breaks;
   lines.clear();
   for (auto pos = input.find('\n'); pos != input.npos; pos = input.find('\n', pos + 1)) lines.push_back(pos);
   auto &tokens = block.tokens;
   tokens.clear();
   tokens.reserve(XPath.size() / 6);  // Empirical analysis shows typical 1:6 char-to-token ratio
   scan_tokens(block, 0);
   return block;
}

//********************************************************************************************************************
// An attribute expression uses the same lexical rules as a query. Stop before its unmatched closing brace.

void XPathTokeniser::scan_tokens(TokenBlock &Block, unsigned TemplateDepth)
{
   auto &tokens = Block.tokens;
   size_t braces = 0;

   // Each direct element starts in literal content, even inside another element's enclosed expression.
   std::vector<size_t> expression_depths;
   bool inside_direct_tag = false;
   bool pending_close_tag = false;

   // Comments, processing instructions and CDATA sections do not contain enclosed expressions.
   auto scan_markup = [&](XPathTokenType Type, size_t Offset, std::string_view Terminator) {
      size_t start = position;
      auto end = input.find(Terminator, start + Offset);
      if (end IS input.npos) {
         tokens.emplace_back(XPathTokenType::UNKNOWN, input.substr(start), start, length - start);
         position = length;
         return;
      }
      position = end + Terminator.size();
      tokens.emplace_back(Type, input.substr(start + Offset, end - start - Offset), start, position - start);
   };

   while (position < length) {
      bool in_constructor_content = not expression_depths.empty() and not inside_direct_tag and
         (expression_depths.back() IS 0);

      if (!in_constructor_content) {
         skip_whitespace();
         if (position >= length) break;

         if (not inside_direct_tag and not is_xpath(language) and match("(#")) {
            tokens.push_back(scan_pragma());
            continue;
         }

         if ((not inside_direct_tag) and match("(:")) {
            size_t start = position;
            if (not skip_comment()) tokens.emplace_back(XPathTokenType::UNKNOWN, input.substr(start, 2), start, 2);
            continue;
         }
      }

      if (in_constructor_content and scan_constructor_text(Block)) continue;

      if (position >= length) break;

      char ch = current();

      if ((ch IS 'Q') and (peek(1) IS '{') and not tokens.empty()) {
         auto prior = tokens.back().type;
         bool test = (tokens.back().text IS "catch") or (prior IS XPathTokenType::PIPE);
         bool qualified = (prior IS XPathTokenType::PERCENT) or ((language != XQL::XP20) and
            (language != XQL::XQ10) and (test or (prior IS XPathTokenType::DOLLAR)));
         auto end = input.find_first_of("{}", position + 2);
         if (qualified and (end != input.npos) and (input[end] IS '}') and (end + 1 < length) and
             (is_name_start_char(input[end + 1]) or (test and (input[end + 1] IS '*')))) {
            auto start = position;
            position = end + 1;
            auto type = XPathTokenType::IDENTIFIER;
            if (input[position] IS '*') ++position;
            else if (scan_identifier(tokens).type IS XPathTokenType::UNKNOWN) type = XPathTokenType::UNKNOWN;
            tokens.emplace_back(type, input.substr(start, position - start), start, position - start);
            continue;
         }
      }

      if (inside_direct_tag and ch IS '/' and peek(1) IS '>') {
         size_t start = position;
         position += 2;
         tokens.emplace_back(XPathTokenType::EMPTY_TAG_CLOSE, input.substr(start, 2), start, 2);
         inside_direct_tag = false;
         pending_close_tag = false;
         if (not expression_depths.empty()) expression_depths.pop_back();
         continue;
      }
      else if (inside_direct_tag and (ch IS '\'' or ch IS '"')) {
         XPathToken token = scan_attribute_value(ch, Block, TemplateDepth);
         tokens.push_back(std::move(token));
         continue;
      }
      else if (inside_direct_tag and ch IS '>') {
         size_t start = position;
         position++;
         tokens.emplace_back(XPathTokenType::TAG_CLOSE, input.substr(start, 1), start, 1);
         inside_direct_tag = false;
         if (pending_close_tag and not expression_depths.empty()) expression_depths.pop_back();
         pending_close_tag = false;
         continue;
      }
      else if (ch IS '{') {
         size_t start = position;
         position++;
         tokens.emplace_back(XPathTokenType::LBRACE, input.substr(start, 1), start, 1);
         if (expression_depths.empty()) ++braces;
         else if (not inside_direct_tag) ++expression_depths.back();
         continue;
      }
      else if (ch IS '}') {
         if (expression_depths.empty()) {
            if (braces) --braces;
            else if (TemplateDepth) break;
         }
         size_t start = position;
         position++;
         tokens.emplace_back(XPathTokenType::RBRACE, input.substr(start, 1), start, 1);
         if (not expression_depths.empty() and not inside_direct_tag and expression_depths.back()) {
            --expression_depths.back();
         }
         continue;
      }
      else if (ch IS '<') {
         size_t start = position;
         if (not is_xpath(language) and match("<!--")) {
            scan_markup(XPathTokenType::DIRECT_COMMENT, 4, "-->");
            continue;
         }
         if (not is_xpath(language) and match("<?")) {
            scan_markup(XPathTokenType::DIRECT_PI, 2, "?>");
            continue;
         }
         if (in_constructor_content and match("<![CDATA[")) {
            scan_markup(XPathTokenType::CDATA, 9, "]]>");
            continue;
         }

         if (peek(1) IS '<') {
            position += 2;
            tokens.emplace_back(XPathTokenType::NODE_BEFORE, input.substr(start, 2), start, 2);
            continue;
         }

         if (peek(1) IS '=') {
            position += 2;
            tokens.emplace_back(XPathTokenType::LESS_EQUAL, input.substr(start, 2), start, 2);
            continue;
         }

         bool prev_is_operand = not tokens.empty() and ends_operand(tokens.back().type);
         if (prev_is_operand and (tokens.size() > 1)) {
            auto op = tokens.back().text;
            auto prior = tokens[tokens.size() - 2].type;
            if ((op IS "union") or (op IS "intersect") or (op IS "except")) {
               if (ends_operand(prior) or (prior IS XPathTokenType::DECLARE)) prev_is_operand = false;
            }
         }
         char lookahead_char = peek(1);

         bool starts_close = lookahead_char IS '/';
         bool starts_name = is_name_start_char(lookahead_char);

         bool constructor_candidate = not is_xpath(language) and (starts_close or starts_name);
         bool treat_as_constructor = constructor_candidate and (not prev_is_operand or in_constructor_content);

         if (treat_as_constructor) {
            if (starts_close) {
               position += 2;
               tokens.emplace_back(XPathTokenType::CLOSE_TAG_OPEN, input.substr(start, 2), start, 2);
               inside_direct_tag = true;
               pending_close_tag = true;
               continue;
            }
            else {
               position++;
               tokens.emplace_back(XPathTokenType::TAG_OPEN, input.substr(start, 1), start, 1);
               inside_direct_tag = true;
               pending_close_tag = false;
               expression_depths.push_back(0);
               continue;
            }
         }

         position++;
         tokens.emplace_back(XPathTokenType::LESS_THAN, input.substr(start, 1), start, 1);
         continue;
      }

      if (input[position] IS '*') {
         size_t start = position;
         position++;

         XPathTokenType type = XPathTokenType::WILDCARD;

         auto is_operand_start = [&](size_t index) {
            if (index >= length) return false;
            char ch = input[index];
            if (is_digit(ch)) return true;
            if (ch IS '.') {
               if (index + 1 < length) {
                  char next = input[index + 1];
                  if (is_digit(next)) return true;
                  if (next IS '.' or next IS '/') return true;
               }
               return true;
            }
            if ((ch IS '/') or (ch IS '*')) return true;
            if (is_name_start_char(ch)) return true;
            if (ch IS '@' or ch IS '$' or ch IS '(') return true;
            if (ch IS '\'' or ch IS '"') return true;
            return false;
         };

         auto unary_context_before = [&](size_t index) {
            size_t prev = index;
            while (prev > 0 and is_whitespace(input[prev - 1])) prev--;
            if (prev IS 0) return true;

            char before = input[prev - 1];
            if (before IS '(' or before IS '[') return true;
            if (before IS '@' or before IS '$' or before IS ',' or before IS ':') return true;
            if (before IS '+' or before IS '-' or before IS '*' or before IS '/' or before IS '|' or before IS '!' or before IS '<' or before IS '>' or before IS '=') return true;
            return false;
         };

         auto next_operand_index = [&]() -> size_t {
            size_t lookahead = position;
            while (lookahead < length and is_whitespace(input[lookahead])) lookahead++;
            if (lookahead >= length) return std::string_view::npos;

            char next_char = input[lookahead];
            if (next_char IS '-' or next_char IS '+') {
               if (not unary_context_before(lookahead)) return std::string_view::npos;
               size_t after_sign = lookahead + 1;
               while (after_sign < length and is_whitespace(input[after_sign])) after_sign++;
               if (after_sign >= length) return std::string_view::npos;
               return is_operand_start(after_sign) ? after_sign : std::string_view::npos;
            }

            return is_operand_start(lookahead) ? lookahead : std::string_view::npos;
         };

         // A wildcard name test can never follow an operand directly, so the previous token is sufficient to identify a
         // multiply operator, irrespective of the enclosing expression.  The right-hand side is also checked because an
         // identifier can precede '*' in an occurrence indicator, e.g. xs:string*, or in a predicate's content pattern.

         if (not tokens.empty() and ends_operand(tokens.back().type) and (next_operand_index() != input.npos)) {
            type = XPathTokenType::MULTIPLY;
         }

         tokens.emplace_back(type, input.substr(start, 1), start, 1);
      }
      else {
         XPathToken token = scan_operator();
         if (token.type IS XPathTokenType::UNKNOWN) {
            if (current() IS '\'' or current() IS '"') {
               token = scan_string(current(), Block);
            }
            else if (is_digit(current())) {
               token = scan_number();
            }
            else if (is_name_start_char(current())) {
               token = scan_identifier(tokens);
            }
            else {
               size_t start = position;
               auto unknown_char = input.substr(start, 1);
               advance();
               token = XPathToken(XPathTokenType::UNKNOWN, unknown_char, start, 1);
            }
         }

         tokens.push_back(std::move(token));
      }
   }

   tokens.emplace_back(XPathTokenType::END_OF_INPUT, std::string_view(), position, 0);
}

//********************************************************************************************************************
// Scan a single name component without consuming a colon or classifying keywords.

bool XPathTokeniser::scan_ncname()
{
   if (not is_name_start_char(current())) return false;
   size_t start = position;

   while (position < length) {
      if (is_name_char(current())) {
         ++position;
         continue;
      }
      if ((uint8_t(current()) < 0xc0) or not is_name_start_char(current())) break;

      // XML 1.0 Fifth Edition NCNameStartChar and the additional NCNameChar ranges.
      int width;
      auto code = UTF8ReadValue(input.substr(position), &width);
      auto in = [code](uint32_t Low, uint32_t High) { return (code >= Low) and (code <= High); };
      bool extra = (code IS 0xb7) or in(0x300, 0x36f) or in(0x203f, 0x2040);
      if (not ((extra and (position > start)) or in(0xc0, 0xd6) or in(0xd8, 0xf6) or in(0xf8, 0x2ff) or
          in(0x370, 0x37d) or in(0x37f, 0x1fff) or in(0x200c, 0x200d) or in(0x2070, 0x218f) or
          in(0x2c00, 0x2fef) or in(0x3001, 0xd7ff) or in(0xf900, 0xfdcf) or in(0xfdf0, 0xfffd) or
          in(0x10000, 0xeffff))) break;
      if ((width < 2) or (position + width > length)) break;
      position += width;
   }
   return position > start;
}

//********************************************************************************************************************
// Only the EQName is significant. After the required separator even quotes, braces and comments are raw text.

XPathToken XPathTokeniser::scan_pragma()
{
   size_t start = position;
   position += 2;
   skip_whitespace();
   size_t name = position;
   bool valid;
   if (match("Q{")) {
      auto end = input.find_first_of("{}", position + 2);
      valid = (end != input.npos) and (input[end] IS '}');
      if (valid) {
         position = end + 1;
         valid = scan_ncname();
      }
   }
   else {
      valid = scan_ncname();
      if (valid and (current() IS ':')) {
         ++position;
         valid = scan_ncname();
      }
   }
   auto text = input.substr(name, position - name);
   auto close = input.find("#)", position);
   if ((close IS input.npos) or ((close != position) and not is_whitespace(current()))) valid = false;
   position = close IS input.npos ? length : close + 2;
   if (not valid) return XPathToken(XPathTokenType::UNKNOWN, input.substr(start, 2), start, position - start);
   return XPathToken(XPathTokenType::PRAGMA, text, start, position - start);
}

//********************************************************************************************************************
// Scans and tokenizes an identifier or keyword from the current position. Checks the scanned name against
// the keyword mappings to determine if it's a reserved word (like 'and', 'or', 'if') or a regular identifier.

XPathToken XPathTokeniser::scan_identifier(const std::vector<XPathToken> &Tokens)
{
   size_t start = position;
   if (not scan_ncname()) {
      ++position;
      return XPathToken(XPathTokenType::UNKNOWN, input.substr(start, 1), start, 1);
   }

   auto identifier = input.substr(start, position - start);

   auto match = std::ranges::find_if(keyword_mappings, [identifier](const KeywordMapping &entry) {
      return identifier IS entry.text;
   });

   auto is_followed_by_word = [&](std::string_view Expected) -> bool {
      size_t lookahead = position;
      bool saw_separator = false;
      while (lookahead < length and is_whitespace(input[lookahead])) {
         saw_separator = true;
         lookahead++;
      }

      if (!saw_separator) return false;

      size_t word_end = lookahead;
      while (word_end < length and is_name_char(input[word_end])) word_end++;

      size_t word_length = word_end - lookahead;
      if (word_length != Expected.size()) return false;

      return input.compare(lookahead, Expected.size(), Expected) IS 0;
   };

   XPathTokenType type = XPathTokenType::IDENTIFIER;

   auto remaining_input = [&]() -> std::string_view {
      size_t lookahead = position;
      while (lookahead < length and is_whitespace(input[lookahead])) lookahead++;
      return input.substr(lookahead);
   };

   auto previous_token_type = Tokens.empty() ? XPathTokenType::UNKNOWN : Tokens.back().type;
   auto prior_token_type = Tokens.size() < 2 ? XPathTokenType::UNKNOWN : Tokens[Tokens.size() - 2].type;

   // Variable names and path name tests are operands even when they match keywords.  Look past a QName
   // prefix so that $n:count and /r/@n:count also allow a following '*' or '<' operator.

   auto is_operand_name = [&]() -> bool {
      auto before_name = previous_token_type;
      if ((before_name IS XPathTokenType::COLON) and (Tokens.size() >= 3) and
          ((prior_token_type IS XPathTokenType::IDENTIFIER) or (prior_token_type IS XPathTokenType::WILDCARD))) {
         const auto &prefix = Tokens[Tokens.size() - 2];
         if ((prefix.position + prefix.length != Tokens.back().position) or (Tokens.back().position + 1 != start)) {
            return false;
         }
         before_name = Tokens[Tokens.size() - 3].type;
      }

      if (before_name IS XPathTokenType::DOLLAR) return true;
      if ((before_name IS XPathTokenType::AT) or (before_name IS XPathTokenType::AXIS_SEPARATOR) or
          (before_name IS XPathTokenType::SLASH) or (before_name IS XPathTokenType::DOUBLE_SLASH)) {
         // Preserve calls, kind tests and constructors.  '(:' starts a comment, not an argument list.
         auto next = remaining_input();
         return next.starts_with("(:") or (not next.starts_with('(') and not next.starts_with('{'));
      }
      return false;
   };

   if ((match != keyword_mappings.end()) and not is_operand_name()) {
      bool treat_as_keyword = true;

      switch (match->type) {
         case XPathTokenType::NODE_IS:
            treat_as_keyword = ends_operand(previous_token_type);
            break;
         case XPathTokenType::FUNCTION:
            treat_as_keyword = (previous_token_type IS XPathTokenType::DECLARE) or
                               (previous_token_type IS XPathTokenType::DEFAULT);
            break;
         case XPathTokenType::VARIABLE:
            treat_as_keyword = (previous_token_type IS XPathTokenType::DECLARE);
            break;
         case XPathTokenType::MAP:
         case XPathTokenType::ARRAY:
            treat_as_keyword = remaining_input().starts_with('{');
            break;
         case XPathTokenType::NAMESPACE:
            treat_as_keyword = (previous_token_type IS XPathTokenType::DECLARE) or
                               (previous_token_type IS XPathTokenType::DEFAULT) or
                               (previous_token_type IS XPathTokenType::FUNCTION) or
                               (previous_token_type IS XPathTokenType::MODULE);
            break;
         case XPathTokenType::EXTERNAL: {
            bool identifier_precedes = (previous_token_type IS XPathTokenType::IDENTIFIER) and
                                       ((prior_token_type IS XPathTokenType::DOLLAR) or
                                        (prior_token_type IS XPathTokenType::COLON));

            treat_as_keyword = (previous_token_type IS XPathTokenType::DECLARE) or
                               (previous_token_type IS XPathTokenType::VARIABLE) or
                               (previous_token_type IS XPathTokenType::RPAREN) or
                               identifier_precedes;
            break;
         }
         case XPathTokenType::BOUNDARY_SPACE:
         case XPathTokenType::BASE_URI:
            treat_as_keyword = (previous_token_type IS XPathTokenType::DECLARE);
            break;
         default:
            break;
      }

      if (treat_as_keyword) {
         switch (match->type) {
            case XPathTokenType::ORDER: if (is_followed_by_word("by")) type = match->type; break;
            case XPathTokenType::GROUP: if (is_followed_by_word("by")) type = match->type; break;
            case XPathTokenType::STABLE: if (is_followed_by_word("order")) type = match->type; break;
            default: type = match->type; break;
         }
      }

   }

   return XPathToken(type, identifier, start, position - start);
}

//********************************************************************************************************************
// Scans numeric literals from the input, handling both integers and decimal numbers. Parses consecutive
// digits and at most one decimal point to form a valid numeric token.

XPathToken XPathTokeniser::scan_number()
{
   size_t start = position;
   bool seen_dot = false;
   while (position < length) {
      char current = input[position];
      if (is_digit(current)) {
         position++;
         continue;
      }

      if (not seen_dot and current IS '.') {
         seen_dot = true;
         position++;
         continue;
      }
      break;
   }

   // Consume optional scientific-notation exponent: [eE][+-]?[0-9]+
   if ((position < length) and ((input[position] IS 'e') or (input[position] IS 'E'))) {
      size_t exp_pos = position + 1;
      if ((exp_pos < length) and ((input[exp_pos] IS '+') or (input[exp_pos] IS '-'))) exp_pos++;
      if ((exp_pos < length) and is_digit(input[exp_pos])) {
         position = exp_pos;
         while ((position < length) and is_digit(input[position])) position++;
      }
   }

   // A number must be separated from a following name, including keyword operators such as div.
   if (is_name_start_char(current())) {
      while (is_name_char(current())) advance();
      return XPathToken(XPathTokenType::UNKNOWN, input.substr(start, position - start), start, position - start);
   }

   auto number_view = input.substr(start, position - start);
   return XPathToken(XPathTokenType::NUMBER, number_view, start, position - start);
}

//********************************************************************************************************************
// Only doubled delimiters escape quotes in an XQuery string. Backslashes belong to the value, including before
// the closing quote. Keep the original view unless a doubled delimiter needs collapsing.

XPathToken XPathTokeniser::scan_string(char QuoteChar, TokenBlock &Block)
{
   size_t start = position++;
   size_t segment = position;
   std::string value;

   while (position < length) {
      if (input[position++] != QuoteChar) continue;
      if ((position >= length) or (input[position] != QuoteChar)) {
         if (value.empty()) {
            auto content = input.substr(segment, position - segment - 1);
            return XPathToken(XPathTokenType::STRING, content, start, position - start);
         }
         value.append(input.substr(segment, position - segment - 1));
         auto stored = Block.write_copy(value);
         return XPathToken(XPathTokenType::STRING, stored, start, position - start, TokenTextKind::ArenaOwned);
      }
      value.append(input.substr(segment, position - segment));
      segment = ++position;
   }

   return XPathToken(XPathTokenType::UNKNOWN, input.substr(start), start, position - start);
}

//********************************************************************************************************************
// Keep template tokens in the outer source coordinates. Namespace declarations later on this tag may
// affect the expression, so the parser consumes the tokens after reading all attributes.

XPathToken XPathTokeniser::scan_attribute_value(char QuoteChar, TokenBlock &Block, unsigned TemplateDepth)
{
   size_t start = position++;
   std::vector<XPathAttributeValuePart> parts;
   std::string current_literal;
   current_literal.reserve(std::min(length - position, size_t(128)));

   auto literal = [&] {
      auto &part = parts.emplace_back();
      part.text = Block.write_copy(current_literal);
      part.text_kind = TokenTextKind::ArenaOwned;
      current_literal.clear();
   };

   while (position < length) {
      char ch = current();
      if (((ch IS QuoteChar) or (ch IS '{') or (ch IS '}')) and (peek(1) IS ch)) {
         current_literal += ch;
         position += 2;
      }
      else if (ch IS QuoteChar) break;
      else if ((ch IS '<') or (ch IS '}')) {
         advance();
         return XPathToken(XPathTokenType::UNKNOWN, input.substr(start, position - start), start, position - start);
      }
      else if (ch IS '{') {
         if (not current_literal.empty()) literal();
         if (TemplateDepth >= 128) {
            position = length;
            break;
         }
         ++position;
         TokenBlock nested { language, xml_edition, Block.storage, {} };
         scan_tokens(nested, TemplateDepth + 1);
         if (position >= length) break;
         auto &part = parts.emplace_back();
         part.is_expression = true;
         part.expression = std::move(nested.tokens);
         ++position;
      }
      else {
         current_literal += ch;
         ++position;
      }
   }

   if (position >= length) return XPathToken(XPathTokenType::UNKNOWN, input.substr(start), start, position - start);
   if (not current_literal.empty() or parts.empty()) literal();

   size_t content_end = position++;
   auto content_view = input.substr(start + 1, content_end - (start + 1));
   XPathToken token(XPathTokenType::STRING, content_view, start, position - start);
   token.attribute_value_parts = std::move(parts);

   return token;
}

//********************************************************************************************************************
// Scans operator tokens including multi-character operators (like '//', '::', '!=') and single-character
// operators. Returns the appropriate token type for recognised operators, or UNKNOWN for unrecognised characters.

XPathToken XPathTokeniser::scan_operator()
{
   size_t start = position;
   char ch = input[position];

   for (const auto &[text, token_type] : multi_char_operators) {
      size_t length_required = text.size();
      if (position + length_required > length) continue;
      if (input.compare(position, length_required, text) IS 0) {
         position += length_required;
         return XPathToken(token_type, input.substr(start, length_required), start, length_required);
      }
   }

   auto single_char = input.substr(position, 1);
   switch (ch) {
      case '/': position++; return XPathToken(XPathTokenType::SLASH, single_char, start, 1);
      case '.':
         if (is_digit(peek(1))) return scan_number();
         position++;
         return XPathToken(XPathTokenType::DOT, single_char, start, 1);
      case '[': position++; return XPathToken(XPathTokenType::LBRACKET, single_char, start, 1);
      case ']': position++; return XPathToken(XPathTokenType::RBRACKET, single_char, start, 1);
      case '(': position++; return XPathToken(XPathTokenType::LPAREN, single_char, start, 1);
      case ')': position++; return XPathToken(XPathTokenType::RPAREN, single_char, start, 1);
      case '@': position++; return XPathToken(XPathTokenType::AT, single_char, start, 1);
      case ',': position++; return XPathToken(XPathTokenType::COMMA, single_char, start, 1);
      case ';': position++; return XPathToken(XPathTokenType::SEMICOLON, single_char, start, 1);
      case '%': position++; return XPathToken(XPathTokenType::PERCENT, single_char, start, 1);
      case '!': position++; return XPathToken(XPathTokenType::BANG, single_char, start, 1);
      case '|': position++; return XPathToken(XPathTokenType::PIPE, single_char, start, 1);
      case '=': position++; return XPathToken(XPathTokenType::EQUALS, single_char, start, 1);
      case '>': position++; return XPathToken(XPathTokenType::GREATER_THAN, single_char, start, 1);
      case '+': position++; return XPathToken(XPathTokenType::PLUS, single_char, start, 1);
      case '-': position++; return XPathToken(XPathTokenType::MINUS, single_char, start, 1);
      case ':': position++; return XPathToken(XPathTokenType::COLON, single_char, start, 1);
      case '$': position++; return XPathToken(XPathTokenType::DOLLAR, single_char, start, 1);
      case '?': {
         // Only treat as LOOKUP if immediately followed by a lookup key (no whitespace).
         // With whitespace (e.g. "xs:string? external"), treat as occurrence indicator.
         char immediate_next = (position + 1 < length) ? input[position + 1] : '\0';
         bool lookup_context = false;
         if (immediate_next IS '(' or immediate_next IS '*' or is_digit(immediate_next) or is_name_start_char(immediate_next)) {
            lookup_context = true;
         }
         XPathTokenType type = lookup_context ? XPathTokenType::LOOKUP : XPathTokenType::QUESTION_MARK;
         position++;
         return XPathToken(type, single_char, start, 1);
      }
   }

   return XPathToken(XPathTokenType::UNKNOWN, std::string_view(""), start, 0);
}
