// SPDX-License-Identifier: GPL-3.0-or-later
// Win32 stand-ins for the Tenet-VI PengVIn port: the types, virtual-key codes, exception
// constants and the structured-exception syntax the upstream sources use, over Linux.
//
// The __try/__except mapping follows the kerosene PengVIn port's PV_TRY pattern
// (pengvin-community-mods, GPL-3.0-or-later): a sigsetjmp point a SIGSEGV/SIGBUS handler
// jumps back to when the guarded block faults. Every __except filter in Tenet-VI is
// EXCEPTION_EXECUTE_HANDLER, so the filter is dropped and the handler always runs.
//
// AddVectoredExceptionHandler is mapped onto the same signal router: a fixup that recognises
// its fault address rewrites the register frame and resumes the title there, exactly like
// world.cpp's cloth-in-zone fault fixup does on Windows.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <setjmp.h>
#include <stdio.h>  // the real FILE, as plugin.cpp's trace handle expects

// Win64 calling convention (the title's) for direct calls and detours. GCC spells it ms_abi;
// MSVC's x64 default already is Win64, so upstream builds see nothing.
#if defined(PENGVIN_NATIVE) && defined(__x86_64__)
#define PV_WIN64 __attribute__((ms_abi))
#else
#define PV_WIN64
#endif

typedef int BOOL;
typedef unsigned char BYTE;
typedef unsigned short WORD;
typedef short SHORT;
typedef uint32_t DWORD;
typedef uint32_t UINT;
typedef int32_t LONG;
typedef uint32_t ULONG;
typedef uint64_t DWORD64;
typedef uint64_t ULONG64;
typedef int64_t LONGLONG;
typedef uint64_t ULONGLONG;
typedef void *LPVOID;
typedef const char *LPCSTR;
typedef char CHAR;
typedef wchar_t WCHAR;
typedef void *HANDLE;
typedef void *HMODULE;
typedef void *HINSTANCE;
typedef void *HWND;

#define APIENTRY
#define CALLBACK
#define WINAPI
#define WINBASEAPI

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

#define DLL_PROCESS_ATTACH 1
#define DLL_PROCESS_DETACH 0
#define DLL_THREAD_ATTACH 2
#define DLL_THREAD_DETACH 3

#define MAX_PATH 260
#define INFINITY_DUMMY 0

// File attributes (GetFileAttributesW).
#define FILE_ATTRIBUTE_NORMAL 0x80
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define INVALID_FILE_ATTRIBUTES ((DWORD)0xFFFFFFFF)
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

// Virtual-key codes: the same values PengVIn's on_key callback delivers.
#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_PAUSE 0x13
#define VK_CAPITAL 0x14
#define VK_ESCAPE 0x1B
#define VK_SPACE 0x20
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_END 0x23
#define VK_HOME 0x24
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_INSERT 0x2D
#define VK_DELETE 0x2E
#define VK_F1 0x70
#define VK_F12 0x7B

// Structured-exception constants and shapes world.cpp's fixup handler uses.
#define EXCEPTION_ACCESS_VIOLATION 0xC0000005UL
#define EXCEPTION_CONTINUE_EXECUTION ((LONG)0xFFFFFFFF)
#define EXCEPTION_CONTINUE_SEARCH ((LONG)0)
#define EXCEPTION_EXECUTE_HANDLER 1

typedef struct _EXCEPTION_RECORD {
    DWORD64 ExceptionCode;
    DWORD64 ExceptionFlags;
    DWORD64 ExceptionAddress;
    DWORD64 NumberParameters;
} EXCEPTION_RECORD;

// The general-purpose registers a fixup may read or rewrite. The signal router fills these
// from the faulting ucontext and writes back whatever changed on EXCEPTION_CONTINUE_EXECUTION.
typedef struct _CONTEXT {
    DWORD64 Rax, Rcx, Rdx, Rbx, Rsp, Rbp, Rsi, Rdi;
    DWORD64 R8, R9, R10, R11, R12, R13, R14, R15;
    DWORD64 Rip;
    DWORD64 Xmm0F, Xmm1F; // the two float slots most fixups touch, as raw bits
} CONTEXT;

typedef struct _EXCEPTION_POINTERS {
    EXCEPTION_RECORD *ExceptionRecord;
    CONTEXT *ContextRecord;
} EXCEPTION_POINTERS;

typedef LONG (*PVECTORED_EXCEPTION_HANDLER)(EXCEPTION_POINTERS *ExceptionInfo);

#ifdef __cplusplus
extern "C" {
#endif

// Registered fixups, tried in registration order on every fault the signal router sees.
HANDLE AddVectoredExceptionHandler(ULONG First, PVECTORED_EXCEPTION_HANDLER Handler);
BOOL RemoveVectoredExceptionHandler(HANDLE Handle);

// Installs the SIGSEGV/SIGBUS router in front of PengVIn's own. Idempotent; call before any
// guarded code runs (the mod entry does, before the plugin's attach).
void pv_install_fault_guard(void);

// The module's own file name, as the loader knows it: this port's library path, found with
// dladdr. Tenet-VI derives the folder of its trace file from it.
DWORD GetModuleFileNameW(HMODULE module, wchar_t *buffer, DWORD size);
// The file's attributes, or INVALID_FILE_ATTRIBUTES; stat underneath.
DWORD GetFileAttributesW(const wchar_t *path);
// fopen with both paths converted from wchar_t; 0 on success, an errno otherwise.
int _wfopen_s(FILE **file, const wchar_t *path, const wchar_t *mode);

#ifdef __cplusplus
}
#endif

uint64_t GetTickCount64(void);
void Sleep(DWORD ms);

// ---- The fault guard ------------------------------------------------------------------------

struct PvGuard {
    sigjmp_buf state;
    PvGuard *previous;
    volatile bool armed = false;
    PvGuard() noexcept;
    ~PvGuard() noexcept;
};

#ifdef __cplusplus
// This thread's innermost armed guard, nullptr outside any __try block. Defined in
// fault_guard.cpp; the fiber scheduler takes it aside across a wait.
extern thread_local PvGuard *volatile g_pv_scope;
#endif

// Structured-exception blocks of the upstream sources. Renamed from __try/__except because
// libstdc++ defines __try/__catch of its own (bits/exception_defines.h) and the two would
// collide inside its template bodies. PV_TRY arms the fault guard and runs the block; when a
// fault jumps back, PV_EXCEPT runs the handler. Every __except filter in Tenet-VI is
// EXCEPTION_EXECUTE_HANDLER, so the filter is dropped here; Windows builds map the names back
// to __try/__except through SDK/inc/main.h.
#define PV_TRY                                                                                 \
    if (PvGuard pvGuard; sigsetjmp(pvGuard.state, 0) == 0 && (pvGuard.armed = true))
#define PV_EXCEPT(...) else

// Swaps the title's TEB stack bounds (NtTib.StackBase +0x08, StackLimit +0x10, self-pointer
// +0x30) to [low, high) for as long as the scope lives, so a title __chkstk walking a large
// frame probes this fiber's stack instead of the thread's. Nothing happens off a fiber or on a
// thread without a TEB. Follows the kerosene port's swap_teb_stack.
class PvTebScope {
public:
    explicit PvTebScope(uintptr_t low, uintptr_t high);
    ~PvTebScope();
    PvTebScope(const PvTebScope &) = delete;
    PvTebScope &operator=(const PvTebScope &) = delete;

private:
    bool m_swapped = false;
    uintptr_t m_prev_low = 0, m_prev_high = 0;
    uintptr_t m_teb = 0;
};

// Takes this thread's armed guard aside across a host call: PengVIn recovers faults of its own
// native and Win64 calls, and a longjmp out of one would corrupt its state.
class PvUnguarded {
public:
    PvUnguarded();
    ~PvUnguarded();

private:
    PvGuard *m_saved = nullptr;
};