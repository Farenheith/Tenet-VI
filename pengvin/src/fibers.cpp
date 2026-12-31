// SPDX-License-Identifier: GPL-3.0-or-later
// Script fibers over glibc ucontext, the pattern both the official pengvin-mod-sdk header and
// the kerosene port use: every fiber runs on its own 1 MiB stack with a guard page below it,
// resumed from the tick callback (the title's script thread) and giving each frame back through
// fiber_wait, where scriptWait landed.
//
// While a fiber runs, its stack bounds are published to the title's TEB (PvTebScope) so a
// title __chkstk walking a large frame probes the fiber's stack instead of the thread's --
// kerosene's swap_teb_stack, without which a vehicle create or a ground probe from a fiber
// faults on the guard page.
//
// A fiber's turn also takes any armed fault guard aside across the wait: the fiber may resume
// with the guard gone, and a fault inside a host native call belongs to PengVIn to recover.
#include "pv_shim.h"

#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#include <dlfcn.h>

#include <cstdio>
#include <exception>

namespace {

constexpr int kMaxFibers = 32;
constexpr size_t kStackLen = 1u << 20;  // 1 MiB, as the official SDK header and kerosene

struct Fiber {
    ucontext_t uc {};
    char* map = nullptr;  // guard page + stack
    void (*entry)() = nullptr;
    HMODULE module = nullptr;
    bool alive = false;
    bool waiting = false;
    uint64_t wake_ms = 0;
    uintptr_t low = 0, high = 0;
};

Fiber g_fibers[kMaxFibers];
ucontext_t g_host {};
Fiber* g_current = nullptr;

void fiber_trampoline(int index) {
    Fiber& f = g_fibers[index];
    try {
        if (f.entry)
            f.entry();
    } catch (const std::exception& e) {
        char line[256];
        snprintf(line, sizeof line, "a script stopped on an exception: %s", e.what());
        pv::log(line);
    } catch (...) {
        pv::log("a script stopped on an uncaught exception");
    }
    f.alive = false;  // uc_link brings the pump back either way
}

}  // namespace

namespace pv {

uint64_t spawn_fiber(HMODULE module, void (*entry)()) {
    if (!entry)
        return 0;
    const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    void* map = mmap(nullptr, page + kStackLen, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
    if (map == MAP_FAILED) {
        log("a fiber's stack could not be mapped");
        return 0;
    }
    // The page below the stack faults on overflow instead of writing past it.
    if (mprotect(map, page, PROT_NONE) != 0) {
        munmap(map, page + kStackLen);
        return 0;
    }
    for (int i = 0; i < kMaxFibers; ++i) {
        Fiber& f = g_fibers[i];
        if (f.alive)
            continue;
        if (f.map) {
            munmap(f.map, page + kStackLen);
            f.map = nullptr;
        }
        f.uc = ucontext_t {};
        getcontext(&f.uc);
        f.uc.uc_stack.ss_sp = static_cast<char*>(map) + page;
        f.uc.uc_stack.ss_size = kStackLen;
        f.uc.uc_link = &g_host;
        makecontext(&f.uc, reinterpret_cast<void (*)()>(&fiber_trampoline), 1, i);
        f.entry = entry;
        f.module = module;
        f.alive = true;
        f.waiting = false;
        f.wake_ms = 0;
        f.low = reinterpret_cast<uintptr_t>(f.uc.uc_stack.ss_sp);
        f.high = f.low + kStackLen;
        // DIAGNOSTIC: name each fiber so a crash's rsp can be mapped back to the script that
        // owns it. dladdr resolves the entry to its symbol when the build keeps them.
        {
            Dl_info di {};
            const char* name =
                dladdr(reinterpret_cast<void*>(entry), &di) ? di.dli_sname : nullptr;
            logf("teb diag: fiber slot=%d stack=[%llx,%llx) entry=%p script=%s", i,
                 (unsigned long long)f.low, (unsigned long long)f.high,
                 reinterpret_cast<void*>(entry), name ? name : "(no symbol)");
        }
        return static_cast<uint64_t>(i) + 1;
    }
    munmap(map, page + kStackLen);
    log("the fiber limit (32) is reached; a script was not started");
    return 0;
}

void cancel_fibers(HMODULE module) {
    for (Fiber& f : g_fibers)
        if (f.alive && f.module == module && &f != g_current)
            f.alive = false;
}

void cancel_all_fibers() {
    for (Fiber& f : g_fibers)
        if (f.alive && &f != g_current)
            f.alive = false;
}

void pump_fibers() {
    const uint64_t now = GetTickCount64();
    for (Fiber& f : g_fibers) {
        if (!f.alive || &f == g_current)
            continue;
        if (f.waiting && now < f.wake_ms)
            continue;
        f.waiting = false;
        g_current = &f;
        // Publish the fiber's stack bounds to the title's TEB for the whole turn.
        PvTebScope teb(f.low, f.high);
        // DIAGNOSTIC: confirm the scope actually published the fiber's bounds. If gs:0x10 is not
        // f.low here, the title's __chkstk probes the wrong stack and faults (the old crash).
        {
            static int s_diag = 0;  // the pump runs on the one tick thread; no atomic needed
            const uintptr_t got = pv::teb_stack_limit_now();
            if (got != f.low && ++s_diag <= 6)
                pv::logf("teb diag: pump_fibers scope did NOT publish — gs:0x10=%llx want f.low=%llx (high=%llx)",
                         (unsigned long long)got, (unsigned long long)f.low,
                         (unsigned long long)f.high);
        }
        swapcontext(&g_host, &f.uc);
        g_current = nullptr;
        // Back here the fiber is waiting, finished, or refused to run again.
    }
}

void fiber_wait(uint32_t ms) {
    Fiber* f = g_current;
    if (!f)
        return;  // outside a fiber: nothing to give back to
    f->waiting = true;
    f->wake_ms = GetTickCount64() + (ms > 60000 ? 60000 : ms);
    // The guard goes with the fiber across the wait (kerosene's scriptWait).
    PvGuard* saved = g_pv_scope;
    g_pv_scope = nullptr;
    swapcontext(&f->uc, &g_host);
    g_pv_scope = saved;
}

void fiber_stack(uintptr_t* low, uintptr_t* high) {
    if (g_current) {
        if (low)
            *low = g_current->low;
        if (high)
            *high = g_current->high;
    } else {
        if (low)
            *low = 0;
        if (high)
            *high = 0;
    }
}

}  // namespace pv