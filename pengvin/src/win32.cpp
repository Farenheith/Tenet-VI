// SPDX-License-Identifier: GPL-3.0-or-later
// The Win32 calls the upstream sources make that the compat header does not inline: the tick
// count, sleep, and the few file APIs plugin.cpp's trace dump uses.
#include "windows.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dlfcn.h>
#include <sys/stat.h>

uint64_t GetTickCount64(void) {
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ull +
           static_cast<uint64_t>(ts.tv_nsec) / 1000000ull;
}

void Sleep(DWORD ms) {
    if (ms == 0)
        return;
    struct timespec ts {};
    ts.tv_sec = static_cast<time_t>(ms / 1000);
    ts.tv_nsec = static_cast<long>(ms % 1000) * 1000000L;
    nanosleep(&ts, nullptr);
}

// The paths here are this library's own and its data folder's: ASCII in practice, widened
// one code unit at a time, which is all Tenet-VI's trace file needs.
static size_t widen(const char* from, wchar_t* to, size_t cap) {
    size_t n = 0;
    for (; from[n] && n + 1 < cap; ++n)
        to[n] = static_cast<wchar_t>(static_cast<unsigned char>(from[n]));
    to[n] = 0;
    return n;
}

static size_t narrow(const wchar_t* from, char* to, size_t cap) {
    size_t n = 0;
    for (; from[n] && n + 1 < cap; ++n) {
        if (from[n] > 127)
            return 0;  // the trace paths never need more
        to[n] = static_cast<char>(from[n]);
    }
    to[n] = 0;
    return n;
}

extern "C" DWORD GetModuleFileNameW(HMODULE /*module*/, wchar_t* buffer, DWORD size) {
    if (!buffer || size == 0)
        return 0;
    Dl_info self {};
    // Any function of this library names its file; the sentinel handle carries no path.
    if (!dladdr(reinterpret_cast<void*>(&GetModuleFileNameW), &self) || !self.dli_fname)
        return 0;
    const size_t n = widen(self.dli_fname, buffer, size);
    return static_cast<DWORD>(n);
}

extern "C" DWORD GetFileAttributesW(const wchar_t* path) {
    if (!path)
        return INVALID_FILE_ATTRIBUTES;
    char utf8[4096];
    if (!narrow(path, utf8, sizeof utf8))
        return INVALID_FILE_ATTRIBUTES;
    struct stat info {};
    if (stat(utf8, &info) != 0)
        return INVALID_FILE_ATTRIBUTES;
    return S_ISDIR(info.st_mode) ? (FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_DIRECTORY)
                                 : FILE_ATTRIBUTE_NORMAL;
}

extern "C" int _wfopen_s(FILE** file, const wchar_t* path, const wchar_t* mode) {
    if (!file)
        return EINVAL;
    char path8[4096], mode8[16];
    if (!narrow(path, path8, sizeof path8) || !narrow(mode, mode8, sizeof mode8))
        return *file = nullptr, EINVAL;
    *file = fopen(path8, mode8);
    return *file ? 0 : errno;
}