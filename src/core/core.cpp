/*********************************************************************************************************************

-MODULE-
Core: The core library provides system calls and controls for the Kotuku system.

The Kotuku Core is a system library that provides a universal API that works on multiple platforms.  It follows an
object oriented design with granular resource tracking to minimise resource usage and memory leaks.

The portability of the core has been safe-guarded by keeping the functions as generalised as possible.  When writing
code for a target platform it will be possible for the application to be completely sandboxed if the host's system
calls are avoided.

This documentation is intended for technical reference and is not suitable as an introductory guide to the framework.

-END-

*********************************************************************************************************************/

#define PRV_CORE
#define PRV_CORE_MODULE

#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>

#ifdef _MSC_VER
#else
 #include <unistd.h>
#endif

#include <forward_list>
#include <sstream>

#ifdef __APPLE__
 #include <limits.h>
 #include <mach-o/dyld.h>
#endif

#ifdef __unix__
 #ifndef __USE_GNU
  #define __USE_GNU
 #endif
 #include <dlfcn.h>
 #include <sys/ipc.h>
 #include <sys/stat.h>

 #ifndef __ANDROID__ // The following are not available for Android
  #include <sys/sem.h>
  #include <sys/msg.h>
  #include <sys/shm.h>
  #include <execinfo.h> // backtrace() is unavailable (unreliable) on Android/ARM
 #endif

 #include <pthread.h>

 #include <sys/time.h>
 #include <sys/wait.h>
 #include <string.h>
 #include <signal.h>
 #include <time.h>
 #include <fcntl.h>
 #include <sys/mman.h>
 #include <sys/utsname.h>
 #include <sys/socket.h>
 #include <sys/un.h>
 #include <sys/resource.h>

#endif // __unix__

#ifdef __ANDROID__
#include <linux/ashmem.h>
#include <android/log.h>
#endif

#include "defs.h"
#include <kotuku/modules/core.h>

static FILE *log_output(void)
{
   return glLogFile ? glLogFile : stderr;
}

#ifndef NDEBUG // KMSG() prints straight to stderr without going through the log.
#define KMSG(...) //fprintf(stderr, __VA_ARGS__)
#else
#define KMSG(...)
#endif

#define KERR(...) fprintf(log_output(), __VA_ARGS__)

#ifdef __unix__
enum class SignalState { IDLE, TERMINATION_REQUESTED, FATAL };
static_assert(std::atomic<SignalState>::is_always_lock_free);
static std::atomic<SignalState> glSignalState = SignalState::IDLE;

[[maybe_unused]] static void CrashHandler(int, siginfo_t *, APTR);
[[maybe_unused]] static void NullHandler(int, siginfo_t *Info, APTR) ;
[[maybe_unused]] static void child_handler(int, siginfo_t *Info, APTR) ;
[[maybe_unused]] static void DiagnosisHandler(int, siginfo_t *Info, APTR) ;
static void termination_handler(int, siginfo_t *, APTR);
static void process_signal_pipe(HOSTHANDLE, APTR);
#elif _WIN32
[[maybe_unused]] static int CrashHandler(int Code, APTR Address, int Continuable, int *Info);
[[maybe_unused]] static void BreakHandler(void);
#endif

extern ERR add_archive_class(void);
extern ERR add_compressed_stream_class(void);
extern ERR add_compression_class(void);
extern ERR add_script_class(void);
extern ERR add_task_class(void);
extern ERR add_thread_class(void);
extern ERR add_module_class(void);
extern ERR add_config_class(void);
extern ERR add_time_class(void);
#ifdef __ANDROID__
extern ERR add_asset_class(void);
#endif
extern ERR add_file_class(void);
extern ERR add_storage_class(void);
extern ERR add_object_class(void);

int InitCore(void);
__export void CloseCore(void);
__export ERR OpenCore(OpenInfo *, struct CoreBase **);
static ERR init_volumes(const std::forward_list<std::string> &);
static ERR set_log_file(CSTRING);

#ifdef _WIN32
#define DLLCALL // __declspec(dllimport)
#define WINAPI  __stdcall
#define HKEY_LOCAL_MACHINE 0x80000002
#define KEY_READ 0x20019
DLLCALL int WINAPI RegOpenKeyExA(int,STRING,int,int,APTR *);
DLLCALL int WINAPI RegQueryValueExA(APTR,STRING,int *,int *,int8_t *,int *);
DLLCALL void WINAPI CloseHandle(APTR);
#endif

static std::string glHomeFolderName;

#include "static_modules.cpp"

//********************************************************************************************************************

[[maybe_unused]] static void print_class_list(void)
{
   std::ostringstream out;
   for (auto & [ cid, v ] : glClassDB) {
      out << v.Name << " ";
   }
   kt::Log("Class List").msg("Total: %d, %s", (int)glClassDB.size(), out.str().c_str());
}

//********************************************************************************************************************

static ERR set_log_file(CSTRING Path)
{
   if ((!Path) or (!Path[0])) {
      fprintf(stderr, "No path specified for --log-file.\n");
      return ERR::Args;
   }

   FILE *file = fopen(Path, "w");
   if (!file) {
      fprintf(stderr, "Failed to open log file '%s': %s\n", Path, strerror(errno));
      return ERR::OpenFile;
   }

   if (glLogFile) fclose(glLogFile);
   glLogFile = file;
   return ERR::Okay;
}

//********************************************************************************************************************
// The _init symbol is used by dlopen() to initialise libraries.

#ifdef __unix__
/*
void _init(void)
{
   //InitCore();
}
*/
#endif

//********************************************************************************************************************

ERR OpenCore(OpenInfo *Info, struct CoreBase **JumpTable)
{
   #ifdef __unix__
      #ifndef __ANDROID__
         bool hold_priority;
      #endif
   #endif
   int i;

   if (!Info) return ERR::NullArgs;
   glOpenInfo     = *Info;
   tlMainThread   = true;
   glMainThreadID = THREADID(GetThreadID());
   glCodeIndex    = 0; // Reset the code index so that CloseCore() will work.
   glAsyncActionsClosed = false;

   if (glProcessID) fprintf(log_output(), "Core module has already been initialised (OpenCore() called more than once.)\n");

#ifdef __unix__
   // Record the 'original' user id and group id, which we need to know in case the binary has been run with the suid
   // bit set.  E.g. If I am user 500 and the program is run as suid, then the ID's are:
   //
   //  EUID: 0 (root);  UID: 500 (user)

   glEUID = geteuid();
   glEGID = getegid();
   glUID  = getuid();
   glGID  = getgid();

   // Reset the file anti-mask for new files.  This is important in case the file system needs to set permission flags
   // for the 'group' and 'other' security flags.

   umask(0);
#endif

#if !defined(__ANDROID__) && defined(__unix__)
   hold_priority = false;

   // If the executable has suid-root rights, we can use direct video access.  The first thing that we're going to
   // do here is actually drop this level of access so that we do not put system security at risk.  This is also
   // important for ensuring any created files have the user's original login and group id.  Privileges can be regained
   // later if needed for the video setup.
   //
   // Any code that needs to regain admin access can use the following code segment:
   //
   //    if (!SetResource(RES::PRIVILEGED_USER, TRUE)) {
   //       ...admin access...
   //       SetResource(RES::PRIVILEGED_USER, FALSE);
   //    }

   seteuid(glUID);  // Ensure that the rest of our code is run under the real user name instead of admin
   setegid(glGID);  // Ensure that we run under the user's default group (important for file creation)
#elif _WIN32
   int id = 0;
   if (glEnableCrashHandler) {
      #ifndef NDEBUG
         winInitialise(&id, nullptr); // Don't set a break handler, this will allow GDB intercept CTRL-C.
      #else
         winInitialise(&id, (APTR)&BreakHandler);
      #endif
   }
   else winInitialise(&id, nullptr);
#endif

   // Randomise the internal random variables

   auto now = std::chrono::steady_clock::now();
   auto duration = now.time_since_epoch();
   srand(std::chrono::duration_cast<std::chrono::microseconds>(duration).count());

   // Get the ID of the current process

   #ifdef __unix__
      glProcessID = getpid();
   #elif _WIN32
      glProcessID = winGetCurrentProcessId();
      glProcessHandle = winGetCurrentProcess();
   #else
      #error Require code to obtain the process ID.
   #endif

   if ((Info->Flags & OPF::ROOT_PATH) != OPF::NIL) SetResourcePath(RP::ROOT_PATH, Info->RootPath.c_str());
   if ((Info->Flags & OPF::MODULE_PATH) != OPF::NIL) SetResourcePath(RP::MODULE_PATH, Info->ModulePath.c_str());
   if ((Info->Flags & OPF::SYSTEM_PATH) != OPF::NIL) SetResourcePath(RP::SYSTEM_PATH, Info->SystemPath.c_str());

   if (glRootPath.empty())   {
      #ifdef _WIN32
         char buffer[128];
         if (winGetExeDirectory(sizeof(buffer), buffer)) glRootPath = buffer;
         else if (winGetCurrentDirectory(sizeof(buffer), buffer)) glRootPath = buffer;
         else {
            fprintf(log_output(), "Failed to determine root folder.\n");
            return ERR::SystemCall;
         }
         if (glRootPath.back() != '\\') glRootPath += '\\';
      #else
         // Get the folder of the running process.
         #ifdef __APPLE__
            char buffer[PATH_MAX];
            uint32_t buffer_size = sizeof(buffer);

            if (_NSGetExecutablePath(buffer, &buffer_size) IS 0) {
               glRootPath.assign(buffer);
            }
            else {
               std::string dyn_buffer(buffer_size, '\0');
               if (_NSGetExecutablePath(dyn_buffer.data(), &buffer_size) IS 0) {
                  glRootPath.assign(dyn_buffer.data());
               }
            }
         #else
            char buffer[128];
            char procfile[50];
            snprintf(procfile, sizeof(procfile), "/proc/%d/exe", getpid());

            if (auto len = readlink(procfile, buffer, sizeof(buffer)-1); len > 0) glRootPath.assign(buffer, len);
         #endif

         if (!glRootPath.empty()) {
            // Strip process name
            auto i = glRootPath.find_last_of("/");
            if (i != std::string::npos) glRootPath.resize(i+1);

            // If the binary is in a 'bin' folder then the root is considered to be the parent folder.
            if (glRootPath.ends_with("bin/")) glRootPath.resize(glRootPath.size()-4);
         }
      #endif
   }

   if (glSystemPath.empty()) {
      // When no system path is specified then treat the install as 'run-anywhere' so that "kotuku:" == "system:"
      glSystemPath = glRootPath;
   }

   // Debug processing

   if ((Info->Flags & OPF::DETAIL) != OPF::NIL)      glLogLevel = (int16_t)Info->Detail;
   if ((Info->Flags & OPF::MAX_DEPTH) != OPF::NIL)   glMaxDepth = (int16_t)Info->MaxDepth;

   // Android sets an important JNI pointer on initialisation.

   if (((Info->Flags & OPF::OPTIONS) != OPF::NIL) and (Info->Options)) {
      for (int i=0; int(Info->Options[i].Tag) != TAGEND; i++) {
         switch (Info->Options[i].Tag) {
            case TOI::ANDROID_ENV: {
               glJNIEnv = Info->Options[i].Value.Pointer;
               break;
            }
            default:
               break;
         }
      }
   }

   // Check if the privileged flag has been set, which means "don't drop administration privileges if my binary is known to be suid".

#if defined(__unix__) && !defined(__ANDROID__)
   if (((Info->Flags & OPF::PRIVILEGED) != OPF::NIL) and (geteuid() != getuid())) {
      glPrivileged = true;
   }
#endif

   std::forward_list<std::string> volumes;

   bool auto_console = true;
   kt::vector<std::string> newargs;
   if ((Info->Flags & OPF::ARGS) != OPF::NIL) {
      for (i=1; i < Info->ArgCount; i++) {
         auto arg = Info->Args[i];
         if ((arg[0] != '-') or (arg[1] != '-')) { newargs.push_back(arg); continue; }
         arg += 2; // Skip '--' as this prepends all Core arguments

         if (startswith("gfx-driver=", arg)) {
            glDisplayDriver.assign(arg+11);
         }
         else if ((iequals(arg, "set-volume")) and (i+1 < Info->ArgCount)) { // --set-volume assets=my:location/
            volumes.emplace_front(Info->Args[++i]);
         }
         else if (iequals(arg, "log-file")) {
            if (i+1 >= Info->ArgCount) {
               fprintf(stderr, "No path specified for --log-file.\n");
               return ERR::Args;
            }

            if (auto error = set_log_file(Info->Args[++i]); error != ERR::Okay) return error;
            if (glLogLevel < 5) glLogLevel = 5;
         }
         else if (startswith("log-file=", arg)) {
            if (auto error = set_log_file(arg + 9); error != ERR::Okay) return error;
            if (glLogLevel < 5) glLogLevel = 5;
         }
         else if (iequals(arg, "no-crash-handler")) glEnableCrashHandler = false;
         else if (iequals(arg, "no-console"))  auto_console = false; // Disables the automatic console window on Win32
         else if (iequals(arg, "sync"))        glSync = true;
         else if (iequals(arg, "log-threads")) glLogThreads = true;
         else if (iequals(arg, "log-none"))    glLogLevel = 0;
         else if (iequals(arg, "log-error"))   glLogLevel = 1;
         else if (iequals(arg, "log-warn"))    glLogLevel = 2;
         else if (iequals(arg, "log-warning")) glLogLevel = 2;
         else if (iequals(arg, "log-info"))    glLogLevel = 4; // Levels 3/4 are for applications (no internal detail)
         else if (iequals(arg, "log-api"))     glLogLevel = 5; // Default level for API messages
         else if (iequals(arg, "log-xapi"))    glLogLevel = 6; // Extended API messages (detail() level).
         else if (iequals(arg, "log-debug"))   glLogLevel = 8; // Messages in debug builds only
         else if (iequals(arg, "log-trace"))   glLogLevel = 9; // Extremely detailed messages in debug builds
         else if (iequals(arg, "log-all"))     glLogLevel = 9; // 9 is the absolute maximum
         else if (iequals(arg, "time"))        glTimeLog = PreciseTime();
         #if defined(__unix__) && !defined(__ANDROID__)
         else if (iequals(arg, "holdpriority")) hold_priority = true;
         #endif
         else if (startswith("home=", arg)) glHomeFolderName.assign(arg + 5);
         else newargs.push_back(Info->Args[i]);
      }

      if (glLogLevel > 2) {
         std::ostringstream cmdline;
         for (int i=0; i < Info->ArgCount; i++) {
            if (i > 0) cmdline << ' ';
            cmdline << Info->Args[i];
         }
         KMSG("Parameters: %s\n", cmdline.str().c_str());
      }
   }

#if defined(__unix__) && !defined(__ANDROID__)
   // Setting stdout to non-blocking can prevent dead-locks at the cost of dropping excess output.  It is only
   // necessary if the terminal has the means to lock a resource that is in use by the running program.

   //if (!glSync) {
   //   glStdErrFlags = fcntl(STDERR_FILENO, F_GETFL);
   //   if (!fcntl(STDERR_FILENO, F_SETFL, glStdErrFlags|O_NONBLOCK)) glStdErrFlags |= O_NONBLOCK;
   //}

   // Ensure that the process priority starts out at zero

   if (!hold_priority) {
      int p = getpriority(PRIO_PROCESS, 0);
      if (p) nice(-p);
   }
#endif

#ifdef __unix__
   struct sigaction sig;
   clearmem(&sig, sizeof(sig));
   sigemptyset(&sig.sa_mask);

   if (pipe(glChildSignalFD) IS -1) {
      KERR("Failed to create child process signal pipe: %s\n", strerror(errno));
      return ERR::SystemCall;
   }

   fcntl(glChildSignalFD[0], F_SETFL, fcntl(glChildSignalFD[0], F_GETFL) | O_NONBLOCK);
   fcntl(glChildSignalFD[1], F_SETFL, fcntl(glChildSignalFD[1], F_GETFL) | O_NONBLOCK);
   fcntl(glChildSignalFD[0], F_SETFD, FD_CLOEXEC);
   fcntl(glChildSignalFD[1], F_SETFD, FD_CLOEXEC);

   sig.sa_flags = SA_SIGINFO;
   if (glEnableCrashHandler) {
      glSignalState.store(SignalState::IDLE);
      sig.sa_sigaction = termination_handler;
      sigaction(SIGHUP,  &sig, 0);  // Hang up detected on controlling terminal
      sigaction(SIGQUIT, &sig, 0);  // Quit from keyboard
      sigaction(SIGTERM, &sig, 0);  // Termination signal

      // Subscribe to the following signals for active crash management.
      sig.sa_sigaction = CrashHandler;
      sigaction(SIGINT,  &sig, 0);  // Interrupt from keyboard
      sigaction(SIGSEGV, &sig, 0);  // Illegal read/write of a memory location
      sigaction(SIGFPE,  &sig, 0);  // Floating point exception
      sigaction(SIGILL,  &sig, 0);  // Illegal instruction

      sig.sa_sigaction = DiagnosisHandler;
      sigaction(SIGUSR1, &sig, 0);      // Print a status report for user signal #1
   }

   sig.sa_sigaction = NullHandler;
   sigaction(SIGALRM, &sig, 0);       // Do nothing when alarms are signalled

   //signal(SIGIO,   NullHandler);     // SIGIO is handled by the filesystem module
   signal(SIGPIPE, SIG_IGN);           // Broken pipe: Write to pipe with no readers
   signal(SIGABRT, SIG_IGN);           // Signal originating from abort()
   signal(SIGXFSZ, SIG_IGN);           // Do not signal if writing a large file (e.g. > 2GB)

   //sig.sa_flags |= SA_NOCLDWAIT;
   sig.sa_sigaction = child_handler;
   sigaction(SIGCHLD, &sig, 0);      // This handler is important for responding to dead child tasks immediately (the default for SIGCHILD is ignore)
   sig.sa_flags &= ~SA_NOCLDWAIT;

   // Remove file size limits so that we can R/W files bigger than 2GB

   struct rlimit rlp;
   rlp.rlim_cur = RLIM_INFINITY;
   rlp.rlim_max = RLIM_INFINITY;
   setrlimit(RLIMIT_FSIZE, &rlp);
#endif

   kt::Log log("Core");

   AdjustLogLevel(1); // Temporarily limit log output when opening the Core because it's not that interesting

#ifdef _WIN32
   glConsoleType = activate_console((glLogLevel > 0) and (auto_console));

   // An exception handler deals with crashes unless the program is being debugged.

   if (!winIsDebuggerPresent()) {
      winSetUnhandledExceptionFilter(&CrashHandler);
   }
   else log.msg("A debugger is active.");
#else
   struct stat stdout_info;
   struct stat stderr_info;
   const bool stdout_valid = (fstat(STDOUT_FILENO, &stdout_info) != -1);
   const bool stderr_valid = (fstat(STDERR_FILENO, &stderr_info) != -1);

   if ((stdout_valid and isatty(STDOUT_FILENO)) or (stderr_valid and isatty(STDERR_FILENO))) {
      glConsoleType = CONTYPE::TERMINAL;
   }
   else if (stdout_valid or stderr_valid) glConsoleType = CONTYPE::HANDLE;
   else glConsoleType = CONTYPE::NONE;
#endif

   // Sockets are used on Unix systems to tell our processes when new messages are available for them to read.

   #ifdef __unix__
      void (*wake_routine)(HOSTHANDLE, APTR) = nullptr;
      if ((glSocket = socket(PF_UNIX, SOCK_DGRAM, 0)) != -1) {
         fcntl(glSocket, F_SETFL, O_NONBLOCK);

         socklen_t socklen;
         struct sockaddr_un *sockpath = get_socket_path(glProcessID, &socklen);

         #ifdef __APPLE__
            unlink(sockpath->sun_path);
         #endif

         if (bind(glSocket, (struct sockaddr *)sockpath, socklen) IS -1) {
            KERR("bind() failed on '%s' [%d]: %s\n", sockpath->sun_path, errno, strerror(errno));
            if (errno IS EADDRINUSE) {
               int reuse;

               // If you open-close-open the Core, the socket needs to be bound to an existing bind address.

               KMSG("Attempting to re-use an earlier bind().\n");
               if (setsockopt(glSocket, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) IS -1) {
                  close(glChildSignalFD[0]);
                  close(glChildSignalFD[1]);
                  glChildSignalFD[0] = -1;
                  glChildSignalFD[1] = -1;
                  return ERR::SystemCall;
               }
            }
            else {
               close(glChildSignalFD[0]);
               close(glChildSignalFD[1]);
               glChildSignalFD[0] = -1;
               glChildSignalFD[1] = -1;
               return ERR::SystemCall;
            }
         }
      }
      else {
         #ifdef __linux__
            const auto socket_error = errno;
            if ((socket_error IS EPERM) or (socket_error IS EACCES) or (socket_error IS EAFNOSUPPORT)) {
               glSocket = open_wake_event();
               if (glSocket != -1) wake_routine = &drain_wake_event;
            }
         #endif

         if (glSocket IS -1) {
            KERR("Failed to create a message wake descriptor: %s\n", strerror(errno));
            close(glChildSignalFD[0]);
            close(glChildSignalFD[1]);
            glChildSignalFD[0] = -1;
            glChildSignalFD[1] = -1;
            return ERR::SystemCall;
         }
      }

      RegisterFD(glSocket, RFD::READ, wake_routine, nullptr);
      RegisterFD(glChildSignalFD[0], RFD::READ, &process_signal_pipe, nullptr);
   #endif

   log.msg("Process: %d, Sync: %s, Root: %s, Console Type: %d", glProcessID, (glSync) ? "Y" : "N", glRootPath.c_str(), int(glConsoleType));
#ifdef __unix__
   log.msg("UID: %d (%d), EUID: %d (%d); GID: %d (%d), EGID: %d (%d)", getuid(), glUID, geteuid(), glEUID, getgid(), glGID, getegid(), glEGID);
#endif

   init_metaclass();

   if (add_object_class() != ERR::Okay)  { CloseCore(); return ERR::AddClass; }
   if (add_task_class() != ERR::Okay)    { CloseCore(); return ERR::AddClass; }
   if (add_thread_class() != ERR::Okay)  { CloseCore(); return ERR::AddClass; }
   if (add_module_class() != ERR::Okay)  { CloseCore(); return ERR::AddClass; }
   if (add_time_class() != ERR::Okay)    { CloseCore(); return ERR::AddClass; }
   if (add_config_class() != ERR::Okay)  { CloseCore(); return ERR::AddClass; }
   if (add_storage_class() != ERR::Okay) { CloseCore(); return ERR::AddClass; }
   if (add_file_class() != ERR::Okay)    { CloseCore(); return ERR::AddClass; }
   if (add_script_class() != ERR::Okay)  { CloseCore(); return ERR::AddClass; }
   if (add_archive_class() != ERR::Okay) { CloseCore(); return ERR::AddClass; }
   if (add_compressed_stream_class() != ERR::Okay) { CloseCore(); return ERR::AddClass; }
   if (add_compression_class() != ERR::Okay) { CloseCore(); return ERR::AddClass; }
   #ifdef __ANDROID__
   if (add_asset_class() != ERR::Okay) { CloseCore(); return ERR::AddClass; }
   #endif

   if (!(glCurrentTask = extTask::create::untracked())) {
      CloseCore();
      return ERR::CreateObject;
   }

   if (init_volumes(volumes) != ERR::Okay) {
      KERR("Failed to initialise the filesystem.");
      CloseCore();
      return ERR::File;
   }

   fs_initialised = true;

#ifndef KOTUKU_STATIC
   if ((Info->Flags & OPF::SCAN_MODULES) IS OPF::NIL) {

      if (auto file = objFile::create { fl::Path(glClassBinPath), fl::Flags(FL::READ) }; file.ok()) {
         int64_t filesize;
         file->getSize(filesize);

         int hdr = 0;
         if ((file->read(std::span((int8_t *)&hdr, sizeof(hdr))) IS ERR::Okay) and (hdr IS CLASSDB_HEADER)) {
            ERR error = ERR::Okay;
            while (file->Position < filesize) {
               if (filesize - file->Position < extClassRecord::MIN_SIZE) {
                  error = ERR::Read;
                  break;
               }
               extClassRecord item;
               if ((error = item.read(*file)) != ERR::Okay) break;

               if (glClassDB.contains(item.ClassID)) {
                  log.warning("Invalid class dictionary file, %s is registered twice.", item.Name.c_str());
                  error = ERR::AlreadyDefined;
                  break;
               }
               glClassDB[item.ClassID] = item;
            }

            if (error != ERR::Okay) glScanClasses = true;
         }
         else {
            // File is probably from an old version and requires recalculation.
            glScanClasses = true;
         }
      }
      else glScanClasses = true; // If no file, a database rebuild is required.
   }
#endif

   if (!newargs.empty()) glCurrentTask->setParameters(newargs);

   // In Windows, set the PATH environment variable so that DLL's installed under modules:lib can be found.

#ifdef _WIN32
   {
      std::string libpath;
      if (!ResolvePath("modules:lib", RSF::NO_FILE_CHECK, &libpath)) {
         winSetDllDirectory(libpath.c_str());
      }
      else log.trace("Failed to resolve modules:lib");
   }
#endif

#ifndef KOTUKU_STATIC
   // Generate the Core table for our new task
   LocalCoreBase = (struct CoreBase *)build_jump_table(glFunctions);
#else
   LocalCoreBase = nullptr;

   register_static_modules();

   // Initialise all the modules because we don't retain a class database in static builds.
   // Note that the order of initialisation is variable because glStaticModules is a map.
   // This can lead to rare bugs in custom builds where modules have dependencies on each other.

   {
      kt::Log log("Core");
      log.branch("Initialising %d static modules.", int(std::ssize(glStaticModules)));
      for (auto & [ name, hdr ] : glStaticModules) {
         objModule::create mod = { kt::FieldValue(strhash("name"), std::string_view(name)) };
      }
   }
#endif

   // Broadcast the creation of the new task

   evTaskCreated task_created = { EVID_SYSTEM_TASK_CREATED, glCurrentTask->UID };
   BroadcastEvent(&task_created, sizeof(task_created));

#ifndef KOTUKU_STATIC
   if ((Info->Flags & OPF::SCAN_MODULES) != OPF::NIL) {
      log.msg("Class scanning has been enforced by user request.");
      glScanClasses = true;
   }

   if (glScanClasses) scan_classes();
#endif

   #ifndef NDEBUG
      print_class_list();
   #endif

   AdjustLogLevel(-1);

   log.msg("PROGRAM OPENED");

   glSystemState = 0; // Indicates that initialisation is complete.

   *JumpTable = LocalCoreBase;
   return ERR::Okay;
}

//********************************************************************************************************************

static const CSTRING signals[] = {
   "00: UNKNOWN",
   "01: SIGHUP",
   "02: SIGINT",
   "03: Quit from keyboard",
   "04: SIGILL",
   "05: SIGTRAP",
   "06: SIGABRT",
   "07: SIGBUS",
   "08: SIGFPE",
   "09: Kill Signal",
   "10: SIGUSR1",
   "11: Invalid memory access",
   "13: SIGPIPE",
   "14: Alarm",
   "15: SIGTERM",
   "16: User Signal #1",
   "17: User Signal #2",
   "18: SIGCHLD",
   "19: SIGCONT",
   "20: SIGSTOP",
   "21: SIGTSTP",
   "22: SIGTTOU",
   "23: SIGSTOP",
   "24: SIGTSTP",
   "25: SIGCONT",
   "26: SIGTTIN",
   "27: SIGTTOU",
	"28: SIGURG",
	"29: SIGXCPU",
	"30: SIGXFSZ",
	"31: SIGVTALRM",
	"32: SIGPROF",
	"33: SIGWINCH",
	"34: SIGIO",
	"35: SIGPOLL",
	"36: SIGPWR",
	"37: SIGSYS"
};

#ifdef __ANDROID__
void print_diagnosis(int Signal)
{
   LOGE("Application diagnosis, signal %d.", Signal);

   const auto &ctx = tlContext.back();

   if (glCodeIndex != CP_PRINT_CONTEXT) {
      if (Signal) {
         if ((Signal > 0) and (Signal < std::ssize(signals))) {
            LOGE("  Signal ID:      %s", signals[Signal]);
         }
         else LOGE("  Signal ID:      %d", Signal);
      }
      glCodeIndex = CP_PRINT_CONTEXT;

      if ((tlContext.size() > 1) and ctx.obj) {
         auto class_id = ctx.obj->classID();
         auto class_name = (class_id != CLASSID::NIL) ? ResolveClassID(class_id) : "None";
         LOGE("  Object Context: #%d / %p [Class: %s / $%.8x]", ctx.obj->UID, ctx.obj, class_name, uint32_t(class_id));
      }

      glPageFault = 0;
   }

   // Print the last action to be executed at the time of the crash.  If this code fails, it indicates a corrupt action table.

   if (glCodeIndex != CP_PRINT_ACTION) {
      glCodeIndex = CP_PRINT_ACTION;
      if (ctx.action > AC::NIL) {
         if (ctx.field) {
            LOGE("  Last Action:    Set.%s", ctx.field->Name);
         }
         else LOGE("  Last Action:    %s", ActionTable[int(ctx.action)].Name);
      }
      else if (ctx.action < AC::NIL) {
         LOGE("  Last Method:    %d", int(ctx.action));
      }
   }
   else LOGE("  The action table is corrupt.");
}

#else

void print_diagnosis(int Signal)
{
   FILE *fd;
#ifndef _WIN32
   char filename[64];
#endif

   //if (glLogLevel <= 1) return;

   fd = log_output();
   fprintf(fd, "Diagnostic Information:\n\n");

   // Print details of the object context at the time of the crash.  If this code fails, it indicates that the object context is corrupt.

   if (glCodeIndex != CP_PRINT_CONTEXT) {
      #ifdef __unix__
         fprintf(fd, "  Page Fault:     %p\n", glPageFault);
      #endif
      fprintf(fd, "  Task ID:        %d\n", glCurrentTask->UID);
      fprintf(fd, "  Process ID:     %d\n", glCurrentTask->ProcessID);
      if (Signal) {
         if ((Signal > 0) and (Signal < std::ssize(signals))) {
            fprintf(fd, "  Signal ID:      %s\n", signals[Signal]);
         }
         else fprintf(fd, "  Signal ID:      %d\n", Signal);
      }
      glCodeIndex = CP_PRINT_CONTEXT;

      if (tlContext.back().obj) {
         CLASSID class_id = CLASSID::NIL;
         CSTRING class_name;
         if (tlContext.size() != 1) {
            if ((class_id = tlContext.back().obj->classID()) != CLASSID::NIL) class_name = ResolveClassID(class_id);
            else class_name = "None";
         }
         else class_name = "None";

         fprintf(fd, "  Object Context: #%d / %p [Class: %s / $%.8x]\n", tlContext.back().obj->UID, tlContext.back().obj, class_name, uint32_t(class_id));
      }

      glPageFault = 0;
   }

   // Print the last action to be executed at the time of the crash.  If this code fails, it indicates a corrupt action table.

   if (glCodeIndex != CP_PRINT_ACTION) {
      glCodeIndex = CP_PRINT_ACTION;
      if (tlContext.back().action > AC::NIL) {
         if (tlContext.back().field) fprintf(fd, "  Last Action:    Set.%s\n", tlContext.back().field->Name);
         else fprintf(fd, "  Last Action:    %s\n", ActionTable[int(tlContext.back().action)].Name);
      }
      else if (tlContext.back().action < AC::NIL) fprintf(fd, "  Last Method:    %d\n", int(tlContext.back().action));
   }
   else fprintf(fd, "  The action table is corrupt.\n");

   fprintf(fd, "\n");

   // Backtrace it
#if defined(__unix__) && !defined(__ANDROID__)
   void *trace[16];
   char **messages = (char **)nullptr;
   int i, trace_size = 0;

   trace_size = backtrace(trace, std::ssize(trace));
   // overwrite sigaction with caller's address
   //trace[1] = pnt;

   messages = backtrace_symbols(trace, trace_size);
   // skip first stack frame (points here)
   fprintf(fd, "Execution path:\n");
   for (i=1; i < trace_size; ++i) fprintf(fd, " %s\n", messages[i]);
#endif

#ifndef _WIN32
   // If the output was to a file, now print that file to stderr

   if ((not (fd IS stderr)) and (not (fd IS glLogFile))) {
      char buffer[4096];

      rewind(fd);
      if (auto len = fread(buffer, 1, sizeof(buffer)-1, fd); len > 0) {
         buffer[len] = 0;
         auto out = log_output();
         fflush(nullptr);
         if (out IS stderr) fsync(STDERR_FILENO);
         fprintf(out, "%s", buffer);

         // Copy process status to the output file

         #ifdef __linux__
            snprintf(filename, sizeof(filename), "/proc/%d/status", glCurrentTask->ProcessID);
            if (auto pf = fopen(filename, "r")) {
               if ((len = fread(buffer, 1, sizeof(buffer)-1, pf)) > 0) {
                  buffer[len] = 0;
                  fprintf(fd, "\n%s\n", buffer);
               }
               fclose(pf);
            }
         #endif
      }
      fclose(fd);
   }
#endif
}
#endif

//********************************************************************************************************************

#ifdef __unix__
static void DiagnosisHandler(int SignalNumber, siginfo_t *Info, APTR Context)
{
   if (glLogLevel < 2) return;
   print_diagnosis(0);
   fflush(nullptr);
}
#endif

//********************************************************************************************************************

#ifdef __unix__
static void CrashHandler(int SignalNumber, siginfo_t *Info, APTR Context)
{
   kt::Log log("Core");

   if (glCrashStatus > 1) {
      if ((glCodeIndex) and (glCodeIndex IS glLastCodeIndex)) {
         fprintf(log_output(), "Unable to recover - exiting immediately.\n");
         exit(255);
      }

      glLastCodeIndex = glCodeIndex;
   }

   if (!glCodeIndex) glCodeIndex = CP_START;

   // Analyse the type of signal that has occurred and respond appropriately

   if ((glCrashStatus IS 0) and (glSignalState.exchange(SignalState::FATAL) IS SignalState::IDLE)) {
      if (glLogLevel >= 5) {
         log.msg("Process terminated.\n");
      }
      else if ((SignalNumber > 0) and (SignalNumber < std::ssize(signals))) {
         fprintf(log_output(), "\nProcess terminated, signal %s.\n\n", signals[SignalNumber]);
      }
      else fprintf(log_output(), "\nProcess terminated, signal %d.\n\n", SignalNumber);

      if ((SignalNumber IS SIGILL) or (SignalNumber IS SIGFPE) or
          (SignalNumber IS SIGSEGV) or (SignalNumber IS SIGBUS)) {
         glPageFault = Info->si_addr;
      }
      else glPageFault = 0;
   }
   else {
      fprintf(log_output(), "Secondary crash or hangup request at code index %d (last %d).\n", glCodeIndex, glLastCodeIndex);
      kill(getpid(), SIGKILL);
      exit(255);
   }

   glCrashStatus = 2;

   print_diagnosis(SignalNumber);

   CloseCore();
   exit(255);
}
#endif

//********************************************************************************************************************

#ifdef __unix__
static void NullHandler(int SignalNumber, siginfo_t *Info, APTR Context)
{
   //printf("Alarm signalled (sig %d).\n", SignalNumber);
}
#endif

//********************************************************************************************************************

#ifdef __unix__
static void wake_signal_pipe(void)
{
   const auto fd = glChildSignalFD[1];
   if (fd IS -1) return;

   const auto saved_errno = errno;
   const uint8_t signal_byte = 1;
   while ((write(fd, &signal_byte, sizeof(signal_byte)) IS -1) and (errno IS EINTR));
   errno = saved_errno;
}

static void child_handler(int, siginfo_t *, APTR)
{
   wake_signal_pipe();
}

static void termination_handler(int, siginfo_t *, APTR)
{
   // Retain the request even if the pipe is full and already readable.
   auto expected = SignalState::IDLE;
   if (glSignalState.compare_exchange_strong(expected, SignalState::TERMINATION_REQUESTED)) wake_signal_pipe();
   else kill(getpid(), SIGKILL);
}

static void process_signal_pipe(HOSTHANDLE FD, APTR)
{
   uint8_t buffer[64];
   while (read(FD, buffer, sizeof(buffer)) > 0);

   if ((glCrashStatus IS 0) and (glSignalState.load() IS SignalState::TERMINATION_REQUESTED)) {
      kt::Log("Core").msg("Termination request - SIGQUIT / SIGHUP / SIGTERM.");
      glCrashStatus = 1;
      SendMessage(MSGID::QUIT, MSF::NIL, {});
   }

   reap_child_processes(false);
}
#endif

//********************************************************************************************************************
// 2014-01-01: The crash handler is having major problems on Windows, it seems to be killed early on in the cleanup
// process and never in the same place.  Log output doesn't flush properly either.

#ifdef _WIN32

#include "microsoft/windefs.h"

const CSTRING ExceptionTable[EXP_END] = {
   "Unknown exception type",
   "Access violation",
   "Breakpoint encountered",
   "Misaligned data access",
   "Invalid numeric calculation",
   "Division by zero",
   "Illegal instruction execution",
   "Stack overflow"
};

static int CrashHandler(int Code, APTR Address, int Continuable, int *Info)
{
   kt::Log log("Core");

   //winDeathBringer(0);  // Win7 doesn't like us calling SendMessage() during our handler?

   if (!glProcessID) return 1;

   if (glCrashStatus > 1) {
      if ((glCodeIndex) and (glCodeIndex IS glLastCodeIndex)) {
         fprintf(log_output(), "Unable to recover - exiting immediately.\n");
         fflush(nullptr);
         return 1;
      }
      glLastCodeIndex = glCodeIndex;
   }

   if (Code < EXP_END) {
      if (glCrashStatus IS 0) {
         if (glLogLevel >= 5) {
            log.warning("CRASH!"); // Using LogF is helpful because branched output can indicate where the crash occurred.
         }
         else fprintf(log_output(), "\n\nCRASH!");

         fprintf(log_output(), "\n%s (%s), at address: %p\n", ExceptionTable[Code], (Continuable) ? "Continuable" : "Fatal", Address);
         if ((Code IS EXP_ACCESS_VIOLATION) and (Info)) {
            CSTRING type;
            if (Info[0] IS 1) type = "write";
            else if (Info[0] IS 0) type = "read";
            else if (Info[0] IS 8) type = "execution";
            else type = "access";
            fprintf(log_output(), "Attempted %s on address %p\n", type, ((void **)(Info+1))[0]);
         }
         fprintf(log_output(), "\n");
      }
      else {
         fprintf(log_output(), "Recovering from secondary crash (%s) at code index %d.\n", ExceptionTable[Code], glCodeIndex);
         return 1;
      }
   }
   else fprintf(log_output(), "\n\nCRASH!  Exception code of %d is unrecognised.\n\n", Code);

   glCrashStatus = 2;

   print_diagnosis(0);
   fflush(nullptr);

   CloseCore();
   return 2; // Force immediate termination of the process
}
#endif

//********************************************************************************************************************

extern "C" ERR convert_errno(int Error, ERR Default)
{
   switch (Error) {
      case 0:       return ERR::Okay;
      case ENAMETOOLONG: return ERR::BufferOverflow;
      case EACCES:  return ERR::NoPermission;
      case EPERM:   return ERR::NoPermission;
      case EBUSY:   return ERR::Locked;
      case EROFS:   return ERR::ReadOnly;
      case EMFILE:  return ERR::ArrayFull;
      case ENFILE:  return ERR::ArrayFull;
      case ENOENT:  return ERR::FileNotFound;
      case ENOMEM:  return ERR::AllocMemory;
      case ENOTDIR: return ERR::FileNotFound;
      case EEXIST:  return ERR::FileExists;
      case ENOSPC:  return ERR::OutOfSpace;
      case EFAULT:  return ERR::IllegalAddress;
      case EIO:     return ERR::InputOutput;
      #ifdef ELOOP
      case ELOOP:   return ERR::Loop;
      #endif
      default:      return Default;
   }
}

//********************************************************************************************************************

#ifdef _WIN32
static void BreakHandler(void)
{
   kt::Log log("Core");

   //winDeathBringer(0);  // Win7 doesn't like us calling SendMessage() during our handler?

   if (glLogLevel >= 5) {
      log.warning("USER BREAK"); // Using log is helpful for branched output to indicate where the crash occurred
   }
   else fprintf(log_output(), "\nUSER BREAK");

   glCrashStatus = 1;

   print_diagnosis(0);
   fflush(nullptr);

   CloseCore();
}
#endif

//********************************************************************************************************************

#ifdef _WIN32
static void win32_enum_folders(CSTRING Volume, CSTRING Label, CSTRING Path, CSTRING Icon, int8_t Hidden)
{
   SetVolume(Volume, Path, Icon, Label, "", VOLUME::REPLACE | (Hidden ? VOLUME::HIDDEN : VOLUME::NIL));
}
#endif

//********************************************************************************************************************

#ifndef _WIN32
static std::string host_temp_path(void)
{
   static constexpr CSTRING env_vars[] = { "TMPDIR", "TEMP", "TMP" };

   for (auto env_var : env_vars) {
      if (auto path = getenv(env_var); path and path[0]) {
         std::string result(path);
         if (result.back() != '/') result.push_back('/');
         return result;
      }
   }

   return "/tmp/";
}
#endif

//********************************************************************************************************************

static ERR init_volumes(const std::forward_list<std::string> &Volumes)
{
   kt::Log log("Core");

   log.branch("Initialising filesystem volumes.");

   {
      std::lock_guard<std::mutex> lock(glmVirtual);
      glVirtual[0] = glFSDefault;
   }

   log.trace("Attempting to create SystemVolumes object.");

   // Add system volumes that require run-time determination.  For the avoidance of doubt, on Unix systems the
   // default settings for a fixed installation are:
   //
   // OPF::ROOT_PATH   : kotuku : glRootPath   = /usr/local
   // OPF::MODULE_PATH : modules : glModulePath = %ROOT%/lib/kotuku
   // OPF::SYSTEM_PATH : system  : glSystemPath = %ROOT%/share/kotuku

   #if defined(_WIN32)
      SetVolume("kotuku", glRootPath, "programs/filemanager", "", "", VOLUME::REPLACE|VOLUME::HIDDEN|VOLUME::SYSTEM);
      SetVolume("system", glRootPath, "misc/brick", "", "", VOLUME::REPLACE|VOLUME::HIDDEN|VOLUME::SYSTEM);

      #ifndef KOTUKU_STATIC
      if (!glModulePath.empty()) {
         SetVolume("modules", glModulePath, "misc/brick", "", "", VOLUME::REPLACE|VOLUME::HIDDEN|VOLUME::SYSTEM);
      }
      else SetVolume("modules", "system:lib/", "misc/brick", "", "", VOLUME::REPLACE|VOLUME::HIDDEN|VOLUME::SYSTEM);
      #endif
   #elif defined(__unix__) or defined(__APPLE__)
      SetVolume("kotuku", glRootPath, "programs/filemanager", "", "", VOLUME::REPLACE|VOLUME::HIDDEN|VOLUME::SYSTEM);
      SetVolume("system", glSystemPath, "misc/brick", "", "", VOLUME::REPLACE|VOLUME::SYSTEM);

      #ifndef KOTUKU_STATIC
      if (!glModulePath.empty()) {
         SetVolume("modules", glModulePath, "misc/brick", "", "", VOLUME::REPLACE|VOLUME::HIDDEN|VOLUME::SYSTEM);
      }
      else {
         std::string path = glRootPath + "lib/kotuku/";
         SetVolume("modules", path, "misc/brick", "", "", VOLUME::REPLACE|VOLUME::HIDDEN|VOLUME::SYSTEM);
      }
      #endif

      #ifdef __linux__
         SetVolume("drive1", "/", "devices/storage", "Linux", "fixed", VOLUME::REPLACE|VOLUME::SYSTEM);
      #elif defined(__APPLE__)
         SetVolume("drive1", "/", "devices/storage", "Mac", "fixed", VOLUME::REPLACE|VOLUME::SYSTEM);
      #endif

      SetVolume("etc", "/etc", "tools/cog", "", "", VOLUME::REPLACE|VOLUME::SYSTEM);
      SetVolume("usr", "/usr", "", "", "", VOLUME::REPLACE|VOLUME::SYSTEM);

      auto temp_path = host_temp_path();
      SetVolume("HostTemp:", temp_path, "items/trash", "Temp", "", VOLUME::REPLACE|VOLUME::HIDDEN);
   #endif

   // Configure some standard volumes.

   #ifdef __ANDROID__
      SetVolume("assets", "EXT:FileAssets", "", "", "", VOLUME::REPLACE|VOLUME::HIDDEN|VOLUME::SYSTEM);
      SetVolume("config", "localcache:config/|assets:config/", "tools/cog", "", "", VOLUME::HIDDEN|VOLUME::SYSTEM);
      SetVolume("HostTemp:", "temp:", "items/trash", "Temp", "", VOLUME::REPLACE|VOLUME::HIDDEN);
   #else
      SetVolume("config", "system:config/", "tools/cog", "", "", VOLUME::HIDDEN|VOLUME::SYSTEM);
      if (!AnalysePath("kotuku:bin/", nullptr)) { // Bin is the location of the tiri and kotuku binaries
         SetVolume("bin", "kotuku:bin/", "", "", "", VOLUME::HIDDEN|VOLUME::SYSTEM);
      }
      else SetVolume("bin", "kotuku:", "", "", "", VOLUME::HIDDEN|VOLUME::SYSTEM);
   #endif

   SetVolume("temp", "user:temp/", "items/trash", "", "", VOLUME::HIDDEN|VOLUME::SYSTEM);
   SetVolume("fonts", "system:config/fonts/", "items/font", "", "", VOLUME::HIDDEN|VOLUME::SYSTEM);
   SetVolume("packages", "system:packages/", "filetypes/source", "", "", VOLUME::HIDDEN|VOLUME::SYSTEM);
   SetVolume("styles", "system:config/styles/", "tools/image_gallery", "", "", VOLUME::HIDDEN);

   // Some platforms need to have special volumes added - these are provided in the OpenInfo structure passed to
   // the Core.

   if (((glOpenInfo.Flags & OPF::OPTIONS) != OPF::NIL) and (glOpenInfo.Options)) {
      for (int i=0; int(glOpenInfo.Options[i].Tag) != TAGEND; i++) {
         switch (glOpenInfo.Options[i].Tag) {
            case TOI::LOCAL_CACHE: {
               SetVolume("localcache", glOpenInfo.Options[i].Value.String, "", "", "", VOLUME::REPLACE|VOLUME::HIDDEN|VOLUME::SYSTEM);
               break;
            }
            case TOI::LOCAL_STORAGE: {
               SetVolume("localstorage", glOpenInfo.Options[i].Value.String, "", "", "", VOLUME::REPLACE|VOLUME::HIDDEN|VOLUME::SYSTEM);
               break;
            }
            default:
               break;
         }
      }
   }

   // The client can specify glHomeFolderName on the command-line if desired.

   if (glHomeFolderName.empty()) glHomeFolderName.assign("kotuku");

   std::string buffer("config:users/default/");

   #ifdef __unix__
      if (auto homedir = getenv("HOME"); homedir and homedir[0] and (std::string_view("/") != homedir)) {
         buffer = homedir;
         if (buffer.back() IS '/') buffer.pop_back();

         SetVolume("home", buffer, "users/user", "", "", VOLUME::REPLACE);

         buffer += "/." + glHomeFolderName + "/";
      }
      else if (auto logname = getenv("LOGNAME"); logname and (logname[0])) {
         buffer = std::string("config:users/") + logname + "/";
      }
   #elif _WIN32
      // Attempt to get the path of the user's personal folder.  If the Windows system doesn't have this
      // facility, attempt to retrieve the login name and store the user files in the system folder.

      char user_folder[256];
      if (winGetUserFolder(user_folder, sizeof(user_folder))) {
         buffer = user_folder + glHomeFolderName + "\\";
      }
      else if (winGetUserName(user_folder, sizeof(user_folder)) and (user_folder[0])) {
         buffer.append(user_folder);
         buffer += "/";
      }
   #endif

   // Copy the default configuration files to the user: folder.  This also has the effect of creating the user
   // folder if it does not already exist.

   if (buffer != "config:users/default/") {
      LOC location_type = LOC::NIL;
      if ((AnalysePath(buffer, &location_type) != ERR::Okay) or (location_type != LOC::DIRECTORY)) {
         buffer.pop_back();
         SetDefaultPermissions(-1, -1, PERMIT::READ|PERMIT::WRITE);
            CopyFile("config:users/default/", buffer, nullptr);
         SetDefaultPermissions(-1, -1, PERMIT::NIL);
         buffer += '/';
      }

      buffer += "|config:users/default/";
   }

   SetVolume("user", buffer, "users/user", "", "", VOLUME::REPLACE|VOLUME::SYSTEM);

   // Make sure that certain default directories exist

   CreateFolder("user:config/", PERMIT::READ|PERMIT::EXEC|PERMIT::WRITE);
   CreateFolder("user:temp/", PERMIT::READ|PERMIT::EXEC|PERMIT::WRITE);

   if (AnalysePath("temp:", nullptr) != ERR::Okay) {
      SetVolume("temp", "user:temp/", "items/trash", "", "", VOLUME::REPLACE|VOLUME::HIDDEN|VOLUME::SYSTEM);
   }

   if (AnalysePath("clipboard:", nullptr) != ERR::Okay) {
      SetVolume("clipboard", "temp:clipboard/", "items/clipboard", "", "", VOLUME::REPLACE|VOLUME::HIDDEN|VOLUME::SYSTEM);
   }

#ifdef _WIN32
   {
      char buffer[256];
      if (auto len = winGetLogicalDriveStrings(buffer, sizeof(buffer)); len > 0) {
         char portable[] = "port1";
         char cd[]  = "cd1";
         char hd[]  = "X";
         char net[] = "net1";
         char usb[] = "usb1";

         for (int i=0; i < len; i++) {
            std::string label, filesystem;
            label = buffer[i];
            int type;
            winGetVolumeInformation(buffer+i, label, filesystem, type);

            if (buffer[i+2] IS '\\') buffer[i+2] = '/';

            switch(type) {
               case DRIVETYPE_USB:
                  SetVolume(usb, buffer+i, "devices/usb_drive", label, "usb", VOLUME::NIL);
                  usb[sizeof(usb)-2]++;
                  break;
               case DRIVETYPE_REMOVABLE: // Unspecific removable media, possibly USB or some form of disk or tape.
                  SetVolume(portable, buffer+i, "devices/storage", label, "portable", VOLUME::NIL);
                  portable[sizeof(portable)-2]++;
                  break;
               case DRIVETYPE_CDROM:
                  SetVolume(cd, buffer+i, "devices/compactdisc", label, "cd", VOLUME::NIL);
                  cd[sizeof(cd)-2]++;
                  break;
               case DRIVETYPE_FIXED:
                  hd[0] = buffer[i];
                  SetVolume(hd, buffer+i, "devices/storage", label, "fixed", VOLUME::NIL);
                  break;
               case DRIVETYPE_NETWORK:
                  SetVolume(net, buffer+i, "devices/network", label, "network", VOLUME::NIL);
                  net[sizeof(net)-2]++;
                  break;
               default:
                  log.traceWarning("Drive %s identified as unsupported type %d.", buffer+i, type);
            }

            while (buffer[i]) i++;
         }
      }

      winEnumSpecialFolders(&win32_enum_folders);
   }
#endif

#if defined(__linux__) && !defined(__ANDROID__)

   // /proc/mounts contains a list of all mounted file systems, one for each line.
   //
   // Format:  devicename mountpoint fstype access 0 0
   // Example: /dev/hda1  /winnt     ntfs   ro     0 0
   //
   // We extract all lines with /dev/hd** and convert those into drives.

   char mount[80], drivename[] = "driveXXX", devpath[40];
   int file;

   log.msg("Scanning /proc/mounts for hard disks");

   int driveno = 2; // Drive 1 is already assigned to root, so start from #2
   if ((file = open("/proc/mounts", O_RDONLY)) != -1) {
      int size = lseek(file, 0, SEEK_END);
      lseek(file, 0, SEEK_SET);
      if (size < 1) size = 8192;

      std::string buffer(size, '\0');
      if ((size = read(file, buffer.data(), size)) > 0) {
         buffer.resize(size);

         std::string_view str = buffer;
         while (!str.empty()) {
            if (str.starts_with("/dev/hd")) {
               // Extract mount point

               int i = 0;
               while ((!str.empty()) and (str.front() > 0x20)) {
                  if (i < std::ssize(devpath)-1) devpath[i++] = str.front();
                  str.remove_prefix(1);
               }
               devpath[i] = 0;

               while ((!str.empty()) and (str.front() <= 0x20)) str.remove_prefix(1);
               for (i=0; (!str.empty()) and (str.front() > 0x20) and (i < std::ssize(mount)-1); i++) {
                  mount[i] = str.front();
                  str.remove_prefix(1);
               }
               mount[i] = 0;

               if ((mount[0] IS '/') and (!mount[1]));
               else {
                  strcopy(std::to_string(driveno++), drivename+5, 3);
                  SetVolume(drivename, mount, "devices/storage", "", "fixed", VOLUME::NIL);
               }
            }

            // Next line
            while ((!str.empty()) and (str.front() != '\n')) str.remove_prefix(1);
            while ((!str.empty()) and (str.front() <= 0x20)) str.remove_prefix(1);
         }
      }

      close(file);
   }
   else log.warning(ERR::File);

   const CSTRING cdroms[] = {
      "/mnt/cdrom", "/mnt/cdrom0", "/mnt/cdrom1", "/mnt/cdrom2", "/mnt/cdrom3", "/mnt/cdrom4", "/mnt/cdrom5", "/mnt/cdrom6", // RedHat
      "/cdrom", "/cdrom0", "/cdrom1", "/cdrom2", "/cdrom3" // Debian
   };
   char cdname[] = "cd1";

   for (int i=0; i < std::ssize(cdroms); i++) {
      if (!access(cdroms[i], F_OK)) {
         SetVolume(cdname, cdroms[i], "devices/compactdisc", "", "cd", VOLUME::NIL);
         cdname[2] = cdname[2] + 1;
      }
   }
#endif

   // Create the 'archive' volume (non-essential)

   create_archive_volume();

   // Custom volumes and overrides specified from the command-line

   for (const auto &vol : Volumes) {
      if (auto v = vol.find('='); v != std::string::npos) {
         std::string name(vol, 0, v);
         std::string path(vol, v + 1, vol.size() - (v + 1));

         auto flags = VOLUME::HIDDEN;
         if (auto lock = std::shared_lock{glmVolumes, 1s}) {
            if (glVolumes.contains(name)) flags = VOLUME::NIL;
         }

         SetVolume(name, path, "", "", "", VOLUME::PRIORITY|flags);
      }
   }

#ifndef KOTUKU_STATIC
   // Change glModulePath to an absolute path to optimise the loading of modules.
   std::string mpath;
   if (!ResolvePath("modules:", RSF::NO_FILE_CHECK, &mpath)) {
      glModulePath.assign(mpath);
   }
#endif

   return ERR::Okay;
}

#include "core_close.cpp"
