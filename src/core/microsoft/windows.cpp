#define PRV_FILESYSTEM

#ifdef _MSC_VER
#pragma warning (disable : 4244 4311 4312 4267 4244 4068) // Disable annoying VC++ warnings
#endif

#define _WIN32_WINNT 0x0A00 // Required for FileRenameInfoEx and POSIX-style file replacement.
#define NO_STRICT // Turn off type management due to C++ mangling issues.
#define PSAPI_VERSION 1

#include <stdio.h>
#include <wtypes.h>
#include <memory.h>
#include <winnt.h>
#include <winbase.h>
#include <psapi.h>
#include <io.h>
#include <fcntl.h>
#include <stdlib.h>
#include <errno.h>
#include <locale.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <algorithm>
#ifndef NDEBUG
#include <crtdbg.h>
#endif
#ifdef _MSC_VER
 #include <io.h>
#else
 #include <unistd.h>
 #include <sys/time.h>
#endif
#include <winioctl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <aclapi.h>

#include <tchar.h>
#include <imagehlp.h>

#ifndef PLATFORM_CONFIG_H
#include <kotuku/config.h>
#endif

#include "windefs.h"
#include <kotuku/system/errors.h>
#include <kotuku/strings.hpp>

#define STD_TIMEOUT 1000

// Constants to replace magic numbers
constexpr long long PROCESS_MESSAGE_TIMEOUT_US = 100000;
constexpr int MAX_MODULE_PATH = 512;
constexpr int MAX_ERROR_MSG = 400;
constexpr int MAX_USERNAME = 256;
constexpr int MAX_ENV_VALUE = 512;

//#define MSG(...) printf(__VA_ARGS__)
#define MSG(...)

#include <string>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <cstring>
#include <vector>

static std::string win_wide_to_utf8(const wchar_t *Text);
static std::wstring win_utf8_to_wide(std::string_view Text);

#define WAITLOCK_EVENTS 1 // Use events instead of semaphores for waitlocks (recommended)

enum {
   STAGE_STARTUP=1,
   STAGE_ACTIVE,
   STAGE_SHUTDOWN
};

extern "C" int glProcessID;
extern "C" HANDLE glProcessHandle;
extern "C" int8_t glProgramStage;

static HANDLE glInstance = nullptr;
static HANDLE glMsgWindow = nullptr;
HANDLE glValidationSemaphore = nullptr;

// Thread safety for global variables
static CRITICAL_SECTION csGlobalAccess;
static bool csGlobalInitialized = false;

#ifndef _MSC_VER
WINBASEAPI VOID WINAPI InitializeConditionVariable(PCONDITION_VARIABLE ConditionVariable);
WINBASEAPI WINBOOL WINAPI SleepConditionVariableCS(PCONDITION_VARIABLE ConditionVariable, PCRITICAL_SECTION CriticalSection, DWORD dwMilliseconds);
WINBASEAPI WINBOOL WINAPI SleepConditionVariableSRW(PCONDITION_VARIABLE ConditionVariable, PSRWLOCK SRWLock, DWORD dwMilliseconds, uint32_t Flags);
WINBASEAPI VOID WINAPI WakeAllConditionVariable(PCONDITION_VARIABLE ConditionVariable);
WINBASEAPI VOID WINAPI WakeConditionVariable(PCONDITION_VARIABLE ConditionVariable);
#endif


extern "C" ERR plAllocPrivateSemaphore(HANDLE *Semaphore, int InitialValue);
extern "C" void plFreePrivateSemaphore(HANDLE *Semaphore);

static LRESULT CALLBACK window_procedure(HWND, UINT, WPARAM, LPARAM);

extern "C" int validate_process(int ProcessID);

typedef void * APTR;
typedef unsigned char uint8_t;

static UINT glDeadProcessMsg; // Read only.

#define LEN_OUTPUTBUFFER 1024

int ExceptionFilter(LPEXCEPTION_POINTERS Args);
static BOOL break_handler(DWORD CtrlType);

static int (*glCrashHandler)(int, APTR, int, APTR) = nullptr;
static void (*glBreakHandler)(void) = nullptr;

struct stdpipe {
   HANDLE Read;
   HANDLE Write;
   HANDLE Event;
   OVERLAPPED OvRead;
   OVERLAPPED OvWrite;
   char Buffer[1024];
};

struct winprocess {
   APTR Task;
   HANDLE Handle;       // The handle to the created process
   struct stdpipe PipeOut;
   struct stdpipe PipeIn;
   struct stdpipe PipeErr;
   OVERLAPPED OutOverlap;
   OVERLAPPED ErrOverlap;
   HANDLE StdErrEvent;
   HANDLE StdOutEvent;
   char OutBuffer[4];
   char ErrBuffer[4];
   DWORD OutTotalRead;
   DWORD ErrTotalRead;
};

#define MAX_HANDLES 20

static struct {
   int   OtherProcess;
   HANDLE OtherHandle;
   HANDLE LocalHandle;
} glHandleBank[MAX_HANDLES];

static int16_t glHandleCount = 0;
static CRITICAL_SECTION csHandleBank;
static CRITICAL_SECTION csJob;


//typedef unsigned char * STRING;
typedef long long int64_t;
typedef void * APTR;
//typedef void * OBJECTPTR;
typedef unsigned char uint8_t;


typedef struct DateTime {
   int16_t Year;
   int8_t Month;
   int8_t Day;
   int8_t Hour;
   int8_t Minute;
   int8_t Second;
   int8_t TimeZone;
} DateTime;

#define DRIVETYPE_REMOVABLE 1
#define DRIVETYPE_CDROM     2
#define DRIVETYPE_FIXED     3
#define DRIVETYPE_NETWORK   4
#define DRIVETYPE_USB       5

#define MFF_READ 0x00000001
#define MFF_MODIFY 0x00000002
#define MFF_CREATE 0x00000004
#define MFF_DELETE 0x00000008
#define MFF_MOVED 0x00000010
#define MFF_ATTRIB 0x00000020
#define MFF_OPENED 0x00000040
#define MFF_CLOSED 0x00000080
#define MFF_UNMOUNT 0x00000100
#define MFF_FOLDER 0x00000200
#define MFF_FILE 0x00000400
#define MFF_SELF 0x00000800
#define MFF_DEEP 0x00001000
#define MFF_RENAME (MFF_MOVED)
#define MFF_WRITE (MFF_MODIFY)
constexpr int WATCH_NOTIFY_SUBTREE = 0x40000000;

// Return codes available to the feedback routine

enum class FFR : int {
   NIL = 0,
   OKAY = 0,
   CONTINUE = 0,
   SKIP = 1,
   ABORT = 2,
};


#define PERMIT_READ 0x00000001
#define PERMIT_WRITE 0x00000002
#define PERMIT_EXEC 0x00000004
#define PERMIT_DELETE 0x00000008
#define PERMIT_GROUP_READ 0x00000010
#define PERMIT_GROUP_WRITE 0x00000020
#define PERMIT_GROUP_EXEC 0x00000040
#define PERMIT_GROUP_DELETE 0x00000080
#define PERMIT_OTHERS_READ 0x00000100
#define PERMIT_OTHERS_WRITE 0x00000200
#define PERMIT_OTHERS_EXEC 0x00000400
#define PERMIT_OTHERS_DELETE 0x00000800
#define PERMIT_HIDDEN 0x00001000
#define PERMIT_ARCHIVE 0x00002000
#define PERMIT_PASSWORD 0x00004000
#define PERMIT_USERID 0x00008000
#define PERMIT_GROUPID 0x00010000
#define PERMIT_INHERIT 0x00020000
#define PERMIT_OFFLINE 0x00040000
#define PERMIT_NETWORK 0x00080000
#define PERMIT_USER_READ (PERMIT_READ)
#define PERMIT_USER_WRITE (PERMIT_WRITE)
#define PERMIT_USER_EXEC (PERMIT_EXEC)
#define PERMIT_EVERYONE_READ (PERMIT_READ|PERMIT_GROUP_READ|PERMIT_OTHERS_READ)
#define PERMIT_EVERYONE_WRITE (PERMIT_WRITE|PERMIT_GROUP_WRITE|PERMIT_OTHERS_WRITE)
#define PERMIT_EVERYONE_EXEC (PERMIT_EXEC|PERMIT_GROUP_EXEC|PERMIT_OTHERS_EXEC)
#define PERMIT_EVERYONE_DELETE (PERMIT_DELETE|PERMIT_GROUP_DELETE|PERMIT_OTHERS_DELETE)
#define PERMIT_ALL_READ (PERMIT_EVERYONE_READ)
#define PERMIT_ALL_WRITE (PERMIT_EVERYONE_WRITE)
#define PERMIT_ALL_EXEC (PERMIT_EVERYONE_EXEC)
#define PERMIT_ALL_DELETE (PERMIT_EVERYONE_DELETE)
#define PERMIT_EVERYONE_ACCESS (PERMIT_EVERYONE_READ|PERMIT_EVERYONE_WRITE|PERMIT_EVERYONE_EXEC|PERMIT_EVERYONE_DELETE)
#define PERMIT_EVERYONE_READWRITE (PERMIT_EVERYONE_READ|PERMIT_EVERYONE_WRITE)
#define PERMIT_USER (PERMIT_READ|PERMIT_WRITE|PERMIT_EXEC|PERMIT_DELETE)
#define PERMIT_GROUP (PERMIT_GROUP_READ|PERMIT_GROUP_WRITE|PERMIT_GROUP_EXEC|PERMIT_GROUP_DELETE)
#define PERMIT_OTHERS (PERMIT_OTHERS_READ|PERMIT_OTHERS_WRITE|PERMIT_OTHERS_EXEC|PERMIT_OTHERS_DELETE)

constexpr int LOC_DIRECTORY = 1;
constexpr int LOC_FOLDER = 1;
constexpr int LOC_VOLUME = 2;
constexpr int LOC_FILE = 3;

struct FileFeedback {
   int64_t Size;          // Size of the file
   int64_t Position;      // Current seek position within the file if moving or copying
   STRING  Path;
   STRING  Dest;          // Destination file/path if moving or copying
   int     FeedbackID;    // Set to one of the FDB integers
   char    Reserved[32];  // Reserved in case of future expansion
};

extern "C" FFR CALL_FEEDBACK(struct FUNCTION *, struct FileFeedback *);
extern "C" ERR convert_errno(int Error, ERR Default);
extern "C" int winReadPipe(HANDLE FD, APTR Buffer, DWORD *Size);
extern std::string winFormatMessage(int Error = GetLastError());

//********************************************************************************************************************

extern std::string winFormatMessage(int Error)
{
   std::string Buffer(MAX_ERROR_MSG, '\0');

   auto i = FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM, 0, Error, 0, Buffer.data(), Buffer.size(), nullptr);
   while ((i > 0) and (Buffer[i-1] <= 0x20)) i--; // Windows puts whitespace at the end of error strings for some reason
   Buffer.resize(i);
   return Buffer;
}

static void printerror(void)
{
   LPVOID lpMsgBuf;
   FormatMessage(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
      GetLastError(), MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPTSTR)&lpMsgBuf, 0, nullptr);
   fprintf(stderr, "WinError: %s", (LPTSTR)lpMsgBuf);
   LocalFree(lpMsgBuf);
}

//********************************************************************************************************************
// Check if a handle refers to a console

static int8_t is_console(HANDLE h)
{
   if (FILE_TYPE_UNKNOWN IS GetFileType(h) and ERROR_INVALID_HANDLE IS GetLastError()) {
      auto console_handle = CreateFile("CONOUT$", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
      if (console_handle != INVALID_HANDLE_VALUE) {
         CloseHandle(console_handle);
         return true;
      }

      return false;
   }

   CONSOLE_FONT_INFO cfi;
   return GetCurrentConsoleFont(h, false, &cfi) != 0;
}

//********************************************************************************************************************
// If the program is launched from a console, attach to it.  Otherwise create a new console window and redirect output
// to it (e.g. if launched from a desktop icon).

enum class CONTYPE : int;

constexpr CONTYPE CONTYPE_NIL      = CONTYPE(0); // No console available
constexpr CONTYPE CONTYPE_TERMINAL = CONTYPE(1); // Launched from a terminal
constexpr CONTYPE CONTYPE_HANDLE   = CONTYPE(2); // Redirected to a file handle
constexpr CONTYPE CONTYPE_MANUAL   = CONTYPE(3); // Console created manually

extern "C" CONTYPE activate_console(int8_t AllowOpenConsole)
{
   static bool activated = false;
   static CONTYPE console_type = CONTYPE_NIL;

   if (not activated) {
      activated = true;
      HANDLE current_out = GetStdHandle(STD_OUTPUT_HANDLE);
      HANDLE current_err = GetStdHandle(STD_ERROR_HANDLE);
      const bool out_valid = (current_out) and (current_out != INVALID_HANDLE_VALUE);
      const bool err_valid = (current_err) and (current_err != INVALID_HANDLE_VALUE);
      const bool out_console = out_valid and is_console(current_out);
      const bool err_console = err_valid and is_console(current_err);
      const bool has_console = out_console or err_console;

      if ((out_valid and not out_console) or (err_valid and not err_console)) {
         if (has_console) {
            SetConsoleOutputCP(CP_UTF8);
            SetConsoleCP(CP_UTF8);
         }

         console_type = CONTYPE_HANDLE;
         return CONTYPE_HANDLE;
      }

      if (has_console) {
         // Already attached to a console; keep the inherited handles and update the code page below.
         console_type = CONTYPE_TERMINAL;
      }
      else {
         char value[8];
         if (GetEnvironmentVariable("TERM", value, sizeof(value)) or
             GetEnvironmentVariable("PROMPT", value, sizeof(value))) { // TERM defined by Cygwin, Mingw, PROMPT defined by cmd.exe

            auto stdout_fd = _fileno(stdout);
            auto stderr_fd = _fileno(stderr);

            if (((stdout_fd >= 0) and (not _isatty(stdout_fd))) or ((stderr_fd >= 0) and (not _isatty(stderr_fd))) or
                (out_valid and not out_console) or (err_valid and not err_console)) {
               return CONTYPE_NIL;
            }

            if (AttachConsole(ATTACH_PARENT_PROCESS)) {
               const HANDLE attached_out = GetStdHandle(STD_OUTPUT_HANDLE);
               const HANDLE attached_err = GetStdHandle(STD_ERROR_HANDLE);
               const bool attached_out_valid = (attached_out) and (attached_out != INVALID_HANDLE_VALUE);
               const bool attached_err_valid = (attached_err) and (attached_err != INVALID_HANDLE_VALUE);
               const bool attached_out_console = attached_out_valid and is_console(attached_out);
               const bool attached_err_console = attached_err_valid and is_console(attached_err);

               // Double-check if we're attached to the console with is_console() because the parent process may have
               // redirected the std* descriptors to a file for instance.  If we freopen() blindly then we otherwise
               // revert output back to the console.

               if (attached_out_console) freopen("CON", "w", stdout);
               if (attached_err_console) freopen("CON", "w", stderr);
               if (attached_out_console or attached_err_console) console_type = CONTYPE_TERMINAL;
               else return CONTYPE_NIL;
            }
            else return CONTYPE_NIL;
         }
         else if (AllowOpenConsole) { // Assume that executable was launched from desktop without a console
            AllocConsole(); // Create a console window
            freopen("CON", "w", stdout);  // Redirect stdout and stderr descriptors to the created console.
            freopen("CON", "w", stderr);
            console_type = CONTYPE_MANUAL;
         }
         else return CONTYPE_NIL;
      }

      // Set console mode to handle UTF-8 properly

      SetConsoleOutputCP(CP_UTF8);
      SetConsoleCP(CP_UTF8);

      // Set the console title to the program name
      char title[MAX_MODULE_PATH];
      ZeroMemory(title, sizeof(title));
      if (GetModuleFileName(nullptr, title, sizeof(title) - 1)) {
         title[sizeof(title) - 1] = 0; // Ensure null termination
         char *last_slash = strrchr(title, '\\');
         if (last_slash) {
            last_slash++; // Skip the slash
            // Remove file extension for cleaner title
            char *dot = strrchr(last_slash, '.');
            if (dot) *dot = 0;
         }
         else last_slash = title; // No path, use the whole string
         SetConsoleTitle(last_slash);
      }

      return console_type;
   }
   else return console_type;
}

//********************************************************************************************************************

#ifndef NDEBUG
static char glSymbolsLoaded = false;
static void windows_print_stacktrace(CONTEXT* context)
{
   if (not glSymbolsLoaded) return;

   STACKFRAME frame = { {0} };

   // setup initial stack frame (64-bit)
   frame.AddrPC.Offset    = context->Rip;
   frame.AddrStack.Offset = context->Rsp;
   frame.AddrFrame.Offset = context->Rbp;
   frame.AddrPC.Mode    = AddrModeFlat;
   frame.AddrStack.Mode = AddrModeFlat;
   frame.AddrFrame.Mode = AddrModeFlat;

   while (StackWalk(IMAGE_FILE_MACHINE_I386, GetCurrentProcess(), GetCurrentThread(), &frame, context, 0, SymFunctionTableAccess, SymGetModuleBase, 0)) {
      // Declare an image help symbol structure to hold symbol info and name up to 256 chars This struct is of variable length though so it must be declared as a raw byte buffer.

      static char symbolBuffer[sizeof(IMAGEHLP_SYMBOL) + 255];
      memset( symbolBuffer, 0, sizeof(IMAGEHLP_SYMBOL) + 255);

      IMAGEHLP_SYMBOL *symbol = (IMAGEHLP_SYMBOL *)symbolBuffer;
      symbol->SizeOfStruct  = sizeof(IMAGEHLP_SYMBOL) + 255;
      symbol->MaxNameLength = 254;

      DWORD64 displacement = 0;
      if (SymGetSymFromAddr(GetCurrentProcess(), frame.AddrPC.Offset, &displacement, symbol)) {
         fprintf(stderr, "0x%p %s\n", (APTR)frame.AddrPC.Offset, symbol->Name);

         IMAGEHLP_LINE line;
         line.SizeOfStruct = sizeof(line);
         line.LineNumber = 0;
         DWORD line_displacement = 0;
         if (SymGetLineFromAddr(GetCurrentProcess(), frame.AddrPC.Offset, &line_displacement, &line)) {
            fprintf(stderr, "Line: %s, %d\n", line.FileName, (int)line.LineNumber);
         }
         else {
            //fprintf(stderr, "SymGetLineFromAddr(): %s\n", winFormatMessage(GetLastError()).c_str());
         }
      }
      else {
         fprintf(stderr, "0x%p\n", (APTR)frame.AddrPC.Offset);
      }
   }

   SymCleanup(GetCurrentProcess());
}
#endif

//********************************************************************************************************************

static const char *glMsgClass = "RKLMessageClass";

using BREAK_HANDLER = void (*)();

extern "C" ERR winInitialise(unsigned int *PathHash, BREAK_HANDLER BreakHandler)
{
   MEMORY_BASIC_INFORMATION mbiInfo;
   char path[255];
   int len;

   #ifndef NDEBUG
      // This is only needed if the application crashes and a stack trace is printed.
      SymSetOptions(SymGetOptions() | SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS);
      if (SymInitialize(GetCurrentProcess(), 0, true)) glSymbolsLoaded = true;
      // These hooks prevent MSVC dialog boxes from appearing when an assert() is made.
      _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG );
      _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR );
   #endif

   // This turns off dialog boxes that Microsoft forces upon the user in certain situations (e.g. "No Disk in Drive"
   // when checking floppy drives).

   SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOOPENFILEERRORBOX); // SEM_NOGPFAULTERRORBOX

   // Calculate a unique hash from the Core's DLL path.  This hash can then be used for telling which Kōtuku
   // programs are using the same set of binaries.

   if (PathHash) {
      *PathHash = 0;

      SetLastError(ERROR_SUCCESS);
      if (VirtualQuery(LPCVOID(winInitialise), &mbiInfo, sizeof(mbiInfo))) {
         if ((len = GetModuleFileName((HINSTANCE)mbiInfo.AllocationBase, path, sizeof(path) - 1))) {
            path[sizeof(path) - 1] = 0;
            *PathHash = kt::strihash(path);
         }
      }
   }

   // These commands turn off buffering, which results in all output being flushed.  This will cause noticeable
   // slowdown when debugging if you enable it.
   //setbuf(stdout, nullptr);
   //setbuf(stderr, nullptr);

   // Setup a handler for intercepting CTRL-C, CTRL-BREAK and segfaults.  This function is limited to Windows 2000 Professional and above.

   if (BreakHandler) {
      glBreakHandler = BreakHandler;
      SetConsoleCtrlHandler((PHANDLER_ROUTINE)&break_handler, true);
   }

   InitializeCriticalSection(&csHandleBank);
   InitializeCriticalSection(&csJob);

   // Initialize global access critical section
   if (not csGlobalInitialized) {
      InitializeCriticalSection(&csGlobalAccess);
      csGlobalInitialized = true;
   }

   // Register a blocking (message style) semaphore for signalling that process validation is required.

   if (plAllocPrivateSemaphore(&glValidationSemaphore, 1) != ERR::Okay) return ERR::SemaphoreOperation;

   glDeadProcessMsg = RegisterWindowMessage("RKL_DeadProcess");

   // Create a dummy window for receiving messages.

   WNDCLASSEX wx;
   ZeroMemory(&wx, sizeof(wx));
   wx.cbSize        = sizeof(WNDCLASSEX);
   wx.lpfnWndProc   = window_procedure;
   wx.hInstance     = glInstance;
   wx.lpszClassName = glMsgClass;
   if (RegisterClassEx(&wx)) {
      glMsgWindow = CreateWindowEx(0, glMsgClass, "Kotuku",
         0, // WS flags
         0, 0, // Coordinates
         CW_USEDEFAULT, CW_USEDEFAULT,
         HWND_MESSAGE, (HMENU)nullptr, glInstance, nullptr);
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Platform specific semaphore handling functions.

extern "C" ERR plAllocPrivateSemaphore(HANDLE *Semaphore, int InitialValue)
{
   SECURITY_ATTRIBUTES security = {
      .nLength = sizeof(SECURITY_ATTRIBUTES),
      .lpSecurityDescriptor = nullptr,
      .bInheritHandle = false
   };
   if (not (*Semaphore = CreateSemaphore(&security, 0, InitialValue, nullptr))) return ERR::SemaphoreOperation;
   else return ERR::Okay;
}

extern "C" void plFreePrivateSemaphore(HANDLE *Semaphore)
{
   if (Semaphore and *Semaphore) {
      CloseHandle(*Semaphore);
      *Semaphore = nullptr;
   }
}

//********************************************************************************************************************
// Broadcast a message saying that our process is dying.  Status should be 0 for an initial broadcast (closure is
// starting) and 1 if the process has finished and closed the Core cleanly.

extern "C" void winDeathBringer(int Status)
{
   static int last_status = -1;

   if (csGlobalInitialized) {
      EnterCriticalSection(&csGlobalAccess);
      if (Status > last_status) {
         last_status = Status;
         SendMessage(HWND_BROADCAST, glDeadProcessMsg, glProcessID, Status);
      }
      LeaveCriticalSection(&csGlobalAccess);
   }
   else {
      // Fallback if critical section not initialized
      if (Status > last_status) {
         last_status = Status;
         SendMessage(HWND_BROADCAST, glDeadProcessMsg, glProcessID, Status);
      }
   }
}

//********************************************************************************************************************

extern "C" int winIsDebuggerPresent(void)
{
   return IsDebuggerPresent();
}

//********************************************************************************************************************
// Remove all allocations here, called at the end of CloseCore()

extern "C" void winShutdown(void)
{
   if (glValidationSemaphore) plFreePrivateSemaphore(&glValidationSemaphore);

   if (glMsgWindow) { DestroyWindow(glMsgWindow); glMsgWindow = nullptr; }
   UnregisterClass(glMsgClass, glInstance);

   EnterCriticalSection(&csHandleBank);
      int16_t i;
      for (i=0; i < glHandleCount; i++) {
         if (glHandleBank[i].LocalHandle) CloseHandle(glHandleBank[i].LocalHandle);
      }
      glHandleCount = 0;
   LeaveCriticalSection(&csHandleBank);

   DeleteCriticalSection(&csHandleBank);
   DeleteCriticalSection(&csJob);

   // Cleanup global access critical section
   if (csGlobalInitialized) {
      DeleteCriticalSection(&csGlobalAccess);
      csGlobalInitialized = false;
   }
}

//********************************************************************************************************************
// Return a duplicate handle linked to some other process.  A cache is used so that re-duplication is minimised.
/*
static HANDLE handle_cache(int OtherProcess, HANDLE OtherHandle, BYTE *Free)
{
   HANDLE result = 0;
   HANDLE foreignprocess;
   WORD i;

   *Free = false;

   if ((OtherProcess IS glProcessID) or (not OtherProcess)) return OtherHandle;

   EnterCriticalSection(&csHandleBank);

      for (i=0; i < glHandleCount; i++) { // Return the handle if it is already registered.
         if ((glHandleBank[i].OtherProcess IS OtherProcess) and (glHandleBank[i].OtherHandle IS OtherHandle)) {
            result = glHandleBank[i].LocalHandle;
            LeaveCriticalSection(&csHandleBank);
            return result;
         }
      }

      if ((foreignprocess = OpenProcess(PROCESS_ALL_ACCESS, false, OtherProcess))) { // Duplicate the handle
         if ((DuplicateHandle(foreignprocess, OtherHandle, glProcessHandle, &result, 0, false, DUPLICATE_SAME_ACCESS))) {
            if (glHandleCount < MAX_HANDLES) { // Store the handle in the cache.
               i = glHandleCount++;
               glHandleBank[i].OtherProcess = OtherProcess;
               glHandleBank[i].OtherHandle  = OtherHandle;
               glHandleBank[i].LocalHandle  = result;
            }
            else *Free = true; // If the handle can't be cached, the caller needs to free it.
         }
         CloseHandle(foreignprocess);
      }

   LeaveCriticalSection(&csHandleBank);
   return result;
}
*/
//********************************************************************************************************************
// The SysLock() function uses these publicly accessible handles for synchronising Core processes.

extern "C" ERR alloc_public_waitlock(HANDLE *Lock, const char *Name)
{
   if (not Lock) return ERR::NullArgs;

#ifdef WAITLOCK_EVENTS
   HANDLE event = nullptr;

   if (Name) {
      if ((event = OpenEvent(SYNCHRONIZE|EVENT_MODIFY_STATE, false, Name))) {
         *Lock = event;
         return ERR::Okay;
      }
   }

   SECURITY_ATTRIBUTES sa = {
      .nLength = sizeof(SECURITY_ATTRIBUTES),
      .lpSecurityDescriptor = nullptr,
      .bInheritHandle = false
   };

   if ((event = CreateEvent(&sa, false, false, Name))) {
      *Lock = event;
      return ERR::Okay;
   }
   else return ERR::SystemCall;
#else
   SECURITY_ATTRIBUTES security;

   security.nLength = sizeof(SECURITY_ATTRIBUTES);
   security.lpSecurityDescriptor = nullptr;
   security.bInheritHandle = false;
   if ((*Lock = CreateSemaphore(&security, 0, 1, Name))) return ERR::Okay;
   else return ERR::SystemCall;
#endif
}

extern "C" void free_public_waitlock(HANDLE Lock) noexcept
{
   if (Lock) CloseHandle(Lock);
}

extern "C" ERR wake_waitlock(HANDLE Lock, int TotalSleepers) noexcept
{
   if (not Lock) return ERR::NullArgs;

   ERR error = ERR::Okay;

   #ifdef WAITLOCK_EVENTS
      while (TotalSleepers-- > 0) {
         if (not SetEvent(Lock)) {
            fprintf(stderr, "SetEvent() failed: %s\n", winFormatMessage(GetLastError()).c_str());
            error = ERR::SystemCall;
            break;
         }
      }
   #else
      int prev;
      if (not ReleaseSemaphore(Lock, 1, &prev)) error = ERR::SystemCall;
   #endif

   return error;
}

//********************************************************************************************************************

extern "C" DWORD winGetExeDirectory(DWORD Length, LPSTR String)
{
   if ((not String) or (Length < 4)) return 0; // Need at least "C:\\" + null terminator

   int len, i;
   WCHAR **list;

   // Use GetModuleFileName() to get the path of our executable and then extract the folder location from that.
   ZeroMemory(String, Length);
   if ((len = GetModuleFileName(nullptr, String, Length - 1))) {
      String[Length - 1] = 0; // Ensure null termination
      char* last_slash = strrchr(String, '\\');
      if (last_slash) {
         *(last_slash + 1) = 0;
         return (DWORD)(last_slash - String + 1);
      }
      return len;
   }

   // Attempt to get our .exe path using CommandLinetoArgv()

   int args;
   if ((list = CommandLineToArgvW(GetCommandLineW(), &args))) {
      size_t converted;
      if (wcstombs_s(&converted, String, Length, list[0], Length - 1) IS 0) {
         String[Length - 1] = 0; // Ensure null termination
      }
      LocalFree(list);

      for (i=0; String[i]; i++);
      while (i > 0) {
         if ((String[i] IS '/') or (String[i] IS '\\')) {
            String[i+1] = 0;
            return i + 1;
         }
         i--;
      }
   }

   // Windows has not prepended the path to the executable.  (Observed in Windows 7 64).  Try another method...

   if ((len = GetProcessImageFileNameA(GetCurrentProcess(), String, Length - 1)) > 0) {
      String[Length - 1] = 0;
      char tmp[MAX_PATH] = "";

      if (GetLogicalDriveStrings(sizeof(tmp)-1, tmp)) {
         char devname[MAX_PATH];
         char szDrive[3] = " :";
         char *p = tmp;

         do {
            szDrive[0] = p[0];

            if (QueryDosDevice(szDrive, devname, sizeof(devname))) {
               int devlen = strlen(devname);
               if (strnicmp(String, devname, devlen) IS 0) {
                  if (String[devlen] IS '\\') {
                     // Replace device path with DOS path
                     std::string tmpfile = szDrive + std::string(String+devlen);
                     if ((tmpfile.size() > 0) and (tmpfile.size() < MAX_PATH)) {
                        size_t last_slash = tmpfile.find_last_of('\\');
                        if (last_slash != std::string::npos) tmpfile.resize(last_slash + 1);
                        else return 0;

                        size_t copy_len = std::min<size_t>(tmpfile.size(), Length - 1);
                        memcpy(String, tmpfile.c_str(), copy_len);
                        String[copy_len] = 0;
                        return copy_len;
                     }
                     else return 0; // Error in formatting
                  }
               }
            }

            while (*p++);
         } while (p[0]);
      }
   }

   // Last resort - use the current folder

   return GetCurrentDirectory(Length, String);
}

//********************************************************************************************************************
// Warning: DispatchMessage() can hang for modal operations.  An example of a modal operation is window resizing.  If
// necessary, this issue can be subverted with threading.
//
// See also: display/windows.c

extern "C" void winProcessMessages(void)
{
   MSG msg;
   auto start_time = std::chrono::steady_clock::now();
   auto timeout = std::chrono::microseconds(PROCESS_MESSAGE_TIMEOUT_US);
   ZeroMemory(&msg, sizeof(msg));
   while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessage(&msg);
      if (std::chrono::steady_clock::now() - start_time > timeout) break; // This timer-break prevents any chance of infinite looping
   }
}

//********************************************************************************************************************

extern "C" void winLowerPriority(void) noexcept
{
   SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
}

//********************************************************************************************************************

extern "C" int winSetProcessPriority(int Priority) noexcept
{
   // Map Kōtuku priority values to Windows priority classes
   // Kōtuku uses: negative = lower priority, positive = higher priority, 0 = normal
   DWORD priorityClass;

   if (Priority <= -20) priorityClass = IDLE_PRIORITY_CLASS;              // Lowest priority
   else if (Priority <= -10) priorityClass = BELOW_NORMAL_PRIORITY_CLASS; // Below normal
   else if (Priority < 10) priorityClass = NORMAL_PRIORITY_CLASS;         // Normal priority (default)
   else if (Priority < 20) priorityClass = ABOVE_NORMAL_PRIORITY_CLASS;   // Above normal
   else priorityClass = HIGH_PRIORITY_CLASS;                              // High priority

   // Set the priority class for the current process
   if (SetPriorityClass(GetCurrentProcess(), priorityClass)) return 0; // Success
   else return GetLastError();
}

//********************************************************************************************************************

extern "C" int winGetProcessPriority(void) noexcept
{
   // Get current process priority class and map to Kōtuku priority values
   const DWORD priorityClass = GetPriorityClass(GetCurrentProcess());
   if (priorityClass IS 0) return -1; // Error occurred

   // Map Windows priority classes to Kōtuku values
   switch (priorityClass) {
      case IDLE_PRIORITY_CLASS:         return -20;  // Lowest priority
      case BELOW_NORMAL_PRIORITY_CLASS: return -10;  // Below normal
      case NORMAL_PRIORITY_CLASS:       return 0;    // Normal priority (default)
      case ABOVE_NORMAL_PRIORITY_CLASS: return 10;   // Above normal
      case HIGH_PRIORITY_CLASS:         return 15;   // High priority
      case REALTIME_PRIORITY_CLASS:     return 20;   // Realtime (highest)
      default:                          return 0;    // Default to normal if unknown
   }
}

extern "C" int64_t winGetProcessAffinityMask(void) noexcept
{
   DWORD_PTR processAffinityMask = 0;
   DWORD_PTR systemAffinityMask = 0;

   // Get current process affinity mask
   if (GetProcessAffinityMask(GetCurrentProcess(), &processAffinityMask, &systemAffinityMask)) {
      return (int64_t)processAffinityMask;
   }
   else {
      return 0; // Error - return 0 to indicate failure
   }
}

extern "C" int winSetProcessAffinityMask(int64_t AffinityMask) noexcept
{
   // Set CPU affinity mask for the current process
   // AffinityMask is a bitmask where each bit represents a CPU core
   // Bit 0 = Core 0, Bit 1 = Core 1, etc.

   if (AffinityMask IS 0) return ERROR_INVALID_PARAMETER; // Invalid mask

   DWORD_PTR processAffinityMask = (DWORD_PTR)AffinityMask;
   DWORD_PTR systemAffinityMask;

   // Get system affinity mask to validate our request
   if (not GetProcessAffinityMask(GetCurrentProcess(), &processAffinityMask, &systemAffinityMask)) {
      return GetLastError();
   }

   // Ensure requested mask is valid for this system
   DWORD_PTR requestedMask = (DWORD_PTR)AffinityMask;
   if ((requestedMask & systemAffinityMask) != requestedMask) {
      return ERROR_INVALID_PARAMETER; // Requested cores not available
   }

   // Set the process affinity mask
   if (SetProcessAffinityMask(GetCurrentProcess(), requestedMask)) return 0; // Success
   else return GetLastError();
}

//********************************************************************************************************************

extern "C" int winGetCurrentThreadId(void)
{
   return GetCurrentThreadId();
}

//********************************************************************************************************************
// A null-terminator will be included in the output buffer.  Returns 0 on error.

extern "C" DWORD winGetCurrentDirectory(DWORD Length, LPSTR String)
{
   return GetCurrentDirectory(Length, String);
}

//********************************************************************************************************************
// Checks if a process exists by attempting to open it.

extern "C" int winCheckProcessExists(DWORD ProcessID)
{
   HANDLE process;

   if ((process = OpenProcess(STANDARD_RIGHTS_REQUIRED, false, ProcessID))) {
      CloseHandle(process);
      return 1;
   }
   else return 0;
}

//********************************************************************************************************************

extern "C" int winFreeLibrary(HMODULE Module)
{
   return FreeLibrary(Module);
}

//********************************************************************************************************************

extern "C" HANDLE winLoadLibrary(LPCSTR Name)
{
   HANDLE h = LoadLibraryExA(Name, nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR|LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_USER_DIRS|LOAD_LIBRARY_SEARCH_SYSTEM32);
   return h;
}

//********************************************************************************************************************

extern "C" FARPROC winGetProcAddress(HMODULE Module, std::string_view Name)
{
   if (not Module) return GetProcAddress(GetModuleHandle(nullptr), std::string(Name).c_str());
   else return GetProcAddress(Module, std::string(Name).c_str());
}

//********************************************************************************************************************

extern "C" HANDLE winGetCurrentProcess(void)
{
   return GetCurrentProcess();
}

//********************************************************************************************************************

extern "C" int winGetCurrentProcessId(void)
{
   return GetCurrentProcessId();
}

//********************************************************************************************************************

extern "C" size_t winGetProcessMemoryUsage(int ProcessID)
{
   PROCESS_MEMORY_COUNTERS pmc;
   ZeroMemory(&pmc, sizeof(pmc));
   HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, false, ProcessID);
   if (process) {
      if (GetProcessMemoryInfo(process, &pmc, sizeof(pmc))) {
         CloseHandle(process);
         return pmc.WorkingSetSize; // Return the working set size in bytes
      }
      CloseHandle(process);
   }
   return 0; // Failed to retrieve memory usage
}

//********************************************************************************************************************

static bool glConsoleMode = true; // Assume running from a terminal by default.
static HANDLE glCachedStdInput = nullptr; // Cache stdin handle

extern "C" int winReadStdInput(HANDLE FD, APTR Buffer, DWORD BufferSize, DWORD *Size)
{
   *Size = 0;

   if ((glConsoleMode) and (ReadConsoleA(GetStdHandle(STD_INPUT_HANDLE), Buffer, BufferSize, Size, nullptr))) {
      return 0; // Read at least 1 character
   }

   *Size = BufferSize;
   return winReadPipe(FD, Buffer, Size);
}

//********************************************************************************************************************

extern "C" HANDLE winGetStdInput(void)
{
   if (not glCachedStdInput) {
      glCachedStdInput = GetStdHandle(STD_INPUT_HANDLE);
      if (glCachedStdInput and !SetConsoleMode(glCachedStdInput, ENABLE_PROCESSED_INPUT)) {
         glConsoleMode = false;
      }
   }
   return glCachedStdInput;
}

//********************************************************************************************************************
// To be used on local handles only.

extern "C" int winWaitForSingleObject(HANDLE Handle, int Time)
{
   if (Time IS -1) Time = INFINITE;

   int result = WaitForSingleObject(Handle, Time);

   if (result IS WAIT_OBJECT_0) return 0;
   else if (result IS WAIT_TIMEOUT) return 1;
   else if (result IS WAIT_ABANDONED) return 2; // WAIT_ABANDONED means that the wait was successful, but indicates that the previous process that held the lock crashed before releasing it.
   else return 3;
}

//********************************************************************************************************************
// Return Values:
//   -1 = Timeout
//   -2 = A handle has been abandoned/freed/is invalid.  Handles[0] will be updated to reflect the bad handle.
//   -3 = A message was received in the windows message queue.
//   -4 = Unknown result returned from windows.

extern "C" int winWaitForObjects(int Total, HANDLE *Handles, int Time, int8_t WinMsgs)
{
   if (Time IS -1) Time = INFINITE;

   int input_flags = WinMsgs ? (QS_INPUT|QS_POSTMESSAGE|QS_TIMER|QS_PAINT|QS_HOTKEY|QS_SENDMESSAGE) : 0;

   auto result = MsgWaitForMultipleObjects(Total, Handles, false, Time, input_flags);

   if (result IS WAIT_TIMEOUT) return -1;
   else if ((result >= WAIT_ABANDONED_0) and (result < WAIT_ABANDONED_0+Total)) {
      Handles[0] = Handles[result - WAIT_ABANDONED_0];
      return -2; // One of the handles has been abandoned (freed)
   }
   else if ((result >= WAIT_OBJECT_0) and (result < WAIT_OBJECT_0+Total)) {
      return result - WAIT_OBJECT_0; // Result is the index of the signalled handle
   }
   else if (result IS WAIT_OBJECT_0+Total) {
      return -3; // A message was received in the windows message queue
   }
   else {
      if (auto error = GetLastError();error IS ERROR_INVALID_HANDLE) {
         Handles[0] = 0; // Find out which handle is to blame
         for (int i=0; i < Total; i++) {
            if (MsgWaitForMultipleObjects(1, Handles+i, false, 1, (WinMsgs) ? QS_ALLINPUT : 0) IS result) {
               if (GetLastError() IS ERROR_INVALID_HANDLE) {
                  Handles[0] = Handles[i];
                  break;
               }
            }
         }
         return -2;
      }
      else {
         fprintf(stderr, "MsgWaitForMultipleObjects(%d) result: %d, error: %s\n", (int)Total, (int)result, winFormatMessage(error).c_str());
         return -4;
      }
   }
}

//********************************************************************************************************************
// Designed for reading from pipes.  Returns -1 on general error, -2 if the pipe is broken, e.g. child process is dead.

extern "C" int winReadPipe(HANDLE FD, APTR Buffer, DWORD *Size)
{
   // Check if there is data available on the pipe

   DWORD avail = 0;
   if (not PeekNamedPipe(FD, nullptr, 0, nullptr, &avail, nullptr)) {
      *Size = 0;
      if (GetLastError() IS ERROR_BROKEN_PIPE) return -2;
      else return -1;
   }

   if (not avail) {
      *Size = 0;
      return 0;
   }

   if (ReadFile(FD, Buffer, *Size, Size, 0)) {
      return 0; // Success
   }
   else {
      *Size = 0;
      if (GetLastError() IS ERROR_BROKEN_PIPE) return -2;
      else return -1;
   }
}

//********************************************************************************************************************
// WARNING: If it is not possible to write all data to the pipe, windows will block until the other side of the pipe
// has been read.  This does not match expected/documented functionality but there is no simple way to implement
// non-blocking anonymous pipes on windows.

extern "C" int winWritePipe(HANDLE FD, APTR Buffer, DWORD *Size)
{
   if (WriteFile(FD, Buffer, *Size, Size, 0)) {
      return 0; // Success
   }
   else {
      if (GetLastError() IS ERROR_BROKEN_PIPE) return -2;
      else return -1;
   }
}

//********************************************************************************************************************
// Used by class_thread.c only.

extern "C" ERR winCreatePipe(HANDLE *Read, HANDLE *Write)
{
   SECURITY_ATTRIBUTES sa;

   sa.nLength = sizeof(sa);
   sa.lpSecurityDescriptor = nullptr;
   sa.bInheritHandle = false;

   if (CreatePipe(Read, Write, &sa, 0)) {
      return ERR::Okay;
   }
   else return ERR::SystemCall;
}

//********************************************************************************************************************
// Returns zero on failure.

extern "C" int winCloseHandle(HANDLE Handle)
{
   if (Handle IS (HANDLE)-1) return 1;
   return CloseHandle(Handle);
}

//********************************************************************************************************************
// Returns zero on failure.

extern "C" int winUnmapViewOfFile(void *Address)
{
   return UnmapViewOfFile(Address);
}

//********************************************************************************************************************

extern "C" size_t winGetFileSize(char *Path)
{
   WIN32_FIND_DATA find;
   HANDLE handle;

   if ((handle = FindFirstFile(Path, &find)) IS INVALID_HANDLE_VALUE) {
      return 0;
   }

   auto size = (find.nFileSizeHigh * (MAXDWORD+1)) + find.nFileSizeLow;

   FindClose(handle);
   return size;
}

//********************************************************************************************************************

HANDLE glMemoryPool;

extern "C" int winCreateSharedMemory(char *Name, int mapsize, int initial_size, HANDLE *ControlID, void **Address)
{
   if ((not ControlID) or (not Address) or (initial_size <= 0)) return -3; // Invalid arguments

   *ControlID = nullptr;
   *Address = nullptr;

   // Create the shared memory area with proper security attributes
   SECURITY_ATTRIBUTES sa = {
      .nLength = sizeof(SECURITY_ATTRIBUTES),
      .lpSecurityDescriptor = nullptr,
      .bInheritHandle = false
   };

   if ((*ControlID = CreateFileMapping((HANDLE)-1, &sa, PAGE_READWRITE, 0, initial_size, Name))) {
      glMemoryPool = *ControlID;
      int init = (GetLastError() != ERROR_ALREADY_EXISTS) ? 1 : 0;
      if ((*Address = MapViewOfFile(*ControlID, FILE_MAP_WRITE, 0, 0, initial_size))) {
         return init;
      }
      else {
         CloseHandle(*ControlID);
         *ControlID = nullptr;
         return -2;
      }
   }
   else return -1;
}

//********************************************************************************************************************
// Allocate memory with OS-level protection using VirtualAlloc

extern "C" void * winAllocProtectedMemory(size_t Size, int ProtectionFlags)
{
   if (Size IS 0) return nullptr;

   // The caller must provide a page-aligned size (see align_page_size).
   // No need to realign here.

   // Determine protection flags from MEM flags
   DWORD protect = PAGE_NOACCESS;
   if (ProtectionFlags IS 0x00030000) protect = PAGE_READWRITE;  // MEM::READ_WRITE
   else if (ProtectionFlags & 0x00020000) protect = PAGE_READWRITE;  // MEM::WRITE
   else if (ProtectionFlags & 0x00010000) protect = PAGE_READONLY;   // MEM::READ

   return VirtualAlloc(nullptr, Size, MEM_COMMIT | MEM_RESERVE, protect);
}

//********************************************************************************************************************
// Free memory allocated with VirtualAlloc

extern "C" int winFreeProtectedMemory(void *Address, size_t Size)
{
   if (not Address) return 0;
   // VirtualFree with MEM_RELEASE ignores the size parameter and releases the entire region
   return VirtualFree(Address, 0, MEM_RELEASE) ? 1 : 0;
}

//********************************************************************************************************************
// Get the system page size

extern "C" size_t winGetPageSize(void)
{
   SYSTEM_INFO si;
   GetSystemInfo(&si);
   return si.dwPageSize;
}

//********************************************************************************************************************
// Change memory protection flags on an existing VirtualAlloc allocation

extern "C" int winProtectMemory(void *Address, size_t Size, bool Read, bool Write, bool Exec)
{
   if ((not Address) or (Size IS 0)) return 0;

   DWORD protect = PAGE_NOACCESS;
   if (Write and Exec) protect = PAGE_EXECUTE_READWRITE;
   else if (Write) protect = PAGE_READWRITE;
   else if (Read and Exec) protect = PAGE_EXECUTE_READ;
   else if (Read) protect = PAGE_READONLY;
   else if (Exec) protect = PAGE_EXECUTE;

   DWORD old_protect;
   return VirtualProtect(Address, Size, protect, &old_protect) ? 1 : 0;
}

//********************************************************************************************************************

extern "C" int winDeleteFile(const char *Path)
{
   return DeleteFile(Path);
}

//********************************************************************************************************************

extern "C" void winGetEnv(const char *Name, std::string &Buffer)
{
   Buffer.clear();
   if (not Name) return;
   char buffer[4096];
   int result = GetEnvironmentVariable(Name, buffer, sizeof(buffer));
   if (result > 0) Buffer.assign(buffer, result);
}

//********************************************************************************************************************

extern "C" int winSetEnv(const char *Name, const char *Value)
{
   return SetEnvironmentVariable(Name, Value);
}

//********************************************************************************************************************

extern "C" void winTerminateThread(HANDLE Handle)
{
   TerminateThread(Handle, 0);
}

//********************************************************************************************************************

extern "C" ERR winWaitThread(HANDLE Handle, int TimeOut)
{
   if (WaitForSingleObject(Handle, TimeOut) IS WAIT_TIMEOUT) return ERR::TimeOut;
   else return ERR::Okay;
}

//********************************************************************************************************************

static BOOL break_handler(DWORD CtrlType)
{
   if (glBreakHandler) glBreakHandler();

   return false;
}

//********************************************************************************************************************

extern "C" void winSetUnhandledExceptionFilter(int (*Function)(int, APTR, int, APTR))
{
   if (Function) glCrashHandler = Function;
   else if (not glCrashHandler) return;  // If we're set with nullptr and no crash handler already exists, do not set or change the exception filter.
   SetUnhandledExceptionFilter((LPTOP_LEVEL_EXCEPTION_FILTER)&ExceptionFilter);
}

//********************************************************************************************************************
// https://docs.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-exception_record

int ExceptionFilter(LPEXCEPTION_POINTERS Args)
{
   int continuable, code, err;

   #ifndef NDEBUG
   if (Args->ExceptionRecord->ExceptionCode != EXCEPTION_STACK_OVERFLOW) {
      windows_print_stacktrace(Args->ContextRecord);
   }
   #endif

   if (Args->ExceptionRecord->ExceptionFlags & EXCEPTION_NONCONTINUABLE) {
      continuable = false;
   }
   else continuable = true;

   if (Args->ExceptionRecord->ExceptionCode IS EXCEPTION_NONCONTINUABLE_EXCEPTION) return EXCEPTION_CONTINUE_SEARCH;

   switch(Args->ExceptionRecord->ExceptionCode) {
      case EXCEPTION_ACCESS_VIOLATION:       code = EXP_ACCESS_VIOLATION; break;
      case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:  code = EXP_ACCESS_VIOLATION; break;
      case EXCEPTION_BREAKPOINT:             code = EXP_BREAKPOINT; break;
      case EXCEPTION_DATATYPE_MISALIGNMENT:  code = EXP_MISALIGNED_DATA; break;
      case EXCEPTION_FLT_DENORMAL_OPERAND:   code = EXP_INVALID_CALCULATION; break;
      case EXCEPTION_FLT_DIVIDE_BY_ZERO:     code = EXP_DIVIDE_BY_ZERO; break;
      case EXCEPTION_FLT_INEXACT_RESULT:     code = EXP_INVALID_CALCULATION; break;
      case EXCEPTION_FLT_INVALID_OPERATION:  code = EXP_INVALID_CALCULATION; break;
      case EXCEPTION_FLT_OVERFLOW:           code = EXP_INVALID_CALCULATION; break;
      case EXCEPTION_FLT_STACK_CHECK:        code = EXP_INVALID_CALCULATION; break;
      case EXCEPTION_FLT_UNDERFLOW:          code = EXP_INVALID_CALCULATION; break;
      case EXCEPTION_ILLEGAL_INSTRUCTION:    code = EXP_ILLEGAL_INSTRUCTION; break;
      case EXCEPTION_IN_PAGE_ERROR:          code = EXP_ACCESS_VIOLATION; break;
      case EXCEPTION_INT_DIVIDE_BY_ZERO:     code = EXP_DIVIDE_BY_ZERO; break;
      case EXCEPTION_INT_OVERFLOW:           code = EXP_INVALID_CALCULATION; break;
      case EXCEPTION_PRIV_INSTRUCTION:       code = EXP_ILLEGAL_INSTRUCTION; break;
      case EXCEPTION_STACK_OVERFLOW:         code = EXP_STACK_OVERFLOW; break;
      default: code = 0;
   }

   if (glCrashHandler) {
      err = glCrashHandler(code, Args->ExceptionRecord->ExceptionAddress, continuable, Args->ExceptionRecord->ExceptionInformation);

      if (err IS 0) return EXCEPTION_CONTINUE_EXECUTION;
      else if (err IS 1) return EXCEPTION_CONTINUE_SEARCH;
      else return EXCEPTION_EXECUTE_HANDLER;
   }
   else return EXCEPTION_EXECUTE_HANDLER;
}

// Sockets can use select() to differentiate between read/write states

extern "C" void winSelect(int FD, char *Read, char *Write)
{
   fd_set fread, fwrite;
   struct timeval tv;

   FD_ZERO(&fread);
   FD_ZERO(&fwrite);

   if (*Read) FD_SET(FD, &fread);
   if (*Write) FD_SET(FD, &fwrite);

   tv.tv_sec = 0;
   tv.tv_usec = 0;
   select(0, &fread, &fwrite, 0, &tv);

   *Read = FD_ISSET(FD, &fread);
   *Write = FD_ISSET(FD, &fwrite);
}

static BOOL CALLBACK TerminateAppEnum( HWND hwnd, LPARAM lParam ) ;

extern "C" ERR winTerminateApp(int dwPID, int dwTimeout)
{
   HANDLE hProc ;
   ERR dwRet;

   // If we can't open the process with PROCESS_TERMINATE rights, then we give up immediately.

   hProc = OpenProcess(SYNCHRONIZE|PROCESS_TERMINATE, false, dwPID);

   if (hProc IS nullptr) return ERR::ProcessCreation;

   // TerminateAppEnum() posts WM_CLOSE to all windows whose PID matches your process's.

   EnumWindows((WNDENUMPROC)TerminateAppEnum, (LPARAM) dwPID) ;

   // Wait on the handle. If it signals, great. If it times out, then you kill it.

   if (WaitForSingleObject(hProc, dwTimeout) != WAIT_OBJECT_0) {
      dwRet = (TerminateProcess(hProc,0) ? ERR::Okay : ERR::ProcessCreation);
   }
   else dwRet = ERR::Okay;

   CloseHandle(hProc);
   return dwRet;
}

static BOOL CALLBACK TerminateAppEnum( HWND hwnd, LPARAM lParam )
{
   DWORD dwID;

   GetWindowThreadProcessId(hwnd, &dwID);

   if (dwID IS (DWORD)lParam) {
      PostMessage(hwnd, WM_CLOSE, 0, 0);
   }

   return true;
}

//********************************************************************************************************************

extern int ProcessMessages(int Flags, int Timeout);

static LRESULT CALLBACK window_procedure(HWND window, UINT msgcode, WPARAM wParam, LPARAM lParam)
{
   if (glProgramStage IS STAGE_SHUTDOWN) return DefWindowProc(window, msgcode, wParam, lParam);

   if (msgcode IS glDeadProcessMsg) {
      validate_process(wParam);
      return 0;
   }
   else return DefWindowProc(window, msgcode, wParam, lParam);
}

//********************************************************************************************************************

#include "processes.cpp"

//********************************************************************************************************************
// Called on file system initialisation to create assignments specific to windows.

struct spec_folder {
   int id;
   std::string assign;
   std::string label;
   std::string icon;
   char hidden;
};

extern "C" void winEnumSpecialFolders(void (*enumfolder)(const char *, const char *, const char *, const char *, char))
{
   static const spec_folder folders[] = {
      //CSIDL_NETWORK
      //CSIDL_PRINTHOOD
      //CSIDL_DESKTOPDIRECTORY
      //{ CSIDL_PRINTERS, "printers:",  "Printers",        "devices/printer" },
      //{ CSIDL_DRIVES,   "computer:",  "My Computer",     "programs/filemanager" }
      { CSIDL_NETHOOD,  "network:",   "Network Places", "devices/network", 0 },
      { CSIDL_PERSONAL, "documents:", "Documents",      "page/multiple", 0 },
      { CSIDL_DESKTOPDIRECTORY, "desktop:", "Desktop",  "devices/harddisk", 0 }
   };
   char path[MAX_PATH];

   for (unsigned i=0; i < sizeof(folders) / sizeof(folders[0]); i++) {
      if (SHGetFolderPath(nullptr, folders[i].id, nullptr, 0, path) IS S_OK) {
         enumfolder(folders[i].assign.c_str(), folders[i].label.c_str(), path, folders[i].icon.c_str(), folders[i].hidden);
      }
   }

   if (GetTempPath(sizeof(path), path) < sizeof(path)) {
      enumfolder("HostTemp:", "Temp", path, "items/trash", 1);
   }
}

//********************************************************************************************************************

extern "C" int winGetFullPathName(const char *Path, int PathLength, char *Output, char **NamePart)
{
   return GetFullPathName(Path, PathLength, Output, NamePart);
}

//********************************************************************************************************************

extern "C" int winGetFinalPathName(CSTRING Path, std::string &Result)
{
   if ((not Path) or (not Path[0])) return 0;

   auto path = win_utf8_to_wide(Path);
   if (path.empty()) return 0;

   const bool trailing_separator = path.ends_with('/') or path.ends_with('\\');

   auto handle = CreateFileW(path.c_str(), 0, FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
   if (handle IS INVALID_HANDLE_VALUE) return 0;

   constexpr DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_DOS;
   const DWORD required = GetFinalPathNameByHandleW(handle, nullptr, 0, flags);
   if (not required) {
      CloseHandle(handle);
      return 0;
   }

   std::wstring final_path(required, 0);
   const DWORD written = GetFinalPathNameByHandleW(handle, final_path.data(), DWORD(final_path.size()), flags);
   CloseHandle(handle);
   if ((not written) or (written >= final_path.size())) return 0;

   final_path.resize(written);
   std::string result = win_wide_to_utf8(final_path.c_str());
   if (result.starts_with("\\\\?\\UNC\\")) result.replace(0, 8, "\\\\");
   else if (result.starts_with("\\\\?\\")) result.erase(0, 4);
   if (result.empty()) return 0;
   if (trailing_separator and (not result.ends_with('/')) and (not result.ends_with('\\'))) result += '\\';

   Result = std::move(result);
   return 1;
}

//********************************************************************************************************************

extern "C" int8_t winGetCommand(char *Path, char *Buffer, int BufferSize)
{
   if (BufferSize < MAX_PATH+3) return 1;

   HINSTANCE result = FindExecutable(Path, nullptr, Buffer+1);
   if ((result > (HINSTANCE)32) and (Buffer[1])) { /* Success */
      *Buffer++ = '"';
      while (*Buffer) Buffer++;
      *Buffer++ = '"';
      *Buffer = 0;
      return 0;
   }
   else return 1;
}

//********************************************************************************************************************

extern "C" int winCurrentDirectory(char *Buffer, int BufferSize)
{
   if ((not Buffer) or (BufferSize <= 0)) return 0;

   Buffer[0] = 0;
   if (auto len = GetModuleFileNameA(nullptr, Buffer, BufferSize - 1)) {
      Buffer[BufferSize - 1] = 0;
      for (auto i=len; i > 0; i--) {
         if (Buffer[i-1] IS '\\') {
            Buffer[i] = 0;
            break;
         }
      }
   }

   // If GetModuleFileName() failed, try GetCurrentDirectory()

   if (not Buffer[0]) GetCurrentDirectoryA(BufferSize, Buffer);

   if (Buffer[0]) return 1;
   else return 0;
}

//********************************************************************************************************************

static void convert_time(FILETIME *Source, struct DateTime *Dest)
{
   FILETIME filetime;
   SYSTEMTIME time;

   FileTimeToLocalFileTime(Source, &filetime);
   if (FileTimeToSystemTime(&filetime, &time)) {
      Dest->Year   = time.wYear;
      Dest->Month  = time.wMonth;
      Dest->Day    = time.wDay;
      Dest->Hour   = time.wHour;
      Dest->Minute = time.wMinute;
      Dest->Second = time.wSecond;
   }
}

//********************************************************************************************************************

extern "C" ERR winGetFileAttributesEx(const char *Path, int8_t *Hidden, int8_t *ReadOnly, int8_t *Archive, int8_t *Folder, int64_t *Size,
   struct DateTime *LastWrite, struct DateTime *LastAccess, struct DateTime *LastCreate)
{
   WIN32_FILE_ATTRIBUTE_DATA info;

   if (not GetFileAttributesEx(Path, GetFileExInfoStandard, &info)) return ERR::SystemCall;

   if (info.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) *Hidden = true;
   else *Hidden = false;

   if (info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) *ReadOnly = true;
   else *ReadOnly = false;

   if (info.dwFileAttributes & FILE_ATTRIBUTE_ARCHIVE) *Archive = true;
   else *Archive = false;

   if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
      *Folder = true;
      *Size = 0;
   }
   else {
      *Folder = false;
      *Size = (info.nFileSizeHigh * (MAXDWORD+1)) + info.nFileSizeLow;
   }

   if (LastWrite) convert_time(&info.ftLastWriteTime, LastWrite);
   if (LastAccess) convert_time(&info.ftLastAccessTime, LastAccess);
   if (LastCreate) convert_time(&info.ftCreationTime, LastCreate);

   return ERR::Okay;
}

//********************************************************************************************************************

extern "C" ERR winCreateDir(const char *Path)
{
   if (auto result = CreateDirectory(Path, nullptr)) return ERR::Okay;
   else {
      result = GetLastError();
      if (result IS ERROR_ALREADY_EXISTS) return ERR::FileExists;
      else if (result IS ERROR_PATH_NOT_FOUND) return ERR::FileNotFound;
      else return ERR::SystemCall;
   }
}

//********************************************************************************************************************

static void trim_trailing_separators(std::string &Path)
{
   while ((Path.size() > 1) and ((Path.back() IS '/') or (Path.back() IS '\\'))) {
      if (((Path.size() IS 3) and (Path[1] IS ':')) or
          ((Path.size() >= 2) and (Path[Path.size() - 2] IS ':'))) break;
      Path.pop_back();
   }
}

//********************************************************************************************************************

static ERR convert_link_error(DWORD Error)
{
   switch (Error) {
      case ERROR_ACCESS_DENIED:
      case ERROR_PRIVILEGE_NOT_HELD:
         return ERR::NoPermission;
      case ERROR_NOT_SUPPORTED:
      case ERROR_INVALID_FUNCTION:
         return ERR::NoSupport;
      case ERROR_ALREADY_EXISTS:
      case ERROR_FILE_EXISTS:
         return ERR::FileExists;
      case ERROR_BUFFER_OVERFLOW:
      case ERROR_FILENAME_EXCED_RANGE:
         return ERR::BufferOverflow;
      case ERROR_PATH_NOT_FOUND:
         return ERR::FileNotFound;
      case ERROR_DISK_FULL:
      case ERROR_HANDLE_DISK_FULL:
         return ERR::OutOfSpace;
      default:
         return ERR::SystemCall;
   }
}

//********************************************************************************************************************

extern "C" ERR winCreateLink(CSTRING Target, CSTRING Link)
{
   if ((not Target) or (not Target[0]) or (not Link) or (not Link[0])) return ERR::NullArgs;

   std::string symlink_path(Target);
   std::string target_path(Link);

   bool is_directory = target_path.ends_with('/') or target_path.ends_with('\\') or target_path.ends_with(':');

   std::string target_probe(target_path);
   trim_trailing_separators(target_probe);
   if (auto attrs = GetFileAttributes(target_probe.c_str()); attrs != INVALID_FILE_ATTRIBUTES) {
      if (attrs & FILE_ATTRIBUTE_DIRECTORY) is_directory = true;
   }

   trim_trailing_separators(symlink_path);
   trim_trailing_separators(target_path);

   if (symlink_path.empty() or target_path.empty()) return ERR::NullArgs;

   DWORD flags = is_directory ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
#ifdef SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
   flags |= SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
#endif

   if (CreateSymbolicLink(symlink_path.c_str(), target_path.c_str(), flags)) return ERR::Okay;

   auto error = GetLastError();
#ifdef SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
   if (((flags & SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0) and (error IS ERROR_INVALID_PARAMETER)) {
      flags &= ~SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
      if (CreateSymbolicLink(symlink_path.c_str(), target_path.c_str(), flags)) return ERR::Okay;
      error = GetLastError();
   }
#endif

   return convert_link_error(error);
}

//********************************************************************************************************************
// Returns true on success.

extern "C" int winGetFreeDiskSpace(char Drive, long long *BytesFree, long long *TotalSize)
{
   DWORD sectors, bytes_per_sector, free_clusters, total_clusters;

   *BytesFree = 0;
   *TotalSize = 0;

   char location[4] = { Drive, ':', '\\', 0 };

   if (GetDiskFreeSpace(location, &sectors, &bytes_per_sector, &free_clusters, &total_clusters)) {
      *BytesFree = (long long)sectors * (long long)bytes_per_sector * (long long)free_clusters;
      *TotalSize = (long long)sectors * (long long)bytes_per_sector * (long long)total_clusters;
      return 1;
   }
   else return 0;
}

//********************************************************************************************************************
// This function retrieves the original Creation date of the file and applies it to the Modification and Access date/times.

extern "C" int winResetDate(STRING Location)
{
   HANDLE handle;

   if ((handle = CreateFile(Location, GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ|FILE_SHARE_WRITE, nullptr,
         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) != INVALID_HANDLE_VALUE) {

      FILETIME filetime;
      if (GetFileTime(handle, &filetime, nullptr, nullptr)) {
         int err = SetFileTime(handle, nullptr, &filetime, &filetime);
         CloseHandle(handle);
         if (err) return 1;
      }
      else CloseHandle(handle);
   }

   return 0;
}

//********************************************************************************************************************

extern "C" void winFindNextChangeNotification(HANDLE Handle)
{
   FindNextChangeNotification(Handle);
}

//********************************************************************************************************************

extern "C" void winFindCloseChangeNotification(HANDLE Handle)
{
   FindCloseChangeNotification(Handle);
}

//********************************************************************************************************************

// The size of the first ReadDirectoryChangesW() request also sizes the buffer that the system uses to queue changes
// between requests.  If either overflows, every queued change is discarded, so it must hold a burst of events such as
// an editor's atomic save (temporary file created, written, original deleted, temporary renamed).  64KB is the limit
// for network shares.

static DWORD win_get_watch_notify_buffer_size(void)
{
   return 32 * 1024;
}

//********************************************************************************************************************

static ERR win_rearm_watch_request(HANDLE Handle, OVERLAPPED *Ovlap, FILE_NOTIFY_INFORMATION *Fni, BOOL WatchFolders, DWORD WatchFlags)
{
   memset(Ovlap, 0, sizeof(OVERLAPPED));
   memset(Fni, 0, win_get_watch_notify_buffer_size());

   DWORD empty;
   if (not ReadDirectoryChangesW(Handle, Fni, win_get_watch_notify_buffer_size(), WatchFolders, WatchFlags, &empty, Ovlap, nullptr)) {
      auto error = GetLastError();
      if (error IS ERROR_ACCESS_DENIED) return ERR::NoPermission;
      else return ERR::SystemCall;
   }

   return ERR::Okay;
}

//********************************************************************************************************************

extern "C" int winGetWatchBufferSize(void)
{
   return sizeof(OVERLAPPED) + win_get_watch_notify_buffer_size();
}

//********************************************************************************************************************

extern "C" int winValidateHandle(HANDLE Handle)
{
   if (not Handle or (Handle IS INVALID_HANDLE_VALUE)) return 0;

   DWORD flags;
   if (GetHandleInformation(Handle, &flags)) return 1;
   else return 0;
}

//********************************************************************************************************************

ERR winAnalysePath(CSTRING Path, bool &IsDirectory, bool &IsSymbolicLink)
{
   if (not Path) return ERR::NullArgs;

   IsDirectory = false;
   IsSymbolicLink = false;

   WIN32_FILE_ATTRIBUTE_DATA fileData;
   if (not GetFileAttributesEx(Path, GetFileExInfoStandard, &fileData)) {
      return ERR::FileNotFound; // Path doesn't exist or access denied
   }

   auto attrs = fileData.dwFileAttributes;

   if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
      IsDirectory = true;

      // Check for junction/symbolic link
      if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
         HANDLE hDir = CreateFile(Path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
         if (hDir != INVALID_HANDLE_VALUE) {
            BYTE reparseBuffer[MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
            DWORD bytesReturned;
            if (DeviceIoControl(hDir, FSCTL_GET_REPARSE_POINT, nullptr, 0, reparseBuffer, sizeof(reparseBuffer), &bytesReturned, nullptr)) {
               auto reparseData = (REPARSE_GUID_DATA_BUFFER *)reparseBuffer;
               if (reparseData->ReparseTag IS IO_REPARSE_TAG_MOUNT_POINT) IsSymbolicLink = true; // Technically a junction
               else if (reparseData->ReparseTag IS IO_REPARSE_TAG_SYMLINK) IsSymbolicLink = true;
            }
            CloseHandle(hDir);
         }
      }
   }
   else { // Is a file
      // Check for file symbolic link
      if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
         HANDLE hFile = CreateFile(Path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
         if (hFile != INVALID_HANDLE_VALUE) {
            BYTE reparseBuffer[MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
            DWORD bytesReturned;
            if (DeviceIoControl(hFile, FSCTL_GET_REPARSE_POINT, nullptr, 0, reparseBuffer, sizeof(reparseBuffer), &bytesReturned, nullptr)) {
               auto reparseData = (REPARSE_GUID_DATA_BUFFER *)reparseBuffer;
               if (reparseData->ReparseTag IS IO_REPARSE_TAG_SYMLINK) {
                  IsSymbolicLink = true;
               }
            }
            CloseHandle(hFile);
         }
      }
   }

   return ERR::Okay; // Success
}

//********************************************************************************************************************

extern "C" void winSetDllDirectory(LPCSTR Path)
{
   SetDllDirectoryA(Path);
}

//********************************************************************************************************************

extern "C" ERR winWatchFile(int Flags, CSTRING Path, APTR WatchBuffer, HANDLE *Handle, int *WinFlags)
{
   if ((not Path) or (not Path[0]) or (not Handle) or (not WinFlags) or (not WatchBuffer)) return ERR::Args;

   *Handle = nullptr;
   *WinFlags = 0;

   bool is_folder, is_symlink;
   if (winAnalysePath(Path, is_folder, is_symlink) != ERR::Okay) return ERR::FileNotFound;

   int nflags = 0;
   if (Flags & MFF_READ) nflags |= FILE_NOTIFY_CHANGE_LAST_ACCESS;
   if (Flags & MFF_MODIFY) nflags |= FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;
   if (Flags & MFF_CREATE) nflags |= FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME;
   if (Flags & MFF_DELETE) nflags |= FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME;
   if (Flags & MFF_OPENED) nflags |= FILE_NOTIFY_CHANGE_LAST_ACCESS;
   if (Flags & MFF_ATTRIB) nflags |= FILE_NOTIFY_CHANGE_SECURITY | FILE_NOTIFY_CHANGE_CREATION | FILE_NOTIFY_CHANGE_ATTRIBUTES;
   //if (Flags & MFF_CLOSED) nflags |= ?; // Not supported by Windows
   if (Flags & (MFF_MOVED|MFF_RENAME)) nflags |= FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME;

   if (not nflags) return ERR::NoSupport;

   std::string monitor_path, resolved_path;

   if (not is_folder) { // For individual files, monitor the parent directory
      resolved_path = Path;
      size_t last_slash = resolved_path.find_last_of('\\');
      if (last_slash IS std::string::npos) return ERR::Args; // Invalid file path
      resolved_path = resolved_path.substr(0, last_slash);
   }
   else resolved_path = Path;

   monitor_path.assign(resolved_path);
   if (monitor_path.ends_with('\\')) monitor_path.pop_back();

   DWORD open_flags = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED;
   if (is_symlink) {
      // For reparse points, we may need to follow the link
      // depending on whether we want to monitor the link itself or the target
      open_flags |= FILE_FLAG_OPEN_REPARSE_POINT;
   }

   *Handle = CreateFile(monitor_path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_DELETE | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, open_flags, nullptr);

   if (*Handle != INVALID_HANDLE_VALUE) {
      // Setup asynchronous monitor
      memset(WatchBuffer, 0, sizeof(OVERLAPPED));
      auto ovlap = (OVERLAPPED *)WatchBuffer;
      auto fni = (FILE_NOTIFY_INFORMATION *)(ovlap + 1);
      const DWORD buffer_size = win_get_watch_notify_buffer_size();

      BOOL watch_folders = (is_folder and (Flags & MFF_DEEP)) ? TRUE : FALSE;

      DWORD empty;
      if (not ReadDirectoryChangesW(*Handle, fni, buffer_size, watch_folders, nflags, &empty, ovlap, nullptr)) {
         auto error = GetLastError();
         CloseHandle(*Handle);
         *Handle = nullptr;
         return (error IS ERROR_ACCESS_DENIED) ? ERR::NoPermission : ERR::SystemCall;
      }

      *WinFlags = nflags | ((watch_folders) ? WATCH_NOTIFY_SUBTREE : 0);
      return ERR::Okay;
   }
   else {
      *Handle = nullptr;

      switch (GetLastError()) {
         case ERROR_FILE_NOT_FOUND: return ERR::FileNotFound;
         case ERROR_PATH_NOT_FOUND: return ERR::FileNotFound;
         case ERROR_ACCESS_DENIED:  return ERR::NoPermission;
         default: return ERR::SystemCall;
      }
   }
}

//********************************************************************************************************************

extern "C" ERR winReadChanges(HANDLE Handle, APTR WatchBuffer, int NotifyFlags, char *PathOutput, int PathSize, int *Status)
{
   if ((not Handle) or (not WatchBuffer) or (not PathOutput) or (PathSize < 2) or (not Status)) return ERR::Args;

   DWORD bytes_out = 0;
   auto ovlap = (OVERLAPPED *)WatchBuffer;
   auto fni = (FILE_NOTIFY_INFORMATION *)(ovlap + 1);
   DWORD watch_flags = NotifyFlags & (~WATCH_NOTIFY_SUBTREE);
   BOOL watch_folders = (NotifyFlags & WATCH_NOTIFY_SUBTREE) ? TRUE : FALSE;
   const DWORD buffer_size = win_get_watch_notify_buffer_size();
   const DWORD header_size = FIELD_OFFSET(FILE_NOTIFY_INFORMATION, FileName);
   const DWORD max_filename_bytes = buffer_size - header_size;

   *Status = 0;
   PathOutput[0] = '\0';

   // Changes that cannot be reported individually are reported as one event with no path and a Status of zero, which
   // tells the client that the content changed in an unknown way and must be scanned again.  Silently discarding
   // them leaves the client out of step with the file system.

   auto report_unknown_change = [&]() -> ERR {
      PathOutput[0] = '\0';
      *Status = 0;
      auto rearm_error = win_rearm_watch_request(Handle, ovlap, fni, watch_folders, watch_flags);
      if (rearm_error != ERR::Okay) return rearm_error;
      return ERR::Okay;
   };

   if (not GetOverlappedResult(Handle, ovlap, &bytes_out, false)) {
      DWORD error = GetLastError();
      if (error IS ERROR_IO_INCOMPLETE or error IS ERROR_IO_PENDING) {
         return ERR::NothingDone;
      }
      else if (error IS ERROR_NOTIFY_ENUM_DIR) return report_unknown_change(); // The system's change buffer overflowed
      else return ERR::SystemCall;
   }

   // A completed request with no data means that the change buffer overflowed and its content was discarded.

   if (not bytes_out) return report_unknown_change();

   if (bytes_out < header_size) return report_unknown_change();

   // An entry with no action is one that was already processed, which cannot be the case for a request that is still
   // being read: remaining entries are moved to the start of the buffer and the request is re-armed after the last.

   if ((not fni->Action) or (fni->FileNameLength > max_filename_bytes)) return report_unknown_change();

   DWORD required_size = header_size + fni->FileNameLength;
   if (required_size > bytes_out) return report_unknown_change();

   // Process the first notification in the buffer
   if (fni->FileNameLength > 0) {
      DWORD filename_length_chars = fni->FileNameLength / sizeof(WCHAR);

      int result = WideCharToMultiByte(CP_UTF8, 0, fni->FileName, filename_length_chars, PathOutput, PathSize - 1, nullptr, nullptr);
      if (result <= 0 or result >= PathSize) return report_unknown_change();
      PathOutput[result] = 0;
   }

   // Map Windows actions to MFF flags more accurately
   switch (fni->Action) {
      case FILE_ACTION_ADDED:             *Status = MFF_CREATE; break;
      case FILE_ACTION_REMOVED:           *Status = MFF_DELETE; break;
      case FILE_ACTION_MODIFIED:          *Status = MFF_MODIFY; break;
      case FILE_ACTION_RENAMED_OLD_NAME:  *Status = MFF_MOVED; break;
      case FILE_ACTION_RENAMED_NEW_NAME:  *Status = MFF_MOVED; break;
      default: *Status = 0; break;
   }

   // Clear the processed notification to prevent reprocessing
   DWORD action = fni->Action;
   fni->Action = 0;

   // Handle multiple notifications in buffer if present
   if (fni->NextEntryOffset > 0 and fni->NextEntryOffset < bytes_out) {
      // Move remaining notifications to the beginning of the buffer
      DWORD remaining_size = bytes_out - fni->NextEntryOffset;
      if (remaining_size > 0 and remaining_size < bytes_out) {
         memmove(fni, (BYTE *)fni + fni->NextEntryOffset, remaining_size);
         memset((BYTE *)fni + remaining_size, 0, bytes_out - remaining_size); // Zero out the rest of the buffer
      }
   }
   else { // No more notifications, clear the buffer and re-subscribe
      auto rearm_error = win_rearm_watch_request(Handle, ovlap, fni, watch_folders, watch_flags);
      if (rearm_error != ERR::Okay) return rearm_error;
   }

   return (action != 0) ? ERR::Okay : ERR::NothingDone;
}

//********************************************************************************************************************

extern "C" int winSetFileTime(STRING Location, bool Folder, int16_t Year, int16_t Month, int16_t Day, int16_t Hour, int16_t Minute, int16_t Second)
{
   SYSTEMTIME time;
   FILETIME filetime, localtime;

   int flags = FILE_ATTRIBUTE_NORMAL, rw;
   if (Folder) {
      rw = FILE_SHARE_WRITE;
      flags |= FILE_FLAG_BACKUP_SEMANTICS;
   }
   else rw = FILE_SHARE_READ|FILE_SHARE_WRITE;

   if (auto handle = CreateFile(Location, GENERIC_WRITE, rw, nullptr,
         OPEN_EXISTING, flags, nullptr); handle != INVALID_HANDLE_VALUE) {
      time.wYear         = Year;
      time.wMonth        = Month;
      time.wDayOfWeek    = 0;
      time.wDay          = Day;
      time.wHour         = Hour;
      time.wMinute       = Minute;
      time.wSecond       = Second;
      time.wMilliseconds = 0;

      SystemTimeToFileTime(&time, &localtime);
      LocalFileTimeToFileTime(&localtime, &filetime);

      int err = SetFileTime(handle, &filetime, &filetime, &filetime);
      CloseHandle(handle);
      if (err) return 1;
   }

   return 0;
}

//********************************************************************************************************************

extern "C" void winFindClose(HANDLE Handle)
{
   FindClose(Handle);
}

//********************************************************************************************************************

extern "C" int winReadKey(LPCSTR Key, LPCSTR Value, LPBYTE Buffer, int Length)
{
   HKEY handle;
   int err = 0;
   DWORD length = Length;
   if (RegOpenKeyEx(HKEY_LOCAL_MACHINE, Key, 0, KEY_READ, &handle) IS ERROR_SUCCESS) {
      if (RegQueryValueEx(handle, Value, 0, 0, Buffer, &length) IS ERROR_SUCCESS) {
         err = length-1;
      }
      RegCloseKey(handle);
   }
   return err;
}

//********************************************************************************************************************

extern "C" int winReadRootKey(LPCSTR Key, LPCSTR Value, LPBYTE Buffer, int Length)
{
   HKEY handle;
   int err = 0;
   DWORD length = Length;
   if (RegOpenKeyEx(HKEY_CLASSES_ROOT, Key, 0, KEY_READ, &handle) IS ERROR_SUCCESS) {
      if (RegQueryValueEx(handle, Value, 0, 0, Buffer, &length) IS ERROR_SUCCESS) {
         err = length-1;
      }
      RegCloseKey(handle);
   }
   return err;
}

//********************************************************************************************************************

extern "C" int winGetUserName(STRING Buffer, int Length)
{
   if ((not Buffer) or (Length <= 0)) return 0;
   if (Length > MAX_USERNAME) Length = MAX_USERNAME;

   DWORD len = Length;
   auto result = GetUserName(Buffer, &len);
   if ((not result) or (not len)) return 0;

   Buffer[len - 1] = 0;
   return len - 1;
}

//********************************************************************************************************************

extern "C" int winGetUserFolder(STRING Buffer, int Size)
{
   LPITEMIDLIST list;
   char path[MAX_PATH];
   int i = 0;
   if (SHGetSpecialFolderLocation(nullptr, CSIDL_APPDATA, &list) IS NOERROR) {
      if (SHGetPathFromIDList(list, path)) {
         for (i=0; (i < Size-1) and (path[i]); i++) Buffer[i] = path[i];
         if (Buffer[i-1] != '\\') Buffer[i++] = '\\';
         Buffer[i] = 0;
      }

      LPMALLOC malloc;
      if (SHGetMalloc(&malloc) IS NOERROR) { // An awkward (but necessary) method for freeing folder string
         malloc->Free(list);
         malloc->Release();
      }
   }
   return i;
}

//********************************************************************************************************************

static void set_open_errno(DWORD Error)
{
   switch (Error) {
      case ERROR_FILE_EXISTS:
      case ERROR_ALREADY_EXISTS:        errno = EEXIST; break;
      case ERROR_FILE_NOT_FOUND:
      case ERROR_PATH_NOT_FOUND:        errno = ENOENT; break;
      case ERROR_ACCESS_DENIED:
      case ERROR_SHARING_VIOLATION:
      case ERROR_LOCK_VIOLATION:        errno = EACCES; break;
      case ERROR_FILENAME_EXCED_RANGE:  errno = ENAMETOOLONG; break;
      case ERROR_INVALID_PARAMETER:
      case ERROR_INVALID_NAME:          errno = EINVAL; break;
      case ERROR_TOO_MANY_OPEN_FILES:   errno = EMFILE; break;
      default:                          errno = EIO; break;
   }
}

// Open a host file with delete sharing so that POSIX-style replacement can preserve existing readers on Windows.

extern "C" int winOpenFile(CSTRING Location, int OpenFlags, int Permissions)
{
   (void)Permissions;

   if (not Location) {
      errno = EINVAL;
      return -1;
   }

   auto location = win_utf8_to_wide(Location);
   if (location.empty()) {
      errno = EINVAL;
      return -1;
   }

   DWORD access;
   if (OpenFlags & O_RDWR) access = GENERIC_READ|GENERIC_WRITE;
   else if (OpenFlags & O_WRONLY) access = GENERIC_WRITE;
   else access = GENERIC_READ;

   DWORD creation;
   if ((OpenFlags & O_CREAT) and (OpenFlags & O_EXCL)) creation = CREATE_NEW;
   else if ((OpenFlags & O_CREAT) and (OpenFlags & O_TRUNC)) creation = CREATE_ALWAYS;
   else if (OpenFlags & O_CREAT) creation = OPEN_ALWAYS;
   else if (OpenFlags & O_TRUNC) creation = TRUNCATE_EXISTING;
   else creation = OPEN_EXISTING;

   auto handle = CreateFileW(location.c_str(), access, FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE, nullptr,
      creation, FILE_ATTRIBUTE_NORMAL, nullptr);
   if (handle IS INVALID_HANDLE_VALUE) {
      set_open_errno(GetLastError());
      return -1;
   }

   int descriptor_flags = OpenFlags & (O_APPEND|O_RDONLY|O_WRONLY|O_RDWR|O_BINARY|O_TEXT);
   int descriptor = _open_osfhandle((intptr_t)handle, descriptor_flags);
   if (descriptor IS -1) CloseHandle(handle);
   return descriptor;
}

//********************************************************************************************************************

struct WinRenameInfo {
   DWORD Flags;
   HANDLE RootDirectory;
   DWORD FileNameLength;
   WCHAR FileName[1];
};

constexpr DWORD WIN_FILE_RENAME_REPLACE_IF_EXISTS = 0x00000001;
constexpr DWORD WIN_FILE_RENAME_POSIX_SEMANTICS = 0x00000002;
constexpr int WIN_FILE_RENAME_INFO_EX = 22;
constexpr int WIN_RENAME_ATTEMPTS = 5;

static std::atomic_bool glPosixRenameSupported = true;

static bool retryable_rename_error(DWORD Error)
{
   return (Error IS ERROR_ACCESS_DENIED) or (Error IS ERROR_SHARING_VIOLATION) or (Error IS ERROR_LOCK_VIOLATION);
}

static DWORD win_rename_file(CSTRING OldName, CSTRING NewName)
{
   std::string old_path(OldName);
   std::string new_path(NewName);
   trim_trailing_separators(old_path);
   trim_trailing_separators(new_path);

   auto old_name = win_utf8_to_wide(old_path);
   auto new_name = win_utf8_to_wide(new_path);
   if (old_name.empty() or new_name.empty()) return ERROR_INVALID_NAME;

   for (int attempt = 0; attempt < WIN_RENAME_ATTEMPTS; attempt++) {
      DWORD error = ERROR_SUCCESS;

      if (glPosixRenameSupported.load(std::memory_order_relaxed)) {
         auto handle = CreateFileW(old_name.c_str(), DELETE,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
         if (handle IS INVALID_HANDLE_VALUE) error = GetLastError();
         else {
            const size_t name_size = new_name.size() * sizeof(WCHAR);
            std::vector<uint8_t> buffer(offsetof(WinRenameInfo, FileName) + name_size + sizeof(WCHAR));
            auto info = (WinRenameInfo *)buffer.data();
            info->Flags = WIN_FILE_RENAME_REPLACE_IF_EXISTS|WIN_FILE_RENAME_POSIX_SEMANTICS;
            info->RootDirectory = nullptr;
            info->FileNameLength = DWORD(name_size);
            memcpy(info->FileName, new_name.c_str(), name_size + sizeof(WCHAR));

            if (SetFileInformationByHandle(handle, FILE_INFO_BY_HANDLE_CLASS(WIN_FILE_RENAME_INFO_EX), info,
                  DWORD(buffer.size()))) {
               CloseHandle(handle);
               return ERROR_SUCCESS;
            }

            error = GetLastError();
            CloseHandle(handle);
            if ((error IS ERROR_INVALID_PARAMETER) or (error IS ERROR_NOT_SUPPORTED) or
                (error IS ERROR_INVALID_FUNCTION)) {
               if (error IS ERROR_INVALID_PARAMETER) glPosixRenameSupported.store(false, std::memory_order_relaxed);
               if (MoveFileExW(old_name.c_str(), new_name.c_str(), MOVEFILE_REPLACE_EXISTING)) return ERROR_SUCCESS;
               error = GetLastError();
            }
         }
      }
      else {
         if (MoveFileExW(old_name.c_str(), new_name.c_str(), MOVEFILE_REPLACE_EXISTING)) return ERROR_SUCCESS;
         error = GetLastError();
      }

      if (not retryable_rename_error(error) or (attempt + 1 IS WIN_RENAME_ATTEMPTS)) return error;
      Sleep(DWORD(1 << attempt));
   }

   return ERROR_GEN_FAILURE;
}

static ERR convert_rename_error(DWORD Error)
{
   switch (Error) {
      case ERROR_SUCCESS:           return ERR::Okay;
      case ERROR_FILE_NOT_FOUND:
      case ERROR_PATH_NOT_FOUND:    return ERR::FileNotFound;
      case ERROR_ACCESS_DENIED:     return ERR::NoPermission;
      case ERROR_SHARING_VIOLATION:
      case ERROR_LOCK_VIOLATION:    return ERR::InUse;
      case ERROR_NOT_SAME_DEVICE:
      case ERROR_NOT_SUPPORTED:     return ERR::NoSupport;
      case ERROR_DISK_FULL:         return ERR::OutOfSpace;
      default:                      return ERR::Failed;
   }
}

extern "C" ERR winRenameFile(CSTRING OldName, CSTRING NewName)
{
   if ((not OldName) or (not NewName)) return ERR::NullArgs;
   return convert_rename_error(win_rename_file(OldName, NewName));
}

//********************************************************************************************************************

extern "C" int winMoveFile(STRING oldname, STRING newname)
{
   if (win_rename_file(oldname, newname) IS ERROR_SUCCESS) return 1;

   auto old_name = win_utf8_to_wide(oldname);
   auto new_name = win_utf8_to_wide(newname);
   if (old_name.empty() or new_name.empty()) return 0;
   return MoveFileExW(old_name.c_str(), new_name.c_str(), MOVEFILE_REPLACE_EXISTING|MOVEFILE_COPY_ALLOWED);
}

//********************************************************************************************************************

extern "C" int winSetEOF(CSTRING Location, __int64 Size)
{
   HANDLE handle;
   LARGE_INTEGER li;

   li.QuadPart = Size;
   if ((handle = CreateFile(Location, GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ|FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) != INVALID_HANDLE_VALUE) {
      li.LowPart = SetFilePointer(handle, li.LowPart, &li.HighPart, FILE_BEGIN);

      if (li.LowPart IS INVALID_SET_FILE_POINTER and GetLastError() != NO_ERROR) {
         printerror();
      }
      else if (SetEndOfFile(handle)) {
         CloseHandle(handle);
         return 1;
      }
      else printerror();

      CloseHandle(handle);
   }
   else printerror();
   return 0;
}

//********************************************************************************************************************

extern "C" int winGetLogicalDrives(void)
{
   return GetLogicalDrives();
}

//********************************************************************************************************************

extern "C" int winGetLogicalDriveStrings(STRING Buffer, int Length)
{
   return GetLogicalDriveStrings(Length, Buffer);
}

//********************************************************************************************************************

extern ERR winGetVolumeInformation(STRING Volume, std::string &Label, std::string &FileSystem, int &Type)
{
   char label_buffer[80] = { 0 };
   char fs_buffer[32] = { 0 };

   switch (GetDriveType(Volume)) {
      case DRIVE_CDROM:     Type = DRIVETYPE_CDROM; break;
      case DRIVE_FIXED:     Type = DRIVETYPE_FIXED; break;
      case DRIVE_REMOVABLE: Type = DRIVETYPE_REMOVABLE; break;
      case DRIVE_REMOTE:    Type = DRIVETYPE_NETWORK; break;
      default: Type = 0;
   }

   if (GetVolumeInformation(Volume, label_buffer, sizeof(label_buffer), nullptr, nullptr, nullptr, fs_buffer, sizeof(fs_buffer))) {
      if (label_buffer[0]) Label.assign(label_buffer);
      if (fs_buffer[0]) FileSystem.assign(fs_buffer);
   }

   if (Type IS DRIVETYPE_REMOVABLE) {
      char drive[] = "\\\\?\\X:";
      drive[4] = Volume[0];
      if (auto hDevice = CreateFile(drive, 0, FILE_SHARE_READ|FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr); hDevice != INVALID_HANDLE_VALUE) {
         char buffer[1024];
         DWORD dwOutBytes;
         STORAGE_PROPERTY_QUERY query = { .PropertyId = StorageDeviceProperty, .QueryType = PropertyStandardQuery };
         if (DeviceIoControl(hDevice, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), buffer, sizeof(buffer), &dwOutBytes, (LPOVERLAPPED)nullptr)) {
            auto info = (PSTORAGE_DEVICE_DESCRIPTOR)buffer;
            if (info->BusType IS BusTypeUsb) Type = DRIVETYPE_USB;
         }
         CloseHandle(hDevice);
      }
   }

   return ERR::Okay;
}

//********************************************************************************************************************

extern "C" int winTestLocation(CSTRING Location, int8_t CaseSensitive)
{
   if (not Location) return 0;

   const std::string_view location(Location);
   if (location.empty()) return 0;

   const auto is_path_separator = [](const char Value) {
      return (Value IS '/') or (Value IS '\\');
   };

   const auto filename_start = [is_path_separator](std::string_view Path, size_t End) {
      while ((End > 0) and (not is_path_separator(Path[End - 1]))) End--;
      return End;
   };

   if (is_path_separator(location.back())) {
      if (location.size() IS 3) {
         // Checking for the existence of a drive letter - does not necessarily mean that there is media in the device.

         char volname[60], fsname[40];
         DWORD volserial, maxcomp, fileflags;

         if (GetVolumeInformation(Location, volname, sizeof(volname), &volserial, &maxcomp, &fileflags, fsname,
            sizeof(fsname))) {
            return LOC_DIRECTORY;
         }
         else return 0;
      }
      else {
         // We have been asked to check for the explicit existence of a folder.

         auto result = 0;
         auto found = false;
         WIN32_FIND_DATA find;
         const std::string folder_path(location.data(), location.size() - 1);

         if (auto handle = FindFirstFile(folder_path.c_str(), &find); handle != INVALID_HANDLE_VALUE) {
            found = true;
            if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) result = LOC_DIRECTORY;
            else while (FindNextFile(handle, &find)) {
               if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                  result = LOC_DIRECTORY;
                  break;
               }
            }
            FindClose(handle);
         }

         if (CaseSensitive) {
            // Check that the filename of the given location matches that of the actual name set on the file system.

            if (found and result) {
               const auto name_start = filename_start(folder_path, folder_path.size());
               if (not (folder_path.substr(name_start) IS std::string_view(find.cFileName))) {
                  result = 0; // Not a case sensitive match
               }
            }
            else result = 0;
         }
         return result;
      }
   }

   WIN32_FIND_DATA find;
   if (auto handle = FindFirstFile(Location, &find); handle != INVALID_HANDLE_VALUE) {
      int result;

      if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
         result = LOC_DIRECTORY;
      }
      else result = LOC_FILE;

      FindClose(handle);

      if (CaseSensitive) {
         // Check that the filename of the given location matches that of the actual name set on the file system.

         const auto name_start = filename_start(location, location.size());
         if (not (location.substr(name_start) IS std::string_view(find.cFileName))) {
            return 0; // Not a case sensitive match
         }
      }

      return result;
   }
   else return 0;
}

//********************************************************************************************************************
// Helper function to remove read-only attribute and delete a file

static ERR grant_delete_access(CSTRING Path, bool Folder)
{
   HANDLE token = nullptr;
   if (not OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return ERR::NoPermission;

   DWORD token_size = 0;
   GetTokenInformation(token, TokenUser, nullptr, 0, &token_size);
   if (not (GetLastError() IS ERROR_INSUFFICIENT_BUFFER)) {
      CloseHandle(token);
      return ERR::SystemCall;
   }

   std::vector<uint8_t> token_buffer(token_size);
   if (not GetTokenInformation(token, TokenUser, token_buffer.data(), token_size, &token_size)) {
      CloseHandle(token);
      return ERR::SystemCall;
   }
   CloseHandle(token);

   auto token_user = (TOKEN_USER *)token_buffer.data();

   PACL old_dacl = nullptr;
   PACL new_dacl = nullptr;
   PSECURITY_DESCRIPTOR security = nullptr;

   auto result = GetNamedSecurityInfoA((LPSTR)Path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
      &old_dacl, nullptr, &security);
   if (not (result IS ERROR_SUCCESS)) return ERR::NoPermission;

   EXPLICIT_ACCESSA access;
   memset(&access, 0, sizeof(access));
   access.grfAccessPermissions = DELETE;
   access.grfAccessMode        = GRANT_ACCESS;
   access.grfInheritance       = Folder ? SUB_CONTAINERS_AND_OBJECTS_INHERIT : NO_INHERITANCE;
   access.Trustee.TrusteeForm  = TRUSTEE_IS_SID;
   access.Trustee.TrusteeType  = TRUSTEE_IS_USER;
   access.Trustee.ptstrName    = (LPSTR)token_user->User.Sid;

   result = SetEntriesInAclA(1, &access, old_dacl, &new_dacl);
   if (result IS ERROR_SUCCESS) {
      result = SetNamedSecurityInfoA((LPSTR)Path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
         new_dacl, nullptr);
   }

   if (new_dacl) LocalFree(new_dacl);
   if (security) LocalFree(security);

   if (result IS ERROR_SUCCESS) return ERR::Okay;
   else return ERR::NoPermission;
}

//********************************************************************************************************************

static ERR delete_file_helper(const std::string &FilePath)
{
   if (auto attrib = GetFileAttributes(FilePath.c_str()); attrib != INVALID_FILE_ATTRIBUTES) {
      if (attrib & FILE_ATTRIBUTE_READONLY) {
         attrib &= ~FILE_ATTRIBUTE_READONLY;
         SetFileAttributes(FilePath.c_str(), attrib);
      }
   }

   if (DeleteFileA(FilePath.c_str())) return ERR::Okay;

   auto error = GetLastError();
   if (error IS ERROR_ACCESS_DENIED) {
      if (!grant_delete_access(FilePath.c_str(), false)) {
         if (DeleteFileA(FilePath.c_str())) return ERR::Okay;
         error = GetLastError();
      }
   }

   switch (error) {
      case ERROR_ACCESS_DENIED: return ERR::NoPermission;
      case ERROR_FILE_NOT_FOUND:
      case ERROR_PATH_NOT_FOUND: return ERR::FileNotFound;
      default: return ERR::SystemCall;
   }
}

//********************************************************************************************************************
// Helper function to remove directory after clearing read-only attribute

static ERR delete_directory_helper(const std::string &DirPath)
{
   if (auto attrib = GetFileAttributes(DirPath.c_str()); attrib != INVALID_FILE_ATTRIBUTES) {
      if (attrib & FILE_ATTRIBUTE_READONLY) {
         attrib &= ~FILE_ATTRIBUTE_READONLY;
         SetFileAttributes(DirPath.c_str(), attrib);
      }
   }

   if (RemoveDirectory(DirPath.c_str())) return ERR::Okay;

   auto error = GetLastError();
   if (error IS ERROR_ACCESS_DENIED) {
      if (!grant_delete_access(DirPath.c_str(), true)) {
         if (RemoveDirectory(DirPath.c_str())) return ERR::Okay;
         error = GetLastError();
      }
   }

   switch (error) {
      case ERROR_ACCESS_DENIED: return ERR::NoPermission;
      case ERROR_FILE_NOT_FOUND:
      case ERROR_PATH_NOT_FOUND: return ERR::FileNotFound;
      default: return ERR::SystemCall;
   }
}

//********************************************************************************************************************
// The Path must not include a trailing slash.

extern ERR delete_tree(std::string &Path, FUNCTION *Callback, struct FileFeedback *Feedback)
{
   if ((Callback) and (Feedback)) {
      Feedback->Path = Path.data();
      auto result = CALL_FEEDBACK(Callback, Feedback);
      if (result IS FFR::ABORT) return ERR::Cancelled;
      else if (result IS FFR::SKIP) return ERR::Okay;
   }

   WIN32_FIND_DATA find;
   auto path_size = Path.size();
   Path.append("\\*");
   auto handle = FindFirstFile(Path.c_str(), &find);
   Path.pop_back();

   if (handle != INVALID_HANDLE_VALUE) {
      int cont = 1;
      while (cont) {
         if ((find.cFileName[0] IS '.') and (find.cFileName[1] IS 0));
         else if ((find.cFileName[0] IS '.') and (find.cFileName[1] IS '.') and (find.cFileName[2] IS 0));
         else {
            Path.resize(path_size + 1);
            Path.append(find.cFileName);

            if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
               if (auto result = delete_tree(Path, Callback, Feedback); result != ERR::Okay) {
                  FindClose(handle);
                  return result;
               }
            }
            else if (auto result = delete_file_helper(Path); result != ERR::Okay) {
               FindClose(handle);
               return result;
            }
         }

         cont = FindNextFile(handle, &find);
      }

      FindClose(handle);
   }

   Path.resize(path_size);

   // Remove the file/folder itself using helper functions

   auto attrib = GetFileAttributes(Path.c_str());
   if (attrib != INVALID_FILE_ATTRIBUTES) {
      if (attrib & FILE_ATTRIBUTE_DIRECTORY) return delete_directory_helper(Path);
      else return delete_file_helper(Path);
   }
   else return ERR::FileNotFound;
}

//********************************************************************************************************************

extern "C" HANDLE winFindDirectory(STRING Location, HANDLE *Handle, STRING Result)
{
   WIN32_FIND_DATA find;
   int i;

   if (*Handle) {
      while (FindNextFile(*Handle, &find)) {
         if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            for (i=0; find.cFileName[i]; i++) Result[i] = find.cFileName[i];
            Result[i] = 0;
            return *Handle;
         }
      }

      FindClose(*Handle);
   }
   else if ((*Handle = FindFirstFile(Location, &find)) != INVALID_HANDLE_VALUE) {
      do {
         if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            for (i=0; find.cFileName[i]; i++) Result[i] = find.cFileName[i];
            Result[i] = 0;
            return *Handle;
         }
      } while (FindNextFile(*Handle, &find));

      FindClose(*Handle);
   }

   *Handle = nullptr;
   return nullptr;
}

//********************************************************************************************************************

extern "C" HANDLE winFindFile(CSTRING Location, HANDLE *Handle, STRING Result)
{
   WIN32_FIND_DATA find;
   int i;

   if (*Handle) {
      while (FindNextFile(*Handle, &find)) {
         if (not (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            for (i=0; find.cFileName[i]; i++) Result[i] = find.cFileName[i];
            Result[i] = 0;
            return *Handle;
         }
      }
      FindClose(*Handle);
   }
   else if ((*Handle = FindFirstFile(Location, &find)) != INVALID_HANDLE_VALUE) {
      do {
         if (not (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            for (i=0; find.cFileName[i]; i++) Result[i] = find.cFileName[i];
            Result[i] = 0;
            return *Handle;
         }
      } while (FindNextFile(*Handle, &find));

      FindClose(*Handle);
   }

   *Handle = nullptr;
   return nullptr;
}

/*********************************************************************************************************************
** Used by fs_scandir()
*/

extern "C" int winScan(HANDLE *Handle, CSTRING Path, std::string &Name, long long *Size, struct DateTime *CreateTime,
   struct DateTime *WriteTime, int8_t *Dir, int8_t *Hidden, int8_t *ReadOnly, int8_t *Archive)
{
   WIN32_FIND_DATA find;
   int i;

   while (true) {
      if (*Handle IS (HANDLE)-1) {
         *Handle = FindFirstFile(Path, &find);
         if (*Handle IS INVALID_HANDLE_VALUE) return 0;
      }
      else if (not FindNextFile(*Handle, &find)) return 0;

      if ((find.cFileName[0] IS '.') and (find.cFileName[1] IS 0)) continue;
      if ((find.cFileName[0] IS '.') and (find.cFileName[1] IS '.') and (find.cFileName[2] IS 0)) continue;

      if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
         *Dir = true;
         *Size = 0;
      }
      else {
         *Dir = false;
         *Size = (find.nFileSizeHigh * (MAXDWORD+1)) + find.nFileSizeLow;
      }

      if (find.dwFileAttributes & (FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_HIDDEN)) *Hidden = true;
      else *Hidden = false;

      if (find.dwFileAttributes & FILE_ATTRIBUTE_READONLY) *ReadOnly = true;
      else *ReadOnly = false;

      if (find.dwFileAttributes & FILE_ATTRIBUTE_ARCHIVE) *Archive = true;
      else *Archive = false;

      Name.assign(find.cFileName);

      if (CreateTime) convert_time(&find.ftCreationTime, CreateTime);
      if (WriteTime) convert_time(&find.ftLastWriteTime, WriteTime);
      //if (LastAccessTime) convert_time(&find.ftLastAccessTime, LastAccessTime); // Last access time is not dependable despite it being a feature...

      return 1;
   }

   return 0;
}

//********************************************************************************************************************

extern "C" int winSetAttrib(CSTRING Path, int Flags)
{
   auto attrib = GetFileAttributes(Path);
   if (attrib IS INVALID_FILE_ATTRIBUTES) return 1;

   if (Flags & PERMIT_HIDDEN) attrib |= FILE_ATTRIBUTE_HIDDEN;
   else attrib &= ~FILE_ATTRIBUTE_HIDDEN;

   if (Flags & PERMIT_ARCHIVE) attrib |= FILE_ATTRIBUTE_ARCHIVE;
   else attrib &= ~FILE_ATTRIBUTE_ARCHIVE;

   if (Flags & PERMIT_WRITE) attrib &= ~FILE_ATTRIBUTE_READONLY;
   else attrib |= FILE_ATTRIBUTE_READONLY;

   SetFileAttributes(Path, attrib);

   return 0;
}

//********************************************************************************************************************

extern "C" void winGetAttrib(CSTRING Path, int *Flags)
{
   *Flags = 0;

   auto attrib = GetFileAttributes(Path);
   if (attrib IS INVALID_FILE_ATTRIBUTES) return;

   if (attrib & FILE_ATTRIBUTE_HIDDEN)   *Flags |= PERMIT_HIDDEN;
   if (attrib & FILE_ATTRIBUTE_ARCHIVE)  *Flags |= PERMIT_ARCHIVE;
   if (attrib & FILE_ATTRIBUTE_OFFLINE)  *Flags |= PERMIT_OFFLINE;

   if (attrib & FILE_ATTRIBUTE_READONLY) *Flags |= PERMIT_READ;
   else *Flags |= PERMIT_READ|PERMIT_WRITE;
}

//********************************************************************************************************************

extern "C" int winFileInfo(CSTRING Path, size_t *Size, struct DateTime *Time, int8_t *Folder)
{
   if (not Path) return 0;

   int len;
   for (len=0; Path[len]; len++);
   if (len < 1) return 0;

   WIN32_FIND_DATA find;
   HANDLE handle;

   if ((Path[len-1] IS '/') or (Path[len-1] IS '\\')) {
      std::string short_path(Path, len-1);
      handle = FindFirstFile(short_path.c_str(), &find);
   }
   else handle = FindFirstFile(Path, &find);

   if (handle IS INVALID_HANDLE_VALUE) return 0;

   if (Folder) {
      if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) *Folder = true;
      else *Folder = false;
   }

   if (Size) *Size = (find.nFileSizeHigh * (MAXDWORD+1)) + find.nFileSizeLow;

   if (Time) {
      if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
         convert_time(&find.ftCreationTime, Time);
      }
      else convert_time(&find.ftLastWriteTime, Time);
   }

   FindClose(handle);

   return 1;
}

//********************************************************************************************************************
// Returns true if the folder exists.

extern "C" int winCheckDirectoryExists(CSTRING Path)
{
   int len;

   for (len=0; Path[len]; len++);
   if (len <= 3) return 1; // Return true if the path is a drive letter

   if ((Path[0] IS '\\') and (Path[1] IS '\\')) {
      // UNC handling.  Use the widechar version of FindFirstFile() because it is required for UNC paths.

      #define SIZE_WSTR 400
      wchar_t wstr[SIZE_WSTR] = { '\\', '\\', '?', '\\', 'U', 'N', 'C', '\\' };
      int i;
      if ((i = MultiByteToWideChar(CP_UTF8, 0, Path+2, -1, wstr+8, SIZE_WSTR-12)) > 0) {
         i += 7;

         if (wstr[i-1] != '\\') wstr[i++] = '\\';
         wstr[i++] = '*';
         wstr[i] = 0;

         HANDLE handle;
         WIN32_FIND_DATAW find;
         if ((handle = FindFirstFileW(wstr, &find)) != INVALID_HANDLE_VALUE) {
            do {
               if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                  FindClose(handle);
                  return 1;
               }
               //else printf("Path exists but is not a folder.\n");

            } while (FindNextFileW(handle, &find));

            FindClose(handle);
         }
         //else printerror();
      }

      return 0;
   }
   else {
      WIN32_FIND_DATA find;
      HANDLE handle;

      if ((Path[len-1] IS '/') or (Path[len-1] IS '\\')) {
         std::string short_path(Path, len-1);
         handle = FindFirstFileA(short_path.c_str(), &find);
      }
      else handle = FindFirstFileA(Path, &find);

      if (handle != INVALID_HANDLE_VALUE) {
         do {
            if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
               FindClose(handle);
               return 1;
            }
            //else fprintf(stderr, "Path exists but is not a folder.\n");

         } while (FindNextFileA(handle, &find));

         FindClose(handle);
      }
      //else printerror();

      return 0;
   }
}

//********************************************************************************************************************
// Time zone information wrappers.

struct WindowsZoneMap {
   CSTRING IANA;
   CSTRING Windows;
};

static const WindowsZoneMap glWindowsZones[] = {
   { "Etc/UTC",                "UTC" },
   { "UTC",                    "UTC" },
   { "Etc/GMT",                "UTC" },
   { "Europe/London",          "GMT Standard Time" },
   { "Europe/Dublin",          "GMT Standard Time" },
   { "Europe/Lisbon",          "GMT Standard Time" },
   { "Europe/Berlin",          "W. Europe Standard Time" },
   { "Europe/Paris",           "Romance Standard Time" },
   { "Europe/Madrid",          "Romance Standard Time" },
   { "Europe/Rome",            "W. Europe Standard Time" },
   { "Europe/Amsterdam",       "W. Europe Standard Time" },
   { "America/New_York",       "Eastern Standard Time" },
   { "America/Detroit",        "Eastern Standard Time" },
   { "America/Chicago",        "Central Standard Time" },
   { "America/Denver",         "Mountain Standard Time" },
   { "America/Phoenix",        "US Mountain Standard Time" },
   { "America/Los_Angeles",    "Pacific Standard Time" },
   { "America/Anchorage",      "Alaskan Standard Time" },
   { "Pacific/Honolulu",       "Hawaiian Standard Time" },
   { "America/Toronto",        "Eastern Standard Time" },
   { "America/Vancouver",      "Pacific Standard Time" },
   { "America/Mexico_City",    "Central Standard Time (Mexico)" },
   { "America/Sao_Paulo",      "E. South America Standard Time" },
   { "America/Argentina/Buenos_Aires", "Argentina Standard Time" },
   { "Asia/Tokyo",             "Tokyo Standard Time" },
   { "Asia/Shanghai",          "China Standard Time" },
   { "Asia/Hong_Kong",         "China Standard Time" },
   { "Asia/Singapore",         "Singapore Standard Time" },
   { "Asia/Seoul",             "Korea Standard Time" },
   { "Asia/Kolkata",           "India Standard Time" },
   { "Asia/Dubai",             "Arabian Standard Time" },
   { "Australia/Sydney",       "AUS Eastern Standard Time" },
   { "Australia/Melbourne",    "AUS Eastern Standard Time" },
   { "Australia/Perth",        "W. Australia Standard Time" },
   { "Pacific/Auckland",       "New Zealand Standard Time" },
   { nullptr,                   nullptr }
};

//********************************************************************************************************************

static bool win_string_iequals(std::string_view Left, CSTRING Right)
{
   if (not Right) return false;
   const auto right_len = strlen(Right);
   return (Left.size() IS right_len) and (_strnicmp(Left.data(), Right, right_len) IS 0);
}

//********************************************************************************************************************

static bool win_is_utc_zone(std::string_view ZoneID)
{
   return win_string_iequals(ZoneID, "UTC") or win_string_iequals(ZoneID, "Etc/UTC") or
      win_string_iequals(ZoneID, "Etc/GMT") or win_string_iequals(ZoneID, "GMT") or
      win_string_iequals(ZoneID, "Zulu");
}

//********************************************************************************************************************

static int64_t win_utc_year_start_us(const int Year)
{
   auto day = std::chrono::sys_days(std::chrono::year(Year) / std::chrono::January / 1);
   return int64_t(std::chrono::duration_cast<std::chrono::microseconds>(day.time_since_epoch()).count());
}

//********************************************************************************************************************

static void win_fill_utc_timezone_info(rkTimeZoneInfo &Info, const int StartYear, const int EndYear, const int IsLocal,
   const int IsFallback)
{
   Info = rkTimeZoneInfo();
   Info.ZoneID             = "UTC";
   Info.NativeID           = "UTC";
   Info.Source             = "utc";
   Info.BaseOffset         = 0;
   Info.StartYear          = StartYear;
   Info.EndYear            = EndYear;
   Info.IsLocal            = IsLocal;
   Info.IsFallback         = IsFallback;
}

//********************************************************************************************************************

static std::string win_wide_to_utf8(const wchar_t *Text)
{
   if ((not Text) or (not Text[0])) return {};

   const int size = WideCharToMultiByte(CP_UTF8, 0, Text, -1, nullptr, 0, nullptr, nullptr);
   if (size <= 1) return {};

   std::string result(size, 0);
   WideCharToMultiByte(CP_UTF8, 0, Text, -1, result.data(), size, nullptr, nullptr);
   result.pop_back();
   return result;
}

//********************************************************************************************************************

static std::wstring win_utf8_to_wide(std::string_view Text)
{
   if (Text.empty()) return {};

   const int size = MultiByteToWideChar(CP_UTF8, 0, Text.data(), int(Text.size()), nullptr, 0);
   if (size <= 0) return {};

   std::wstring result(size, 0);
   MultiByteToWideChar(CP_UTF8, 0, Text.data(), int(Text.size()), result.data(), size);
   return result;
}

//********************************************************************************************************************

extern "C" ERR winOpenURI(const std::string_view &URI)
{
   const auto uri = win_utf8_to_wide(URI);
   if (uri.empty()) return ERR::InvalidURI;

   const auto result = intptr_t(ShellExecuteW(nullptr, L"open", uri.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
   if (result > 32) return ERR::Okay;

   switch(result) {
      case SE_ERR_FNF:
      case SE_ERR_PNF:
      case SE_ERR_DLLNOTFOUND:
         return ERR::FileNotFound;
      case SE_ERR_ACCESSDENIED:
         return ERR::NoPermission;
      case SE_ERR_OOM:
         return ERR::NoMemory;
      case SE_ERR_ASSOCINCOMPLETE:
      case SE_ERR_NOASSOC:
         return ERR::NoSupport;
      default:
         return ERR::SystemCall;
   }
}

//********************************************************************************************************************

static CSTRING win_windows_id_from_iana(std::string_view ZoneID)
{
   for (auto map = glWindowsZones; map->IANA; map++) {
      if (win_string_iequals(ZoneID, map->IANA)) return map->Windows;
   }

   return nullptr;
}

//********************************************************************************************************************

static CSTRING win_iana_from_windows_id(std::string_view NativeID)
{
   for (auto map = glWindowsZones; map->IANA; map++) {
      if (win_string_iequals(NativeID, map->Windows)) return map->IANA;
   }

   return nullptr;
}

//********************************************************************************************************************

static bool win_find_timezone(std::string_view NativeID, DYNAMIC_TIME_ZONE_INFORMATION &Zone)
{
   const auto native_wide = win_utf8_to_wide(NativeID);
   if (native_wide.empty()) return false;
   if (native_wide.size() >= std::size(Zone.TimeZoneKeyName)) return false;

   memset(&Zone, 0, sizeof(Zone));
   wcscpy_s(Zone.TimeZoneKeyName, std::size(Zone.TimeZoneKeyName), native_wide.c_str());
   return true;
}

//********************************************************************************************************************

static int win_timezone_offset_seconds(const LONG Bias, const LONG Adjustment)
{
   return -int(Bias + Adjustment) * 60;
}

//********************************************************************************************************************

static int win_last_day_of_month(const int Year, const int Month)
{
   auto last = std::chrono::year_month_day_last(std::chrono::year(Year) / std::chrono::month(unsigned(Month)) /
      std::chrono::last);
   return int(unsigned(last.day()));
}

//********************************************************************************************************************

static bool win_transition_local_us(const int Year, const SYSTEMTIME &Rule, int64_t &LocalTime)
{
   if (Rule.wMonth IS 0) return false;

   const auto first_day = std::chrono::sys_days(std::chrono::year(Year) / std::chrono::month(Rule.wMonth) / 1);
   const auto first_weekday = std::chrono::weekday(first_day).c_encoding();
   int day = 1 + int((7 + int(Rule.wDayOfWeek) - int(first_weekday)) % 7) + (int(Rule.wDay) - 1) * 7;

   const int month_days = win_last_day_of_month(Year, int(Rule.wMonth));
   if (day > month_days) day -= 7;

   LocalTime = int64_t(std::chrono::duration_cast<std::chrono::microseconds>(first_day.time_since_epoch()).count());
   LocalTime += int64_t(day - 1) * 24LL * 60LL * 60LL * 1000000LL;
   LocalTime += int64_t(Rule.wHour) * 60LL * 60LL * 1000000LL;
   LocalTime += int64_t(Rule.wMinute) * 60LL * 1000000LL;
   LocalTime += int64_t(Rule.wSecond) * 1000000LL;
   LocalTime += int64_t(Rule.wMilliseconds) * 1000LL;
   return true;
}

//********************************************************************************************************************

static void win_add_timezone_transition(std::vector<rkTimeZoneTransition> &Transitions, const int Year,
   const SYSTEMTIME &Rule, const int OffsetBefore, const int OffsetAfter, const int DaylightSaving,
   const std::string &Name, const int StartYear, const int EndYear)
{
   int64_t local_us = 0;
   if (not win_transition_local_us(Year, Rule, local_us)) return;

   rkTimeZoneTransition transition;
   transition.Instant         = local_us - (int64_t(OffsetBefore) * 1000000LL);
   transition.Abbreviation    = Name;
   transition.OffsetBefore    = OffsetBefore;
   transition.OffsetAfter     = OffsetAfter;
   transition.DaylightSaving  = DaylightSaving;

   if ((transition.Instant >= win_utc_year_start_us(StartYear)) and
         (transition.Instant < win_utc_year_start_us(EndYear + 1))) {
      Transitions.push_back(std::move(transition));
   }
}

//********************************************************************************************************************

ERR winGetTimeZoneInfo(std::string_view ZoneID, const int StartYear, const int EndYear, rkTimeZoneInfo &Info)
{
   const bool is_local = ZoneID.empty();
   DYNAMIC_TIME_ZONE_INFORMATION dynamic_zone;
   memset(&dynamic_zone, 0, sizeof(dynamic_zone));

   std::string native_id;

   if (is_local) {
      if (GetDynamicTimeZoneInformation(&dynamic_zone) IS TIME_ZONE_ID_INVALID) {
         win_fill_utc_timezone_info(Info, StartYear, EndYear, 1, 1);
         return ERR::Okay;
      }

      native_id = win_wide_to_utf8(dynamic_zone.TimeZoneKeyName);
      if (native_id.empty()) native_id = win_wide_to_utf8(dynamic_zone.StandardName);
   }
   else {
      CSTRING mapped_id = win_windows_id_from_iana(ZoneID);
      native_id = mapped_id ? mapped_id : std::string(ZoneID);

      if (win_is_utc_zone(native_id)) {
         win_fill_utc_timezone_info(Info, StartYear, EndYear, 0, 0);
         return ERR::Okay;
      }

      if (not win_find_timezone(native_id, dynamic_zone)) return ERR::Search;
   }

   Info = rkTimeZoneInfo();
   Info.NativeID    = native_id;
   Info.Source      = "win32";
   Info.StartYear   = StartYear;
   Info.EndYear     = EndYear;
   Info.IsLocal     = is_local ? 1 : 0;
   Info.IsFallback  = 0;

   if (is_local) {
      CSTRING iana_id = win_iana_from_windows_id(native_id);
      Info.ZoneID = iana_id ? iana_id : native_id;
   }
   else Info.ZoneID = std::string(ZoneID);

   TIME_ZONE_INFORMATION year_zone;
   memset(&year_zone, 0, sizeof(year_zone));

   if (not GetTimeZoneInformationForYear(USHORT(StartYear), &dynamic_zone, &year_zone)) {
      if (is_local) return ERR::SystemCall;
      else return ERR::Search;
   }

   Info.BaseOffset = win_timezone_offset_seconds(year_zone.Bias, year_zone.StandardBias);

   for (int year = StartYear; year <= EndYear; year++) {
      memset(&year_zone, 0, sizeof(year_zone));
      if (not GetTimeZoneInformationForYear(USHORT(year), &dynamic_zone, &year_zone)) return ERR::SystemCall;

      const int standard_offset = win_timezone_offset_seconds(year_zone.Bias, year_zone.StandardBias);
      const int daylight_offset = win_timezone_offset_seconds(year_zone.Bias, year_zone.DaylightBias);

      if ((year_zone.DaylightDate.wMonth IS 0) or (year_zone.StandardDate.wMonth IS 0) or
            (standard_offset IS daylight_offset)) {
         continue;
      }

      win_add_timezone_transition(Info.Transitions, year, year_zone.DaylightDate, standard_offset, daylight_offset, 1,
         win_wide_to_utf8(year_zone.DaylightName), StartYear, EndYear);
      win_add_timezone_transition(Info.Transitions, year, year_zone.StandardDate, daylight_offset, standard_offset, 0,
         win_wide_to_utf8(year_zone.StandardName), StartYear, EndYear);
   }

   std::sort(Info.Transitions.begin(), Info.Transitions.end(), [](const rkTimeZoneTransition &A,
      const rkTimeZoneTransition &B) { return A.Instant < B.Instant; });

   return ERR::Okay;
}

//********************************************************************************************************************
// Set system time on Windows - requires administrator privileges

extern "C" int winSetSystemTime(int16_t Year, int16_t Month, int16_t Day, int16_t Hour, int16_t Minute, int16_t Second)
{
   SYSTEMTIME st;
   ZeroMemory(&st, sizeof(st));

   st.wYear         = Year;
   st.wMonth        = Month;
   st.wDay          = Day;
   st.wHour         = Hour;
   st.wMinute       = Minute;
   st.wSecond       = Second;
   st.wMilliseconds = 0;

   // Set the system time - requires SE_SYSTEMTIME_NAME privilege
   if (SetSystemTime(&st)) {
      return 1; // Success
   }
   else {
      // Common error codes:
      // ERROR_PRIVILEGE_NOT_HELD (1314) - Process lacks required privilege
      // ERROR_INVALID_PARAMETER (87) - Invalid time values
      return 0; // Failure
   }
}
