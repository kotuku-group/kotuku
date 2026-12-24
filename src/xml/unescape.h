//********************************************************************************************************************
// XML Entity and Character Reference Decoding Interface
//
// Provides functions for decoding XML entity references and numeric character references.  These utilities
// handle the conversion of XML escape sequences back to their literal character representations.
//
// Key functions:
//   - decode_numeric_reference: Decodes &#xHH; and &#DDD; character references to UTF-8
//   - unescape_all: Processes all entity references in an XML document's tag content
//
// This module ensures proper handling of XML escape sequences whilst maintaining Unicode correctness.

#pragma once

#include <cstddef>
#include "xml.h"

constexpr bool strict_xml(XMF Flags)
{
   return (Flags & (XMF::WELL_FORMED|XMF::PARSE_HTML)) IS XMF::WELL_FORMED;
}

bool decode_numeric_reference(std::string_view Reference, char *Buffer, size_t &ResultLength, XMF Flags);
std::string_view read_xml_name(std::string_view &Text, bool AllowTokenStart = false);
ERR validate_references(XMF Flags, std::string_view Text, const XMLDeclarations &Declarations);
ERR decode_references(XMF Flags, std::string_view Text, std::string &Result);
ERR decode_entity_value(XMF Flags, const XMLEntityValue &Value, std::string &Text, const XMLDeclarations &Declarations);
ERR unescape_all(XMF Flags, TAGS &Tags, const XMLDeclarations &Declarations);
