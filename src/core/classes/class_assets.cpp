/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
FileAssets: Provides read-only access to files packaged in an Android application.
-END-

*********************************************************************************************************************/

#define PRV_FILE
#define PRV_FILESYSTEM
#include "../defs.h"
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>

static AAssetManager *glAssetManager = nullptr;
static jobject glAssetReference = nullptr;
static bool glAssetVolume = false;
constexpr int LEN_ASSETS = 7; // "assets:" length

//********************************************************************************************************************

static bool is_asset_separator(char Value)
{
   return (Value IS '/') or (Value IS '\\');
}

//********************************************************************************************************************

static std::string asset_subpath(std::string_view Path)
{
   auto subpath = Path;
   if (subpath.size() >= LEN_ASSETS) subpath.remove_prefix(LEN_ASSETS);
   while ((not subpath.empty()) and is_asset_separator(subpath.front())) subpath.remove_prefix(1);
   while ((not subpath.empty()) and is_asset_separator(subpath.back())) subpath.remove_suffix(1);
   return std::string(subpath);
}

//********************************************************************************************************************

static std::string asset_child_path(std::string_view Parent, CSTRING Name)
{
   auto path = asset_subpath(Parent);
   if ((not path.empty()) and (not is_asset_separator(path.back()))) path += '/';
   path += Name;
   return path;
}

//********************************************************************************************************************

// Android may open a directory handle for a missing path.  Only the root can be confirmed without an entry.

static bool asset_folder_exists(const std::string &Path)
{
   if (Path.empty()) return true;
   auto dir = AAssetManager_openDir(glAssetManager, Path.c_str());
   if (not dir) return false;
   auto found = AAssetDir_getNextFileName(dir) != nullptr;
   AAssetDir_close(dir);
   return found;
}

//********************************************************************************************************************

static ERR ASSET_Delete(objFile *Self, struct fl::Delete *Args)
{
   if (Args) Args->Callback.consume();
   return ERR::NoSupport;
}

//********************************************************************************************************************

static ERR ASSET_Free(objFile *Self)
{
   if (Self->DerivedPtr) {
      AAsset_close((AAsset *)Self->DerivedPtr);
      Self->DerivedPtr = nullptr;
   }
   return ERR::NothingDone; // Let the base File class run its destructor.
}

//********************************************************************************************************************

static ERR ASSET_Init(objFile *Self)
{
   if (Self->Path.empty()) return ERR::FieldNotSet;
   if (not kt::startswith("assets:", Self->Path)) return ERR::NoSupport;
   if ((Self->Flags & (FL::NEW|FL::WRITE)) != FL::NIL) return ERR::ReadOnly;
   if (not glAssetManager) return ERR::InvalidState;

   const auto path = asset_subpath(Self->Path);
   if (path.empty() or is_asset_separator(Self->Path.back()) or ((Self->Flags & FL::FOLDER) != FL::NIL)) {
      if (not asset_folder_exists(path)) return ERR::DoesNotExist;
      Self->Flags |= FL::FOLDER;
   }
   else {
      auto asset = AAssetManager_open(glAssetManager, path.c_str(), AASSET_MODE_RANDOM);
      if (not asset) return ERR::DoesNotExist;
      Self->DerivedPtr = asset;
      Self->Flags |= FL::FILE;
      Self->Size = AAsset_getLength64(asset);
   }
   Self->Permissions = PERMIT::READ;
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR ASSET_Move(objFile *Self, struct fl::Move *Args)
{
   if (Args) Args->Callback.consume();
   return ERR::NoSupport;
}

//********************************************************************************************************************

static ERR ASSET_Read(objFile *Self, struct acRead *Args)
{
   if ((not Args) or (not Args->Buffer.data())) return ERR::NullArgs;
   Args->Result = 0;
   if (Args->Buffer.size() > size_t(INT_MAX)) return ERR::OutOfRange;
   if ((Self->Flags & FL::READ) IS FL::NIL) return ERR::FileReadFlag;
   if (not Self->DerivedPtr) return ERR::InvalidState;

   auto count = AAsset_read((AAsset *)Self->DerivedPtr, Args->Buffer.data(), Args->Buffer.size());
   if (count < 0) return ERR::Read;
   Args->Result = count;
   Self->Position += count;
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR ASSET_Rename(objFile *Self, struct acRename *Args)
{
   return ERR::NoSupport;
}

//********************************************************************************************************************

static ERR ASSET_Seek(objFile *Self, struct acSeek *Args)
{
   if (not Args) return ERR::NullArgs;
   if (not Self->DerivedPtr) return ERR::InvalidState;

   int method;
   auto offset = int64_t(Args->Offset);
   switch (Args->Position) {
      case SEEK::START:   method = SEEK_SET; break;
      case SEEK::CURRENT: method = SEEK_CUR; break;
      case SEEK::END:     method = SEEK_END; offset = -offset; break;
      default: return ERR::Args;
   }

   auto position = AAsset_seek64((AAsset *)Self->DerivedPtr, offset, method);
   if (position IS -1) return ERR::Seek;
   Self->Position = position;
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR ASSET_Write(objFile *Self, struct acWrite *Args)
{
   return ERR::NoSupport;
}

//********************************************************************************************************************

static ERR ASSET_GET_Permissions(objFile *Self, PERMIT *Value)
{
   *Value = PERMIT::READ;
   return ERR::Okay;
}

static ERR ASSET_SET_Permissions(objFile *Self, PERMIT Value)
{
   return ERR::ReadOnly;
}

//********************************************************************************************************************

static ERR ASSET_GET_Size(objFile *Self, int64_t *Value)
{
   *Value = Self->Size;
   return ERR::Okay;
}

//********************************************************************************************************************
// Open the assets: volume for scanning.

static ERR open_dir(DirInfo *Dir)
{
   kt::Log log(__FUNCTION__);
   log.traceBranch("%s", Dir->prvResolvedPath);
   if (not glAssetManager) return ERR::InvalidState;

   const auto path = asset_subpath(Dir->prvResolvedPath);
   Dir->prvHandle = AAssetManager_openDir(glAssetManager, path.c_str());

   return Dir->prvHandle ? ERR::Okay : ERR::InvalidPath;
}

//********************************************************************************************************************
// Scan the next entry in the folder.

static ERR scan_dir(DirInfo *Dir)
{
   auto mgr = glAssetManager;
   if (not mgr or not Dir->prvHandle) return ERR::InvalidState;

   while (auto filename = AAssetDir_getNextFileName((AAssetDir *)Dir->prvHandle)) {
      auto entry_path = asset_child_path(Dir->prvResolvedPath, filename);

      if (auto asset = AAssetManager_open(mgr, entry_path.c_str(), AASSET_MODE_UNKNOWN)) {
         auto close_asset = kt::Defer([asset] { AAsset_close(asset); });
         if ((Dir->prvFlags & RDF::FILE) IS RDF::NIL) continue;
         Dir->Info->Flags |= RDF::FILE;
         if ((Dir->prvFlags & RDF::SIZE) != RDF::NIL) Dir->Info->Size = AAsset_getLength64(asset);
      }
      else {
         if (((Dir->prvFlags & RDF::FOLDER) IS RDF::NIL) or not asset_folder_exists(entry_path)) continue;
         Dir->Info->Flags |= RDF::FOLDER;
      }

      Dir->Info->Name = filename;
      Dir->prvIndex++;
      Dir->prvTotal++;
      return ERR::Okay;
   }

   return ERR::EndOfSequence;
}

//********************************************************************************************************************
// Close the assets: volume.

static ERR close_dir(DirInfo *Dir)
{
   if (Dir->prvHandle) {
      AAssetDir_close((AAssetDir *)Dir->prvHandle);
      Dir->prvHandle = nullptr;
   }

   return ERR::Okay;
}

//********************************************************************************************************************

static ERR probe_asset(std::string_view Path, LOC &Type, int64_t *Size)
{
   if (not glAssetManager) return ERR::InvalidState;
   if (not kt::startswith("assets:", Path)) return ERR::NoSupport;

   const auto path = asset_subpath(Path);
   if (not path.empty() and not is_asset_separator(Path.back())) {
      if (auto asset = AAssetManager_open(glAssetManager, path.c_str(), AASSET_MODE_UNKNOWN)) {
         if (Size) *Size = AAsset_getLength64(asset);
         AAsset_close(asset);
         Type = LOC::FILE;
         return ERR::Okay;
      }
   }

   if (not asset_folder_exists(path)) return ERR::DoesNotExist;
   Type = LOC::DIRECTORY;
   if (Size) *Size = 0;
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR get_info(std::string_view Path, FileInfo &Info)
{
   LOC type;
   auto error = probe_asset(Path, type, &Info.Size);
   if (error != ERR::Okay) return error;

   Info.Flags = (type IS LOC::DIRECTORY) ? RDF::FOLDER : RDF::FILE|RDF::SIZE;
   Info.Modified.clear(); // Android provides no modification times for packaged assets.
   while ((Path.size() > LEN_ASSETS) and is_asset_separator(Path.back())) Path.remove_suffix(1);
   Info.Name = Path.substr(Path.find_last_of("/\\:") + 1);
   if (type IS LOC::DIRECTORY) Info.Name += '/';

   Info.Permissions = PERMIT::READ;
   Info.UserID      = 0;
   Info.GroupID     = 0;
   Info.Tags        = nullptr;
   return ERR::Okay;
}

//********************************************************************************************************************
// Test an assets: location.

static ERR test_path(std::string &Path, RSF Flags, LOC *Type)
{
   LOC type;
   auto error = probe_asset(Path, type, nullptr);
   if ((error IS ERR::Okay) and Type) *Type = type;
   return error;
}

//********************************************************************************************************************

static const ActionArray clAssetActions[] = {
   { AC::Free,   ASSET_Free },
   { AC::Init,   ASSET_Init },
   { AC::Read,   ASSET_Read },
   { AC::Rename, ASSET_Rename },
   { AC::Seek,   ASSET_Seek },
   { AC::Write,  ASSET_Write },
   { AC::NIL,    nullptr }
};

static const MethodEntry clAssetMethods[] = {
   { fl::Delete::id, (APTR)ASSET_Delete, "Delete", nullptr, sizeof(fl::Delete) },
   { fl::Move::id,   (APTR)ASSET_Move,   "Move",   nullptr, sizeof(fl::Move) },
   { AC::NIL, nullptr, nullptr, nullptr, 0 }
};

static const FieldArray clAssetFields[] = {
   { "Permissions", FDF_INTFLAGS|FDF_RW,      ASSET_GET_Permissions, ASSET_SET_Permissions },
   { "Size",        FDF_INT64|FDF_R|FDF_PURE, ASSET_GET_Size },
   END_FIELD
};

//********************************************************************************************************************

void free_asset_class(void)
{
   if (glAssetVolume) {
      VirtualVolume("assets", VAS::DEREGISTER, TAGEND);
      glAssetVolume = false;
   }

   if (glAssetClass) {
      FreeResource(glAssetClass);
      glAssetClass = nullptr;
   }

   if (glAssetReference) {
      ((JNIEnv *)glJNIEnv)->DeleteGlobalRef(glAssetReference);
      glAssetReference = nullptr;
   }
   glAssetManager = nullptr;
}

//********************************************************************************************************************

ERR add_asset_class(void)
{
   CSTRING class_name = nullptr;
   if (((glOpenInfo.Flags & OPF::OPTIONS) != OPF::NIL) and glOpenInfo.Options) {
      for (auto option = glOpenInfo.Options; int(option->Tag) != TAGEND; ++option) {
         if (option->Tag IS TOI::ANDROID_CLASS) class_name = option->Value.String;
         else if (option->Tag IS TOI::ANDROID_ASSETMGR) glAssetManager = (AAssetManager *)option->Value.Pointer;
      }
   }

   // A native manager belongs to the host.  For a Java manager keep its owner alive until Core shutdown.
   if (not glAssetManager) {
      auto env = (JNIEnv *)glJNIEnv;
      if (not env or not class_name) return ERR::InvalidState;
      auto activity = env->FindClass(class_name);
      if (not activity) return ERR::SystemCall;
      auto release_activity = kt::Defer([&] { env->DeleteLocalRef(activity); });
      auto field = env->GetStaticFieldID(activity, "assetManager", "Landroid/content/res/AssetManager;");
      if (not field) return ERR::SystemCall;
      auto manager = env->GetStaticObjectField(activity, field);
      if (not manager) return ERR::SystemCall;
      auto release_manager = kt::Defer([&] { env->DeleteLocalRef(manager); });
      glAssetReference = env->NewGlobalRef(manager);
      if (not glAssetReference) return ERR::AllocMemory;
      glAssetManager = AAssetManager_fromJava(env, glAssetReference);
      if (not glAssetManager) {
         free_asset_class();
         return ERR::SystemCall;
      }
   }

   glAssetClass = extMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILE),
      fl::ClassID(CLASSID(kt::strihash("FileAssets"))),
      fl::Name("FileAssets"),
      fl::Actions(clAssetActions),
      fl::Methods(clAssetMethods),
      fl::Fields(clAssetFields),
      fl::Path("modules:core"));

   if (not glAssetClass) {
      free_asset_class();
      return ERR::CreateObject;
   }

   auto error = VirtualVolume("assets",
      VAS::OPEN_DIR,  &open_dir,
      VAS::SCAN_DIR,  &scan_dir,
      VAS::CLOSE_DIR, &close_dir,
      VAS::TEST_PATH, &test_path,
      VAS::GET_INFO,  &get_info,
      0);
   glAssetVolume = error IS ERR::Okay;
   if (not glAssetVolume) free_asset_class();
   return error;
}
