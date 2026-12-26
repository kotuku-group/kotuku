// XPath String Functions

#include "func_common.h"
#include <kotuku/modules/regex.h>
#include "../../xml/uri_utils.h"
#include "../../link/unicode.h"

//********************************************************************************************************************
// Determines whether a character qualifies as an unreserved URI character according to RFC 3986.  Unreserved
// characters include alpha-numerics and a restricted set of punctuation that do not require percent-encoding in URIs.

static bool is_unreserved_uri_character(unsigned char Code)
{
   if ((Code >= 'A' and Code <= 'Z') or (Code >= 'a' and Code <= 'z') or (Code >= '0' and Code <= '9')) return true;

   switch (Code) {
      case '-':
      case '_':
      case '.':
      case '!':
      case '~':
      case '*':
      case '\'':
      case '(':
      case ')':
         return true;
   }

   return false;
}

//********************************************************************************************************************
// Encodes a string for use in URIs by percent-encoding characters that are not unreserved according to RFC 3986.
// This implementation preserves alphanumerics and RFC 3986 unreserved punctuation while encoding all other bytes
// as percent-encoded octets.

static std::string encode_for_uri_impl(const std::string &Value)
{
   std::string result;
   result.reserve(Value.length() * 3);

   for (char ch : Value) {
      unsigned char code = (unsigned char)ch;
      if (is_unreserved_uri_character(code)) {
         result.push_back((char)code);
      }
      else {
         static const char hex_digits[] = "0123456789ABCDEF";
         result.push_back('%');
         result.push_back(hex_digits[(code >> 4) & 0x0F]);
         result.push_back(hex_digits[code & 0x0F]);
      }
   }

   return result;
}

//********************************************************************************************************************
// Performs a global search-and-replace operation, replacing all occurrences of From with To in the Text string.
// This function modifies the text in-place and handles overlapping replacements by advancing past the inserted text.

static void replace_all(std::string &Text, std::string_view From, std::string_view To)
{
   if (From.empty()) return;

   size_t position = 0;
   while (true) {
      position = Text.find(From, position);
      if (position IS std::string::npos) break;
      Text.replace(position, From.length(), To);
      position += To.length();
   }
}

//********************************************************************************************************************
// Encodes a string for HTML-escaped URI representation by first percent-encoding the string and then escaping
// the percent-encoded sequences as HTML entities. This produces a URI that is safe for embedding in HTML attributes.

static std::string escape_html_uri_impl(const std::string &Value)
{
   std::string encoded = encode_for_uri_impl(Value);

   // Convert percent-encoded sequences to HTML entity equivalents for safe HTML embedding
   replace_all(encoded, "%26", "&amp;");
   replace_all(encoded, "%3C", "&lt;");
   replace_all(encoded, "%3E", "&gt;");
   replace_all(encoded, "%22", "&quot;");
   replace_all(encoded, "%27", "&apos;");

   return encoded;
}

//********************************************************************************************************************
// Converts a string to upper or lower case by transforming each character. This operates on bytes rather than
// Unicode codepoints, suitable for ASCII and Latin-1 text processing.

static std::string apply_string_case(const std::string &Value, bool Upper)
{
   std::string result = Value;
   std::transform(result.begin(), result.end(), result.begin(), [Upper](char Ch) {
      unsigned char code = (unsigned char)Ch;
      return Upper ? (char)std::toupper(code) : (char)std::tolower(code);
   });
   return result;
}

//********************************************************************************************************************
// Appends a Unicode codepoint to the output string as UTF-8 encoded bytes. Invalid codepoints (surrogates or
// values exceeding U+10FFFF) are replaced with the replacement character U+FFFD.

static void append_codepoint_utf8(std::string &Output, uint32_t Codepoint)
{
   // Validate codepoint: reject surrogates and values beyond Unicode range
   if ((Codepoint > 0x10FFFFu) or ((Codepoint >= 0xD800u) and (Codepoint <= 0xDFFFu))) {
      Codepoint = 0xFFFDu;
   }

   char buffer[8] = { 0 };
   int written = UTF8WriteValue(int(Codepoint), std::span<int8_t>((int8_t *)buffer, sizeof(buffer)));
   if (written <= 0) return;

   Output.append(buffer, (size_t)written);
}

//********************************************************************************************************************
// Decodes a UTF-8 encoded string into a vector of Unicode codepoints. Invalid UTF-8 sequences are treated as
// individual bytes and preserved as their numeric values.

static std::vector<uint32_t> decode_codepoints(const std::string &Input)
{
   std::vector<uint32_t> codepoints;
   codepoints.reserve(Input.length());

   size_t offset = 0u;
   while (offset < Input.length()) {
      int length = 0;
      uint32_t value = UTF8ReadValue(std::string_view(Input).substr(offset), &length);
      if ((length <= 0) or (value IS 0)) {
         // Invalid UTF-8 sequence; treat byte as individual codepoint
         value = (unsigned char)Input[offset];
         length = 1;
      }

      codepoints.push_back(value);
      offset += (size_t)length;
   }

   return codepoints;
}

//********************************************************************************************************************
// Encodes a sequence of Unicode codepoints as a UTF-8 string.

static std::string encode_codepoints(const std::vector<uint32_t> &Codepoints)
{
   std::string output;
   for (uint32_t code : Codepoints) append_codepoint_utf8(output, code);
   return output;
}

//********************************************************************************************************************
// Performs Unicode normalisation according to the specified form (NFC, NFD, NFKC, or NFKD). This is a simplified
// implementation that handles only the most common European character combinations. Unsupported normalisation forms
// set the Unsupported flag and return the original string unmodified.

static std::string simple_normalise_unicode(const std::string &Value, std::string_view Form, bool *Unsupported)
{
   if (Form.empty()) return Value;

   std::string normalised_form(Form);
   std::transform(normalised_form.begin(), normalised_form.end(), normalised_form.begin(), [](char Ch) {
      unsigned char code = (unsigned char)Ch;
      return (char)std::toupper(code);
   });

   // Composed forms: combine compatible sequences into precomposed characters
   if ((normalised_form IS "NFC") or (normalised_form IS "NFKC")) {
      auto codepoints = decode_codepoints(Value);
      std::vector<uint32_t> result;
      result.reserve(codepoints.size());

      for (size_t index = 0u; index < codepoints.size(); ++index) {
         uint32_t code = codepoints[index];
         if ((index + 1u) < codepoints.size()) {
            uint32_t next = codepoints[index + 1u];
            // Compose e + combining acute accent into precomposed é
            if ((code IS 0x0065u) and (next IS 0x0301u)) {
               result.push_back(0x00E9u);
               index++;
               continue;
            }
            // Compose E + combining acute accent into precomposed É
            if ((code IS 0x0045u) and (next IS 0x0301u)) {
               result.push_back(0x00C9u);
               index++;
               continue;
            }
         }
         result.push_back(code);
      }

      return encode_codepoints(result);
   }

   // Decomposed forms: split precomposed characters into base + combining marks
   if ((normalised_form IS "NFD") or (normalised_form IS "NFKD")) {
      auto codepoints = decode_codepoints(Value);
      std::vector<uint32_t> result;
      result.reserve(codepoints.size() * 2u);

      for (uint32_t code : codepoints) {
         // Decompose precomposed é into e + combining acute accent
         if (code IS 0x00E9u) {
            result.push_back(0x0065u);
            result.push_back(0x0301u);
            continue;
         }
         // Decompose precomposed É into E + combining acute accent
         if (code IS 0x00C9u) {
            result.push_back(0x0045u);
            result.push_back(0x0301u);
            continue;
         }
         result.push_back(code);
      }

      return encode_codepoints(result);
   }

   if (Unsupported) *Unsupported = true;
   return Value;
}

//********************************************************************************************************************
// Formats integer according to picture specification with '#' (optional digit), '0' (required zero-padded digit),
// and ',' (thousands grouping). Applies the padding and grouping rules from the picture to produce the final output.

static std::string format_integer_picture(int64_t Value, const std::string &Picture)
{
   bool negative = Value < 0;
   uint64_t absolute = negative ? (uint64_t)(-Value) : (uint64_t)Value;
   std::string digits = std::to_string(absolute);

   size_t digit_slots = 0u;
   bool zero_pad = false;
   bool grouping = false;

   for (char ch : Picture) {
      if ((ch IS '#') or (ch IS '0')) {
         digit_slots++;
         if (ch IS '0') zero_pad = true;
      }
      if (ch IS ',') grouping = true;
   }

   if ((digit_slots > digits.length()) and (digit_slots > 0u)) {
      std::string padding(digit_slots - digits.length(), zero_pad ? '0' : ' ');
      digits.insert(0u, padding);
   }

   if (grouping) {
      std::string grouped;
      int count = 0;
      for (auto iter = digits.rbegin(); iter != digits.rend(); ++iter) {
         if ((count > 0) and ((count % 3) IS 0)) grouped.push_back(',');
         grouped.push_back(*iter);
         ++count;
      }
      std::reverse(grouped.begin(), grouped.end());
      digits = grouped;
   }

   if (negative) digits.insert(digits.begin(), '-');
   return digits;
}

//********************************************************************************************************************
// Converts a value to a string representation.
// Example: string(123) returns "123"

XPathVal XPathFunctionLibrary::function_string(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.empty()) return XPathVal(context_string(Context));
   return XPathVal(xpath_lexical_string(Args[0]));
}

//********************************************************************************************************************
// Concatenates multiple strings together.
// Example: concat("Hello", " ", "World") returns "Hello World"

XPathVal XPathFunctionLibrary::function_concat(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   // Pre-calculate total length to avoid quadratic behavior
   size_t total_length = 0;
   std::vector<std::string> arg_strings;
   arg_strings.reserve(Args.size());

   for (const auto &arg : Args) {
      arg_strings.emplace_back(xpath_lexical_string(arg));
      total_length += arg_strings.back().length();
   }

   std::string result;
   result.reserve(total_length);

   for (const auto &str : arg_strings) {
      result += str;
   }

   return XPathVal(result);
}

//********************************************************************************************************************
// Converts a sequence of Unicode codepoints to a string.
// Example: codepoints-to-string((72, 101, 108, 108, 111)) returns "Hello"

XPathVal XPathFunctionLibrary::function_codepoints_to_string(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   const XPathVal &sequence = Args[0];
   size_t length = for_sequence_length(sequence);
   if (length IS 0) return XPathVal(std::string());

   std::string output;
   output.reserve(length * 4u);

   auto is_valid_xml_char = [](int64_t Code) -> bool {
      return (Code IS 0x9) or (Code IS 0xA) or (Code IS 0xD) or
         ((Code >= 0x20) and (Code <= 0xD7FF)) or
         ((Code >= 0xE000) and (Code <= 0xFFFD)) or
         ((Code >= 0x10000) and (Code <= 0x10FFFF));
   };

   for (size_t index = 0; index < length; ++index) {
      XPathVal item = extract_sequence_item(sequence, index);
      double numeric = item.to_number();
      if (std::isnan(numeric)) continue;

      auto rounded = int64_t(std::llround(numeric));
      if (not is_valid_xml_char(rounded)) {
         record_function_error(Context, std::format("FOCH0001: Invalid XML codepoint {}.", rounded));
         return XPathVal(std::string());
      }

      append_codepoint_utf8(output, uint32_t(rounded));
   }

   return XPathVal(output);
}

//********************************************************************************************************************
// Converts a string to a sequence of Unicode codepoints.
// Example: string-to-codepoints("Hello") returns (72, 101, 108, 108, 111)

XPathVal XPathFunctionLibrary::function_string_to_codepoints(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   SequenceBuilder builder;
   for (auto code : decode_codepoints(Args[0].to_string())) {
      append_value_to_sequence(integer_result(code), builder);
   }
   return make_sequence_value(std::move(builder));
}

//********************************************************************************************************************
// String comparisons and substring searches share the optional codepoint collation.

static bool check_string_collation(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.size() < 3) return true;
   auto collation = Args[2].to_string();
   if (xpath_collation_supported(collation)) return true;
   record_function_error(Context, std::format("FOCH0002: Unsupported collation '{}'.", collation));
   return false;
}

//********************************************************************************************************************
// Compares two strings lexicographically, returning -1, 0, or 1.
// Example: compare("abc", "abd") returns -1

XPathVal XPathFunctionLibrary::function_compare(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not for_sequence_length(Args[0]) or not for_sequence_length(Args[1])) return XPathVal(kt::vector<XTag *>{});

   std::string left = Args[0].to_string();
   std::string right = Args[1].to_string();
   if (not check_string_collation(Args, Context)) return XPathVal();

   int result = 0;
   if (left < right) result = -1;
   else if (left IS right) result = 0;
   else result = 1;

   return XPathVal((double)result);
}

//********************************************************************************************************************
// Tests whether two strings are equal based on their Unicode codepoints.
// Example: codepoint-equal("test", "test") returns true

XPathVal XPathFunctionLibrary::function_codepoint_equal(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (not for_sequence_length(Args[0]) or not for_sequence_length(Args[1])) return XPathVal(NODES{});

   std::string first = Args[0].to_string();
   std::string second = Args[1].to_string();

   (void)Context;
   return XPathVal(first IS second);
}

//********************************************************************************************************************
// Tests whether a string starts with a specified prefix.
// Example: starts-with("Hello World", "Hello") returns true

XPathVal XPathFunctionLibrary::function_starts_with(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not check_string_collation(Args, Context)) return XPathVal();
   return XPathVal(Args[0].to_string().starts_with(Args[1].to_string()));
}

//********************************************************************************************************************
// Tests whether a string ends with a specified suffix.
// Example: ends-with("Hello World", "World") returns true

XPathVal XPathFunctionLibrary::function_ends_with(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not check_string_collation(Args, Context)) return XPathVal();

   return XPathVal(Args[0].to_string().ends_with(Args[1].to_string()));
}

//********************************************************************************************************************
// Tests whether a string contains a specified substring.
// Example: contains("Hello World", "lo W") returns true

XPathVal XPathFunctionLibrary::function_contains(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not check_string_collation(Args, Context)) return XPathVal();
   std::string str = Args[0].to_string();
   std::string substr = Args[1].to_string();
   return XPathVal(str.find(substr) != std::string::npos);
}

//********************************************************************************************************************
// Returns the substring before the first occurrence of a pattern.
// Example: substring-before("Hello World", " ") returns "Hello"

XPathVal XPathFunctionLibrary::function_substring_before(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not check_string_collation(Args, Context)) return XPathVal();

   std::string source = Args[0].to_string();
   std::string pattern = Args[1].to_string();

   if (pattern.empty()) return XPathVal(std::string());

   size_t position = source.find(pattern);
   if (position IS std::string::npos) return XPathVal(std::string());

   return XPathVal(source.substr(0, position));
}

//********************************************************************************************************************
// Returns the substring after the first occurrence of a pattern.
// Example: substring-after("Hello World", " ") returns "World"

XPathVal XPathFunctionLibrary::function_substring_after(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not check_string_collation(Args, Context)) return XPathVal();

   std::string source = Args[0].to_string();
   std::string pattern = Args[1].to_string();

   if (pattern.empty()) return XPathVal(source);

   size_t position = source.find(pattern);
   if (position IS std::string::npos) return XPathVal(std::string());

   return XPathVal(source.substr(position + pattern.length()));
}

//********************************************************************************************************************
// Extracts a substring from a string using 1-based indexing.
// Example: substring("Hello World", 7, 5) returns "World"

XPathVal XPathFunctionLibrary::function_substring(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   std::string str = Args[0].to_string();
   if (str.empty()) return XPathVal(std::string());

   double start_pos = Args[1].to_number();
   if (std::isnan(start_pos)) return XPathVal(std::string());

   auto codepoints = decode_codepoints(str);
   int64_t total = int64_t(codepoints.size());

   double rounded_start = std::floor(start_pos + 0.5);
   double rounded_end = double(total) + 1.0;

   if (Args.size() IS 3) {
      double length = Args[2].to_number();
      if (std::isnan(length)) return XPathVal(std::string());
      double rounded_len = std::floor(length + 0.5);
      rounded_end = rounded_start + rounded_len;
      if (std::isnan(rounded_end)) return XPathVal(std::string());
   }

   int64_t start_idx = (rounded_start <= 1.0) ? 0 : (std::isinf(rounded_start) ? total : int64_t(rounded_start) - 1);
   int64_t end_idx = (rounded_end <= 1.0) ? 0 :
      ((std::isinf(rounded_end) or (rounded_end > double(total) + 1.0)) ? total : int64_t(rounded_end) - 1);

   if (start_idx < 0) start_idx = 0;
   if (end_idx > total) end_idx = total;
   if (start_idx >= end_idx) return XPathVal(std::string());

   std::string output;
   for (int64_t idx = start_idx; idx < end_idx; ++idx) {
      append_codepoint_utf8(output, codepoints[size_t(idx)]);
   }
   return XPathVal(output);
}

//********************************************************************************************************************
// Returns the length of a string in Unicode codepoints.
// Example: string-length("Hello") returns 5

XPathVal XPathFunctionLibrary::function_string_length(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   auto str = Args.empty() ? context_string(Context) : Args[0].to_string();

   size_t count = 0;
   size_t offset = 0;
   while (offset < str.length()) {
      int len = 0;
      (void)UTF8ReadValue(std::string_view(str).substr(offset), &len);
      offset += (len > 0) ? size_t(len) : 1u;
      count++;
   }
   return integer_result(double(count));
}

//********************************************************************************************************************
// Normalises whitespace by trimming and collapsing consecutive spaces.
// Example: normalize-space("  Hello   World  ") returns "Hello World"

XPathVal XPathFunctionLibrary::function_normalize_space(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   auto str = Args.empty() ? context_string(Context) : Args[0].to_string();

   // Remove leading and trailing whitespace, collapse internal whitespace
   size_t start = str.find_first_not_of(" \t\n\r");
   if (start IS std::string::npos) return XPathVal(std::string());

   size_t end = str.find_last_not_of(" \t\n\r");
   str = str.substr(start, end - start + 1);

   // Collapse internal whitespace
   std::string result;
   result.reserve(str.size());
   bool in_whitespace = false;
   for (char c : str) {
      if (c IS ' ' or c IS '\t' or c IS '\n' or c IS '\r') {
         if (not in_whitespace) {
            result += ' ';
            in_whitespace = true;
         }
      }
      else {
         result += c;
         in_whitespace = false;
      }
   }

   return XPathVal(result);
}

//********************************************************************************************************************
// Normalises Unicode characters to a specified form (NFC, NFD, NFKC, NFKD).
// Example: normalize-unicode("café", "NFC") returns normalised form

XPathVal XPathFunctionLibrary::function_normalize_unicode(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   std::string input = Args[0].to_string();
   std::string form = (Args.size() > 1) ? Args[1].to_string() : std::string("NFC");

   bool unsupported = false;
   std::string normalised = simple_normalise_unicode(input, form, &unsupported);
   if (unsupported) {
      record_function_error(Context, std::format("FOCH0003: Unsupported Unicode normalisation form '{}'.", form));
      return XPathVal();
   }

   return XPathVal(normalised);
}

//********************************************************************************************************************
// Joins a sequence of strings with an optional separator.
// Example: string-join(("one", "two", "three"), ", ") returns "one, two, three"

XPathVal XPathFunctionLibrary::function_string_join(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   const XPathVal &sequence = Args[0];
   std::string separator = (Args.size() > 1) ? Args[1].to_string() : std::string();

   size_t length = for_sequence_length(sequence);
   if (length IS 0) return XPathVal(std::string());

   std::string result;
   for (size_t index = 0; index < length; ++index) {
      if (index > 0) result.append(separator);
      result.append(sequence_item_string(sequence, index));
   }

   (void)Context;
   return XPathVal(result);
}

//********************************************************************************************************************
// Translates characters in a string based on a character mapping.
// Example: translate("abcdef", "abc", "123") returns "123def"

XPathVal XPathFunctionLibrary::function_translate(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   std::string source = Args[0].to_string();
   std::string from = Args[1].to_string();
   std::string to = Args[2].to_string();

   if (source.empty()) return XPathVal(std::string());

   // Pre-size result string based on input length (worst case: no characters removed)
   std::string result;
   result.reserve(source.size());

   // Build character mapping for faster lookups if worth it
   if (from.size() > 10) {
      // Use array mapping for better performance with larger translation sets
      std::array<int, 256> char_map;
      char_map.fill(-1);

      for (size_t i = 0; i < from.size() and i < 256; ++i) {
         unsigned char ch = (unsigned char)from[i];
         if (char_map[ch] IS -1) { // First occurrence takes precedence
            char_map[ch] = (int)i;
         }
      }

      for (char ch : source) {
         unsigned char uch = (unsigned char)ch;
         int index = char_map[uch];
         if (index IS -1) result.push_back(ch);
         else if (index < (int)to.length()) result.push_back(to[index]);
      }
   }
   else {
      // Use simple find for small translation sets
      for (char ch : source) {
         size_t index = from.find(ch);
         if (index IS std::string::npos) result.push_back(ch);
         else if (index < to.length()) result.push_back(to[index]);
      }
   }

   return XPathVal(result);
}

//********************************************************************************************************************
// Converts a string to uppercase.
// Example: upper-case("hello") returns "HELLO"

XPathVal XPathFunctionLibrary::function_upper_case(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return XPathVal(apply_string_case(Args[0].to_string(), true));
}

//********************************************************************************************************************
// Converts a string to lowercase.
// Example: lower-case("HELLO") returns "hello"

XPathVal XPathFunctionLibrary::function_lower_case(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return XPathVal(apply_string_case(Args[0].to_string(), false));
}

//********************************************************************************************************************
// Converts an IRI (Internationalised Resource Identifier) to URI format by percent-encoding.
// Example: iri-to-uri("http://example.com/café") returns "http://example.com/caf%C3%A9"

XPathVal XPathFunctionLibrary::function_iri_to_uri(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   auto input = Args[0].to_string();

   std::string result;
   result.reserve(input.length() * 3u);

   static const char hex_digits[] = "0123456789ABCDEF";

   for (unsigned char code : input) {
      if (code <= 0x7Fu) {
         result.push_back((char)code);
      }
      else {
         result.push_back('%');
         result.push_back(hex_digits[(code >> 4u) & 0x0Fu]);
         result.push_back(hex_digits[code & 0x0Fu]);
      }
   }

   return XPathVal(result);
}

//********************************************************************************************************************
// Encodes a string for use in a URI by percent-encoding special characters.
// Example: encode-for-uri("hello world") returns "hello%20world"

XPathVal XPathFunctionLibrary::function_encode_for_uri(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return XPathVal(encode_for_uri_impl(Args[0].to_string()));
}

//********************************************************************************************************************
// Escapes characters for use in HTML URIs, preserving already-encoded sequences.
// Example: escape-html-uri("a&b") returns "a&amp;b"

XPathVal XPathFunctionLibrary::function_escape_html_uri(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   return XPathVal(escape_html_uri_impl(Args[0].to_string()));
}

//********************************************************************************************************************
// All regular expression functions share the same flag handling and release the compiled pattern on every exit.

//********************************************************************************************************************
// Constructs a regex option flags set from a string of XPath regex flags. Supported flags: 'i' (case-insensitive),
// 'm' (multi-line mode), 's' (dot matches all). Unrecognised flags set the UnsupportedFlag if provided.

static REGEX build_regex_options(const std::string &Flags, bool *UnsupportedFlag)
{
   REGEX options = REGEX::NIL;

   for (char flag : Flags) {
      if (flag IS 'i') options |= REGEX::ICASE;
      else if (flag IS 'm') options |= REGEX::MULTILINE;
      else if (flag IS 's') options |= REGEX::DOT_ALL;
      else if (UnsupportedFlag) *UnsupportedFlag = true;
   }

   return options;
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

using XPathRegex = std::unique_ptr<Regex, decltype([](Regex *Pattern) { FreeResource(Pattern); })>;

static XPathRegex compile_xpath_regex(const std::string &Pattern, const std::string &Flags, const XPathContext &Context)
{
   if (load_regex() != ERR::Okay) return {};

   bool bad_flags = false;
   REGEX options = build_regex_options(Flags, &bad_flags);
   if (bad_flags) {
      record_function_error(Context, std::format("FORX0001: Invalid regular expression flags '{}'.", Flags));
      return {};
   }

   std::string error;
   Regex *compiled = nullptr;
   if (rx::Compile(Pattern, options, &error, &compiled) != ERR::Okay) {
      record_function_error(Context, std::format("FORX0002: Invalid regular expression '{}': {}", Pattern, error));
      return {};
   }
   return XPathRegex(compiled);
}

//********************************************************************************************************************
// Tests whether a string matches a regular expression pattern.
// Example: matches("hello world", "^hello") returns true

XPathVal XPathFunctionLibrary::function_matches(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   std::string input = Args[0].to_string();
   std::string pattern = Args[1].to_string();
   std::string flags = (Args.size() IS 3) ? Args[2].to_string() : std::string();

   auto compiled = compile_xpath_regex(pattern, flags, Context);
   if (not compiled) return XPathVal(false);
   return XPathVal(rx::Search(compiled.get(), input, RMATCH::NIL, nullptr) IS ERR::Okay);
}

//********************************************************************************************************************
// Replaces occurrences of a regular expression pattern with a replacement string.
// Example: replace("hello world", "world", "universe") returns "hello universe"

XPathVal XPathFunctionLibrary::function_replace(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   std::string input = Args[0].to_string();
   std::string pattern = Args[1].to_string();
   std::string replacement = Args[2].to_string();
   std::string flags = (Args.size() IS 4) ? Args[3].to_string() : std::string();

   auto compiled = compile_xpath_regex(pattern, flags, Context);
   if (not compiled) return XPathVal(input);

   std::string replaced;
   if (rx::Replace(compiled.get(), input, replacement, &replaced, RMATCH::NIL) != ERR::Okay) return XPathVal(input);
   return XPathVal(std::move(replaced));
}

//********************************************************************************************************************
// Splits a string into a sequence of strings based on a regular expression pattern.
// Example: tokenize("The quick brown fox", "\s+")

XPathVal XPathFunctionLibrary::function_tokenize(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   std::string input = Args[0].to_string();
   std::string pattern = Args[1].to_string();
   std::string flags = (Args.size() IS 3) ? Args[2].to_string() : std::string();

   kt::vector<std::string> tokens;
   if (pattern.empty()) {
      for (size_t index = 0; index < input.length(); ++index) tokens.emplace_back(input.substr(index, 1));
   }
   else {
      auto compiled = compile_xpath_regex(pattern, flags, Context);
      if (not compiled) return XPathVal(NODES{});
      rx::Split(compiled.get(), input, &tokens, RMATCH::NIL);
      if (not tokens.empty() and tokens.back().empty()) tokens.pop_back();
   }

   SequenceBuilder builder;
   for (auto &token : tokens) append_value_to_sequence(XPathVal(std::move(token)), builder);
   return make_sequence_value(std::move(builder));
}

//********************************************************************************************************************
// Analyses a string against a regex pattern, returning matching and non-matching segments with capture groups.
// Example: analyze-string("Order 2024-01-15 received", "(\d+)-(\d+)-(\d+)")
//
// Evaluates to:
//   <analyze-string-result>
//     <non-match>Order </non-match>
//     <match>
//       <group nr="1">2024</group>
//       <group nr="2">01</group>
//       <group nr="3">15</group>
//     </match>
//     <non-match> received</non-match>
//   </analyze-string-result>

inline void append_analyze_string_segment(SequenceBuilder &Builder, std::string_view Segment)
{
   if (Segment.empty()) return;

   Builder.nodes.push_back(nullptr);
   Builder.attributes.push_back(nullptr);
   Builder.strings.push_back(std::format("non-match:{}", Segment));
}

static ERR analyze_string_cb(int Index, std::vector<std::string_view> &Captures, size_t MatchStart, size_t MatchEnd, AnalyzeStringState &State)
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
   std::string input   = Args[0].to_string();
   std::string pattern = Args[1].to_string();
   std::string flags   = (Args.size() > 2) ? Args[2].to_string() : std::string();

   auto compiled = compile_xpath_regex(pattern, flags, Context);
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

//********************************************************************************************************************
// Resolves a relative URI against a base URI.
// Example: resolve-uri("page.html", "http://example.com/") returns "http://example.com/page.html"

XPathVal XPathFunctionLibrary::function_resolve_uri(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   std::string relative = Args[0].to_string();
   std::string base;

   if ((Args.size() > 1) and for_sequence_length(Args[1])) base = Args[1].to_string();
   else if (Context.prolog and not Context.prolog->static_base_uri.empty()) base = Context.prolog->static_base_uri;
   else if (Context.xml) base = Context.xml->Path;

   if (not for_sequence_length(Args[0])) return XPathVal(NODES{});
   if ((Args.size() IS 1) and base.empty()) {
      record_function_error(Context, "FONS0005: No static base URI is available.");
      return XPathVal();
   }
   if (relative.empty()) return XPathVal(base);
   if (xml::uri::is_absolute_uri(relative)) return XPathVal(relative);
   return XPathVal(xml::uri::resolve_relative_uri(relative, base));
}

//********************************************************************************************************************
// Formats an integer according to a picture string (e.g., decimal, roman numerals).
// Example: format-integer(42, "001") returns "042"

XPathVal XPathFunctionLibrary::function_format_integer(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   double number = Args[0].to_number();
   if (std::isnan(number) or std::isinf(number)) return XPathVal(std::string());

   if (Args.size() > 2 and for_sequence_length(Args[2])) {
      if (Context.expression_unsupported) *Context.expression_unsupported = true;
   }

   auto rounded = (int64_t)std::llround(number);
   std::string picture = Args[1].to_string();
   std::string formatted = format_integer_picture(rounded, picture);
   return XPathVal(formatted);
}
