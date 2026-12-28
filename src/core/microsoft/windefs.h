
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#define EXP_ACCESS_VIOLATION    1
#define EXP_BREAKPOINT          2
#define EXP_MISALIGNED_DATA     3
#define EXP_INVALID_CALCULATION 4
#define EXP_DIVIDE_BY_ZERO      5
#define EXP_ILLEGAL_INSTRUCTION 6
#define EXP_STACK_OVERFLOW      7
#define EXP_END                 8 // Array size

#define TSTD_IN  0x01
#define TSTD_OUT 0x02
#define TSTD_ERR 0x04

struct rkTimeZoneTransition {
   int64_t Instant = 0;
   std::string Abbreviation;
   int OffsetBefore = 0;
   int OffsetAfter = 0;
   int DaylightSaving = 0;
};

struct rkTimeZoneInfo {
   std::string ZoneID;
   std::string NativeID;
   std::string Source;
   std::string DataPath;
   std::string Version;
   std::vector<rkTimeZoneTransition> Transitions;
   int BaseOffset = 0;
   int StartYear = 0;
   int EndYear = 0;
   int IsLocal = 0;
   int IsFallback = 0;
};

#ifdef _WIN32
// Use the native DWORD type without importing the Windows SDK macros into Core.
enum class ERR : int32_t;
class extTask;
struct winprocess;
using BREAK_HANDLER = void (*)();
using CRASH_HANDLER = int (*)(int, void *, int, const uintptr_t *);

enum class WinWaitStatus { Signalled, Timeout, Message, Invalid, Abandoned, Failed };

WinWaitStatus winWaitForObjects(int Total, void *const *Handles, int Time, int &Index);

extern "C" ERR winInitialise(BREAK_HANDLER);
extern "C" void winSetUnhandledExceptionFilter(CRASH_HANDLER);
extern "C" int winReadStdInput(void *, void *, int, int *);
extern "C" unsigned long winGetExeDirectory(unsigned long, char *);
extern "C" unsigned long winGetCurrentDirectory(unsigned long, char *);
extern "C" int winSetEnv(const char *, const char *);
extern "C" ERR winTerminateApp(int, int);

extern "C" void deregister_process_pipes(extTask *, void *);
extern "C" void register_process_pipes(extTask *, void *);
extern "C" void task_register_stdout(extTask *, void *);
extern "C" void task_register_stderr(extTask *, void *);
extern "C" void task_deregister_incoming(void *);

extern "C" int winLaunchProcess(extTask *, char *, char *, int8_t, int8_t, winprocess **, char, char *, char *, int *);
extern "C" void winFreeProcess(winprocess *);
extern "C" ERR winGetExitCodeProcess(winprocess *, int *);
extern "C" void winResetStdOut(winprocess *, char *, int *);
extern "C" void winResetStdErr(winprocess *, char *, int *);
extern "C" int winWriteStd(winprocess *, const void *, int);
extern "C" int winReadStd(winprocess *, int, void *, int *);
#endif
