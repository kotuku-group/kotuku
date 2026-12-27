/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

*********************************************************************************************************************/

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <kotuku/startup.h>
#include <kotuku/modules/filesystem.h>
#include <kotuku/modules/processes.h>

using namespace kt;

CSTRING ProgName = "UnixDescriptors";

//********************************************************************************************************************

static int descriptor_count()
{
   auto dir = opendir("/proc/self/fd");
   if (not dir) dir = opendir("/dev/fd");
   if (not dir) return -1;

   int count = 0;
   while (auto entry = readdir(dir)) {
      if (entry->d_name[0] != '.') count++;
   }
   closedir(dir);
   return count;
}

//********************************************************************************************************************
// Redirect only this test process's stream so that reading stdin cannot block or consume caller input.

static bool standard_stream(int FD, CSTRING Path)
{
   int saved = dup(FD);
   if (saved IS -1) return false;
   auto restore = kt::Defer([&] {
      dup2(saved, FD);
      close(saved);
   });

   int device = open("/dev/null", (FD IS STDIN_FILENO) ? O_RDONLY : O_WRONLY);
   if (device IS -1) return false;
   int result = dup2(device, FD);
   close(device);
   if (result IS -1) return false;

   auto usable = [FD](int Handle) {
      char byte;
      if (FD IS STDIN_FILENO) return read(Handle, &byte, 1) IS 0;
      return write(Handle, "x", 1) IS 1;
   };

   int before = descriptor_count();
   if (before < 0) return false;
   for (int i = 0; i < 4; i++) {
      {
         objFile::create file = { fl::Path(Path) };
         int64_t handle;
         if (not file.ok() or (file->getHandle(handle) != ERR::Okay) or (handle <= STDERR_FILENO)) return false;
         if ((fcntl(int(handle), F_GETFD) != FD_CLOEXEC) or (not usable(int(handle)))) return false;
      }
      if (not usable(FD)) return false;

      // Direct Init dispatch leaves Path mutable. Repeating it must leave only one owned handle to release.
      objFile::create file;
      if (not file.ok() or (file->setPath(Path) != ERR::Okay)) return false;
      if (Action(AC::Init, *file, nullptr) != ERR::Okay) return false;
      if (Action(AC::Init, *file, nullptr) != ERR::Okay) return false;
      if ((file->setPath("string:replacement") != ERR::Okay) or (not usable(FD))) return false;
      if (descriptor_count() != before) return false;
   }

   close(FD);
   objFile::create missing = { fl::Path(Path) };
   return missing.error IS ERR::SystemCall;
}

//********************************************************************************************************************

static void capture_output(objTask *, std::span<std::byte> Data, APTR Meta)
{
   ((std::string *)Meta)->append((const char *)Data.data(), Data.size());
}

static bool quiet_tasks(bool Output, bool Errors)
{
   int before = descriptor_count();
   if (before < 0) return false;
   for (int i = 0; i < 3; i++) {
      std::string output, errors;
      objTask::create task;
      if (not task.ok() or (task->setLocation("/bin/sh") != ERR::Okay)) return false;
      task->setFlags(TSF::WAIT|TSF::QUIET);
      task->setTimeout(5);
      task->setParameters({ "-c", "printf out; printf err >&2" });
      if (Output and (task->setOutputCallback(C_FUNCTION(capture_output, &output)) != ERR::Okay)) return false;
      if (Errors and (task->setErrorCallback(C_FUNCTION(capture_output, &errors)) != ERR::Okay)) return false;
      if ((task->init() != ERR::Okay) or (task->activate() != ERR::Okay)) return false;

      int code;
      if ((task->getReturnCode(code) != ERR::Okay) or code) return false;
      if ((output != (Output ? "out" : "")) or (errors != (Errors ? "err" : ""))) return false;
   }
   return descriptor_count() IS before;
}

//********************************************************************************************************************

int main(int Argc, CSTRING *Argv)
{
   if (auto msg = init_kotuku(Argc, Argv)) {
      printf("%s\n", msg);
      return 1;
   }

   int failures = 0;
   CSTRING paths[] = { "std:in", "std:out", "std:err" };
   for (int fd = 0; fd < 3; fd++) {
      if (not standard_stream(fd, paths[fd])) {
         printf("Descriptor ownership failed for %s.\n", paths[fd]);
         failures++;
      }
   }

   for (bool output : { false, true }) {
      for (bool errors : { false, true }) {
         if (not quiet_tasks(output, errors)) {
            printf("Quiet task failed with output callback %d and error callback %d.\n", output, errors);
            failures++;
         }
      }
   }

   close_kotuku();
   return failures;
}
