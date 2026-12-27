/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

*********************************************************************************************************************/

#ifdef __unix__
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "../defs.h"

//********************************************************************************************************************

static bool delete_folder_without_args()
{
   auto path = "temp:delete_folder_" + std::to_string(PreciseTime()) + "/";
   if (CreateFolder(path, PERMIT::NIL) != ERR::Okay) return false;

   objFile::create folder = { fl::Path(path), fl::Flags(FL::FOLDER) };
   if (folder.ok() and (Action(fl::Delete::id, *folder, nullptr) IS ERR::Okay) and
       (AnalysePath(path, nullptr) IS ERR::FileNotFound)) return true;

   DeleteFile(path, nullptr);
   return false;
}

//********************************************************************************************************************
// Use direct dispatch so a wrapper cannot mask a stale transfer count on error.

static bool empty_loop_transfers()
{
   objFile::create file = { fl::Flags(FL::BUFFER|FL::LOOP) };
   if (not file.ok() or (file->seekStart(7) != ERR::Okay)) return false;

   int8_t data[] = { 42 };
   struct acRead read = { data, -1 };
   if ((Action(AC::Read, *file, &read) != ERR::InvalidState) or (read.Result != 0) or
       (file->Position != 7) or (data[0] != 42)) return false;

   struct acWrite write = { data, -1 };
   return (Action(AC::Write, *file, &write) IS ERR::InvalidState) and (write.Result IS 0) and
      (file->Position IS 7) and (file->Size IS 0);
}

//********************************************************************************************************************

#ifdef __unix__
// Without search permission the children of a folder can be enumerated but not queried.  Every name must be returned.

static bool scan_inaccessible_children()
{
   auto path = "temp:scan_folder_" + std::to_string(PreciseTime()) + "/";
   if (CreateFolder(path + "child/", PERMIT::NIL) != ERR::Okay) return false;
   auto cleanup = kt::Defer([&] { DeleteFile(path, nullptr); });

   for (auto name : { "a", "b", "c" }) {
      objFile::create file = { fl::Path(path + name), fl::Flags(FL::NEW|FL::WRITE) };
      if (not file.ok()) return false;
   }

   std::string resolved;
   if (ResolvePath(path, RSF::NIL, &resolved) != ERR::Okay) return false;
   DirInfo *dir;
   if (OpenDir(path, RDF::FILE|RDF::FOLDER|RDF::DATE|RDF::PERMISSIONS, &dir) != ERR::Okay) return false;
   auto close_dir = kt::Defer([&] { FreeResource(dir); });

   if (ScanDir(dir) != ERR::Okay or (not dir->Info->Modified.Year)) return false;
   bool first_file = (dir->Info->Flags & RDF::FILE) != RDF::NIL;
   int files = first_file, folders = not first_file;

   if (chmod(resolved.c_str(), S_IRUSR|S_IWUSR)) return false;
   auto restore = kt::Defer([&] { chmod(resolved.c_str(), S_IRWXU); });
   bool metadata_unavailable = access(resolved.c_str(), X_OK) IS -1;

   ERR error;
   while ((error = ScanDir(dir)) IS ERR::Okay) {
      if (metadata_unavailable and (dir->Info->Created.Year or dir->Info->Modified.Year or dir->Info->Timestamp)) {
         return false;
      }
      if ((dir->Info->Flags & RDF::FOLDER) != RDF::NIL) folders++;
      else if ((dir->Info->Flags & RDF::FILE) != RDF::NIL) files++;
   }
   return (error IS ERR::EndOfSequence) and (files IS 3) and (folders IS 1);
}
#endif

//********************************************************************************************************************

void file_unit_tests(int &Passed, int &Total)
{
   #ifdef __unix__
   Total++;
   if (scan_inaccessible_children()) Passed++;
   else kt::Log("File").warning("Inaccessible children were omitted from a folder scan.");
   #endif

   Total++;
   if (delete_folder_without_args()) Passed++;
   else kt::Log("File").warning("Deleting a folder without an argument block failed.");

   Total++;
   if (empty_loop_transfers()) Passed++;
   else kt::Log("File").warning("An empty loop buffer did not reject reads and writes with zero bytes transferred.");
}
