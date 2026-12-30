//********************************************************************************************************************
// XPath Document and Text Retrieval Functions

#include "func_common.h"
#include "accessor_support.h"
#include <filesystem>
#include <kotuku/modules/filesystem.h>

//*********************************************************************************************************************
// Only cache complete UTF-8 reads. A successful empty file has a cache entry of its own.

const std::string * read_text_resource(XPathEvaluator &Eval, const std::string &URI)
{
   if (auto entry = Eval.text_cache.find(URI); entry != Eval.text_cache.end()) return &entry->second;

   kt::Log log(__FUNCTION__);
   log.branch("Loading: %s", URI.c_str());

   objFile::create file { fl::Path(URI), fl::Flags(FL::READ) };
   if (not file.ok()) return nullptr;

   int64_t file_size;
   std::string buffer;
   if ((file->getSize(file_size) != ERR::Okay) or (file_size < 0) or (size_t(file_size) > buffer.max_size())) {
      return nullptr;
   }
   if (file_size) {
      buffer.resize(file_size);
      size_t bytes_read = 0;
      if ((file->read(std::span<int8_t>((int8_t *)buffer.data(), buffer.size()), &bytes_read) != ERR::Okay) or
          (bytes_read != buffer.size())) return nullptr;
   }
   return &Eval.text_cache.emplace(URI, normalise_newlines(buffer)).first->second;
}

//*********************************************************************************************************************
// Get the directory of the current document, if available.

static std::optional<std::string> get_context_directory(const XPathContext &Context)
{
   if ((Context.xml) and (not Context.xml->Path.empty())) {
      std::string resolved;
      if (!ResolvePath(Context.xml->Path, RSF::NO_FILE_CHECK, &resolved)) {
         std::filesystem::path base_path(resolved);
         base_path = base_path.parent_path();
         return base_path.string();
      }

      const std::string &raw = Context.xml->Path;
      size_t slash = raw.find_last_of("/\\");
      if (slash != std::string::npos) return raw.substr(0, slash + 1u);
   }

   return std::nullopt;
}

//*********************************************************************************************************************
// Resolve a resource URI to a usable path or string.
// URI's can absolute paths, e.g. temp:thing.xml or relative, e.g. thing.xml.  Relative paths will ultimately use the
// current working path and it is the responsibility of the caller to manage the path prior to making queries.

static bool resolve_resource_location(const std::string &URI, std::string &Resolved)
{
   if (URI.empty()) return false;
   if (is_string_uri(URI)) { Resolved = URI; return true; }

   if (!ResolvePath(URI, RSF::NO_FILE_CHECK, &Resolved)) {
      return true;
   }
   else Resolved = URI;

   return true;
}

//*********************************************************************************************************************
// Load (or retrieve from cache) an XML document.
// Note: For the time being, cached XML documents are considered read-only (modifying the tags would upset cached
// tag references).

static extXML * load_document(CompiledXQuery *State, std::string URI, const std::string *Path = nullptr)
{
   using Source = CompiledXQuery::DocumentSource;
   auto key = std::pair(std::move(URI), Path ? Source::Mapped : Source::File);
   auto existing = State->XMLCache.find(key);
   if (existing != State->XMLCache.end()) return existing->second;

   // TODO: Loading from URI's needs to be supported by the File class.

   auto flags = XMF::WELL_FORMED | XMF::NAMESPACE_AWARE;
   bool document_node = Path or (State->language IS XQL::XQ30);
   if (Path) flags |= XMF::INCLUDE_WHITESPACE | XMF::INCLUDE_COMMENTS;
   auto document = kt::Create<extXML>::global({ fl::Path(Path ? *Path : key.first), fl::Flags(flags) });

   if (!document) return nullptr;
   if (document->Tags.empty()) {
      FreeResource(document);
      return nullptr;
   }

   // Both mapped and file-backed XQuery 3.0 inputs expose a document node for paths such as $doc/*/record.
   // Automatic XML queries retain their top-level element behaviour.
   // Filter the top level before indexing. Moving the whole vector preserves the indexed tag addresses.
   if (document_node) {
      auto &tags = document->Tags;
      tags.erase(std::remove_if(tags.begin(), tags.end(), [](const XTag &Tag) {
         return not is_document_child(Tag) or (Tag.isContent() and ((Tag.Flags & XTF::COMMENT) IS XTF::NIL));
      }), tags.end());
      document->modified();
      auto &index = document->getMap();
      int id = std::numeric_limits<int>::max();
      while (index.contains(id)) --id;
      XTag root(id, 0, { { "#document", "" } });
      root.Children = std::move(tags);
      for (auto &child : root.Children) child.ParentID = id;
      tags.push_back(std::move(root));
      index.emplace(id, &tags.front());
   }
   else (void)document->getMap();

   State->XMLCache.emplace(std::move(key), document);
   return document;
}

//*********************************************************************************************************************
// Locate the root node of the document containing a given node.

static XTag * locate_root_node(extXML *Document, XTag *Node)
{
   if ((!Document) or (!Node)) return nullptr;

   XTag *current = Node;
   while (current->ParentID != 0) {
      XTag *parent = Document->getTag(current->ParentID);
      if (!parent) break;
      current = parent;
   }

   return current;
}

//*********************************************************************************************************************
// Tokenise the arguments shared by id() and idref() using XML whitespace.

using RequestedIDs = std::unordered_set<std::string, TransparentStringHash, TransparentStringEqual>;

static std::string_view next_id_token(std::string_view &Text)
{
   constexpr std::string_view whitespace = " \t\r\n";
   auto start = Text.find_first_not_of(whitespace);
   if (start IS Text.npos) return {};
   Text.remove_prefix(start);
   auto token = Text.substr(0, Text.find_first_of(whitespace));
   Text.remove_prefix(token.size());
   return token;
}

static bool matches_requested_id(const RequestedIDs &IDs, std::string_view Text)
{
   for (auto token = next_id_token(Text); not token.empty(); token = next_id_token(Text)) {
      if (IDs.contains(token)) return true;
   }
   return false;
}

static RequestedIDs collect_requested_ids(const std::vector<XPathVal> &Args)
{
   RequestedIDs requested;
   auto add_tokens = [&](std::string_view Text) {
      for (auto token = next_id_token(Text); not token.empty(); token = next_id_token(Text)) {
         requested.emplace(token);
      }
   };

   for (const auto &value : Args) {
      if ((value.Type IS XPVT::Map) or (value.Type IS XPVT::Array)) continue;
      if ((value.Type IS XPVT::Number) and std::isnan(value.NumberValue)) continue;

      if (value.Type != XPVT::NodeSet) add_tokens(value.to_string());
      else if (not value.node_set_string_values.empty()) {
         for (const auto &entry : value.node_set_string_values) add_tokens(entry);
      }
      else if (value.node_set_string_override) add_tokens(*value.node_set_string_override);
      else {
         for (auto *node : value.node_set) {
            if (node) add_tokens(node->getContent());
         }
      }
   }
   return requested;
}

XPathVal XPathFunctionLibrary::function_id(const std::vector<XPathVal> &Args, const XPathContext &Context) {
   kt::vector<XTag *> results;

   auto requested_ids = collect_requested_ids(Args);
   if (requested_ids.empty()) return XPathVal(results);
   if (not Context.xml) return XPathVal(results);

   std::unordered_set<int> seen_tags;

   std::function<void(XTag &)> visit = [&](XTag &Tag) {
      if (Tag.isTag()) {
         for (size_t index = 1; index < Tag.Attribs.size(); ++index) {
            const auto &attrib = Tag.Attribs[index];
            if (not (kt::iequals(attrib.Name, "id") or kt::iequals(attrib.Name, "xml:id"))) continue;

            if (matches_requested_id(requested_ids, attrib.Value)) {
               if (seen_tags.insert(Tag.ID).second) results.push_back(&Tag);
               break;
            }
         }
      }

      for (auto &child : Tag.Children) visit(child);
   };

   for (auto &root : Context.xml->Tags) visit(root);

   return XPathVal(results);
}

//********************************************************************************************************************
// Collect all nodes in the document that have an IDREF or IDREFS attribute matching one of the target IDs.

static void collect_idref_matches(extXML *Document, const RequestedIDs &Targets,
   std::unordered_set<const XTag *> &Seen, kt::vector<XTag *> &Matches)
{
   if ((!Document) or Targets.empty()) return;

   kt::vector<XTag *> stack;
   stack.reserve(Document->Tags.size());
   for (auto &root : Document->Tags) stack.push_back(&root);

   while (!stack.empty()) {
      XTag *current = stack.back();
      stack.pop_back();

      if ((!current->Attribs.empty()) and current->isTag()) {
         for (size_t index = 1; index < current->Attribs.size(); ++index) {
            const auto &attrib = current->Attribs[index];
            if (attrib.Name.empty()) continue;

            if (kt::iequals(attrib.Name, "idref") or kt::iequals(attrib.Name, "xml:idref") or
                kt::iequals(attrib.Name, "idrefs") or kt::iequals(attrib.Name, "xml:idrefs")) {
               if (matches_requested_id(Targets, attrib.Value)) {
                  if (Seen.insert(current).second) Matches.push_back(current);
                  break;
               }
            }
         }
      }

      for (auto &child : current->Children) stack.push_back(&child);
   }
}

//*********************************************************************************************************************
// Enumerate all XML files in a directory.

static std::vector<std::string> enumerate_collection(const std::string &Directory)
{
   namespace fs = std::filesystem;
   std::vector<std::string> entries;
   std::error_code ec;
   fs::directory_iterator iter(fs::path(Directory), fs::directory_options::skip_permission_denied, ec);
   if (ec) return entries;

   fs::directory_iterator end;
   for (; iter != end; iter.increment(ec)) {
      if (ec) break;
      const fs::directory_entry &entry = *iter;

      std::error_code status_ec;
      if (not entry.is_regular_file(status_ec)) continue;

      std::string extension = entry.path().extension().string();
      if (kt::iequals(extension, ".xml")) entries.push_back(entry.path().string());
   }

   std::sort(entries.begin(), entries.end());
   return entries;
}

//*********************************************************************************************************************
// XPath Document and Text Retrieval Functions
// See https://www.w3.org/TR/xpath-functions-31/#docfunc for details

XPathVal XPathFunctionLibrary::function_root(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Args.empty() ? not Context.has_focus() : not is_node_item(Args.front(), 0)) return XPathVal(NODES{});
   auto node = node_target(Args, Context).node;
   auto document = node ? xpath::accessor::locate_node_document(Context, node) : Context.xml;
   if (not document) return XPathVal(NODES{});

   // The host document and its descendants share the same root, including with a restricted subtree.
   if (Context.eval and (document IS Context.xml) and (not node or (Context.eval->language IS XQL::XQ30))) {
      return Context.eval->path_node_value({{ nullptr, nullptr }});
   }

   XTag *root = locate_root_node(document, node);
   if (!root) return XPathVal(kt::vector<XTag *>());

   kt::vector<XTag *> result = { root };
   return XPathVal(result);
}

//*********************************************************************************************************************
static bool allow_external_resource(const XPathContext &Context)
{
   if (not Context.eval->sandboxed()) return true;
   Context.eval->fail_sandbox("FODC0002: External resource access is disabled in sandbox mode.");
   return false;
}

//********************************************************************************************************************
// The host can provide a local file for an otherwise unresolvable document URI.

static const std::string * document_location(const XPathContext &Context, const std::string &URI)
{
   if (not Context.eval->query) return nullptr;
   const auto &locations = Context.eval->query->DocumentLocations;
   auto entry = locations.find(URI);
   return entry IS locations.end() ? nullptr : &entry->second;
}

//********************************************************************************************************************
// Load a document using the query language and any URI mapping supplied by the host.

XPathVal XPathFunctionLibrary::function_doc(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not allow_external_resource(Context)) return XPathVal();

   std::string uri = Args[0].to_string();
   if (uri.empty()) return XPathVal(kt::vector<XTag *>());

   auto path = document_location(Context, uri);
   std::string resolved;
   if (not path) resolve_resource_location(uri, resolved);
   auto document = load_document(Context.eval->parse_context, std::move(path ? uri : resolved), path);
   if (not document) {
      if (path or (Context.eval->language != XQL::AUTO)) {
         Context.eval->record_error("FODC0002: Cannot load document " + Args[0].to_string(), true);
      }
      return XPathVal(kt::vector<XTag *>());
   }

   kt::vector<XTag *> nodes;
   for (auto &tag : document->Tags) {
      if ((tag.Flags & XTF::INSTRUCTION) != XTF::NIL) continue;
      nodes.push_back(&tag);
   }

   return XPathVal(nodes);
}

//*********************************************************************************************************************
// The doc-available() function checks if a document at a given URI can be loaded.

XPathVal XPathFunctionLibrary::function_doc_available(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (Context.eval->sandboxed()) return XPathVal(false);

   std::string uri = Args[0].to_string();
   if (uri.empty()) return XPathVal(false);

   if (auto path = document_location(Context, uri)) {
      return XPathVal(load_document(Context.eval->parse_context, std::move(uri), path) != nullptr);
   }
   if (not Context.xml) return XPathVal(false);

   std::string resolved;
   if (!resolve_resource_location(uri, resolved)) return XPathVal(false);

   if (is_string_uri(resolved)) return XPathVal(true);

   auto key = std::pair(std::move(resolved), CompiledXQuery::DocumentSource::File);
   if (Context.eval->parse_context->XMLCache.contains(key)) return XPathVal(true);

   // TODO: Testing validity of URI's needs to be supported by the File class.

   LOC file_type;
   if (!AnalysePath(key.first, &file_type)) {
      return XPathVal(true);
   }

   return XPathVal(false);
}

//*********************************************************************************************************************
static std::vector<std::string> collection_entries(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not Context.xml) return {};

   std::string resolved;
   if (Args.empty()) {
      auto directory = get_context_directory(Context);
      if (not directory) return {};
      resolved = std::move(*directory);
   }
   else if (not resolve_resource_location(Args[0].to_string(), resolved)) return {};

   if (is_string_uri(resolved)) return {};
   return enumerate_collection(resolved);
}

//********************************************************************************************************************
// The collection() function loads all XML documents in a given directory and returns their top-level element nodes.

XPathVal XPathFunctionLibrary::function_collection(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not allow_external_resource(Context)) return XPathVal();

   auto entries = collection_entries(Args, Context);
   kt::vector<XTag *> nodes;

   for (auto &entry : entries) {
      auto document = load_document(Context.eval->parse_context, std::move(entry));
      if (!document) continue;

      auto &tags = document->Tags;
      auto &roots = is_document_wrapper(&tags.front()) ? tags.front().Children : tags;
      for (auto &tag : roots) {
         if ((tag.Flags & XTF::INSTRUCTION) != XTF::NIL) continue;
         nodes.push_back(&tag);
      }
   }

   return XPathVal(nodes);
}

//*********************************************************************************************************************
// The uri-collection() function enumerates all XML files in a given directory and returns their URIs.

XPathVal XPathFunctionLibrary::function_uri_collection(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not allow_external_resource(Context)) return XPathVal();

   auto entries = collection_entries(Args, Context);
   kt::vector<XTag *> nodes;
   std::vector<std::string> values;

   for (const auto &entry : entries) {
      nodes.push_back(nullptr);
      values.push_back(entry);
   }

   return XPathVal(nodes, std::nullopt, values);
}

//*********************************************************************************************************************
static const std::string * load_unparsed_text(const std::vector<XPathVal> &Args, const XPathContext &Context,
   bool ReportErrors = true)
{
   if (not for_sequence_length(Args[0])) return nullptr;

   if (Args.size() > 1) {
      auto encoding = lowercase_copy(Args[1].to_string());
      if ((encoding != "utf-8") and (encoding != "utf8")) {
         if (ReportErrors) record_function_error(Context, "FOUT1190: Unsupported text encoding.");
         return nullptr;
      }
   }

   auto uri = Args[0].to_string();
   std::string resolved;
   if (resolve_resource_location(uri, resolved)) {
      if (auto text = read_text_resource(*Context.eval, resolved)) return text;
   }
   if (ReportErrors) record_function_error(Context, std::format("FOUT1170: Cannot read text resource '{}'.", uri));
   return nullptr;
}

//********************************************************************************************************************
// The unparsed-text() function loads a text resource from a given URI and returns its content as a string.

XPathVal XPathFunctionLibrary::function_unparsed_text(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   if (not allow_external_resource(Context)) return XPathVal();

   if (auto text = load_unparsed_text(Args, Context)) return XPathVal(*text);
   return XPathVal(NODES{});
}

//*********************************************************************************************************************
// The unparsed-text-available() function checks if a text resource at a given URI can be loaded.

XPathVal XPathFunctionLibrary::function_unparsed_text_available(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (Context.eval->sandboxed()) return XPathVal(false);

   return XPathVal(load_unparsed_text(Args, Context, false) != nullptr);
}

//*********************************************************************************************************************
// The unparsed-text-lines() function loads a text resource from a given URI and returns its content as a sequence of lines.

XPathVal XPathFunctionLibrary::function_unparsed_text_lines(const std::vector<XPathVal> &Args,
   const XPathContext &Context)
{
   if (not allow_external_resource(Context)) return XPathVal();

   auto *text = load_unparsed_text(Args, Context);
   if (not text) return XPathVal(NODES{});

   std::vector<std::string> lines;

   size_t start = 0;
   while (start < text->length()) {
      size_t end = text->find('\n', start);
      if (end IS std::string::npos) {
         lines.emplace_back(text->substr(start));
         break;
      }

      lines.emplace_back(text->substr(start, end - start));
      start = end + 1;
   }

   kt::vector<XTag *> nodes;
   for (size_t i = 0; i < lines.size(); ++i) nodes.push_back(nullptr);
   return XPathVal(nodes, std::nullopt, lines);
}

//*********************************************************************************************************************
// The idref() function returns all elements that have an IDREF or IDREFS attribute matching one of the given IDs.

XPathVal XPathFunctionLibrary::function_idref(const std::vector<XPathVal> &Args, const XPathContext &Context)
{
   kt::vector<XTag *> results;
   if (!Context.xml) return XPathVal(results);

   auto requested_ids = collect_requested_ids(Args);
   if (requested_ids.empty()) return XPathVal(results);

   std::unordered_set<const XTag *> seen;
   collect_idref_matches(Context.xml, requested_ids, seen, results);

   for (const auto &entry : Context.eval->parse_context->XMLCache) {
      collect_idref_matches(entry.second, requested_ids, seen, results);
   }

   return XPathVal(results);
}
