//********************************************************************************************************************
// XML Entity Decoding and Character Reference Processing
//
// Provides functions for decoding XML entity references and numeric character references in XML content.  This
// module handles both named entities (like &amp;, &lt;, &gt;) and numeric character references (&#xHH; and &#DDD;)
// according to XML specifications.
//
// Key functionality:
//   - Numeric character reference decoding (decimal and hexadecimal)
//   - Unicode codepoint to UTF-8 conversion
//   - Entity reference lookup and substitution
//   - Character validation and bounds checking
//
// The implementation ensures safe decoding of XML escape sequences whilst preserving Unicode correctness and
// handling edge cases like invalid references and out-of-range codepoints.

#include "unescape.h"
#include <charconv>
#include <span>
#include <stdint.h>
#include <string.h>
#include "xml.h"
#include "../link/unicode.h"

#define IS ==

static bool is_xml_name_start(uint32_t Codepoint)
{
   if (Codepoint < 0x80) return is_name_start(char(Codepoint));
   return ((Codepoint >= 0xc0) and (Codepoint <= 0xd6)) or
      ((Codepoint >= 0xd8) and (Codepoint <= 0xf6)) or ((Codepoint >= 0xf8) and (Codepoint <= 0x2ff)) or
      ((Codepoint >= 0x370) and (Codepoint <= 0x37d)) or ((Codepoint >= 0x37f) and (Codepoint <= 0x1fff)) or
      ((Codepoint >= 0x200c) and (Codepoint <= 0x200d)) or ((Codepoint >= 0x2070) and (Codepoint <= 0x218f)) or
      ((Codepoint >= 0x2c00) and (Codepoint <= 0x2fef)) or ((Codepoint >= 0x3001) and (Codepoint <= 0xd7ff)) or
      ((Codepoint >= 0xf900) and (Codepoint <= 0xfdcf)) or ((Codepoint >= 0xfdf0) and (Codepoint <= 0xfffd)) or
      ((Codepoint >= 0x10000) and (Codepoint <= 0xeffff));
}

// XML NMTOKEN allows any NameChar in the first position.
std::string_view read_xml_name(std::string_view &Text, bool AllowTokenStart)
{
   size_t length = 0;
   while (length < Text.size()) {
      int width = 1;
      uint32_t codepoint = uint8_t(Text[length]);
      if (codepoint >= 0x80) codepoint = UTF8ReadValue(Text.substr(length), &width);
      if (not is_xml_name_start(codepoint)) {
         if (not length and not AllowTokenStart) break;
         if (codepoint < 0x80) {
            if (not is_name_char(char(codepoint))) break;
         }
         else if ((codepoint != 0xb7) and ((codepoint < 0x300) or (codepoint > 0x36f)) and
                  ((codepoint < 0x203f) or (codepoint > 0x2040))) break;
      }
      length += width;
   }

   const auto name = Text.substr(0, length);
   Text.remove_prefix(length);
   return name;
}

bool decode_numeric_reference(std::string_view Reference, char *Buffer, size_t &ResultLength, XMF Flags)
{
   if ((Reference.size() < 4) or (not Reference.starts_with("&#")) or (not Reference.ends_with(';'))) return false;

   const bool hex = (Reference[2] IS 'x') or ((not strict_xml(Flags)) and (Reference[2] IS 'X'));
   const auto end = Reference.data() + Reference.size() - 1;
   const auto digits = Reference.data() + (hex ? 3 : 2);
   uint32_t unicode = 0;
   const auto parsed = std::from_chars(digits, end, unicode, hex ? 16 : 10);
   if ((parsed.ec != std::errc()) or (parsed.ptr != end)) return false;
   if (((Flags & XMF::PARSE_HTML) IS XMF::NIL) and not ((unicode IS 9) or (unicode IS 10) or (unicode IS 13) or
       ((unicode >= 0x20) and (unicode <= 0xd7ff)) or ((unicode >= 0xe000) and (unicode <= 0xfffd)) or
       ((unicode >= 0x10000) and (unicode <= 0x10ffff)))) return false;

   if (unicode > 0x10ffff) return false;
   ResultLength = UTF8WriteValue(int(unicode), std::span<int8_t>((int8_t *)Buffer, 6));
   return ResultLength > 0;
}

static const XMLStringLookupMap<std::string_view> glOfficial = {
   { "amp",  "&" },
   { "lt",   "<" },
   { "gt",   ">" },
   { "apos", "\'" },
   { "quot", "\"" }
};

static const XMLStringLookupMap<uint16_t> glHTML = {
   { "AElig",   0xc6 },
   { "Aacute",  0xC1 },
   { "Acirc",   0xC2 },
   { "Agrave",  0xC0 },
   { "Alpha",   0x391 },
   { "Aring",   0xC5 },
   { "Atilde",  0xC3 },
   { "Auml",    0xC4 },
   { "Beta",    0x392 },
   { "Ccedil",  0xC7 },
   { "Chi",     0x3A7 },
   { "Dagger",  0x2021 },
   { "Delta",   0x394 },
   { "ETH",     0xD0 },
   { "Eacute",  0xC9 },
   { "Ecirc",   0xCA },
   { "Egrave",  0xC8 },
   { "Epsilon", 0x395 },
   { "Eta",     0x397 },
   { "Euml",    0xCB },
   { "Gamma",   0x393 },
   { "Iacute",  0xCD },
   { "Icirc",   0xCE },
   { "Igrave",  0xCC },
   { "Iota",    0x399 },
   { "Iuml",    0xCF },
   { "Kappa",   0x39A },
   { "Lambda",  0x39B },
   { "Mu",      0x39C },
   { "Ntilde",  0xD1 },
   { "Nu",      0x39D },
   { "OElig",   0x152 },
   { "Oacute",  0xD3 },
   { "Ocirc",   0xD4 },
   { "Ograve",  0xD2 },
   { "Omega",   0x3A9 },
   { "Omicron", 0x39F },
   { "Oslash",  0xD8 },
   { "Otilde",  0xD5 },
   { "Ouml",    0xD6 },
   { "Phi",     0x3A6 },
   { "Pi",      0x3A0 },
   { "Prime",   0x2033 },
   { "Psi",     0x3A8 },
   { "Rho",     0x3A1 },
   { "Scaron",  0x160 },
   { "Sigma",   0x3A3 },
   { "THORN",   0xDE },
   { "Tau",     0x3A4 },
   { "Theta",   0x398 },
   { "Uacute",  0xDA },
   { "Ucirc",   0xDB },
   { "Ugrave",  0xD9 },
   { "Upsilon", 0x3A5 },
   { "Uuml",    0xDC },
   { "Xi",      0x39E },
   { "Yacute",  0xDD },
   { "Yuml",    0x178 },
   { "Zeta",    0x396 },
   { "aacute",  0xE1 },
   { "acirc",   0xE2 },
   { "acute",   0xB4 },
   { "aelig",   0xE6 },
   { "agrave",  0xE0 },
   { "alefsym", 0x2135 },
   { "alpha",   0x3B1 },
   { "and",     0x2227 },
   { "ang",     0x2220 },
   { "aring",   0xE5 },
   { "asymp",   0x2248 },
   { "atilde",  0xE3 },
   { "auml",    0xE4 },
   { "bdquo",   0x201E },
   { "beta",    0x3B2 },
   { "brvbar",  0xA6 },
   { "bull",    0x2022 },
   { "cap",     0x2229 },
   { "ccedil",  0xE7 },
   { "cedil",   0xB8 },
   { "cent",    0xA2 },
   { "chi",     0x3C7 },
   { "circ",    0x2C6 },
   { "clubs",   0x2663 },
   { "cong",    0x2245 },
   { "copy",    0xA9 },
   { "crarr",   0x21B5 },
   { "cup",     0x222A },
   { "curren",  0xA4 },
   { "dArr",    0x21D3 },
   { "dagger",  0x2020 },
   { "darr",    0x2193 },
   { "deg",     0xB0 },
   { "delta",   0x3B4 },
   { "diams",   0x2666 },
   { "divide",  0xF7 },
   { "eacute",  0xE9 },
   { "ecirc",   0xEA },
   { "egrave",  0xE8 },
   { "empty",   0x2205 },
   { "emsp",    0x2003 },
   { "ensp",    0x2002 },
   { "epsilon", 0x3B5 },
   { "equiv",   0x2261 },
   { "eta",     0x3B7 },
   { "eth",     0xF0 },
   { "euml",    0xEB },
   { "euro",    0x20AC },
   { "exist",   0x2203 },
   { "fnof",    0x192 },
   { "forall",  0x2200 },
   { "frac12",  0xBD },
   { "frac14",  0xBC },
   { "frac34",  0xBE },
   { "frasl",   0x2044 },
   { "gamma",   0x3B3 },
   { "ge",      0x2265 },
   { "gt",      0x3E },
   { "hArr",    0x21D4 },
   { "harr",    0x2194 },
   { "hearts",  0x2665 },
   { "hellip",  0x2026 },
   { "iacute",  0xED },
   { "icirc",   0xEE },
   { "iexcl",   0xA1 },
   { "igrave",  0xEC },
   { "image",   0x2111 },
   { "infin",   0x221E },
   { "int",     0x222B },
   { "iota",    0x3B9 },
   { "iquest",  0xBF },
   { "isin",    0x2208 },
   { "iuml",    0xEF },
   { "kappa",   0x3BA },
   { "lArr",    0x21D0 },
   { "lambda",  0x3BB },
   { "lang",    0x2329 },
   { "laquo",   0xAB },
   { "larr",    0x2190 },
   { "lceil",   0x2308 },
   { "ldquo",   0x201C },
   { "le",      0x2264 },
   { "lfloor",  0x230A },
   { "lowast",  0x2217 },
   { "loz",     0x25CA },
   { "lrm",     0x200E },
   { "lsaquo",  0x2039 },
   { "lsquo",   0x2018 },
   { "lt",     '<' },
   { "macr",    0xAF },
   { "mdash",   0x2014 },
   { "micro",   0xB5 },
   { "middot",  0xB7 },
   { "minus",   0x2212 },
   { "mu",      0x3BC },
   { "nabla",   0x2207 },
   { "nbsp",    0xA0 },
   { "ndash",   0x2013 },
   { "ne",      0x2260 },
   { "ni",      0x220B },
   { "not",     0xAC },
   { "notin",   0x2209 },
   { "nsub",    0x2284 },
   { "ntilde",  0xF1 },
   { "nu",      0x3BD },
   { "oacute",  0xF3 },
   { "ocirc",   0xF4 },
   { "oelig",   0x153 },
   { "ograve",  0xF2 },
   { "oline",   0x203E },
   { "omega",   0x3C9 },
   { "omicron", 0x3BF },
   { "oplus",   0x2295 },
   { "or",      0x2228 },
   { "ordf",    0xAA },
   { "ordm",    0xBA },
   { "oslash",  0xF8 },
   { "otilde",  0xF5 },
   { "otimes",  0x2297 },
   { "ouml",    0xF6 },
   { "para",    0xB6 },
   { "part",    0x2202 },
   { "permil",  0x2030 },
   { "perp",    0x22A5 },
   { "phi",     0x3D5 },
   { "pi",      0x3C0 },
   { "piv",     0x3D6 },
   { "plusmn",  0xB1 },
   { "pound",   0xA3 },
   { "prime",   0x2032 },
   { "prod",    0x220F },
   { "prop",    0x221D },
   { "psi",     0x3C8 },
   { "quot",    0x22 },
   { "rArr",    0x21D2 },
   { "radic",   0x221A },
   { "rang",    0x232A },
   { "raquo",   0xBB },
   { "rarr",    0x2192 },
   { "rceil",   0x2309 },
   { "rdquo",   0x201D },
   { "real",    0x211C },
   { "reg",     0xAE },
   { "rfloor",  0x230B },
   { "rho",     0x3C1 },
   { "rlm",     0x200F },
   { "rsaquo",  0x203A },
   { "rsquo",   0x2019 },
   { "sbquo",   0x201A },
   { "scaron",  0x161 },
   { "sdot",    0x22C5 },
   { "sect",    0xA7 },
   { "shy",     0xAD },
   { "sigma",   0x3C3 },
   { "sigmaf",  0x3C2 },
   { "sim",     0x223C },
   { "spades",  0x2660 },
   { "sub",     0x2282 },
   { "sube",    0x2286 },
   { "sum",     0x2211 },
   { "sup",     0x2283 },
   { "sup1",    0xB9 },
   { "sup2",    0xB2 },
   { "sup3",    0xB3 },
   { "supe",    0x2287 },
   { "szlig",   0xDF },
   { "tau",     0x3C4 },
   { "there4",  0x2234 },
   { "theta",   0x3B8 },
   { "thetasym",0x3D1 },
   { "thinsp",  0x2009 },
   { "thorn",   0xFE },
   { "tilde",   0x2DC },
   { "times",   0xD7 },
   { "trade",   0x2122 },
   { "uArr",    0x21D1 },
   { "uacute",  0xFA },
   { "uarr",    0x2191 },
   { "ucirc",   0xFB },
   { "ugrave",  0xF9 },
   { "uml",     0xA8 },
   { "upsih",   0x3D2 },
   { "upsilon", 0x3C5 },
   { "uuml",    0xFC },
   { "weierp",  0x2118 },
   { "xi",      0x3BE },
   { "yacute",  0xFD },
   { "yen",     0xA5 },
   { "yuml",    0xFF },
   { "zeta",    0x3B6 },
   { "zwj",     0x200D },
   { "zwnj",    0x200C }
};

struct EntityScan {
   ankerl::unordered_dense::set<const XMLEntityValue *> Active;
   ankerl::unordered_dense::set<std::string_view> Validated;
};

// Keep Text unchanged while scanning so declaration offsets stay valid and replacements are decoded only once.
static ERR scan_references(XMF Flags, std::string_view Text, const XMLDeclarations &Declarations,
   std::string *Decoded, EntityScan &Scan, bool EntityValue = false, std::span<const size_t> ParameterReferences = {})
{
   const bool strict = strict_xml(Flags);
   const bool parse_entities = (Flags & XMF::PARSE_ENTITY) != XMF::NIL;
   const bool parse_html = (Flags & XMF::PARSE_HTML) != XMF::NIL;
   const bool scan_markup = EntityValue and (not parse_html);
   if ((not Decoded) or (not parse_entities) or strict) ParameterReferences = {};
   std::string output;
   size_t literal_start = 0;
   size_t position = 0;
   size_t marker = 0;
   while (true) {
      while ((not ParameterReferences.empty()) and (ParameterReferences.front() < position)) {
         ParameterReferences = ParameterReferences.subspan(1);
      }
      if (marker <= position) marker = scan_markup ? Text.find_first_of("<&", position) : Text.find('&', position);
      position = ParameterReferences.empty() ? marker : std::min(marker, ParameterReferences.front());
      if (position IS Text.npos) break;
      if (Text[position] IS '<') {
         // References in these parts of an entity's replacement text are literal.
         const auto tail = Text.substr(position);
         std::string_view terminator;
         size_t opener_length = 0;
         if (tail.starts_with("<![CDATA[")) {
            terminator = "]]>";
            opener_length = 9;
         }
         else if (tail.starts_with("<!--")) {
            terminator = "-->";
            opener_length = 4;
         }
         else if (tail.starts_with("<?")) {
            terminator = "?>";
            opener_length = 2;
         }

         if (opener_length) {
            const auto end = Text.find(terminator, position + opener_length);
            if (end != Text.npos) {
               position = end + terminator.size();
               continue;
            }
            if (strict) return ERR::InvalidData;
         }

         position++;
         continue;
      }

      const auto end = Text.find(';', position + 1);
      if (end IS Text.npos) {
         if (strict) return ERR::InvalidData;
         break;
      }

      const auto reference = Text.substr(position, end - position + 1);
      const auto name = reference.substr(1, reference.size() - 2);
      std::optional<std::string_view> replacement;
      char utf8[6];
      std::string resolved;

      if (Text[position] IS '%') {
         if (const auto parameter = Declarations.ParameterEntities.find(name);
               (parameter != Declarations.ParameterEntities.end()) and Scan.Active.insert(&parameter->second).second) {
            auto error = scan_references(Flags, parameter->second.Text, Declarations, &resolved, Scan, true,
               parameter->second.ParameterReferences);
            Scan.Active.erase(&parameter->second);
            if (error != ERR::Okay) return error;
            replacement = resolved;
         }
      }
      else if (name.starts_with('#')) {
         size_t length = 0;
         if (decode_numeric_reference(reference, utf8, length, Flags)) replacement.emplace(utf8, length);
      }
      else if (const auto entity = glOfficial.find(name); entity != glOfficial.end()) replacement = entity->second;
      else if (const auto entity = Declarations.Entities.find(name);
               (strict or parse_entities) and (entity != Declarations.Entities.end())) {
         const auto &[value, kind] = entity->second;
         if (strict and (kind IS XMLEntityKind::UNPARSED)) return ERR::InvalidData;

         const bool expand = Decoded and parse_entities and Declarations.Parsed;
         if (kind IS XMLEntityKind::INTERNAL) {
            if ((not expand) and ((not strict) or Scan.Validated.contains(name))) {
               position = end + 1;
               continue;
            }

            if (not Scan.Active.insert(&value).second) {
               if (strict) return ERR::InvalidData;
            }
            else {
               auto error = scan_references(Flags, value.Text, Declarations, expand ? &resolved : nullptr, Scan, true,
                  value.ParameterReferences);
               Scan.Active.erase(&value);
               if (error != ERR::Okay) return error;
               if (expand) replacement = resolved;
               else Scan.Validated.insert(entity->first);
            }
         }
         else if (expand and ((Flags & XMF::STANDALONE) IS XMF::NIL)) replacement = value.Text;

         if (not replacement) {
            position = end + 1;
            continue;
         }
      }
      else if (parse_html and not parse_entities) {
         if (const auto entity = glHTML.find(name); entity != glHTML.end()) {
            const auto length = UTF8WriteValue(entity->second, std::span<int8_t>((int8_t *)utf8, sizeof(utf8)));
            replacement.emplace(utf8, length);
         }
      }
      else if (Declarations.Skipped) {
         auto remaining = name;
         if ((not read_xml_name(remaining).empty()) and remaining.empty()) {
            position = end + 1;
            continue;
         }
      }

      if (not replacement) {
         if (strict) return ERR::InvalidData;
         position++;
      }
      else if (Decoded) {
         output.append(Text.substr(literal_start, position - literal_start));
         output.append(*replacement);
         position = literal_start = end + 1;
      }
      else position = end + 1;
   }
   if (literal_start) {
      output.append(Text.substr(literal_start));
      *Decoded = std::move(output);
   }
   else if (Decoded and (Decoded->data() != Text.data())) Decoded->assign(Text);
   return ERR::Okay;
}

//********************************************************************************************************************

ERR validate_references(XMF Flags, std::string_view Text, const XMLDeclarations &Declarations)
{
   EntityScan scan;
   return scan_references(Flags, Text, Declarations, nullptr, scan);
}

ERR decode_references(XMF Flags, std::string_view Text, std::string &Result)
{
   EntityScan scan;
   return scan_references(Flags, Text, {}, &Result, scan);
}

ERR decode_entity_value(XMF Flags, const XMLEntityValue &Value, std::string &Text, const XMLDeclarations &Declarations)
{
   EntityScan scan;
   return scan_references(Flags, Value.Text, Declarations, &Text, scan, true, Value.ParameterReferences);
}

ERR unescape_all(XMF Flags, TAGS &Tags, const XMLDeclarations &Declarations)
{
   const bool decode = (Flags & XMF::NO_ESCAPE) IS XMF::NIL;
   for (auto &tag : Tags) {
      if (not tag.Children.empty()) {
         if (auto error = unescape_all(Flags, tag.Children, Declarations); error != ERR::Okay) return error;
      }

      if ((tag.Flags & (XTF::CDATA|XTF::COMMENT)) != XTF::NIL) continue;
      if (strict_xml(Flags) and ((tag.Flags & XTF::INSTRUCTION) != XTF::NIL)) continue;
      for (auto &attrib : tag.Attribs) {
         if (attrib.Value.empty()) continue;
         EntityScan scan;
         const auto error = scan_references(Flags, attrib.Value, Declarations, decode ? &attrib.Value : nullptr, scan);
         if (error != ERR::Okay) {
            kt::Log(__FUNCTION__).warning("Invalid XML character or entity reference at line %d.", tag.LineNo);
            return error;
         }
      }
   }
   return ERR::Okay;
}
