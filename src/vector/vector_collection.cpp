// Support for the SVG asset collections that are mounted by the module: patterns: and effects:.
//
// An asset is identified by a name in the format '[Category/]Name[?Key=Value&...]'.  It is parsed into a private scene
// that belongs to the client's scene, from which one public definition is selected for the client.

#include <kotuku/modules/svg.h>

#include <algorithm>
#include <cctype>
#include <unordered_set>
#include "../link/asset_id.h"
#include "../link/filter_list.h"

// Selects the public definition from a parsed asset.  ID is the name that the definition has by convention.

typedef ERR ASSET_SELECTOR(objSVG *, extVectorScene *, const std::string &, OBJECTPTR &);

struct collection_type {
   std::string_view Volume;
   std::string_view IgnoreFolder; // Optional name of a root folder that doesn't contain assets
   std::string_view IDPrefix;     // Prefix of the public definition's ID, e.g. 'pid' for 'pidGradientsSunset'
   ASSET_SELECTOR *Select;
};

//********************************************************************************************************************
// Build an index of the SVG files in a collection, keyed by their lower-case basename.  IgnoreFolder names a folder in
// the root of the collection that doesn't contain assets.

static ERR index_directory(std::string_view Path, std::unordered_multimap<std::string, std::string> &Paths,
   std::string_view IgnoreFolder, unsigned Depth = 0)
{
   if (Depth > 32) return ERR::InvalidData;

   DirInfo *dir;
   if (auto error = OpenDir(Path, RDF::FILE|RDF::FOLDER, &dir); error != ERR::Okay) return error;

   LocalResource free_dir(dir);

   ERR error;
   while ((error = ScanDir(dir)) IS ERR::Okay) {
      auto name = dir->Info->Name;
      if ((name IS ".") or (name IS "..")) continue;
      auto path = std::string(Path) + name;
      if ((dir->Info->Flags & RDF::FOLDER) != RDF::NIL) {
         if (name.ends_with('/')) name.pop_back();
         if ((Depth IS 0) and (not IgnoreFolder.empty()) and iequals(name, IgnoreFolder)) continue;
         if (not path.ends_with('/')) path += '/';
         if (auto result = index_directory(path, Paths, IgnoreFolder, Depth + 1); result != ERR::Okay) return result;
      }
      else if ((name.size() > 4) and iequals(name.substr(name.size() - 4), ".svg")) {
         name.resize(name.size() - 4);
         for (auto &c : name) c = std::tolower((unsigned char)c);
         Paths.emplace(std::move(name), std::move(path));
      }
   }

   return (error IS ERR::EndOfSequence) ? ERR::Okay : error;
}

//********************************************************************************************************************
// Decodes a key or value from a collection reference's query.  Malformed escapes are retained literally.

static std::string percent_decode(std::string_view Value)
{
   auto hex = [](char Ch) -> int {
      if ((Ch >= '0') and (Ch <= '9')) return Ch - '0';
      if ((Ch >= 'a') and (Ch <= 'f')) return Ch - 'a' + 10;
      if ((Ch >= 'A') and (Ch <= 'F')) return Ch - 'A' + 10;
      return -1;
   };

   std::string result;
   result.reserve(Value.size());
   for (size_t i=0; i < Value.size(); i++) {
      if ((Value[i] IS '%') and (i + 2 < Value.size()) and (hex(Value[i+1]) >= 0) and (hex(Value[i+2]) >= 0)) {
         result.push_back(char((hex(Value[i+1])<<4) | hex(Value[i+2])));
         i += 2;
      }
      else result.push_back(Value[i]);
   }
   return result;
}

//********************************************************************************************************************
// Parses "key=value&key=value" from a collection reference.  Pairs with an empty key are skipped and later duplicates
// overwrite earlier ones.  A pair with no '=' defines the key with an empty value.

static KEYVALUE parse_asset_query(std::string_view Query)
{
   KEYVALUE params;

   while (not Query.empty()) {
      auto end = Query.find('&');
      auto pair = Query.substr(0, end);
      Query = (end IS std::string_view::npos) ? std::string_view{} : Query.substr(end + 1);

      auto eq = pair.find('=');
      auto key = percent_decode(pair.substr(0, eq));
      if (key.empty()) continue;
      params[key] = (eq IS std::string_view::npos) ? std::string() : percent_decode(pair.substr(eq + 1));
   }

   return params;
}

//********************************************************************************************************************
// Returns true if a category-qualified name, e.g. 'metals/chrome', matches the end of an asset's path at a folder
// boundary.

static bool asset_path_matches(std::string_view Path, std::string_view Qualified)
{
   if (Path.size() <= Qualified.size() + 4) return false;
   Path.remove_suffix(4); // Remove '.svg'
   auto offset = Path.size() - Qualified.size();
   if ((Path[offset-1] != '/') and (Path[offset-1] != ':')) return false;
   return iequals(Path.substr(offset), Qualified);
}

//********************************************************************************************************************
// Load an asset into a private scene owned by the Scene and return its public definition.  Collection files are parsed
// as ordinary SVG documents without validation.  Params are passed to the SVG object for the resolution of param()
// references in the asset.
//
// The SVG object creates the private scene so that the asset determines its own compliance: an asset that declares a
// Kotuku namespace is rendered with Kotuku's enhancements (e.g. enhanced lighting) and any other asset is rendered to
// the SVG standard.  Ownership of the scene is transferred to the client Scene once the definition has been found.

static ERR load_asset(const collection_type &Type, extVectorScene *Scene, std::string_view Path, const KEYVALUE &Params,
   OBJECTPTR &Asset)
{
   kt::Log log(__FUNCTION__);

   objSVG::create svg;
   if (not svg.ok()) return log.warning(ERR::CreateObject);
   if (auto error = svg->setPath(Path); error != ERR::Okay) return log.warning(error);

   std::vector<std::string_view> accepted;
   for (auto &[key, value] : Params) {
      if (auto error = acSetKey(*svg, key, value); error != ERR::Okay) {
         log.warning("Ignoring parameter '%s' for '%.*s': %s", key.c_str(), int(Path.size()), Path.data(),
            GetErrorMsg(error));
      }
      else accepted.push_back(key);
   }

   if (svg->init() != ERR::Okay) return log.warning(ERR::CreateObject);

   objVectorScene *private_scene;
   if ((svg->getScene(private_scene) != ERR::Okay) or (not private_scene)) return log.warning(ERR::GetField);

   // A parameter that the asset does not reference has no effect, which would otherwise hide a misspelt key.

   if (std::span<std::string> names; (not accepted.empty()) and (svg->getParamNames(names) IS ERR::Okay)) {
      for (auto key : accepted) {
         if (not std::binary_search(names.begin(), names.end(), key)) {
            log.warning("Parameter '%.*s' is not used by '%.*s'", int(key.size()), key.data(), int(Path.size()),
               Path.data());
         }
      }
   }

   OBJECTPTR asset = nullptr;
   if (auto error = Type.Select(*svg, (extVectorScene *)private_scene, asset_id(Type.IDPrefix, Path), asset);
       error != ERR::Okay) return log.warning(error);

   // The SVG object created the scene as a local resource that it would free itself.  Under the new owner it is an
   // ordinary child, freed automatically with the Scene.

   if (auto error = SetOwner(private_scene, Scene); error != ERR::Okay) return log.warning(error);
   private_scene->clearFlag(NF::LOCAL);
   Asset = asset;
   return ERR::Okay;
}

//********************************************************************************************************************
// Resolve '[Category/]Name[?Key=Value&...]' to an asset's public definition.  Definitions are cached per scene, and the
// collection is indexed on first use.  Resolve the name to a unique stored path before checking the cache.  This keeps
// assets with the same basename distinct while allowing short and qualified references to share a definition.  Each
// distinct set of sorted and decoded parameters has its own cache entry.
//
// Each asset is parsed into its own private scene, so an asset that refers to itself (directly or through another
// asset) re-enters this function with a different Scene.  The set of paths being loaded is therefore tracked per
// thread rather than per scene, otherwise a cyclic reference would recurse until the stack is exhausted.  Tracking
// is per asset rather than per cache key, so that an asset cannot evade the check by varying its parameters.

static thread_local std::unordered_set<std::string> tlLoadingAssets;

static ERR resolve_asset(const collection_type &Type, asset_collection &Collection, extVectorScene *Scene,
   std::string_view Name, OBJECTPTR &Asset, std::string &Conflicts)
{
   if (not Collection.Indexed) {
      decltype(Collection.Paths) paths;
      if (auto error = index_directory(Type.Volume, paths, Type.IgnoreFolder); error != ERR::Okay) return error;
      Collection.Paths   = std::move(paths);
      Collection.Indexed = true;
   }

   auto query = Name.find('?');
   auto name = Name.substr(0, query);
   auto sep = name.rfind('/');
   std::string basename(sep IS std::string_view::npos ? name : name.substr(sep + 1));
   for (auto &c : basename) c = std::tolower((unsigned char)c);

   auto [first, last] = Collection.Paths.equal_range(basename);
   auto match = last;
   for (auto it = first; it != last; ++it) {
      if ((sep != std::string_view::npos) and (not asset_path_matches(it->second, name))) continue;
      if (match IS last) match = it;
      else {
         if (Conflicts.empty()) Conflicts = match->second;
         Conflicts.append(", ").append(it->second);
      }
   }
   if (match IS last) return ERR::NotFound;
   if (not Conflicts.empty()) return ERR::ResourceExists;

   const auto &asset = match->second;

   KEYVALUE params;
   if (query != std::string_view::npos) params = parse_asset_query(Name.substr(query + 1));

   auto cache_key = asset;
   if (not params.empty()) {
      cache_key.push_back('?');
      for (auto &[key, value] : params) {
         cache_key.append(key).push_back('\x1f');
         cache_key.append(value).push_back('\x1e');
      }
   }

   if (auto cached = Collection.Assets.find(cache_key); cached != Collection.Assets.end()) {
      // A client can free the public definition independently of the scene that loaded it.
      if (auto object = GetObjectPtr(cached->second); object and (not object->collecting())) {
         Asset = object;
         return ERR::Okay;
      }
      Collection.Assets.erase(cached);
   }

   if (not tlLoadingAssets.insert(asset).second) return ERR::Recursion;

   auto guard = deferred_call([&asset] { tlLoadingAssets.erase(asset); });

   if (auto error = load_asset(Type, Scene, asset, params, Asset); error != ERR::Okay) return error;
   Collection.Assets.emplace(std::move(cache_key), Asset->UID);
   return ERR::Okay;
}

//********************************************************************************************************************
// Patterns declare a gradient or VectorPattern with the conventional ID.

static ERR select_paint(objSVG *SVG, extVectorScene *Scene, const std::string &ID, OBJECTPTR &Paint)
{
   OBJECTPTR paint;
   if (auto error = Scene->findDef(ID, &paint); error != ERR::Okay) return error;
   if ((paint->baseClassID() != CLASSID::GRADIENT) and (paint->classID() != CLASSID::VECTORPATTERN)) {
      return ERR::NoSupport;
   }

   // Pattern tiles otherwise blend in the consumer's colour space.  Assets are authored and previewed as SVG, which
   // composites in sRGB, so the tile content defaults to sRGB to look the same in native scenes.  Content that
   // declares color-interpolation in the asset keeps its own colour space.

   if (paint->classID() IS CLASSID::VECTORPATTERN) {
      auto viewport = ((extVectorPattern *)paint)->Viewport;
      if (VCS colour_space; (viewport->getColourSpace(colour_space) IS ERR::Okay) and (colour_space IS VCS::INHERIT)) {
         viewport->setColourSpace(VCS::SRGB);
      }
   }

   Paint = paint;
   return ERR::Okay;
}

ERR resolve_database_paint(extVectorScene *Scene, std::string_view Name, OBJECTPTR &Paint, std::string &Conflicts)
{
   static const collection_type type = { "patterns:", "", "pid", select_paint };
   return resolve_asset(type, Scene->Patterns, Scene, Name, Paint, Conflicts);
}

//********************************************************************************************************************
// The public filter of an effect is the first of these to be present: the filter with the conventional ID, the filter
// referenced by the root <svg> element, or the only filter in the document.

static ERR select_effect(objSVG *SVG, extVectorScene *Scene, const std::string &ID, OBJECTPTR &Effect)
{
   kt::Log log(__FUNCTION__);

   OBJECTPTR effect = nullptr;
   std::string_view root_filter;
   auto root = (extVectorViewport *)SVG->Viewport;
   if (auto def = Scene->Defs.find(ID); def != Scene->Defs.end()) effect = def->second;
   else if (root and (root->getFilter(root_filter) IS ERR::Okay) and (not root_filter.empty())) {
      // FindDef returns one definition.  Only SVG.Target can apply a whole list from the document.
      std::string_view id;
      if (not visit_filter_list(root_filter, [&](std::string_view, std::string_view Name) {
         if (not id.empty()) return false;
         id = Name;
         return true;
      })) {
         log.warning("A collection effect must identify a single public filter.");
         return ERR::NoSupport;
      }
      if (auto error = Scene->findDef(id, &effect); error != ERR::Okay) {
         log.warning("The root filter '%.*s' does not exist.", int(root_filter.size()), root_filter.data());
         return error;
      }
   }
   else if (root and (root->filter_error() != ERR::Okay)) {
      auto error = root->filter_error();
      log.warning("The root filter could not be resolved: %s", GetErrorMsg(error));
      return error;
   }
   else {
      for (auto &[name, def] : Scene->Defs) {
         if ((def->baseClassID() != CLASSID::VECTORFILTER) or (def IS effect)) continue;
         if (effect) {
            log.warning("Unable to choose from multiple filters.  Name one of them '%s'.", ID.c_str());
            return ERR::ResourceExists;
         }
         effect = def;
      }

      if (not effect) {
         log.warning("The document does not define a filter.");
         return ERR::NotFound;
      }
   }

   if (effect->baseClassID() != CLASSID::VECTORFILTER) return ERR::NoSupport;

   Effect = effect;
   return ERR::Okay;
}

ERR resolve_database_effect(extVectorScene *Scene, std::string_view Name, OBJECTPTR &Effect)
{
   kt::Log log(__FUNCTION__);
   static const collection_type type = { "effects:", "previews", "eid", select_effect };

   std::string conflicts;
   auto error = resolve_asset(type, Scene->Effects, Scene, Name, Effect, conflicts);
   if (not conflicts.empty()) {
      log.warning("Ambiguous effect '%.*s' matches %s", int(Name.size()), Name.data(), conflicts.c_str());
   }
   else if (error != ERR::Okay) {
      log.warning("Failed to load effect '%.*s': %s", int(Name.size()), Name.data(), GetErrorMsg(error));
   }
   return error;
}
