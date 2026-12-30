// XQuery Prolog and Module Management
//
// Implements the XQuery prolog data structures used by the XPath/XQuery engine. The prolog records
// construction mode, default namespaces, collations, decimal formats, and user declarations of functions
// and variables. It also normalises QNames, resolves prefixes, and validates that library modules export
// symbols in the declared target namespace.
//
// This translation unit additionally provides a lightweight module cache that consults the owning XML
// document, resolves import location hints, loads library modules, compiles them, and enforces circular-
// dependency and namespace checks. Prolog lookups (functions, variables, prefixes) are optimised via
// canonical keys such as the qname/arity signature.

#include <ranges>

#include "xquery_errors.h"
#include "xquery_functions.h"
#include "../functions/accessor_support.h"
#include "../../xml/uri_utils.h"

//********************************************************************************************************************
// File-scope helpers

static std::string xp_normalise_cache_key(const std::string &Value)
{
   return xml::uri::normalise_uri_separators(Value);
}

static std::string xp_strip_file_scheme(const std::string &Value)
{
   if (not Value.rfind("file:", 0)) {
      std::string stripped = Value.substr(5);
      if (not stripped.rfind("//", 0)) stripped = stripped.substr(2);
      return stripped;
   }
   return Value;
}

static bool xp_is_windows_drive_path(std::string_view Value)
{
   if (Value.size() < 3U) return false;
   char letter = Value[0];
   bool letter_is_alpha = ((letter >= 'A') and (letter <= 'Z')) or ((letter >= 'a') and (letter <= 'z'));
   if (not letter_is_alpha) return false;
   if (Value[1] IS ':') {
      char slash = Value[2];
      constexpr char backslash = '\\';
      return (slash IS '/') or (slash IS backslash);
   }
   return false;
}

static std::string xp_resolve_hint_to_path(const std::string &Hint, const XQueryProlog &Prolog,
   const std::optional<std::string> &BaseDir)
{
   std::string normalised = xp_normalise_cache_key(Hint);
   if (normalised.empty()) return std::string();

   if (normalised[0] IS '/') return normalised;

   if (xml::uri::is_absolute_uri(normalised)) {
      if (not normalised.rfind("file:", 0)) {
         return xp_normalise_cache_key(xp_strip_file_scheme(normalised));
      }
      // Treat Windows-style drive paths (e.g. "E:/...") as filesystem paths
      if (xp_is_windows_drive_path(normalised)) {
         return xp_normalise_cache_key(normalised);
      }
      return std::string();
   }

   if (not Prolog.static_base_uri.empty()) {
      std::string resolved = xml::uri::resolve_relative_uri(normalised, Prolog.static_base_uri);
      if (not resolved.rfind("file:", 0)) {
         return xp_normalise_cache_key(xp_strip_file_scheme(resolved));
      }
      // Accept absolute Windows drive paths resolved from a non-URI base
      if (xp_is_windows_drive_path(resolved)) {
         return xp_normalise_cache_key(resolved);
      }
      if (not xml::uri::is_absolute_uri(resolved)) return xp_normalise_cache_key(resolved);
   }

   if (BaseDir) {
      std::string combined = std::format("{}{}", *BaseDir, normalised);
      return xp_normalise_cache_key(combined);
   }

   return normalised;
}

//********************************************************************************************************************
// Initialises the prolog defaults so that standard collations and decimal format entries are always present.

XQueryProlog::XQueryProlog()
{
   default_collation = "http://www.w3.org/2005/xpath-functions/collation/codepoint";
   decimal_formats[std::string()] = DecimalFormat();
}

//********************************************************************************************************************
// Returns the canonical signature text used to register the function in the prolog lookup table.
// The signature is cached on first access to avoid repeated string allocations.

const std::string & XQueryFunction::signature() const
{
   if (cached_signature.empty()) {
      cached_signature = std::format("{}/{}", qname, parameter_names.size());
   }
   return cached_signature;
}

//********************************************************************************************************************
// Check the complete import before executing any calls, including exports the query never references.
// Each import has one target namespace. Function keys are already expanded, but variable keys retain prefixes.

bool XQueryModuleCache::validate_imports(const XQueryProlog &Prolog, XPathEvaluator &Eval)
{
   for (const auto &import : Prolog.module_imports) {
      if (resolved_imports.contains(&import)) continue;
      auto libraries = load_import(import, Prolog, Eval);
      if (libraries.empty()) return false;
      if ((libraries.size() IS 1) and Prolog.variables.empty() and Prolog.functions.empty()) {
         resolved_imports.emplace(&import, std::move(libraries));
         continue;
      }

      std::unordered_set<std::string_view> variables;
      std::unordered_set<FunctionKeyView, FunctionKeyHash, FunctionKeyEqual> functions;
      for (const auto &[name, variable] : Prolog.variables) {
         if (auto expanded = split_expanded_name(name)) {
            if (expanded->uri IS import.target_namespace) variables.insert(expanded->lexical);
         }
         else if (auto colon = name.find(':'); colon != name.npos) {
            std::string_view lexical(name);
            auto uri = Prolog.find_namespace_uri(lexical.substr(0, colon));
            if (uri and (*uri IS import.target_namespace)) variables.insert(lexical.substr(colon + 1));
         }
      }

      for (const auto &library : libraries) {
         for (const auto &[name, variable] : library->variables) {
            if (variable.is_private) continue;
            auto local = std::string_view(name).substr(name.find_last_of(":}") + 1);
            if (not variables.insert(local).second) {
               Eval.record_error(std::format("XQST0049: Duplicate variable Q{{{}}}{}.",
                  import.target_namespace, local), true);
               return false;
            }
         }
         for (const auto &[key, function] : library->functions) {
            if (function.is_private) continue;
            if (Prolog.functions.contains(key) or not functions.insert(key).second) {
               Eval.record_error(std::format("XQST0034: Duplicate function {}#{}.", key.qname, key.arity), true);
               return false;
            }
         }
      }
      resolved_imports.emplace(&import, std::move(libraries));
   }
   return true;
}

//********************************************************************************************************************
// The query owns these bindings, so queries sharing a prolog can resolve the same import to different files.

std::span<const std::shared_ptr<XQueryProlog>> XQueryModuleCache::libraries_for(const XQueryModuleImport &Import) const
{
   auto entry = resolved_imports.find(&Import);
   if (entry IS resolved_imports.end()) return {};
   return entry->second;
}

//********************************************************************************************************************
// An import can name several libraries in one namespace. Keep each library's private scope separate.

XQueryModuleCache::Libraries XQueryModuleCache::load_import(const XQueryModuleImport &Import,
   const XQueryProlog &Prolog, XPathEvaluator &Eval)
{
   const auto &uri_key = Import.target_namespace;
   std::vector<std::string> locations;
   std::optional<std::string> base_dir;
   if (not Import.location_hints.empty()) base_dir = xpath::accessor::resolve_document_base_directory(base_path);
   for (const auto &hint : Import.location_hints) {
      auto path = xp_resolve_hint_to_path(hint, Prolog, base_dir);
      if (not path.empty() and (std::ranges::find(locations, path) IS locations.end())) {
         locations.push_back(std::move(path));
      }
   }
   if (locations.empty()) {
      auto hint = Eval.query->ModuleLocations.find(uri_key);
      if (hint IS Eval.query->ModuleLocations.end()) locations.push_back(uri_key);
      else {
         for (auto part : std::views::split(hint->second, '\n')) {
            std::string path(part.begin(), part.end());
            if (not path.empty() and (path.back() IS '\r')) path.pop_back();
            if (not path.empty() and (std::ranges::find(locations, path) IS locations.end())) {
               locations.push_back(std::move(path));
            }
         }
      }
   }

   Libraries libraries;
   for (const auto &path : locations) {
      auto library = load_library(uri_key, path, Eval);
      if (not library) return {};
      libraries.push_back(library->prolog);
   }
   return libraries;
}

//********************************************************************************************************************

CompiledXQuery * XQueryModuleCache::load_library(const std::string &URI, const std::string &Location,
   XPathEvaluator &Eval)
{
   kt::Log log(__FUNCTION__);
   if (auto entry = modules.find(Location); entry != modules.end()) {
      auto &name = entry->second->prolog->module_namespace_uri;
      if (name IS URI) return entry->second.get();
      Eval.record_error(xquery::errors::namespace_mismatch(URI, name.value_or("")));
      return nullptr;
   }
   if (not loading_in_progress.insert(Location).second) {
      Eval.record_error(xquery::errors::circular_module_dependency(URI));
      return nullptr;
   }
   auto cleanup = kt::Defer([&]() { loading_in_progress.erase(Location); });

   auto content = read_text_resource(Eval, Location);
   if (not content) {
      Eval.record_error(std::format("XQST0059: Cannot load module for namespace {} (attempted: {})", URI, Location));
      return nullptr;
   }

   // Compile the module query

   CompiledXQuery compiled;
   {
      XPathTokeniser tokeniser(XQL::XQ30, Eval.query->XmlEdition);
      XPathParser parser;

      auto token_block = tokeniser.tokenize(content->c_str());
      compiled = parser.parse(std::move(token_block));

      if (parser.has_errors()) {
         Eval.record_error(parser.get_errors().front());
         return nullptr;
      }

      if ((compiled.prolog) and (compiled.prolog->is_library_module)) {
         if (not compiled.expression) compiled.expression = std::make_unique<XPathNode>(XQueryNodeType::EMPTY_SEQUENCE);
      }
      else if (not compiled.expression) {
         Eval.record_error(std::format("Cannot compile module: {}", URI));
         return nullptr;
      }

      // Bind/propagate module cache for subsequent imports and evaluation
      auto module_cache_ptr = Eval.context.module_cache;
      if (not module_cache_ptr) {
         module_cache_ptr = std::make_shared<XQueryModuleCache>();
         module_cache_ptr->query = query;
      }

      compiled.module_cache = module_cache_ptr;
      if (compiled.prolog) compiled.prolog->bind_module_cache(module_cache_ptr);
   }

   // Verify that it's a library module

   auto module_prolog = compiled.prolog;
   if ((not module_prolog) or (not module_prolog->is_library_module)) {
      Eval.record_error(xquery::errors::not_library_module(URI));
      return nullptr;
   }

   // Validate namespace matches

   if (module_prolog->module_namespace_uri != URI) {
      Eval.record_error(xquery::errors::namespace_mismatch(URI, module_prolog->module_namespace_uri.value_or("")));
      return nullptr;
   }

   // Validate exports

   if (not module_prolog->validate_library_exports()) {
      Eval.record_error(std::format("Module exports not in target namespace: {}", URI));
      return nullptr;
   }

   // The static_base_uri will initially be set to the XML object's path, change it to the actual folder that the
   // file was loaded from.

   module_prolog->module_location = Location;
   if (not module_prolog->static_base_uri_declared) {
      module_prolog->static_base_uri = xml::uri::extract_directory_path(Location);
      log.msg("static-base-uri updated to %s", module_prolog->static_base_uri.c_str());
   }

   // Resolve and validate transitive imports before caching the module.
   if (not validate_imports(*module_prolog, Eval)) {
      // The failed prolog will be destroyed. Discard any keys pointing into its import list.
      for (const auto &import : module_prolog->module_imports) resolved_imports.erase(&import);
      return nullptr;
   }

   auto cached = std::make_shared<CompiledXQuery>(std::move(compiled));
   modules[Location] = cached;
   return cached.get();
}

//********************************************************************************************************************
// Performs a lookup for a user-defined function using the generated signature key.

const XQueryFunction * XQueryProlog::find_function(std::string_view qname, size_t arity) const
{
   if (not functions.empty()) {
      auto entry = functions.find(FunctionKeyView{ qname, arity });
      if (entry != functions.end()) return &entry->second;
   }
   return parent_prolog ? parent_prolog->find_function(qname, arity) : nullptr;
}

//********************************************************************************************************************
// Retrieves a declared variable definition by its canonical QName string.

const XQueryVariable * XQueryProlog::find_variable(std::string_view qname) const
{
   auto entry = variables.find(qname);
   if (entry != variables.end()) return &entry->second;
   return parent_prolog ? parent_prolog->find_variable(qname) : nullptr;
}

//********************************************************************************************************************
// Library exports have already been checked against the target namespace. The importer's prefix may differ.

const XQueryVariable * XQueryProlog::exported_variable(std::string_view LocalName) const
{
   for (const auto &[key, variable] : variables) {
      if (variable.is_private) continue;
      auto local = std::string_view(key).substr(key.find_last_of(":}") + 1);
      if (local IS LocalName) return &variable;
   }
   return nullptr;
}

//********************************************************************************************************************

const XQueryModuleImport * XQueryProlog::find_import(uint32_t NamespaceHash) const
{
   if (not NamespaceHash) return nullptr;
   for (auto prolog = this; prolog; prolog = prolog->parent_prolog.get()) {
      for (const auto &import : prolog->module_imports) {
         if (kt::strhash(import.target_namespace) IS NamespaceHash) return &import;
      }
   }
   return nullptr;
}

const std::string * XQueryProlog::find_namespace_uri(std::string_view Prefix) const
{
   auto entry = declared_namespace_uris.find(Prefix);
   if (entry != declared_namespace_uris.end()) return &entry->second;
   return parent_prolog ? parent_prolog->find_namespace_uri(Prefix) : nullptr;
}

//********************************************************************************************************************
// Resolves a namespace prefix against the prolog declarations, falling back to the document bindings when required.

uint32_t XQueryProlog::resolve_prefix(std::string_view prefix, const extXML *document) const
{
   for (auto prolog = this; prolog; prolog = prolog->parent_prolog.get()) {
      auto mapping = prolog->declared_namespaces.find(prefix);
      if (mapping != prolog->declared_namespaces.end()) return mapping->second;
      if (prefix.empty() and prolog->default_element_namespace) return *prolog->default_element_namespace;
   }

   if (prefix.empty()) return 0;

   if (document) {
      auto doc_entry = document->Prefixes.find(prefix);
      if (doc_entry != document->Prefixes.end()) return doc_entry->second;
   }

   return 0;
}

//********************************************************************************************************************
// Records a namespace binding inside the prolog and optionally mirrors it into the backing document.  Rejects duplicates.

bool XQueryProlog::declare_namespace(std::string_view prefix, std::string_view uri, extXML *document)
{
   std::string cleaned = xml::uri::normalise_uri_separators(std::string(uri));
   auto hash = kt::strhash(cleaned);
   std::string prefix_key(prefix);
   auto inserted = declared_namespaces.emplace(prefix_key, hash);
   if (not inserted.second) return false;
   declared_namespace_uris[prefix_key] = cleaned;

   if (document) {
      document->NSRegistry[hash] = cleaned;
      document->Prefixes[prefix_key] = hash;
   }
   return true;
}

//********************************************************************************************************************
// Stores a variable declaration, ensuring the original QName is preserved as the map key.  Rejects duplicates.

bool XQueryProlog::declare_variable(std::string_view qname, XQueryVariable variable)
{
   std::string key(qname);
   auto inserted = variables.emplace(key, std::move(variable));
   if (not inserted.second) return false;
   inserted.first->second.qname = key;
   return true;
}

//********************************************************************************************************************
// Inserts a function declaration using the computed signature as the lookup handle.  Rejects duplicates.

bool XQueryProlog::declare_function(XQueryFunction function)
{
   FunctionKey key{ function.qname, function.parameter_names.size() };
   return functions.emplace(std::move(key), std::move(function)).second;
}

//********************************************************************************************************************
// Records a module import declaration, ensuring no duplicate imports for the same namespace (XQST0047).

bool XQueryProlog::declare_module_import(XQueryModuleImport import_decl, std::string *error_message)
{
   import_decl.target_namespace = xp_normalise_cache_key(import_decl.target_namespace);
   for (const auto &existing : module_imports) {
      if (existing.target_namespace IS import_decl.target_namespace) {
         if (error_message) *error_message = xquery::errors::duplicate_module_import(import_decl.target_namespace);
         return false;
      }
   }

   module_imports.push_back(std::move(import_decl));
   return true;
}

//********************************************************************************************************************

bool XQueryProlog::validate_library_exports() const
{
   return validate_library_exports_detailed().valid;
}

//********************************************************************************************************************

XQueryProlog::ExportValidationResult XQueryProlog::validate_library_exports_detailed() const
{
   ExportValidationResult result;

   if (not is_library_module) {
      result.valid = true;
      return result;
   }

   if (not module_namespace_uri) {
      result.valid = false;
      result.error_message = "Library module is missing namespace URI declaration";
      return result;
   }

   uint32_t module_hash = kt::strhash(*module_namespace_uri);

   auto matches_namespace = [&](std::string_view qname) -> bool {
      if (qname.empty()) return false;

      if (auto name = split_expanded_name(qname)) return name->uri IS *module_namespace_uri;

      // prefix:local format
      size_t colon = qname.find(':');
      if (colon IS std::string::npos) return false;
      std::string_view prefix = qname.substr(0, colon);
      uint32_t prefix_hash = resolve_prefix(prefix, nullptr);
      if (prefix_hash IS 0) return false;
      return prefix_hash IS module_hash;
   };

   // Validate all functions are in the module namespace (XQST0048)
   for (const auto &entry : functions) {
      if (not matches_namespace(entry.second.qname)) {
         result.valid = false;
         result.problematic_qname = entry.second.qname;
         result.is_function = true;
         result.error_message = xquery::errors::export_not_in_namespace(
            "Function", entry.second.qname, *module_namespace_uri);
         return result;
      }
   }

   // Validate all variables are in the module namespace (XQST0048)
   for (const auto &entry : variables) {
      if (not matches_namespace(entry.second.qname)) {
         result.valid = false;
         result.problematic_qname = entry.second.qname;
         result.is_function = false;
         result.error_message = xquery::errors::export_not_in_namespace(
            "Variable", entry.second.qname, *module_namespace_uri);
         return result;
      }
   }

   result.valid = true;
   return result;
}

//********************************************************************************************************************
// Associates a module cache with the prolog so evaluators can reuse loaded modules.

void XQueryProlog::bind_module_cache(std::shared_ptr<XQueryModuleCache> cache)
{
   module_cache = cache;
}

//********************************************************************************************************************
// Returns the active module cache if one has been attached to the prolog.

std::shared_ptr<XQueryModuleCache> XQueryProlog::get_module_cache() const
{
   return module_cache.lock();
}

//********************************************************************************************************************
// Normalises a function QName using the prolog to produce the canonical expanded form.

std::string XQueryProlog::normalise_function_qname(std::string_view QName) const
{
   auto build_expanded = [](const std::string &NamespaceURI, std::string_view Local) {
      return std::format("Q{{{}}}{}", NamespaceURI, Local);
   };

   if (QName.starts_with("Q{")) return std::string(QName);

   if (size_t colon = QName.find(':'); colon != std::string_view::npos) {
      std::string prefix(QName.substr(0, colon));
      std::string_view local_view = QName.substr(colon + 1);

      if (auto uri = find_namespace_uri(prefix)) return build_expanded(*uri, local_view);

      // Built-in fallback for the standard function namespace prefix "fn"
      if (prefix IS std::string("fn")) {
         static const std::string functions_ns("http://www.w3.org/2005/xpath-functions");
         return build_expanded(functions_ns, local_view);
      }
      return std::string(QName);
   }
   else if (default_function_namespace_uri.has_value()) {
      return build_expanded(*default_function_namespace_uri, QName);
   }
   else if (default_function_namespace.has_value()) {
      return std::format("Q{{{}}}{}", *default_function_namespace, QName);
   }
   else return parent_prolog ? parent_prolog->normalise_function_qname(QName) : std::string(QName);
}
