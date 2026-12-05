//********************************************************************************************************************
// XML Module Functions and Utilities
//
// Provides string utilities, character classification, and helper functions for the XML module.  These functions
// support XML serialisation, attribute value escaping, content formatting, and general-purpose string operations
// used throughout the XML processing pipeline.
//
// Key functionality:
//   - XML character escaping and attribute value formatting
//   - String utilities for XML content manipulation
//   - Character classification for XML syntax validation
//   - URI handling and encoding utilities
//
// This module ensures consistent XML output formatting and provides the building blocks for safe XML generation.

#include <ankerl/unordered_dense.h>
#include <format>
#include <vector>
#include <utility>

#include "unescape.h"
#include "uri_utils.h"

static void output_attribvalue(std::string_view String, std::ostringstream &Output)
{
   size_t last_pos = 0;
   for (size_t i = 0; i < String.size(); ++i) {
      auto escape = xml_escape_table[static_cast<unsigned char>(String[i])];
      if (escape) {
         // Output any unescaped characters before this one
         if (i > last_pos) {
            Output.write(String.data() + last_pos, i - last_pos);
         }
         Output << escape;
         last_pos = i + 1;
      }
   }
   // Output any remaining unescaped characters
   if (last_pos < String.size()) {
      Output.write(String.data() + last_pos, String.size() - last_pos);
   }
}

static bool ci_keyword(std::string_view &View, std::string_view Keyword) noexcept
{
   if (Keyword.empty() or View.size() < Keyword.size()) return false;

   for (size_t i = 0; i < Keyword.size(); ++i) {
      if (to_lower(View[i]) != to_lower(Keyword[i])) return false;
   }

   // Check that we're not matching a partial name
   if ((View.size() > Keyword.size()) and
       is_name_char(View[Keyword.size()]) and
       (View[Keyword.size()] != '[')) return false;

   View.remove_prefix(Keyword.size());
   return true;
}

static bool ci_keyword(ParseState &State, std::string_view Keyword) noexcept
{
   auto view = State.cursor;
   if (ci_keyword(view, Keyword)) {
      State.next(Keyword.size());
      return true;
   }
   return false;
}

struct XMLDoctype {
   XMLDeclarations Declarations;
   std::string Name;
   std::string PublicID;
   std::string SystemID;
};

struct XMLReferenceContext {
   const XMLDeclarations &DocumentDeclarations;
   bool Strict;
   std::optional<XMLDoctype> Doctype;

   const XMLDeclarations &declarations() const {
      return Doctype ? Doctype->Declarations : DocumentDeclarations;
   }
};

//********************************************************************************************************************
// Support for !DOCTYPE parsing.  Note: DTD and !ATTLIST is not to be implemented as it is surpassed by XML Schema.

static bool read_dtd_literal(ParseState &State, int &LineNo, std::string_view &Value)
{
   const auto quote = State.current();
   if ((quote != '"') and (quote != '\'')) return false;
   State.next();
   const auto text = State.cursor;
   State.skipTo(quote, LineNo);
   if (State.done()) return false;
   Value = text.substr(0, text.size() - State.cursor.size());
   State.next();
   return true;
}

// Character references are interpreted in the declaration. General references are interpreted when it is used.

static XMLEntityValue read_entity_value(std::string_view Text, XMF Flags, const XMLDeclarations &Declarations)
{
   XMLEntityValue result;
   const bool defer_parameters = Declarations.Parsed and (not strict_xml(Flags));
   size_t literal_start = 0;
   size_t position = 0;
   while ((position = Text.find_first_of("&%", position)) != Text.npos) {
      auto tail = Text.substr(position);
      char utf8[6];
      std::string_view replacement;
      const XMLEntityValue *parameter = nullptr;
      size_t length;
      if (tail.starts_with("&#")) {
         const auto end = tail.find(';');
         size_t width = 0;
         if ((end IS tail.npos) or (not decode_numeric_reference(tail.substr(0, end + 1), utf8, width, Flags))) {
            position++;
            continue;
         }
         length = end + 1;
         replacement = std::string_view(utf8, width);
      }
      else if (tail.starts_with('%')) {
         tail.remove_prefix(1);
         const auto name = read_xml_name(tail);
         if (name.empty() or (not tail.starts_with(';'))) {
            position++;
            continue;
         }
         length = name.size() + 2;
         if (const auto entity = Declarations.ParameterEntities.find(name);
               entity != Declarations.ParameterEntities.end()) {
            parameter = &entity->second;
            replacement = parameter->Text;
         }
         else {
            if (defer_parameters) result.ParameterReferences.push_back(result.Text.size() + position - literal_start);
            position += length;
            continue;
         }
      }
      else {
         position++;
         continue;
      }

      result.Text.append(Text.substr(literal_start, position - literal_start));
      if (parameter) {
         for (const auto offset : parameter->ParameterReferences) {
            result.ParameterReferences.push_back(result.Text.size() + offset);
         }
      }
      result.Text.append(replacement);
      position += length;
      literal_start = position;
   }
   result.Text.append(Text.substr(literal_start));
   return result;
}

static void skip_dtd_markup(ParseState &State, int &LineNo)
{
   while ((not State.done()) and (State.current() != '>')) {
      if ((State.current() IS '"') or (State.current() IS '\'')) {
         std::string_view ignored;
         read_dtd_literal(State, LineNo, ignored);
      }
      else {
         if (State.current() IS '\n') LineNo++;
         State.next();
      }
   }
}

static void parse_doctype(extXML *Self, ParseState &State, XMLReferenceContext &References)
{
   State.skipWhitespace(Self->LineNo);

   auto view = State.cursor;
   const auto type_view = read_xml_name(view);
   if (type_view.empty()) return;

   auto &doctype = References.Doctype.emplace();
   auto &declarations = doctype.Declarations;
   declarations.Parsed = (Self->Flags & XMF::PARSE_ENTITY) != XMF::NIL;
   if (declarations.Parsed) doctype.Name = type_view;

   const bool standalone = (Self->Flags & XMF::STANDALONE) != XMF::NIL;
   State.next(type_view.size());
   State.skipWhitespace(Self->LineNo);

   const bool public_id = ci_keyword(State, "PUBLIC");
   if (public_id or ci_keyword(State, "SYSTEM")) {
      if (public_id) {
         State.skipWhitespace(Self->LineNo);
         std::string_view value;
         if (read_dtd_literal(State, Self->LineNo, value) and declarations.Parsed and (not standalone)) {
            doctype.PublicID = value;
         }
      }
      State.skipWhitespace(Self->LineNo);
      std::string_view system_id;
      if (read_dtd_literal(State, Self->LineNo, system_id) and (not standalone)) {
         declarations.Skipped = true; // The external subset is not loaded.
         if (declarations.Parsed) doctype.SystemID = system_id;
      }
   }

   State.skipWhitespace(Self->LineNo);

   if (State.current() IS '[') {
      State.next();

      while (not State.done()) {
         State.skipWhitespace(Self->LineNo);
         if (State.done()) break;
         if (State.current() IS ']') { State.next(); break; }

         if (State.startsWith("<!--")) {
            State.skipTo("-->", Self->LineNo);
            if (not State.done()) State.next(3);
         }
         else if (State.startsWith("<?")) {
            State.skipTo("?>", Self->LineNo);
            if (not State.done()) State.next(2);
         }
         else if (State.startsWith("<!")) {
            State.next(2);

            if (ci_keyword(State, "ENTITY")) {
               State.skipWhitespace(Self->LineNo);
               bool parameter = false;
               if (State.current() IS '%') {
                  parameter = true;
                  State.next();
                  State.skipWhitespace(Self->LineNo);
               }

               auto name_view = State.cursor;
               auto entity_name = read_xml_name(name_view);
               if (entity_name.empty()) {
                  skip_dtd_markup(State, Self->LineNo);
                  if (State.current() IS '>') State.next();
                  continue;
               }

               State.next(entity_name.size());
               State.skipWhitespace(Self->LineNo);

               const bool public_entity = ci_keyword(State, "PUBLIC");
               const bool external = public_entity or ci_keyword(State, "SYSTEM");
               if (public_entity) {
                  State.skipWhitespace(Self->LineNo);
                  std::string_view ignored;
                  read_dtd_literal(State, Self->LineNo, ignored);
               }
               State.skipWhitespace(Self->LineNo);

               std::string_view literal;
               if (read_dtd_literal(State, Self->LineNo, literal)) {
                  State.skipWhitespace(Self->LineNo);
                  const bool unparsed = external and ci_keyword(State, "NDATA");
                  if (parameter) {
                     if (not (external and standalone)) {
                        declarations.ParameterEntities.try_emplace(std::string(entity_name),
                           external ? XMLEntityValue{ std::string(literal), {} } :
                              read_entity_value(literal, Self->Flags, declarations));
                     }
                  }
                  else if (References.Strict or (not (external and standalone))) {
                     const auto kind = (References.Strict and unparsed) ? XMLEntityKind::UNPARSED :
                        external ? XMLEntityKind::EXTERNAL : XMLEntityKind::INTERNAL;
                     auto value = external ? XMLEntityValue{ std::string(literal), {} } :
                        read_entity_value(literal, Self->Flags, declarations);
                     declarations.Entities.try_emplace(std::string(entity_name), XMLEntity{ std::move(value), kind });
                  }
               }

               skip_dtd_markup(State, Self->LineNo);
               if (State.current() IS '>') State.next();
            }
            else if (declarations.Parsed and ci_keyword(State, "NOTATION")) {
               State.skipWhitespace(Self->LineNo);
               auto name_view = State.cursor;
               const auto notation_name = read_xml_name(name_view);
               if (not notation_name.empty()) {
                  State.next(notation_name.size());
                  State.skipWhitespace(Self->LineNo);

                  std::string notation_value;
                  if (ci_keyword(State, "PUBLIC")) {
                     State.skipWhitespace(Self->LineNo);
                     std::string_view name;
                     if (read_dtd_literal(State, Self->LineNo, name)) {
                        notation_value = name;
                        State.skipWhitespace(Self->LineNo);
                        std::string_view system_id;
                        if (read_dtd_literal(State, Self->LineNo, system_id)) {
                           notation_value.append(" ").append(system_id);
                        }
                     }
                  }
                  else if (ci_keyword(State, "SYSTEM")) {
                     State.skipWhitespace(Self->LineNo);
                     std::string_view system_id;
                     if (read_dtd_literal(State, Self->LineNo, system_id)) notation_value = system_id;
                  }

                  if ((not notation_value.empty()) and (not standalone)) {
                     declarations.Notations[std::string(notation_name)] = std::move(notation_value);
                  }
               }

               skip_dtd_markup(State, Self->LineNo);
               if (State.current() IS '>') State.next();
            }
            else {
               skip_dtd_markup(State, Self->LineNo);
               if (State.current() IS '>') State.next();
            }
         }
         else {
            if (References.Strict and (not standalone) and (State.current() IS '%')) {
               auto tail = State.cursor.substr(1);
               if ((not read_xml_name(tail).empty()) and tail.starts_with(';')) declarations.Skipped = true;
            }
            if (State.current() IS '\n') Self->LineNo++;
            State.next();
         }
      }
   }

   State.skipWhitespace(Self->LineNo);
}

//********************************************************************************************************************
// Extract content and add it to the end of Tags

static ERR extract_content(extXML *Self, TAGS &Tags, ParseState &State, const XMLReferenceContext &References)
{
   const auto line = Self->LineNo;
   if ((Self->Flags & XMF::STRIP_CONTENT) != XMF::NIL) {
      const auto text = State.cursor;
      State.skipTo('<', Self->LineNo);
      if (References.Strict) {
         const auto content = text.substr(0, text.size() - State.cursor.size());
         if (auto error = validate_references(Self->Flags, content, References.declarations()); error != ERR::Okay) {
            kt::Log(__FUNCTION__).warning("Invalid XML character or entity reference at line %d.", line);
            return error;
         }
      }
      return ERR::Okay;
   }

   if ((Self->Flags & XMF::INCLUDE_WHITESPACE) IS XMF::NIL) {
      // Skip initial whitespace to find content.  We only drop content strings when they are pure whitespace.

      auto original = State.cursor;
      auto ch = State.skipWhitespace(Self->LineNo); // Find first non-whitespace character

      // If we found content (not '<'), reset to original position to preserve leading whitespace
      if ((not State.done()) and (ch != '<')) State.cursor = original;
   }

   if ((not State.done()) and (State.current() != '<')) {
      auto content = State;
      State.skipTo('<', Self->LineNo);

      std::string str;
      str.reserve(std::max(size_t(State - content), size_t(64))); // Reserve at least 64 bytes

      auto end_ptr = State.cursor.data();
      auto ptr = content.cursor.data();

      // skipTo() counted LF bytes. In XML mode, normalise lone CR bytes to LF and collapse CRLF pairs.
      while (ptr < end_ptr) {
         char ch = *ptr++;
         if (ch != '\r') str.push_back(ch);
         else if (References.Strict and ((ptr IS end_ptr) or (*ptr != '\n'))) str.push_back('\n');
      }

      auto &content_tag = Tags.emplace_back(XTag(glTagID++, line, { { "", std::move(str) } }));
      Self->BaseURIMap[content_tag.ID] = State.CurrentBase;
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Called by txt_to_xml() to extract the next tag from an XML string.  This function also recurses into itself.

class NamespaceScopeGuard {
   private:
   struct PrefixEntry {
      std::string Prefix;
      bool Restore;
      uint32_t PreviousValue;
   };

   ParseState &state;
   uint32_t default_namespace;
   std::vector<PrefixEntry> entries;

   public:
   explicit NamespaceScopeGuard(ParseState &StateRef)
      : state(StateRef), default_namespace(StateRef.DefaultNamespace)
   {
   }

   ~NamespaceScopeGuard()
   {
      for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
         if (it->Restore) {
            state.PrefixMap[it->Prefix] = it->PreviousValue;
         }
         else {
            state.PrefixMap.erase(it->Prefix);
         }
      }
      state.DefaultNamespace = default_namespace;
   }

   void registerInsertion(const std::string &Prefix, bool Inserted, uint32_t PreviousValue = 0)
   {
      entries.push_back(PrefixEntry{Prefix, not Inserted, PreviousValue});
   }
};

class BaseScopeGuard {
   private:
   ParseState &state;
   std::string previous_base;

   public:
   explicit BaseScopeGuard(ParseState &StateRef)
      : state(StateRef), previous_base(StateRef.CurrentBase)
   {
   }

   ~BaseScopeGuard()
   {
      state.CurrentBase = previous_base;
   }
};

static ERR parse_tag(extXML *Self, TAGS &Tags, ParseState &State, XMLReferenceContext &References)
{
   enum { RAW_NONE=0, RAW_CDATA, RAW_NDATA };

   kt::Log log(__FUNCTION__);

   log.traceBranch("%.*s", int(State.cursor.size()), State.cursor.data());
   const bool well_formed = References.Strict;

   NamespaceScopeGuard namespace_guard(State);
   BaseScopeGuard base_guard(State);

   if (State.current() != '<') {
      log.warning("Malformed XML statement detected.");
      return ERR::InvalidData;
   }

   State.next(); // Skip '<'

   auto line_no = Self->LineNo;

   if (State.startsWith("!--")) {
      if ((Self->Flags & XMF::INCLUDE_COMMENTS) IS XMF::NIL) {
         if (auto i = State.cursor.find("-->"); i != State.cursor.npos) {
            State.next(i + 3);
            return ERR::NothingDone;
         }
         else {
            log.warning("Detected malformed comment (missing --> terminator).");
            return ERR::InvalidData;
         }
      }

      State.next(3);
      auto comment = State;
      comment.skipTo("-->", Self->LineNo);

      if (comment.done()) {
         log.warning("Detected malformed comment (missing --> terminator).");
         return ERR::InvalidData;
      }

      std::string comment_text(State.cursor.data(), comment - State);
      auto &comment_tag = Tags.emplace_back(XTag(glTagID++, line_no, { { "", comment_text } }));
      comment_tag.Flags |= XTF::COMMENT;
      Self->BaseURIMap[comment_tag.ID] = State.CurrentBase;
      State = comment;
      State.next(3);
      return ERR::Okay;
   }

   line_no = Self->LineNo;
   int8_t raw_content;

   if (State.startsWith("![CDATA[")) { raw_content = RAW_CDATA; State.next(8); }
   else if (State.startsWith("![NDATA[")) { raw_content = RAW_NDATA; State.next(8); }
   else raw_content = RAW_NONE;

   if (raw_content) {
      // CDATA handler

      auto content = State; // Save start of content
      if (raw_content IS RAW_CDATA) {
         State.skipTo("]]>", Self->LineNo);
      }
      else if (raw_content IS RAW_NDATA) {
         int nest = 1;
         while (not State.done()) {
            if (State.startsWith("]]>")) {
               nest--;
               if (not nest) break;
            }
            else if ((State.startsWith("![CDATA[")) or (State.startsWith("![NDATA[")))  {
               nest++;
               State.next(8);
            }
            else if (State.current() IS '\n') Self->LineNo++;
         }
      }

      // CDATA counts as content and therefore can be stripped out if desired

      if (((Self->Flags & XMF::STRIP_CONTENT) != XMF::NIL) or (State - content IS 0)) {
         State.next(3);
         return ERR::NothingDone;
      }

      if (State.done()) {
         log.warning("Malformed XML:  A CDATA section is missing its closing string.");
         return ERR::InvalidData;
      }

      // CDATA sections are assimilated into the parent tag as content

      auto &cdata_tag = Tags.emplace_back(XTag(glTagID++, line_no, {
         { "", std::string(content.cursor.data(), State - content) }
      }));
      cdata_tag.Flags |= XTF::CDATA;
      Self->BaseURIMap[cdata_tag.ID] = State.CurrentBase;
      State.next(3); // Skip "]]>"
      return ERR::Okay;
   }

   if (State.startsWith("!DOCTYPE")) {
      if (well_formed and State.Balance) return log.warning(ERR::InvalidData);
      State.next(8);

      if (well_formed or ((Self->Flags & XMF::PARSE_ENTITY) != XMF::NIL)) {
         parse_doctype(Self, State, References);
      }
      else {
         int depth = 0;
         while (not State.done()) {
            char ch = State.current();
            if (ch IS '[') depth++;
            else if ((ch IS ']') and depth) depth--;
            else if ((ch IS '>') and (depth IS 0)) break;
            if (ch IS '\n') Self->LineNo++;
            State.next();
         }
      }

      if (State.current() IS '>') State.next();
      else if (well_formed) return log.warning(ERR::UnbalancedXML);
      return ERR::NothingDone;
   }

   const bool strip_headers = (Self->Flags & XMF::STRIP_HEADERS) != XMF::NIL;
   bool strip_declaration = false;
   if (well_formed and (State.current() IS '?')) {
      auto tail = State.cursor.substr(1);
      const auto target = read_xml_name(tail);
      if (target.empty()) return log.warning(ERR::InvalidData);

      if (not kt::iequals(target, "xml")) {
         State.next(1 + target.size());
         if ((not State.startsWith("?>")) and (uint8_t(State.current()) > 0x20)) {
            return log.warning(ERR::InvalidData);
         }
         State.skipWhitespace(Self->LineNo);
         const auto body = State.cursor;
         State.skipTo("?>", Self->LineNo);
         if (State.done()) return log.warning(ERR::UnbalancedXML);
         const auto payload = body.substr(0, body.size() - State.cursor.size());
         State.next(2);
         if (strip_headers) return ERR::NothingDone;

         auto &tag = Tags.emplace_back(XTag(glTagID++, line_no, {
            { std::string("?").append(target), payload }
         }));
         tag.Flags |= XTF::INSTRUCTION;
         Self->BaseURIMap[tag.ID] = State.CurrentBase;
         return ERR::Okay;
      }
      strip_declaration = strip_headers;
   }
   else if (strip_headers and ((State.current() IS '?') or (State.current() IS '!'))) {
      State.skipTo('>', Self->LineNo);
      if (State.current() IS '>') State.next();
      return ERR::NothingDone;
   }

   State.Balance++;

   auto &tag = Tags.emplace_back(XTag(glTagID++, line_no));
   std::string node_base = State.CurrentBase;
   std::string inherited_base = State.CurrentBase;

   if (State.current() IS '?') tag.Flags |= XTF::INSTRUCTION; // Detect <?xml ?> style instruction elements.
   else if ((State.current() IS '!') and (State.cursor.size() > 1) and (State.cursor[1] >= 'A') and (State.cursor[1] <= 'Z')) tag.Flags |= XTF::NOTATION;

   bool xml_instruction = ((tag.Flags & XTF::INSTRUCTION) != XTF::NIL);
   bool is_xml_declaration = false;

   // Extract all attributes within the tag
   tag.Attribs.reserve(8); // Reserve space for typical attribute count

   State.skipWhitespace(Self->LineNo);
   while ((not State.done()) and (State.current() != '>')) {
      if (State.startsWith("/>")) break; // Termination checks
      if (State.startsWith("?>")) break;

      if (State.current() IS '=') return log.warning(ERR::InvalidData);

      const bool check_attributes = well_formed and ((tag.Flags IS XTF::NIL) or is_xml_declaration);
      std::string_view name;

      if (check_attributes) {
         name = read_xml_name(State.cursor);
         if (name.empty()) return log.warning(ERR::InvalidData);
      }
      else if (State.current() IS '"') {
         // Quoted notation attributes are parsed as content values
      }
      else {
         size_t length = 0;
         while ((length < State.cursor.size()) and (uint8_t(State.cursor[length]) > 0x20) and
                (State.cursor[length] != '>') and (State.cursor[length] != '=')) {
            if ((State.cursor[length] IS '/') and (length + 1 < State.cursor.size()) and (State.cursor[length+1] IS '>')) break;
            if ((State.cursor[length] IS '?') and (length + 1 < State.cursor.size()) and (State.cursor[length+1] IS '>')) break;
            length++;
         }
         name = State.cursor.substr(0, length);
         State.next(length);
      }

      State.skipWhitespace(Self->LineNo);

      std::string name_string(name);
      bool has_value = false;
      std::string value_string;

      if (State.current() IS '=') {
         State.next();
         State.skipWhitespace(Self->LineNo);
         if (check_attributes and ((tag.Attribs.empty()) or ((State.current() != '"') and (State.current() != '\'')))) {
            return log.warning(ERR::InvalidData);
         }

         std::string val;
         val.reserve(64); // Reserve space for typical attribute value

         if (State.current() IS '"') {
            State.next();
            auto value_start = State.cursor.data();
            State.skipTo('"', Self->LineNo); // SSE4.2-accelerated scan to the closing quote
            val.assign(value_start, State.cursor.data() - value_start);
            if (State.current() IS '"') State.next();
         }
         else if (State.current() IS '\'') {
            State.next();
            auto value_start = State.cursor.data();
            State.skipTo('\'', Self->LineNo);
            val.assign(value_start, State.cursor.data() - value_start);
            if (State.current() IS '\'') State.next();
         }
         else {
            auto value_start = State.cursor.data();
            while ((not State.done()) and (State.current() > 0x20) and (State.current() != '>')) {
               if ((State.current() IS '/') and (State.cursor.size() > 1) and (State.cursor[1] IS '>')) break;
               if ((State.current() IS '?') and (State.cursor.size() > 1) and (State.cursor[1] IS '>')) break;
               State.next();
            }
            val.assign(value_start, State.cursor.data() - value_start);
         }

         if (check_attributes and (State.done() or (val.find('<') != std::string::npos))) {
            return log.warning(ERR::InvalidData);
         }
         if (well_formed and is_xml_declaration and (val.find('&') != std::string::npos)) {
            return log.warning(ERR::InvalidData);
         }
         if (check_attributes and (uint8_t(State.current()) > 0x20) and (State.current() != '>') and
             (not State.startsWith("/>")) and (not State.startsWith("?>"))) return log.warning(ERR::InvalidData);
         value_string = val;
         has_value = true;
         tag.Attribs.emplace_back(name_string, val);

         if ((Self->Flags & XMF::NAMESPACE_AWARE) != XMF::NIL) {
            if (name.starts_with("xmlns")) {
               auto ns_hash = Self->registerNamespace(val);

               if (name IS "xmlns") {
                  State.DefaultNamespace = ns_hash;
               }
               else if ((name.size() > 6) and (name[5] IS ':')) {
                  std::string prefix(name.substr(6));
                  Self->Prefixes[prefix] = ns_hash;
                  auto result = State.PrefixMap.try_emplace(prefix, ns_hash);
                  if (result.second) {
                     namespace_guard.registerInsertion(prefix, true);
                  }
                  else {
                     auto &existing = result.first->second;
                     auto previous = existing;
                     namespace_guard.registerInsertion(prefix, false, previous);
                     existing = ns_hash;
                  }
               }
            }
         }
      }
      else if ((name.empty()) and (State.current() IS '"')) {
         State.next();
         auto value_state = State;
         while ((not State.done()) and (State.current() != '"')) {
            if (State.current() IS '\n') Self->LineNo++;
            State.next();
         }
         tag.Attribs.emplace_back(name_string, std::string(value_state.cursor.data(), State - value_state));
         if (State.current() IS '"') State.next();
      }
      else {
         if (check_attributes and (not tag.Attribs.empty())) return log.warning(ERR::InvalidData);
         tag.Attribs.emplace_back(name_string, std::string{});
      }

      if (has_value and kt::iequals(name_string, "xml:base")) {
         std::string resolved;

         if (value_string.empty()) {
            resolved = inherited_base;
         }
         else if (inherited_base.empty()) {
            resolved = value_string;
         }
         else {
            resolved = xml::uri::resolve_relative_uri(value_string, inherited_base);
         }

         resolved = xml::uri::normalise_uri_separators(std::move(resolved));
         node_base = resolved;
         State.CurrentBase = resolved;
         inherited_base = resolved;
     }

      if (xml_instruction) {
         if (tag.Attribs.size() IS 1) {
            is_xml_declaration = kt::iequals(tag.Attribs[0].Name, "?xml");
         }
         else if (is_xml_declaration and has_value and kt::iequals(name_string, "standalone")) {
            if (kt::iequals(value_string, "yes")) Self->Flags |= XMF::STANDALONE;
            else Self->Flags &= ~XMF::STANDALONE;
         }
      }

      State.skipWhitespace(Self->LineNo);
   }

   if (tag.Attribs.empty()) {
      log.warning("No attributes parsed for tag at line %d", Self->LineNo);
      return ERR::Syntax;
   }
   if (well_formed and (State.done() or (xml_instruction and (not State.startsWith("?>"))))) {
      return log.warning(ERR::UnbalancedXML);
   }
   if (well_formed and (tag.Flags IS XTF::NIL) and State.startsWith("?>")) return log.warning(ERR::InvalidData);

   if (strip_declaration) {
      State.next(2);
      State.Balance--;
      Tags.pop_back();
      return ERR::NothingDone;
   }
   Self->BaseURIMap[tag.ID] = node_base;

   // Resolve prefixed tag names to namespace IDs

   if ((Self->Flags & XMF::NAMESPACE_AWARE) != XMF::NIL) {
      if (not tag.Attribs[0].Name.empty()) {
         auto &tag_name = tag.Attribs[0].Name;
         if (auto colon = tag_name.find(':'); colon != std::string::npos) {
            std::string prefix = tag_name.substr(0, colon);
            if (auto it = State.PrefixMap.find(prefix); it != State.PrefixMap.end()) {
               tag.NamespaceID = it->second;
            }
         }
         else if (State.DefaultNamespace) { // Apply default namespace if no prefix
            tag.NamespaceID = State.DefaultNamespace;
         }
      }
   }

   if ((State.current() IS '>') and (not tag.Attribs.empty()) and
       (tag.Attribs[0].Name[0] != '!') and (tag.Attribs[0].Name[0] != '?')) {
      // We reached the end of an open tag.  Extract the content within it and handle any child tags.

      State.next();
      if (auto error = extract_content(Self, tag.Children, State, References); error != ERR::Okay) return error;

      // Each cycle of the loop needs to start with an open tag

      while ((not State.done()) and (State.current() IS '<') and
             (State.cursor.size() > 1) and (State.cursor[1] != '/')) {
         auto error = parse_tag(Self, tag.Children, State, References);
         if ((error != ERR::Okay) and (error != ERR::NothingDone)) return error;
         if (auto content_error = extract_content(Self, tag.Children, State, References);
               content_error != ERR::Okay) {
            return content_error;
         }
      }

      // There should be a closing tag - skip past it

      if (State.cursor.starts_with("</")) {
         State.Balance--;
         if (well_formed) {
            State.next(2);
            const auto name = read_xml_name(State.cursor);
            State.skipWhitespace(Self->LineNo);
            if ((name != tag.Attribs[0].Name) or (State.current() != '>')) {
               log.warning("Expected closing tag for '%s' at line %d.", tag.name(), Self->LineNo);
               return ERR::UnbalancedXML;
            }
         }
         else State.skipTo('>', Self->LineNo);
      }

      if (State.current() IS '>') State.next();
   }
   else {
      if (State.cursor.starts_with("/>")) State.next(2);
      else if (State.cursor.starts_with("?>")) State.next(2);
      else if (State.current() IS '>') State.next();
      State.Balance--;
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Parse a text string into XML tags.

static ERR txt_to_xml(extXML *Self, TAGS &Tags, std::string_view Text)
{
   kt::Log log(__FUNCTION__);

   if (&Tags IS &Self->Tags) {
      Self->DocType.clear();
      Self->PublicID.clear();
      Self->SystemID.clear();
      Self->Declarations = {};
      Self->BaseURIMap.clear();
      Self->Flags &= ~XMF::STANDALONE;
   }

   // Extract the tag information.  This loop will extract the top-level tags.  The parse_tag() function is recursive
   // to extract the child tags.

   log.msg(VLF::BRANCH|VLF::DETAIL, "Parsing %" PRId64 " bytes...", Text.size());

   // Estimate tag count and reserve space (heuristic: 1 tag per 100 characters)
   Tags.reserve(std::max(size_t(Text.size() / 100), size_t(16)));

   ParseState state(Text);

   if (not Self->Path.empty()) state.CurrentBase = xml::uri::normalise_uri_separators(Self->Path);
   else state.CurrentBase.clear();

   const bool well_formed = strict_xml(Self->Flags);
   XMLReferenceContext references{ Self->Declarations, well_formed, std::nullopt };
   if (well_formed) {
      if (state.cursor.starts_with("\xef\xbb\xbf")) state.next(3);
      state.skipWhitespace(Self->LineNo);
   }
   else state.skipTo('<', Self->LineNo);
   if (state.done()) {
      Self->ParseError = log.warning(ERR::InvalidData);
      return Self->ParseError;
   }

   // Each cycle of the loop needs to start with an open tag

   while ((not state.done()) and (state.current() IS '<') and
          (state.cursor.size() > 1) and (state.cursor[1] != '/')) {
      ERR error = parse_tag(Self, Tags, state, references);

      if ((error != ERR::Okay) and (error != ERR::NothingDone)) {
         return log.warning(error);
      }

      // Skip content/whitespace to get to the next tag.  NB: We are working on the basis that
      // we are at the root level of the document and Kotuku permits multiple root tags.

      if (well_formed) state.skipWhitespace(Self->LineNo);
      else state.skipTo('<', Self->LineNo);
   }

   // If the WELL_FORMED flag is used, the tags must balance.

   if ((Self->Flags & XMF::WELL_FORMED) != XMF::NIL) {
      if (state.Balance != 0) return log.warning(ERR::UnbalancedXML);
      if (well_formed and (not state.done())) return log.warning(ERR::InvalidData);
   }

   if (well_formed or ((Self->Flags & XMF::NO_ESCAPE) IS XMF::NIL)) {
      log.trace("Processing XML references.");
      if (auto error = unescape_all(Self->Flags, Tags, references.declarations()); error != ERR::Okay) return error;
   }

   if (auto &doctype = references.Doctype) {
      Self->Declarations = std::move(doctype->Declarations);
      if (Self->Declarations.Parsed) {
         Self->DocType = std::move(doctype->Name);
         Self->PublicID = std::move(doctype->PublicID);
         Self->SystemID = std::move(doctype->SystemID);
      }
   }

   Self->modified();

   log.trace("XML parsing complete.");
   return ERR::Okay;
}

//********************************************************************************************************************
// Serialise XML data into string form.

static bool has_content_child(const XTag &Tag, XMF Flags)
{
   for (auto &child : Tag.Children) {
      if (not child.Attribs[0].isContent()) continue;
      if ((child.Flags & XTF::COMMENT) != XTF::NIL) continue;
      if (((child.Flags & XTF::CDATA) != XTF::NIL) and ((Flags & XMF::STRIP_CDATA) != XMF::NIL)) continue;
      return true;
   }

   return false;
}

static void serialise_xml(XTag &Tag, std::ostringstream &Buffer, XMF Flags, size_t Depth = 0, bool Inline = false)
{
   if (((Tag.Flags & XTF::CDATA) != XTF::NIL) and ((Flags & XMF::STRIP_CDATA) != XMF::NIL)) return;

   const bool readable = ((Flags & XMF::READABLE) != XMF::NIL) and (not Inline);
   if (readable) Buffer << std::string(Depth * 3, ' ');

   if ((Tag.Flags & XTF::COMMENT) != XTF::NIL) {
      Buffer << "<!--" << Tag.Attribs[0].Value << "-->";
      if (readable) Buffer << '\n';
   }
   else if (Tag.Attribs[0].isContent()) {
      if (not Tag.Attribs[0].Value.empty()) {
         if ((Tag.Flags & XTF::CDATA) != XTF::NIL) {
            Buffer << "<![CDATA[" << Tag.Attribs[0].Value << "]]>";
         }
         else {
            // Use lookup table for efficient escaping (matching output_attribvalue)
            const auto &str = Tag.Attribs[0].Value;
            size_t last_pos = 0;
            for (size_t j = 0; j < str.size(); ++j) {
               if (auto escape = xml_escape_table[uint8_t(str[j])]; escape) {
                  if (j > last_pos) Buffer.write(str.data() + last_pos, j - last_pos);
                  Buffer << escape;
                  last_pos = j + 1;
               }
            }
            if (last_pos < str.size()) Buffer.write(str.data() + last_pos, str.size() - last_pos);
         }
      }
      if (readable) Buffer << '\n';
   }
   else if ((Flags & XMF::OMIT_TAGS) != XMF::NIL) {
      if (not Tag.Children.empty()) {
         const bool inline_children = Inline or has_content_child(Tag, Flags);
         for (auto &child : Tag.Children) {
            serialise_xml(child, Buffer, Flags, Depth, inline_children);
         }
      }
   }
   else if (((Tag.Flags & XTF::INSTRUCTION) != XTF::NIL) and (Tag.Attribs.size() IS 1)) {
      const auto &instruction = Tag.Attribs[0];
      Buffer << '<';
      output_attribvalue(instruction.Name, Buffer);
      if (not instruction.Value.empty()) Buffer << ' ' << instruction.Value;
      Buffer << "?>";
      if (readable) Buffer << '\n';
   }
   else {
      Buffer << '<';

      bool insert_space = false;
      for (size_t i = 0; i < Tag.Attribs.size(); i++) {
         auto &scan = Tag.Attribs[i];
         if (insert_space) Buffer << ' ';
         if (not scan.Name.empty()) output_attribvalue(scan.Name, Buffer);

         const bool requires_value = (i > 0) and ((Tag.Flags & (XTF::INSTRUCTION|XTF::NOTATION)) IS XTF::NIL);
         if (requires_value or (not scan.Value.empty())) {
            if (not scan.Name.empty()) Buffer << '=';
            Buffer << '"';
            output_attribvalue(scan.Value, Buffer);
            Buffer << '"';
         }
         insert_space = true;
      }

      if ((Tag.Flags & XTF::INSTRUCTION) != XTF::NIL) {
         Buffer << "?>";
         if (readable) Buffer << '\n';
      }
      else if ((Tag.Flags & XTF::NOTATION) != XTF::NIL) {
         Buffer << '>';
         if (readable) Buffer << '\n';
      }
      else if (not Tag.Children.empty()) {
         const bool inline_children = Inline or has_content_child(Tag, Flags);
         Buffer << '>';
         if (readable and (not inline_children)) Buffer << '\n';

         for (auto &child : Tag.Children) {
            serialise_xml(child, Buffer, Flags, Depth + 1, inline_children);
         }

         if (readable and (not inline_children)) Buffer << std::string(Depth * 3, ' ');
         Buffer << "</";
         output_attribvalue(Tag.Attribs[0].Name, Buffer);
         Buffer << '>';
         if (readable) Buffer << '\n';
      }
      else {
         Buffer << "/>";
         if (readable) Buffer << '\n';
      }
   }
}

//********************************************************************************************************************

static ERR parse_source(extXML *Self)
{
   kt::Log log(__FUNCTION__);
   CacheFile *filecache;

   log.traceBranch();

   Self->Tags.clear();
   Self->LineNo = 1;

   // Although the file will be uncached as soon it is loaded, the developer can pre-cache XML files with his own
   // call to LoadFile(), which can lead our use of LoadFile() to being quite effective.

   if (Self->Source) {
      constexpr size_t initial_size = 64 * 1024;
      constexpr size_t growth_threshold = 1024;

      std::string buffer;
      buffer.reserve(initial_size);
      Self->ParseError = ERR::Okay;
      acSeekStart(Self->Source, 0);

      while (true) {
         // Ensure we have space for the next read
         size_t current_size = buffer.size();
         if (buffer.capacity() - current_size < growth_threshold) {
            buffer.reserve(buffer.capacity() * 2);
         }

         // Read directly into the buffer
         buffer.resize(current_size + growth_threshold);
         int result;
         if (acRead(Self->Source,
             std::span<int8_t>((int8_t *)buffer.data() + current_size, growth_threshold), &result) != ERR::Okay) {
            Self->ParseError = ERR::Read;
            break;
         }
         else if (result <= 0) {
            buffer.resize(current_size); // Trim unused space
            break;
         }

         buffer.resize(current_size + result); // Adjust to actual read size
      }

      if (!Self->ParseError) {
         Self->ParseError = txt_to_xml(Self, Self->Tags, std::string_view(buffer));
      }
   }
   else if (!LoadFile(Self->Path, LDF::NIL, &filecache)) {
      Self->ParseError = txt_to_xml(Self, Self->Tags, std::string_view((char *)filecache->Data, filecache->Size));
      UnloadFile(filecache);
   }
   else Self->ParseError = ERR::File;

   return Self->ParseError;
}
