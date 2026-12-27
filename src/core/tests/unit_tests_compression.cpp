/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

*********************************************************************************************************************/

// Included by class_compression.cpp so only the test archive's private File receives the failing actions.

#ifdef __unix__
#include <unistd.h>
#endif

static bool compression_io_check(std::string_view Root, AC ActionID, int Call, bool Short, bool Large,
   bool Replace = false)
{
   auto folder = std::string(Root) + "input/";
   auto source = folder + "data";
   {
      objFile::create file = { fl::Path(source), fl::Flags(FL::NEW|FL::WRITE) };
      std::vector<int8_t> data(Large ? SIZE_COMPRESSION_BUFFER * 8 : 32, 42);
      if (not file.ok() or (acWrite(*file, data) != ERR::Okay)) return false;
   }

   kt::Create<extCompression> archive = {
      fl::Path(std::string(Root) + "output.zip"), fl::Flags(CMF::NEW)
   };
   if (not archive.ok() or (archive->setCompressionLevel(0) != ERR::Okay)) return false;

   if (Replace and (archive->compressFile(folder, "") != ERR::Okay)) return false;

   auto output = archive->FileIO;
   extMetaClass proxy(nullptr, 0);
   proxy.Base = output->ExtClass;
   proxy.ClassName = proxy.Base->ClassName;
   proxy.Dictionary = proxy.Base->Dictionary;
   std::copy_n(proxy.Base->ActionTable, int(AC::END), proxy.ActionTable);

   struct Fault {
      int Remaining;
      bool ShortWrite;
   } fault { Call, Short };

   proxy.CreatorMeta = &fault;
   proxy.ActionTable[int(ActionID)].PerformAction = [](OBJECTPTR File, APTR Args) {
      auto fault = (Fault *)File->ExtClass->CreatorMeta;
      if (--fault->Remaining > 0) return ERR::NoAction; // Delegate preceding writes to File.
      if (fault->ShortWrite) {
         auto write = (struct acWrite *)Args;
         write->Result = int(write->Buffer.size()) - 1;
         return ERR::Okay;
      }
      return ERR::OutOfSpace;
   };

   auto prefix = ((ActionID IS AC::Write) and (Call IS 1)) ? "folder/" : "";
   output->ExtClass = &proxy;
   auto error = archive->compressFile(folder, prefix);
   output->ExtClass = proxy.Base;

   if (error != (Short ? ERR::Write : ERR::OutOfSpace)) {
      kt::Log("Compression").warning("Action %d, call %d returned %s.", int(ActionID), Call, GetErrorMsg(error));
      return false;
   }
   if (archive->Zip.active() or (archive->Files.size() != (Replace ? 1u : 0u))) return false;

   if (archive->compressFile(folder, "") != ERR::Okay) return false;
   return (archive->Files.size() IS 1) and (archive->Files.front().Name IS "data");
}

//********************************************************************************************************************

static bool compression_rewrite_check(std::string_view Root)
{
   auto folder = std::string(Root) + "archives/";
   auto path = folder + "rewrite.zip";
   auto input = std::string(Root) + "input/";
   if (CreateFolder(folder, PERMIT::NIL) != ERR::Okay) return false;

   auto write_input = [&](std::string_view Name, int8_t Byte) {
      objFile::create file = { fl::Path(input + std::string(Name)), fl::Flags(FL::NEW|FL::WRITE) };
      std::array<int8_t, 32> data;
      data.fill(Byte);
      return file.ok() and (acWrite(*file, data) IS ERR::Okay);
   };
   if (not write_input("first", 11) or (not write_input("second", 22))) return false;

   {
      kt::Create<extCompression> archive = { fl::Path(path), fl::Flags(CMF::NEW) };
      if (not archive.ok()) return false;
      if (archive->compressFile(input + "first", "") != ERR::Okay) return false;
      if (archive->compressFile(input + "second", "") != ERR::Okay) return false;
   }

#ifdef __unix__
   auto alias = std::string(Root) + "alias.zip";
   std::string folder_path, zip_path, alias_path;
   if ((ResolvePath(folder, RSF::NIL, &folder_path) != ERR::Okay) or
       (ResolvePath(path, RSF::NIL, &zip_path) != ERR::Okay) or
       (ResolvePath(alias, RSF::NO_FILE_CHECK, &alias_path) != ERR::Okay)) return false;
   if (link(zip_path.c_str(), alias_path.c_str()) IS -1) return false;
   if (chmod(folder_path.c_str(), S_IRUSR|S_IXUSR) IS -1) return false;
   auto restore_permissions = kt::Defer([&] { chmod(folder_path.c_str(), S_IRWXU); });
#endif

   auto has_payload = [](objCompression *Archive, std::string_view Name, int8_t Byte) {
      objFile::create buffer = { fl::Flags(FL::BUFFER) };
      if (not buffer.ok() or (Archive->decompressObject(Name, *buffer) != ERR::Okay)) return false;
      std::span<int8_t> data;
      if ((buffer->getBuffer(data) != ERR::Okay) or (data.size() != 32)) return false;
      return std::ranges::all_of(data, [Byte](int8_t Value) { return Value IS Byte; });
   };

   {
      kt::Create<extCompression> archive = { fl::Path(path) };
      if (not archive.ok()) return false;
      ZipRewrite rewrite;
      auto remove = [](const ZipFile &Entry) { return Entry.Name IS "first"; };
      if (rewrite.prepare(*archive, remove) != ERR::Okay) return false;

      extMetaClass proxy(nullptr, 0);
      proxy.Base = rewrite.Output->ExtClass;
      proxy.ClassName = proxy.Base->ClassName;
      proxy.Dictionary = proxy.Base->Dictionary;
      std::copy_n(proxy.Base->ActionTable, int(AC::END), proxy.ActionTable);
      proxy.ActionTable[int(AC::Flush)].PerformAction = [](OBJECTPTR, APTR) { return ERR::OutOfSpace; };
      rewrite.Output->ExtClass = &proxy;
      auto error = rewrite.publish(*archive);
      rewrite.Output->ExtClass = proxy.Base;
      if ((error != ERR::OutOfSpace) or (not has_payload(*archive, "first", 11)) or
          (not has_payload(*archive, "second", 22))) return false;
   }

   {
      objCompression::create archive = { fl::Path(path) };
      if (not archive.ok() or (not has_payload(*archive, "first", 11)) or
          (not has_payload(*archive, "second", 22)) or (not write_input("first", 33))) return false;
   }

   {
      kt::Create<extCompression> archive = { fl::Path(path) };
      if (not archive.ok()) return false;
      auto file = archive->FileIO;
      extMetaClass proxy(nullptr, 0);
      proxy.Base = file->ExtClass;
      proxy.ClassName = proxy.Base->ClassName;
      proxy.Dictionary = proxy.Base->Dictionary;
      std::copy_n(proxy.Base->ActionTable, int(AC::END), proxy.ActionTable);
      bool fail_flush = true;
      proxy.CreatorMeta = &fail_flush;
      proxy.ActionTable[int(AC::Flush)].PerformAction = [](OBJECTPTR File, APTR) {
         auto fault = (bool *)File->ExtClass->CreatorMeta;
         return std::exchange(*fault, false) ? ERR::OutOfSpace : ERR::NoAction;
      };
      file->ExtClass = &proxy;
      auto error = archive->compressFile(input + "first", "");
      file->ExtClass = proxy.Base;
      if ((error != ERR::OutOfSpace) or (not has_payload(*archive, "first", 11)) or
          (not has_payload(*archive, "second", 22))) return false;
   }

   {
      objCompression::create archive = { fl::Path(path) };
      if (not archive.ok() or (not has_payload(*archive, "first", 11)) or
          (not has_payload(*archive, "second", 22))) return false;
      if (archive->compressFile(input + "first", "") != ERR::Okay) return false;
   }

#ifdef __unix__
   auto check_path = alias;
#else
   auto check_path = path;
#endif
   {
      objCompression::create archive = { fl::Path(check_path) };
      if (not archive.ok() or (not has_payload(*archive, "first", 33)) or
          (not has_payload(*archive, "second", 22))) return false;
   }

   {
      objCompression::create archive = { fl::Path(path) };
      if (not archive.ok() or (archive->removeFile("first") != ERR::Okay)) return false;
   }

   objCompression::create archive = { fl::Path(check_path) };
   return archive.ok() and (archive->find("first", false, false, nullptr) IS ERR::Search) and
      has_payload(*archive, "second", 22);
}

//********************************************************************************************************************

void compression_unit_tests(int &Passed, int &Total)
{
   auto root = "temp:compress_io_" + std::to_string(PreciseTime()) + "/";
   Total++;
   if (CreateFolder(root + "input/", PERMIT::NIL) != ERR::Okay) return;
   auto cleanup = kt::Defer([&] { DeleteFile(root, nullptr); });

   // The small file writes a placeholder, final deflate output, local header and name, in that order.
   if (compression_io_check(root, AC::Write, 1, false, false) and
       compression_io_check(root, AC::Write, 1, true, false) and
       compression_io_check(root, AC::Write, 2, false, true) and
       compression_io_check(root, AC::Write, 2, true, true) and
       compression_io_check(root, AC::Write, 2, true, false) and
       compression_io_check(root, AC::Write, 2, false, false) and
       compression_io_check(root, AC::Write, 3, false, false) and
       compression_io_check(root, AC::Flush, 1, false, false) and
       compression_io_check(root, AC::Read, 2, false, false, true)) Passed++;
   else kt::Log("Compression").warning("An archive I/O error was lost or prevented retry.");

   Total++;
   if (compression_rewrite_check(root)) Passed++;
   else kt::Log("Compression").warning("An archive could not be read or retried after a failed rewrite.");
}
