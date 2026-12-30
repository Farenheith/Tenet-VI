// SPDX-License-Identifier: GPL-3.0-or-later
// MSVC's intrin.h, for the two intrinsics audio.cpp uses: the spin hint in its SpinLock and
// the caller's return address inside the copy-channel detour.
#pragma once

#if defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#define YieldProcessor() _mm_pause()
#else
#define YieldProcessor() ((void)0)
#endif

// The address the current function was called from: inside a detour installed by the host,
// the caller in the title, which is what audio.cpp subtracts the image base from.
#define _ReturnAddress() __builtin_return_address(0)