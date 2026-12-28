// XPath regular expression functions. Translate the XPath grammar to the Regex module's ECMAScript Unicode sets.

#include "func_common.h"
#include "unicode_blocks.h"
#include <algorithm>
#include <kotuku/modules/regex.h>

//********************************************************************************************************************
// In free-spacing mode even whitespace between a backslash and its escape code is removed. Escaped brackets
// do not change the nesting depth.

static void strip_regex_whitespace(std::string &Pattern)
{
   size_t depth = 0;
   size_t length = 0;
   bool escaped = false;
   for (char ch : Pattern) {
      if (not depth and ((ch IS ' ') or (ch IS '\t') or (ch IS '\r') or (ch IS '\n'))) continue;
      if (escaped) escaped = false;
      else if (ch IS '\\') escaped = true;
      else if (ch IS '[') ++depth;
      else if ((ch IS ']') and depth) --depth;
      Pattern[length++] = ch;
   }
   Pattern.resize(length);
}

//********************************************************************************************************************
// The first digit always belongs to the reference. Further digits are literal once the number exceeds the
// available capture count. This applies to both pattern back-references and replacement strings.

static size_t read_capture_number(std::string_view &Digits, size_t Count)
{
   // Leading zeros in a replacement do not make a reference with a single significant digit literal.
   size_t number = Digits.front() - '0';
   Digits.remove_prefix(1);
   while (not Digits.empty() and (Digits.front() >= '0') and (Digits.front() <= '9')) {
      size_t digit = Digits.front() - '0';
      if (number and ((number > Count / 10) or (number * 10 + digit > Count))) break;
      number = number * 10 + digit;
      Digits.remove_prefix(1);
   }
   return number;
}

//********************************************************************************************************************
// Retain the older XML Schema block names for blocks renamed since Unicode 3.1.

static const UnicodeBlock * find_unicode_block(std::string_view Name)
{
   if (Name IS "Greek") Name = "GreekandCoptic";
   else if (Name IS "CombiningMarksforSymbols") Name = "CombiningDiacriticalMarksforSymbols";
   else if (Name IS "CyrillicSupplementary") Name = "CyrillicSupplement";

   auto block = std::ranges::lower_bound(glUnicodeBlocks, Name, {}, &UnicodeBlock::name);
   return ((block != std::end(glUnicodeBlocks)) and (block->name IS Name)) ? block : nullptr;
}

//********************************************************************************************************************
// XML Schema permits general categories and named Unicode blocks, not arbitrary ECMAScript properties.

static bool append_regex_property(std::string_view &Pattern, bool Negative, std::string &Output)
{
   if (not Pattern.starts_with('{')) return false;
   auto end = Pattern.find('}');
   if (end IS Pattern.npos) return false;

   auto name = Pattern.substr(1, end - 1);
   Pattern.remove_prefix(end + 1);

   // XML Schema's original PrivateUse block spans all three private-use areas.
   if (name IS "IsPrivateUse") Output += Negative ? R"(\P{Co})" : R"(\p{Co})";
   else if (name.starts_with("Is")) {
      auto block = find_unicode_block(name.substr(2));
      if (not block) return false;
      Output += Negative ? "[^" : "[";
      Output += std::format(R"(\u{{{:X}}}-\u{{{:X}}}])", block->first, block->last);
   }
   else {
      static constexpr std::string_view categories[] = {
         "L", "Lu", "Ll", "Lt", "Lm", "Lo", "M", "Mn", "Mc", "Me", "N", "Nd", "Nl", "No",
         "P", "Pc", "Pd", "Ps", "Pe", "Pi", "Pf", "Po", "Z", "Zs", "Zl", "Zp",
         "S", "Sm", "Sc", "Sk", "So", "C", "Cc", "Cf", "Co", "Cs", "Cn"
      };
      if (std::ranges::find(categories, name) IS std::end(categories)) return false;
      Output += Negative ? "\\P{" : "\\p{";
      Output += name;
      Output += '}';
   }
   return true;
}

//********************************************************************************************************************
// Expand XML NameStartChar and NameChar, XML whitespace and the Unicode digit and word classes.

static constexpr std::string_view glSingleRegexEscapes = R"(nrt\|.?*+(){}$-[]^)";

static bool append_regex_escape(std::string_view &Pattern, std::string &Output, bool InClass, bool IgnoreCase)
{
   if (Pattern.empty()) return false;
   char ch = Pattern.front();
   Pattern.remove_prefix(1);

   if (glSingleRegexEscapes.find(ch) != glSingleRegexEscapes.npos) {
      if (InClass or (ch != '-')) Output += '\\';
      Output += ch;
      return true;
   }

   static constexpr std::string_view name_start =
      R"(:A-Z_a-z\u00C0-\u00D6\u00D8-\u00F6\u00F8-\u02FF\u0370-\u037D\u037F-\u1FFF\u200C-\u200D)"
      R"(\u2070-\u218F\u2C00-\u2FEF\u3001-\uD7FF\uF900-\uFDCF\uFDF0-\uFFFD\u{10000}-\u{EFFFF})";

   // Case folding applies to literal characters and ranges, not to category escapes.
   if (IgnoreCase) Output += "(?-i:";
   switch (ch) {
      case 'i': case 'I': case 'c': case 'C':
         Output += ((ch IS 'I') or (ch IS 'C')) ? "[^" : "[";
         Output += name_start;
         if ((ch IS 'c') or (ch IS 'C')) Output += R"(\-.0-9\u00B7\u0300-\u036F\u203F-\u2040)";
         Output += ']';
         break;
      case 's': Output += R"([ \t\r\n])"; break;
      case 'S': Output += R"([^ \t\r\n])"; break;
      case 'd': Output += R"(\p{Nd})"; break;
      case 'D': Output += R"(\P{Nd})"; break;
      case 'w': Output += R"([^\p{P}\p{Z}\p{C}])"; break;
      case 'W': Output += R"([\p{P}\p{Z}\p{C}])"; break;
      case 'p': case 'P':
         if (not append_regex_property(Pattern, ch IS 'P', Output)) return false;
         break;
      default: return false;
   }
   if (IgnoreCase) Output += ')';
   return true;
}

//********************************************************************************************************************
// Case-insensitive matching applies to literal characters and ranges only. Keep Unicode properties in a
// separate alternative with folding disabled, including inside negated groups.

static bool read_regex_group(std::string_view &Pattern, bool IgnoreCase, std::string &Group)
{
   bool negative = Pattern.starts_with('^');
   if (negative) Pattern.remove_prefix(1);

   std::string properties;
   bool first = true;
   bool range_end = false;
   while (not Pattern.empty() and not Pattern.starts_with(']') and not Pattern.starts_with("-[")) {
      char ch = Pattern.front();
      Pattern.remove_prefix(1);
      if (ch IS '[') return false;
      bool single = true;
      if (ch IS '\\') {
         if (Pattern.empty()) return false;
         single = glSingleRegexEscapes.find(Pattern.front()) != glSingleRegexEscapes.npos;
         auto &target = (IgnoreCase and not single) ? properties : Group;
         if (not append_regex_escape(Pattern, target, true, false)) return false;
      }
      else if (ch IS '-') {
         if (not first and not Pattern.starts_with(']') and not Pattern.starts_with("-[")) return false;
         Group += "\\-";
         single = false;
      }
      else {
         // Unicode sets reserve punctuation for set operators and future extensions.
         static constexpr std::string_view reserved = R"(!#$%&()*+,./:;<=>?@^`{|}~)";
         if (reserved.find(ch) != reserved.npos) Group += '\\';
         Group += ch;
         while (not Pattern.empty() and ((uint8_t(Pattern.front()) & 0xc0) IS 0x80)) {
            Group += Pattern.front();
            Pattern.remove_prefix(1);
         }
      }

      if (range_end and not single) return false;
      // In [a--[b]] the first hyphen ends the base group and the second starts the subtraction.
      range_end = not range_end and single and Pattern.starts_with('-') and
         not Pattern.starts_with("-[") and not Pattern.starts_with("-]") and not Pattern.starts_with("--[");
      if (range_end) {
         Group += '-';
         Pattern.remove_prefix(1);
      }
      first = false;
   }
   if (first or range_end) return false;

   if (properties.empty()) {
      Group.insert(0, negative ? "[^" : "[");
      Group += ']';
   }
   else {
      if (Group.empty()) Group = "(?-i:[" + properties + "])";
      else Group = "(?:[" + Group + "]|(?-i:[" + properties + "]))";
      if (negative) Group = "(?:(?!" + Group + ")[\\s\\S])";
   }
   return true;
}

//********************************************************************************************************************
// Subtraction must be last in its class. Save each base until the excluded set is complete, then close
// the groups inside out. A negative lookahead lets each operand retain its own case-folding rules.

static bool append_regex_class(std::string_view &Pattern, bool IgnoreCase, std::string &Output)
{
   std::vector<std::string> bases;
   while (Pattern.starts_with('[')) {
      Pattern.remove_prefix(1);
      std::string group;
      if (not read_regex_group(Pattern, IgnoreCase, group)) return false;
      if (Pattern.starts_with("-[")) {
         Output += "(?:(?!";
         bases.push_back(std::move(group));
         Pattern.remove_prefix(1);
         continue;
      }

      Output += group;
      if (not Pattern.starts_with(']')) return false;
      Pattern.remove_prefix(1);
      while (not bases.empty()) {
         if (not Pattern.starts_with(']')) return false;
         Pattern.remove_prefix(1);
         Output += ')';
         Output += bases.back();
         Output += ')';
         bases.pop_back();
      }
      return true;
   }
   return false;
}

//********************************************************************************************************************
// Validate groups as we go. The capture count determines the extent of a numeric back-reference, but only
// a group whose closing parenthesis has already been read may be referenced.

static std::string_view translate_xpath_regex(std::string_view Pattern, std::string_view Flags, std::string &Output)
{
   Output.reserve(Pattern.size());
   if (Flags.find('q') != Flags.npos) {
      static constexpr std::string_view special = R"(\^$.|?*+()[]{})";
      for (char ch : Pattern) {
         if (special.find(ch) != special.npos) Output += '\\';
         Output += ch;
      }
      return {};
   }

   bool multiline = Flags.find('m') != Flags.npos;
   bool dot_all = Flags.find('s') != Flags.npos;
   bool ignore_case = Flags.find('i') != Flags.npos;
   std::vector<size_t> groups;
   std::vector<bool> closed{ false };

   while (not Pattern.empty()) {
      if (Pattern.starts_with('[')) {
         if (not append_regex_class(Pattern, ignore_case, Output)) return "Invalid character class";
         continue;
      }

      char ch = Pattern.front();
      Pattern.remove_prefix(1);
      if (ch IS '\\') {
         if (not Pattern.empty() and (Pattern.front() >= '1') and (Pattern.front() <= '9')) {
            auto number = read_capture_number(Pattern, closed.size() - 1);
            if ((number >= closed.size()) or not closed[number]) return "Invalid back-reference";
            // Delimit the reference so a following literal digit cannot change its number in ECMAScript.
            Output += std::format("(?:\\{})", number);
         }
         else if (not append_regex_escape(Pattern, Output, false, ignore_case)) return "Invalid escape";
      }
      else if (ch IS '(') {
         if (Pattern.starts_with("?:")) {
            groups.push_back(0);
            Pattern.remove_prefix(2);
            Output += "(?:";
         }
         else {
            if (Pattern.starts_with('?')) return "Invalid group";
            groups.push_back(closed.size());
            closed.push_back(false);
            Output += '(';
         }
      }
      else if (ch IS ')') {
         if (groups.empty()) return "Unmatched closing parenthesis";
         if (groups.back()) closed[groups.back()] = true;
         groups.pop_back();
         Output += ')';
      }
      else if ((ch IS '^') or (ch IS '$')) {
         // Only LF separates lines. A terminal LF does not start a new line. XPath also permits quantifying
         // anchors, which ECMAScript requires us to express as a group with alternatives.
         if (multiline) {
            if (ch IS '^') Output += R"((?:^|(?<=\n)(?!$)))";
            else Output += R"((?:(?=\n)|(?<!\n)$))";
         }
         else if (Pattern.substr(0, 1).find_first_of("*+?{") IS 0) Output += (ch IS '^') ? "(?:^|^)" : "(?:$|$)";
         else Output += ch;
      }
      else if ((ch IS '.') and not dot_all) Output += R"([^\n\r])";
      else Output += ch;
   }
   if (not groups.empty()) return "Unclosed group";
   return {};
}

//********************************************************************************************************************

using XPathRegex = std::unique_ptr<Regex, decltype([](Regex *Pattern) { FreeResource(Pattern); })>;

static XPathRegex compile_xpath_regex(std::string Pattern, std::string_view Flags, const XPathContext &Context,
   bool AllowEmpty = false)
{
   if (load_regex() != ERR::Okay) {
      record_function_error(Context, "Unable to load the Regex module.");
      return {};
   }

   if (Flags.find_first_not_of("imsxq") != Flags.npos) {
      record_function_error(Context, std::format("FORX0001: Invalid regular expression flags '{}'.", Flags));
      return {};
   }

   REGEX options = REGEX::NIL;
   if (Flags.find('i') != Flags.npos) options |= REGEX::ICASE;
   if (Flags.find('s') != Flags.npos) options |= REGEX::DOT_ALL;
   if ((Flags.find('x') != Flags.npos) and (Flags.find('q') IS Flags.npos)) strip_regex_whitespace(Pattern);

   std::string translated;
   std::string error(translate_xpath_regex(Pattern, Flags, translated));
   Regex *compiled = nullptr;
   if (not error.empty() or (rx::Compile(translated, options, &error, &compiled) != ERR::Okay)) {
      record_function_error(Context, std::format("FORX0002: Invalid regular expression '{}': {}", Pattern, error));
      return {};
   }

   XPathRegex result(compiled);
   if (not AllowEmpty and (rx::Search(compiled, "", RMATCH::NIL, nullptr) IS ERR::Okay)) {
      record_function_error(Context, "FORX0003: Regular expression matches the empty string.");
      return {};
   }
   return result;
}

//********************************************************************************************************************

XPathVal XPathFunctionLibrary::function_matches(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   auto flags = (Args.size() IS 3) ? Args[2].to_string() : std::string();
   auto compiled = compile_xpath_regex(Args[1].to_string(), flags, Context, true);
   if (not compiled) return XPathVal(false);
   return XPathVal(rx::Search(compiled.get(), Args[0].to_string(), RMATCH::NIL, nullptr) IS ERR::Okay);
}

//********************************************************************************************************************
// Validate replacement syntax even when there is no match. A quoted replacement is always literal.

static bool valid_xpath_replacement(std::string_view Text)
{
   while (not Text.empty()) {
      char ch = Text.front();
      Text.remove_prefix(1);
      if (ch IS '\\') {
         if (not Text.starts_with('\\') and not Text.starts_with('$')) return false;
         Text.remove_prefix(1);
      }
      else if (ch IS '$') {
         if (Text.empty() or (Text.front() < '0') or (Text.front() > '9')) return false;
      }
   }
   return true;
}

struct ReplaceStringState {
   std::string_view input;
   std::string_view replacement;
   bool quoted;
   size_t offset = 0;
   std::string output;
};

static ERR replace_string_cb(int Index, std::vector<std::string_view> &Captures, size_t Start, size_t End,
   ReplaceStringState &State)
{
   State.output += State.input.substr(State.offset, Start - State.offset);
   State.offset = End;
   if (State.quoted) State.output += State.replacement;
   else {
      auto text = State.replacement;
      while (not text.empty()) {
         char ch = text.front();
         text.remove_prefix(1);
         if (ch IS '$') {
            auto number = read_capture_number(text, Captures.size() - 1);
            if (number < Captures.size()) State.output += Captures[number];
         }
         else if (ch IS '\\') {
            State.output += text.front();
            text.remove_prefix(1);
         }
         else State.output += ch;
      }
   }
   return ERR::Okay;
}

XPathVal XPathFunctionLibrary::function_replace(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   auto flags = (Args.size() IS 4) ? Args[3].to_string() : std::string();
   auto compiled = compile_xpath_regex(Args[1].to_string(), flags, Context);
   if (not compiled) return XPathVal();

   auto replacement = Args[2].to_string();
   bool quoted = flags.find('q') != flags.npos;
   auto input = Args[0].to_string();

   // Literal replacements need no capture vectors or callbacks. The Regex module expands '$' even in quoted text.
   if (replacement.find_first_of(quoted ? "$" : "$\\") IS replacement.npos) {
      std::string output;
      if (rx::Replace(compiled.get(), input, replacement, &output, RMATCH::NIL) != ERR::Okay) {
         return XPathVal(std::move(input));
      }
      return XPathVal(std::move(output));
   }

   if (not quoted and not valid_xpath_replacement(replacement)) {
      record_function_error(Context, "FORX0004: Invalid replacement string.");
      return XPathVal();
   }

   ReplaceStringState state{ input, replacement, quoted, 0, {} };
   auto cb = C_FUNCTION(&replace_string_cb, &state);
   rx::Search(compiled.get(), input, RMATCH::NIL, &cb);
   state.output += state.input.substr(state.offset);
   return XPathVal(std::move(state.output));
}

//********************************************************************************************************************
// Preserve leading, adjacent and trailing empty tokens. Only empty input produces the empty sequence.

XPathVal XPathFunctionLibrary::function_tokenize(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   auto flags = (Args.size() IS 3) ? Args[2].to_string() : std::string();
   auto compiled = compile_xpath_regex(Args[1].to_string(), flags, Context);
   if (not compiled) return XPathVal(NODES{});

   auto input = Args[0].to_string();
   if (input.empty()) return XPathVal(NODES{});

   kt::vector<std::string> tokens;
   rx::Split(compiled.get(), input, &tokens, RMATCH::NIL);

   SequenceBuilder builder;
   for (auto &token : tokens) append_value_to_sequence(XPathVal(std::move(token)), builder);
   return make_sequence_value(std::move(builder));
}

//********************************************************************************************************************
// Maintains state for the analyze-string function during regex matching. Tracks the builder accumulating results,
// the input string data, and the last processed offset to identify gaps between matches.

struct AnalyzeStringState
{
   SequenceBuilder *builder;
   const char *input_data;
   size_t input_length;
   size_t last_offset;
};

//********************************************************************************************************************
// Preserve the existing sequence of non-match, match and group strings for XML callers.

inline void append_analyze_string_segment(SequenceBuilder &Builder, std::string_view Segment)
{
   if (Segment.empty()) return;

   Builder.nodes.push_back(nullptr);
   Builder.attributes.push_back(nullptr);
   Builder.strings.push_back(std::format("non-match:{}", Segment));
}

static ERR analyze_string_cb(int Index, std::vector<std::string_view> &Captures, size_t MatchStart,
   size_t MatchEnd, AnalyzeStringState &State)
{
   if (Captures.empty()) return ERR::Okay;

   SequenceBuilder &builder = *State.builder;

   // Handle gap between last match and this match
   if (MatchStart > State.last_offset) {
      std::string_view gap(State.input_data + State.last_offset, MatchStart - State.last_offset);
      append_analyze_string_segment(builder, gap);
   }

   // Add the match itself
   builder.nodes.push_back(nullptr);
   builder.attributes.push_back(nullptr);
   builder.strings.push_back(std::format("match:{}", Captures[0]));

   // Add capture groups
   for (size_t index = 1; index < Captures.size(); ++index) {
      builder.nodes.push_back(nullptr);
      builder.attributes.push_back(nullptr);
      builder.strings.push_back(std::format("group{}:{}", index, Captures[index]));
   }

   // Update last offset to end of this match
   State.last_offset = MatchEnd;

   return ERR::Okay;
}

XPathVal XPathFunctionLibrary::function_analyze_string(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   std::string input = Args[0].to_string();
   std::string flags = (Args.size() > 2) ? Args[2].to_string() : std::string();

   auto compiled = compile_xpath_regex(Args[1].to_string(), flags, Context);
   if (not compiled) return XPathVal(NODES{});

   SequenceBuilder builder;
   AnalyzeStringState state{ &builder, input.data(), input.length(), 0 };
   auto cb = C_FUNCTION(&analyze_string_cb, &state);
   ERR search_result = rx::Search(compiled.get(), input, RMATCH::NIL, &cb);

   if (!search_result) {
      if (state.last_offset < state.input_length) {
         std::string_view tail(state.input_data + state.last_offset, state.input_length - state.last_offset);
         append_analyze_string_segment(builder, tail);
      }
   }
   else {
      builder.nodes.push_back(nullptr);
      builder.attributes.push_back(nullptr);
      builder.strings.push_back(std::format("non-match:{}", input));
   }

   return make_sequence_value(std::move(builder));
}
